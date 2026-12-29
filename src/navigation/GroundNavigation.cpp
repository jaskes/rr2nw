#include "GroundNavigation.h"
#include "DeckJoint.h"
#include "GroundTileArchive.h"
#include "CharacterSwimming.h"
#include "WaterMotion.h"

#include <Recast.h>
#include <RecastAlloc.h>
#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <DetourNode.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

namespace rr2nw::navigation {
namespace {
using namespace physics;
constexpr double kPadding=.001;
constexpr unsigned char kCloseToWall=1;
constexpr unsigned char kSwimming=2;
static_assert(sizeof(dtPolyRef)==8,"ground navigation requires Detour DT_POLYREF64; process ABI is unchanged");
constexpr unsigned kMaximumTiles=8192,kMaximumPolygons=4096;
constexpr std::size_t kMiB=1024u*1024u;
enum class Pool : unsigned { Scratch,Resident,Query };
struct AllocationHeader;
struct NativeBudgetExceeded {};
struct Budget {
  Pool pool; std::size_t limit,used=0,peak=0; bool denied=false;
  AllocationHeader* head=nullptr;
  ~Budget();
};
struct Memory {
  std::mutex mutex;
  std::size_t used[3]{},blocks=0;
  std::uint64_t refused=0,rolledBack=0;
};
Memory& MemoryOwner() {
  // Fixed process-lifetime bookkeeping: callbacks may run while static client
  // objects are being destroyed. Do not depend on cross-TU destruction order.
  static Memory* const owner=new Memory; return *owner;
}
constexpr std::size_t kPoolLimits[]={64*kMiB,64*kMiB,8*kMiB};
bool Charge(Budget& budget,std::size_t bytes) {
  auto& owner=MemoryOwner();
  std::lock_guard<std::mutex> lock(owner.mutex);
  const unsigned pool=static_cast<unsigned>(budget.pool);
  if (bytes>budget.limit-budget.used || bytes>kPoolLimits[pool]-owner.used[pool]) {
    budget.denied=true; ++owner.refused; return false;
  }
  budget.used+=bytes; owner.used[pool]+=bytes;
  budget.peak=(std::max)(budget.peak,budget.used);
  return true;
}
void Uncharge(Budget& budget,std::size_t bytes) {
  auto& owner=MemoryOwner();
  std::lock_guard<std::mutex> lock(owner.mutex);
  assert(bytes<=budget.used);
  budget.used-=bytes; owner.used[static_cast<unsigned>(budget.pool)]-=bytes;
}
struct alignas(std::max_align_t) AllocationHeader {
  Budget* budget; std::size_t bytes;
  AllocationHeader* previous=nullptr;
  AllocationHeader* next=nullptr;
};
thread_local Budget* currentScratch=nullptr;
thread_local Budget* currentPermanent=nullptr;
void* Allocate(Budget* budget,std::size_t bytes) {
  if (!budget || bytes>(std::numeric_limits<std::size_t>::max)()-sizeof(AllocationHeader)) {
    auto& owner=MemoryOwner(); std::lock_guard<std::mutex> lock(owner.mutex); ++owner.refused;
    throw NativeBudgetExceeded{};
  }
  const auto charged=bytes+sizeof(AllocationHeader);
  if (!Charge(*budget,charged)) throw NativeBudgetExceeded{};
  auto* header=static_cast<AllocationHeader*>(std::malloc(charged));
  if (!header) { Uncharge(*budget,charged); budget->denied=true; throw NativeBudgetExceeded{}; }
  new (header) AllocationHeader{budget,charged};
  {
    auto& owner=MemoryOwner(); std::lock_guard<std::mutex> lock(owner.mutex);
    header->next=budget->head;
    if (header->next) header->next->previous=header;
    budget->head=header; ++owner.blocks;
  }
  return header+1;
}
void Free(void* pointer) {
  if (!pointer) return;
  auto* header=static_cast<AllocationHeader*>(pointer)-1;
  Uncharge(*header->budget,header->bytes);
  {
    auto& owner=MemoryOwner(); std::lock_guard<std::mutex> lock(owner.mutex);
    if (header->previous) header->previous->next=header->next;
    else header->budget->head=header->next;
    if (header->next) header->next->previous=header->previous;
    --owner.blocks;
  }
  std::free(header);
}
Budget::~Budget() {
  // All legitimate native owners have already unwound. Some upstream raw
  // constructor/local allocations have no RAII owner on an exceptional exit.
  while (head) {
    { auto& owner=MemoryOwner(); std::lock_guard<std::mutex> lock(owner.mutex); ++owner.rolledBack; }
    Free(head+1);
  }
  assert(used==0); // Adapter reservations must also outlive their buffers.
}
void* RecastAllocate(std::size_t bytes,rcAllocHint) { return Allocate(currentScratch,bytes); }
void* DetourAllocate(std::size_t bytes,dtAllocHint hint) {
  return Allocate(hint==DT_ALLOC_TEMP ? currentScratch : currentPermanent,bytes);
}
struct AllocationScope {
  Budget* previousScratch=currentScratch;
  Budget* previousPermanent=currentPermanent;
  AllocationScope(Budget& scratch,Budget& permanent) {
    static std::once_flag installed;
    std::call_once(installed,[] {
      // Exclusive process ownership. Hooks never change while native blocks live.
      rcAllocSetCustom(RecastAllocate,Free); dtAllocSetCustom(DetourAllocate,Free);
    });
    currentScratch=&scratch; currentPermanent=&permanent;
  }
  ~AllocationScope() { currentScratch=previousScratch; currentPermanent=previousPermanent; }
};
struct Reservation {
  Budget* budget=nullptr; std::size_t bytes=0;
  Reservation()=default;
  Reservation(Budget& owner,std::size_t count) : budget(&owner),bytes(count) {
    if (!Charge(owner,count)) throw GroundNavigationError(GroundReason::AllocationCapacity,"bounded adapter buffer allocation");
  }
  ~Reservation() { if (budget) Uncharge(*budget,bytes); }
  Reservation(const Reservation&)=delete;
};
template<class T,void (*Destroy)(T*)> using Owner=std::unique_ptr<T,decltype(Destroy)>;
using NavOwner=Owner<dtNavMesh,dtFreeNavMesh>;
using QueryOwner=Owner<dtNavMeshQuery,dtFreeNavMeshQuery>;
void Require(bool condition,GroundReason reason,const char* message) {
  if (!condition) throw GroundNavigationError(reason,message);
}
bool Finite(Point3 p) { return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z); }
bool Finite(double value) { return std::isfinite(value); }
void Hash(std::uint64_t& value,const void* bytes,std::size_t count) {
  const auto* data=static_cast<const unsigned char*>(bytes);
  for (std::size_t i=0;i<count;++i) { value^=data[i]; value*=1099511628211ull; }
}
bool SameProfile(const BodyDefinition& a,const BodyDefinition& b) {
  if (a.profile!=b.profile || a.motion!=b.motion || a.shape!=b.shape || a.vehicleHull!=b.vehicleHull ||
      a.dimensions.x!=b.dimensions.x || a.dimensions.y!=b.dimensions.y || a.dimensions.z!=b.dimensions.z) return false;
  if (IsChassis(a.motion)) return SameChassis(a.chassis,b.chassis);
  if (a.motion==MotionKind::Drum) return a.drum.slopeRadians==b.drum.slopeRadians;
  return a.swim.enabled==b.swim.enabled && (!a.swim.enabled ||
      (a.swim.referenceHeight==b.swim.referenceHeight && a.swim.hysteresis==b.swim.hysteresis)) &&
      a.character.slopeRadians==b.character.slopeRadians && a.character.stepUp==b.character.stepUp &&
      a.character.stepDown==b.character.stepDown;
}
// Recast stores the height of the capsule's feet. At swimming entry the
// physics controller tests its reference point against the lower water band.
std::optional<double> SwimFloor(const BodyDefinition& body,std::optional<double> water) {
  if (!water || body.motion!=MotionKind::Character || !body.swim.enabled) return {};
  return SurfaceSwimHeight(body.swim,*water)-body.dimensions.x-body.dimensions.y;
}
template<class Visit> void ClipAtHeight(const std::array<Point3,3>& triangle,double height,bool above,Visit visit) {
  std::array<Point3,4> polygon;
  unsigned count=0;
  auto previous=triangle.back();
  for (auto point:triangle) {
    if ((previous.y<height && point.y>height) || (previous.y>height && point.y<height)) {
      const double t=(height-previous.y)/(point.y-previous.y);
      polygon[count++]={previous.x+t*(point.x-previous.x),height,previous.z+t*(point.z-previous.z)};
    }
    if (above ? point.y>=height : point.y<=height) polygon[count++]=point;
    previous=point;
  }
  for (unsigned i=2;i<count;++i) visit(std::array<Point3,3>{polygon[0],polygon[i-1],polygon[i]});
}
bool Inside(Point3 point,const Bounds& bounds) {
  return point.x>=bounds.minimum.x && point.x<=bounds.maximum.x &&
      point.z>=bounds.minimum.z && point.z<=bounds.maximum.z;
}
bool Overlap(const Bounds& a,const Bounds& b) {
  return a.minimum.x<=b.maximum.x && a.maximum.x>=b.minimum.x &&
      a.minimum.z<=b.maximum.z && a.maximum.z>=b.minimum.z;
}
Bounds EmptyBounds() {
  const double high=(std::numeric_limits<double>::max)();
  return {{high,high,high},{-high,-high,-high}};
}
void Include(Bounds& bounds,Point3 point) {
  bounds.minimum={ (std::min)(bounds.minimum.x,point.x),(std::min)(bounds.minimum.y,point.y),(std::min)(bounds.minimum.z,point.z)};
  bounds.maximum={ (std::max)(bounds.maximum.x,point.x),(std::max)(bounds.maximum.y,point.y),(std::max)(bounds.maximum.z,point.z)};
}
bool GoodTriangle(const std::array<Point3,3>& triangle) {
  const Point3 a{triangle[1].x-triangle[0].x,triangle[1].y-triangle[0].y,triangle[1].z-triangle[0].z};
  const Point3 b{triangle[2].x-triangle[0].x,triangle[2].y-triangle[0].y,triangle[2].z-triangle[0].z};
  const Point3 cross{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
  return cross.x*cross.x+cross.y*cross.y+cross.z*cross.z>1e-20;
}
GroundReason PlacementReason(SpawnStatus status) {
  switch(status) {
    case SpawnStatus::Created:return GroundReason::None;
    case SpawnStatus::NoSupport:return GroundReason::NoSupport;
    case SpawnStatus::Occupied:return GroundReason::Occupied;
    case SpawnStatus::OutOfBounds:return GroundReason::OutOfBounds;
    case SpawnStatus::Capacity:return GroundReason::AllocationCapacity;
    default:return GroundReason::InvalidInput;
  }
}
} // namespace

struct GroundNavMesh::Impl {
  Budget resident{Pool::Resident,64*kMiB};
  std::shared_ptr<const WorldDefinition> definition;
  BodyDefinition profile;
  double radius=0,slope=0,vehicleSupportRise=0;
  GroundBakeSettings settings;
  GroundTileRect tiles;
  Bounds coverage;
  bool hasMechanisms=false;
  Bounds mechanismRegion{};
  std::vector<Bounds> mechanismBounds;
  GroundBakeReport report;
  NavOwner nav{nullptr,dtFreeNavMesh};
  std::uint32_t tileColumns=0,tileRows=0;
  unsigned TileCount() const {
    return settings.selectedTiles.empty() ? tiles.width*tiles.height : unsigned(settings.selectedTiles.size());
  }
  bool ContainsTile(unsigned x,unsigned z) const {
    if (x<tiles.x || x-tiles.x>=tiles.width || z<tiles.z || z-tiles.z>=tiles.height) return false;
    const auto& selection=settings.selectedTiles;
    return selection.empty() || std::binary_search(selection.begin(),selection.end(),GroundTileIndex{x,z});
  }
  std::vector<Bounds> MovingSurfaces(const PhysicsWorld& world) const {
    auto surfaces=world.MovingSurfaceBounds(mechanismRegion);
    if (settings.selectedTiles.empty()) return surfaces;
    const auto origin=definition->bounds.minimum;
    const double pad=(report.borderCells+1)*settings.cellSize,size=settings.tileSize;
    surfaces.erase(std::remove_if(surfaces.begin(),surfaces.end(),[&](const Bounds& b) {
      return std::none_of(settings.selectedTiles.begin(),settings.selectedTiles.end(),[&](GroundTileIndex tile) {
        const double x=origin.x+tile.x*size,z=origin.z+tile.z*size;
        return b.minimum.x<=x+size+pad && b.maximum.x>=x-pad && b.minimum.z<=z+size+pad && b.maximum.z>=z-pad;
      });
    }),surfaces.end());
    return surfaces;
  }
  // Native allocations retain &resident, which outlives nav and every query.
};
struct GroundPathSearch::Impl {
  Budget budget{Pool::Query,8*kMiB};
  std::shared_ptr<GroundNavMesh::Impl> mesh;
  GroundQueryLimits limits;
  QueryOwner query{nullptr,dtFreeNavMeshQuery};
  dtQueryFilter filter;
  GroundEndpoint start,goal;
  std::unique_ptr<Reservation> resultStorage;
  GroundPathResult result;
  bool ReachedUnloadedTile() const {
    if (mesh->report.fullWorldCoverage) return false;
    const auto* nodes=query->getNodePool();
    for (int i=1;i<=nodes->getNodeCount();++i) {
      const auto* node=nodes->getNodeAtIdx(i);
      const dtMeshTile* tile;
      const dtPoly* poly;
      mesh->nav->getTileAndPolyByRefUnsafe(node->id,&tile,&poly);
      const auto x=unsigned(tile->header->x),z=unsigned(tile->header->y);
      for (int edge=0;edge<poly->vertCount;++edge) {
        // Detour preserves the portal direction on a baked polygon even
        // when its neighbouring tile has not been added to this sector.
        switch (poly->neis[edge]) {
          case DT_EXT_LINK|0: if (x+1<mesh->tileColumns && !mesh->ContainsTile(x+1,z)) return true; break;
          case DT_EXT_LINK|2: if (z+1<mesh->tileRows && !mesh->ContainsTile(x,z+1)) return true; break;
          case DT_EXT_LINK|4: if (x && !mesh->ContainsTile(x-1,z)) return true; break;
          case DT_EXT_LINK|6: if (z && !mesh->ContainsTile(x,z-1)) return true; break;
        }
      }
    }
    return false;
  }
};
GroundNavigationError::GroundNavigationError(GroundReason reason,const char* message)
    : std::runtime_error(message),reason_(reason) {}
const char* GroundReasonName(GroundReason reason) {
  switch(reason) {
#define RR_NAV_REASON(name) case GroundReason::name:return #name
    RR_NAV_REASON(None); RR_NAV_REASON(InvalidInput); RR_NAV_REASON(InvalidProfile);
    RR_NAV_REASON(IdentityMismatch); RR_NAV_REASON(DynamicGeometryUnsupported);
    RR_NAV_REASON(UnsupportedVerticalRange); RR_NAV_REASON(AllocationCapacity);
    RR_NAV_REASON(TileCapacity); RR_NAV_REASON(SpanCapacity); RR_NAV_REASON(TriangleBudget);
    RR_NAV_REASON(WorkBudget); RR_NAV_REASON(NodeCapacity); RR_NAV_REASON(PathCapacity);
    RR_NAV_REASON(EndpointCapacity); RR_NAV_REASON(OutOfBounds); RR_NAV_REASON(NoSupport);
    RR_NAV_REASON(Occupied); RR_NAV_REASON(AmbiguousLayer); RR_NAV_REASON(NoPolygon);
    RR_NAV_REASON(UnknownCoverage); RR_NAV_REASON(BackendFailure);
#undef RR_NAV_REASON
  }
  return "InvalidReason";
}
GroundMemoryUsage ReadGroundNavigationMemory() {
  auto& owner=MemoryOwner(); std::lock_guard<std::mutex> lock(owner.mutex);
  return {owner.used[0],owner.used[1],owner.used[2],owner.blocks,owner.refused,owner.rolledBack};
}
GroundNavMesh::GroundNavMesh(std::shared_ptr<Impl> impl):impl_(std::move(impl)){}
GroundNavMesh::GroundNavMesh(GroundNavMesh&&) noexcept=default;
GroundNavMesh& GroundNavMesh::operator=(GroundNavMesh&&) noexcept=default;
GroundNavMesh::~GroundNavMesh()=default;
const GroundBakeReport& GroundNavMesh::Report() const {
  Require(bool(impl_),GroundReason::InvalidInput,"moved-from navigation mesh"); return impl_->report;
}
void RefineChassisGrid(GroundBakeSettings& grid,const Bounds& hull) {
  const double radius=std::max(-hull.minimum.x,hull.maximum.x)+kPadding;
  Require(Finite(radius) && radius>kPadding && Finite(grid.cellSize) && grid.cellSize>=.01 &&
      Finite(grid.tileSize) && grid.tileSize>=1 && grid.tileSize<=128,
      GroundReason::InvalidInput,"invalid chassis grid");
  // Recast removes ceil(radius / cellSize) cells on each side. Fit that
  // same number more closely to the physical radius, rounding the number
  // of columns down so the resulting clearance never undercuts the hull.
  const double cells=std::ceil(radius/grid.cellSize);
  const double columns=grid.tileSize/grid.cellSize;
  const double limit=std::min(columns*1.125,grid.tileSize/.01);
  const double refined=std::floor(std::min(limit,grid.tileSize*cells/radius));
  if (refined>columns) grid.cellSize=grid.tileSize/refined;
}
std::vector<GroundTileIndex> GroundTileCorridor(GroundTileRect bounds,GroundTileIndex from,
    GroundTileIndex to,unsigned paddingTiles,unsigned maximumTiles) {
  const auto inBounds=[&](GroundTileIndex p) {
    return p.x>=bounds.x && p.x-bounds.x<bounds.width && p.z>=bounds.z && p.z-bounds.z<bounds.height;
  };
  Require(inBounds(from) && inBounds(to) && std::uint64_t(bounds.x)+bounds.width<=kMaximumTiles &&
      std::uint64_t(bounds.z)+bounds.height<=kMaximumTiles && paddingTiles<=kMaximumTiles &&
      maximumTiles>0 && maximumTiles<=kMaximumTiles,GroundReason::InvalidInput,"invalid ground tile corridor");
  if (to.z<from.z) std::swap(from,to);
  // Twice the tile-centre coordinates keep exact corner contacts integral.
  const std::int64_t sx=2LL*from.x+1,sz=2LL*from.z+1,ex=2LL*to.x+1,ez=2LL*to.z+1;
  const auto dz=ez-sz,denominator=dz ? 2*dz : 2;
  std::vector<GroundTileIndex> result;
  for (unsigned z=bounds.z;z<bounds.z+bounds.height;++z) {
    const std::int64_t low=2LL*z-2LL*paddingTiles,high=2LL*z+2+2LL*paddingTiles;
    if (high<sz || low>ez) continue;
    const auto x0=dz ? sx*dz+(ex-sx)*(std::max(low,sz)-sz) : sx;
    const auto x1=dz ? sx*dz+(ex-sx)*(std::min(high,ez)-sz) : ex;
    // Include both touching neighbours at an exact tile corner: Detour
    // polygons connect across edges, never diagonally across a point.
    const int left=std::max(int(bounds.x),int((std::min(x0,x1)+denominator-1)/denominator)-1-int(paddingTiles));
    const int right=std::min(int(bounds.x+bounds.width-1),int(std::max(x0,x1)/denominator)+int(paddingTiles));
    Require(result.size()+std::size_t(right-left+1)<=maximumTiles,GroundReason::TileCapacity,"ground tile corridor exceeds budget");
    for (int x=left;x<=right;++x) result.push_back({unsigned(x),z});
  }
  return result;
}
std::vector<GroundTileIndex> GroundTileSpan(const std::vector<GroundTileIndex>& corridor,
    GroundTileIndex from,GroundTileIndex to) {
  const auto valid=[](GroundTileIndex p) { return p.x<kMaximumTiles && p.z<kMaximumTiles; };
  Require(valid(from) && valid(to),GroundReason::InvalidInput,"invalid ground span endpoints");
  // Separating axes of a tile and the swept square: X, Z and the normal
  // to the segment. Both half-tile extents contribute to each projection.
  const std::int64_t dx=std::int64_t(to.x)-from.x,dz=std::int64_t(to.z)-from.z;
  std::vector<GroundTileIndex> span;
  for (const auto p:corridor) {
    Require(valid(p),GroundReason::InvalidInput,"invalid ground span tile");
    const std::int64_t x=std::int64_t(p.x)-from.x,z=std::int64_t(p.z)-from.z;
    if (std::abs(2*x-dx)<=std::abs(dx)+2 && std::abs(2*z-dz)<=std::abs(dz)+2 &&
        std::abs(dx*z-dz*x)<=std::abs(dx)+std::abs(dz)) span.push_back(p);
  }
  return span;
}
namespace {
// Reserve half of the smallest voxel dimension around a traffic snapshot.
// Corresponding corners bound the displacement of the whole convex footprint.
// Always compare with the cut that was baked, never the previous observation.
double TrafficMargin(const GroundBakeSettings& grid) {
  return .5*std::min(grid.cellHeight,grid.cellSize);
}
bool WithinTrafficMargin(const GroundObstacle& a,const GroundObstacle& b,double margin) {
  return std::abs(a.top-b.top)<=margin && std::equal(a.base.begin(),a.base.end(),b.base.begin(),[=](Point3 p,Point3 q) {
    return std::abs(p.y-q.y)<=margin && std::hypot(p.x-q.x,p.z-q.z)<=margin;
  });
}
}
GroundSectorMatch GroundNavMesh::Match(const BodyDefinition& profile,GroundTileRect area,const GroundBakeSettings& settings,
    const PhysicsWorld* liveWorld) const {
  if (!impl_ || impl_->settings.obstacles.size()!=settings.obstacles.size() ||
      !area.width || !area.height || !SameProfile(impl_->profile,profile)) return GroundSectorMatch::Incompatible;
  const auto& grid=impl_->settings;
  if (grid.tileSize!=settings.tileSize || grid.cellSize!=settings.cellSize || grid.cellHeight!=settings.cellHeight ||
      grid.triangulateDenseContours!=settings.triangulateDenseContours ||
      (liveWorld && !liveWorld->UsesDefinition(impl_->definition))) return GroundSectorMatch::Incompatible;
  const auto& tiles=impl_->tiles;
  if (area.x<tiles.x || area.z<tiles.z || std::uint64_t(area.x)+area.width>std::uint64_t(tiles.x)+tiles.width ||
      std::uint64_t(area.z)+area.height>std::uint64_t(tiles.z)+tiles.height) return GroundSectorMatch::Incompatible;
  if (!grid.selectedTiles.empty()) {
    if (!settings.selectedTiles.empty()) {
      if (!std::includes(grid.selectedTiles.begin(),grid.selectedTiles.end(),settings.selectedTiles.begin(),settings.selectedTiles.end()))
        return GroundSectorMatch::Incompatible;
    } else {
      if (std::uint64_t(area.width)*area.height>grid.selectedTiles.size()) return GroundSectorMatch::Incompatible;
      for (unsigned z=area.z;z<area.z+area.height;++z)
        for (unsigned x=area.x;x<area.x+area.width;++x) if (!impl_->ContainsTile(x,z)) return GroundSectorMatch::Incompatible;
    }
  }
  if (impl_->hasMechanisms && !liveWorld) return GroundSectorMatch::Incompatible;
  for (std::size_t i=0;i<grid.obstacles.size();++i)
    if (!WithinTrafficMargin(grid.obstacles[i],settings.obstacles[i],TrafficMargin(grid)))
      return GroundSectorMatch::ObstaclesMoved;
  if (impl_->hasMechanisms && impl_->mechanismBounds!=impl_->MovingSurfaces(*liveWorld))
    return GroundSectorMatch::ObstaclesMoved;
  return GroundSectorMatch::Current;
}
bool GroundNavMesh::PathClearOfMovedSurfaces(const GroundPathResult& path,const PhysicsWorld& world,
    const std::vector<GroundObstacle>& traffic) const {
  if (!impl_ || path.status!=GroundPathStatus::Full || path.corridor.empty() ||
      path.meshIdentity!=impl_->report.identity || !world.UsesDefinition(impl_->definition) ||
      traffic.size()!=impl_->settings.obstacles.size()) return false;
  // Obstacles only remove walkable area. Moving one away cannot invalidate a
  // positive path. Check every newly occupied box, including incoming surfaces.
  auto moved=impl_->MovingSurfaces(world);
  const auto& baked=impl_->mechanismBounds;
  moved.erase(std::remove_if(moved.begin(),moved.end(),[&](const Bounds& b) {
    return std::find(baked.begin(),baked.end(),b)!=baked.end();
  }),moved.end());
  const auto& grid=impl_->settings;
  for (std::size_t i=0;i<traffic.size();++i)
    if (!WithinTrafficMargin(grid.obstacles[i],traffic[i],TrafficMargin(grid))) moved.push_back(traffic[i].Envelope());
  if (moved.empty()) return true;
  const auto hull=GroundVehicleBounds(impl_->profile);
  const double reach=hull ? std::hypot(std::max(-hull->minimum.x,hull->maximum.x),
      std::max(-hull->minimum.z,hull->maximum.z)) : impl_->radius;
  const double margin=std::max(reach,(impl_->report.borderCells+1)*grid.cellSize);
  const double vertical=impl_->vehicleSupportRise+(impl_->report.climbCells+2)*grid.cellHeight+kPadding;
  for (const auto ref:path.corridor) {
    const dtMeshTile* tile=nullptr;
    const dtPoly* poly=nullptr;
    if (dtStatusFailed(impl_->nav->getTileAndPolyByRef(ref,&tile,&poly))) return false;
    Bounds space=EmptyBounds();
    const auto include=[&](const float* v){ Include(space,{v[0],v[1],v[2]}); };
    for (int i=0;i<poly->vertCount;++i) include(tile->verts+3*poly->verts[i]);
    const auto& detail=tile->detailMeshes[poly-tile->polys];
    for (int i=0;i<detail.vertCount;++i) include(tile->detailVerts+3*(detail.vertBase+i));
    space.minimum.x-=margin; space.maximum.x+=margin;
    space.minimum.z-=margin; space.maximum.z+=margin;
    space.minimum.y-=vertical;
    space.maximum.y+=vertical+impl_->report.heightCells*grid.cellHeight;
    for (const auto& b:moved)
      if (Overlap(b,space) && b.minimum.y<=space.maximum.y && b.maximum.y>=space.minimum.y) return false;
  }
  return true;
}
std::vector<GroundBoundary> GroundNavMesh::WalkingBoundaries(const GroundPathResult& path) const {
  if (!impl_ || path.meshIdentity!=impl_->report.identity || path.corridor.empty() ||
      impl_->profile.motion!=MotionKind::Character) return {};
  const dtMeshTile* tile=nullptr;
  const dtPoly* poly=nullptr;
  if (dtStatusFailed(impl_->nav->getTileAndPolyByRef(path.corridor.back(),&tile,&poly)) ||
      poly->getArea()==kSwimming) return {};
  std::vector<GroundBoundary> result;
  for (int i=0;i<poly->vertCount;++i) {
    if (poly->neis[i]) continue;
    const auto a=tile->verts+3*poly->verts[i];
    const auto b=tile->verts+3*poly->verts[(i+1)%poly->vertCount];
    const double dx=b[0]-a[0],dz=b[2]-a[2],length=std::hypot(dx,dz);
    if (length<2*impl_->radius) continue;
    // Detour polygons wind clockwise in X/Z. Project toward the goal
    // while keeping a capsule radius clear of either corner.
    const double inset=impl_->radius/length;
    const double along=((path.goal.x-a[0])*dx+(path.goal.z-a[2])*dz)/(length*length);
    const double t=std::clamp(along,inset,1-inset);
    result.push_back({{a[0]+dx*t,a[1]+(b[1]-a[1])*t,a[2]+dz*t},{-dz/length,0,dx/length}});
  }
  return result;
}
GroundPathSearch::GroundPathSearch(std::unique_ptr<Impl> impl):impl_(std::move(impl)){}
GroundPathSearch::GroundPathSearch(GroundPathSearch&&) noexcept=default;
GroundPathSearch& GroundPathSearch::operator=(GroundPathSearch&&) noexcept=default;
GroundPathSearch::~GroundPathSearch()=default;

struct GroundBake::Impl {
  struct Carve { Bounds bounds; std::array<float,12> footprint{}; };
  std::shared_ptr<GroundNavMesh::Impl> mesh=std::make_shared<GroundNavMesh::Impl>();
  Budget scratch;
  Owner<void,rcFree> boundStorage{nullptr,rcFree};
  const GroundTileArchive* archive;
  std::vector<Carve> footprints;
  std::uint64_t cookKey=14695981039346656037ull,padded=0;
  double height=0,tileCells=0;
  unsigned turnCells=0;
  bool prepared=false;
  Impl(std::shared_ptr<const WorldDefinition> definition,const BodyDefinition& profile,GroundTileRect tiles,
      const GroundBakeSettings& settings,const GroundTileArchive* archiveSource,const PhysicsWorld* liveWorld);
  void PrepareSource();
  void BuildTile(unsigned x,unsigned z,unsigned* remaining,bool first);
  void backend(bool good,const char* message) const {
    Require(good&&!scratch.denied&&!mesh->resident.denied,
        scratch.denied||mesh->resident.denied ? GroundReason::AllocationCapacity : GroundReason::BackendFailure,message);
  }
};
GroundBake::Impl::Impl(std::shared_ptr<const WorldDefinition> definition,const BodyDefinition& profile,GroundTileRect tiles,
    const GroundBakeSettings& settings,const GroundTileArchive* archiveSource,const PhysicsWorld* liveWorld)
    :scratch{Pool::Scratch,settings.scratchBytes},archive(archiveSource) {
  const auto began=std::chrono::steady_clock::now();
  Require(definition && !definition->identity.empty(),GroundReason::InvalidInput,"missing world identity");
  const auto& bounds=definition->bounds;
  Require(Finite(bounds.minimum)&&Finite(bounds.maximum)&&bounds.minimum.x<bounds.maximum.x &&
      bounds.minimum.y<bounds.maximum.y&&bounds.minimum.z<bounds.maximum.z,GroundReason::InvalidInput,"invalid world bounds");
  const bool drum=profile.motion==MotionKind::Drum;
  const auto vehicle=GroundVehicleBounds(profile);
  Require(vehicle || (profile.motion==MotionKind::Character&&profile.shape==ShapeKind::Capsule&&Finite(profile.dimensions)&&
      profile.dimensions.x>=.02&&profile.dimensions.x<=100&&profile.dimensions.x==profile.dimensions.z&&
      (profile.dimensions.y==0||profile.dimensions.y>=.02)&&profile.dimensions.y<=100&&profile.chassis.axles.empty()&&Finite(profile.character.slopeRadians)&&
      profile.character.slopeRadians>=0&&profile.character.slopeRadians<=1.4&&Finite(profile.character.stepUp)&&
      profile.character.stepUp>=0&&profile.character.stepUp<=profile.dimensions.x+profile.dimensions.y),
      GroundReason::InvalidProfile,"unsupported ground navigation profile");
  if (profile.motion==MotionKind::Character)
    Require(ValidSwim(profile),GroundReason::InvalidProfile,"invalid character swimming profile");
  Require(Finite(settings.cellSize)&&settings.cellSize>=.01&&settings.cellSize<=10&&
      Finite(settings.cellHeight)&&settings.cellHeight>=.01&&settings.cellHeight<=1&&
      Finite(settings.tileSize)&&settings.tileSize>=1&&settings.tileSize<=128&&
      settings.scratchBytes>0&&settings.scratchBytes<=64*kMiB&&settings.residentBytes>0&&settings.residentBytes<=64*kMiB&&
      settings.maximumTiles>0&&settings.maximumTiles<=kMaximumTiles&&settings.maximumSpansPerTile>0&&
      settings.maximumSpansPerTile<=1000000&&settings.maximumTriangleVisits>0&&
      settings.maximumPolygonsPerTile>0&&settings.maximumPolygonsPerTile<=kMaximumPolygons,
      GroundReason::InvalidInput,"invalid bake settings");
  const bool mechanisms=!definition->boxSurfaces.empty() || std::any_of(definition->scene.placements.begin(),
      definition->scene.placements.end(),[](const StaticPlacement& placement){ return placement.kinematic; });
  Require(!mechanisms || liveWorld,GroundReason::DynamicGeometryUnsupported,"moving level geometry requires live surface bounds");
  Require(!liveWorld || liveWorld->UsesDefinition(definition),GroundReason::IdentityMismatch,"navigation world mismatch");
  tileCells=settings.tileSize/settings.cellSize;
  Require(std::abs(tileCells-std::round(tileCells))<1e-9,GroundReason::InvalidInput,"tile size must be an integer number of cells");
  tileCells=std::round(tileCells);
  const double columns=std::ceil((bounds.maximum.x-bounds.minimum.x)/settings.tileSize);
  const double rows=std::ceil((bounds.maximum.z-bounds.minimum.z)/settings.tileSize);
  Require(columns<=kMaximumTiles&&rows<=kMaximumTiles,
      GroundReason::TileCapacity,"world tile coordinate exceeds bounded range");
  const auto& selection=settings.selectedTiles;
  const auto count=selection.empty() ? std::uint64_t(tiles.width)*tiles.height : selection.size();
  Require(tiles.width&&tiles.height&&std::uint64_t(tiles.x)+tiles.width<=columns&&
      std::uint64_t(tiles.z)+tiles.height<=rows&&count<=settings.maximumTiles,
      GroundReason::TileCapacity,"selected tiles exceed bounds/work budget");
  for (std::size_t i=0;i<selection.size();++i) {
    const auto p=selection[i];
    Require(p.x>=tiles.x && p.x-tiles.x<tiles.width && p.z>=tiles.z && p.z-tiles.z<tiles.height &&
        (!i || selection[i-1]<p),GroundReason::InvalidInput,"invalid or unordered tile selection");
  }
  mesh->tileColumns=unsigned(columns); mesh->tileRows=unsigned(rows);
  mesh->resident.limit=settings.residentBytes; mesh->definition=std::move(definition);
  mesh->profile=profile; mesh->settings=settings; mesh->tiles=tiles;
  mesh->coverage={{bounds.minimum.x+tiles.x*settings.tileSize,bounds.minimum.y,bounds.minimum.z+tiles.z*settings.tileSize},
      {(std::min)(bounds.maximum.x,bounds.minimum.x+(tiles.x+tiles.width)*settings.tileSize),bounds.maximum.y,
       (std::min)(bounds.maximum.z,bounds.minimum.z+(tiles.z+tiles.height)*settings.tileSize)}};
  auto& report=mesh->report;
  report.nativeReferenceBytes=sizeof(dtPolyRef);
  static std::atomic<std::uint64_t> nextIdentity{1}; report.identity=nextIdentity.fetch_add(1);
  report.contentHash=14695981039346656037ull;
  report.fullWorldCoverage=count==std::uint64_t(mesh->tileColumns)*mesh->tileRows;
  // A straight corridor needs the chassis width. Longitudinal overhang
  // and turning clearance depend on heading and are resolved by the vehicle.
  mesh->radius=vehicle ? std::max(-vehicle->minimum.x,vehicle->maximum.x) : profile.dimensions.x;
  mesh->slope=drum ? profile.drum.slopeRadians : vehicle ? profile.chassis.slopeRadians : profile.character.slopeRadians;
  if (vehicle) mesh->vehicleSupportRise=std::hypot(mesh->radius,std::max(-vehicle->minimum.z,vehicle->maximum.z))*std::tan(mesh->slope);
  height=vehicle ? vehicle->maximum.y-vehicle->minimum.y : 2*(profile.dimensions.x+profile.dimensions.y);
  footprints.reserve(settings.obstacles.size());
  for (const auto& obstacle:settings.obstacles) {
    // Recast's convex-area test samples cell centers. Include every cell
    // touched by the rectangle, including a narrow corner between centers.
    const auto padAxis=[&](Point3 end) {
      const double dx=end.x-obstacle.base[0].x,dz=end.z-obstacle.base[0].z;
      const double lengthSquared=dx*dx+dz*dz;
      Require(Finite(lengthSquared) && lengthSquared>1e-12,GroundReason::InvalidInput,"empty obstacle edge");
      const double scale=.5*settings.cellSize*(std::abs(dx)+std::abs(dz))/lengthSquared+
          TrafficMargin(settings)/std::sqrt(lengthSquared);
      return Point3{dx*scale,0,dz*scale};
    };
    const auto a=padAxis(obstacle.base[1]),b=padAxis(obstacle.base[3]);
    auto paddedObstacle=obstacle;
    auto& carve=footprints.emplace_back();
    for (unsigned i=0;i<4;++i) {
      const auto p=obstacle.base[i];
      Require(Finite(p) && std::abs(p.x)<=1e7 && std::abs(p.z)<=1e7 && p.y==obstacle.base[0].y &&
          Finite(obstacle.top) && p.y<obstacle.top,GroundReason::InvalidInput,"invalid obstacle footprint");
      const double sa=i==1 || i==2 ? 1 : -1,sb=i>=2 ? 1 : -1;
      auto& q=paddedObstacle.base[i];
      q.x+=sa*a.x+sb*b.x; q.z+=sa*a.z+sb*b.z;
      carve.footprint[3*i]=float(q.x); carve.footprint[3*i+2]=float(q.z);
    }
    carve.bounds=paddedObstacle.Envelope();
    carve.bounds.minimum.y-=height+kPadding+settings.cellHeight+TrafficMargin(settings);
    carve.bounds.maximum.y+=kPadding+settings.cellHeight+TrafficMargin(settings);
  }
  report.radiusCells=static_cast<unsigned>(std::ceil((mesh->radius+kPadding)/settings.cellSize));
  // rcErodeWalkableArea compares an 8-bit distance with uint8_t(2 * radius).
  Require(report.radiusCells<=127,GroundReason::TileCapacity,"profile erosion radius exceeds the native distance range");
  report.heightCells=static_cast<unsigned>(std::ceil((height+2*kPadding)/settings.cellHeight));
  // nextafter avoids losing an exactly intended .30/.05 step to binary rounding.
  // Adjacent raster samples on a continuous slope can differ by this much.
  // Vehicles follow continuous terrain through their native ground contacts.
  const double climb=vehicle ? std::ceil(std::sqrt(2.)*settings.cellSize*std::tan(mesh->slope)/settings.cellHeight)*settings.cellHeight
      : profile.character.stepUp;
  report.climbCells=static_cast<unsigned>(std::floor(std::nextafter(climb/settings.cellHeight,
      (std::numeric_limits<double>::infinity)())));
  // A turn can need more room than a straight passage. Retain the narrow
  // passage and prefer a wider approach when the surrounding space permits.
  if (IsChassis(profile.motion)) {
    const double length=std::max(-vehicle->minimum.z,vehicle->maximum.z);
    double extra=std::hypot(mesh->radius,length)-mesh->radius;
    if (profile.motion==MotionKind::Wheeled)
      extra=std::max(extra,profile.chassis.MinimumTurnRadius());
    turnCells=static_cast<unsigned>(std::min(127.,std::ceil(extra/settings.cellSize)));
  }
  report.borderCells=report.radiusCells+turnCells+3;
  mesh->hasMechanisms=mechanisms;
  if (mechanisms) {
    const double border=(report.borderCells+1)*settings.cellSize;
    mesh->mechanismRegion=mesh->coverage;
    mesh->mechanismRegion.minimum.x-=border; mesh->mechanismRegion.minimum.z-=border;
    mesh->mechanismRegion.maximum.x+=border; mesh->mechanismRegion.maximum.z+=border;
    mesh->mechanismBounds=mesh->MovingSurfaces(*liveWorld);
  }
  if (archive && !archive->For(mesh->definition)) archive=nullptr;
  if (archive) {
    const auto field=[&](const auto& v){ Hash(cookKey,&v,sizeof(v)); };
    field(mesh->radius); field(mesh->slope); field(height); field(report.climbCells);
    field(settings.cellSize); field(settings.cellHeight); field(settings.tileSize); field(turnCells);
    field(profile.motion); field(settings.maximumSpansPerTile); field(settings.maximumTriangleVisits);
    field(settings.maximumPolygonsPerTile);
    // Both budgets are capped at 64 MiB. Preserve the original x86 key width.
    field(std::uint32_t(settings.scratchBytes)); field(std::uint32_t(settings.residentBytes));
    if (settings.triangulateDenseContours) field(std::uint32_t{0x31495254}); // TRI1
    if (IsChassis(profile.motion) && profile.chassis.canDriveSubmerged) field(std::uint32_t{0x31444542}); // BED1
    else if (mesh->definition->scene.waterHeight) field(std::uint32_t{0x31524853}); // SHR1
    if (const auto floor=SwimFloor(profile,mesh->definition->scene.waterHeight)) {
      field(std::uint32_t{0x324d5753}); field(*floor); // SWM2
    }
  }
  padded=std::uint64_t(tileCells)+2*report.borderCells;
  Require(padded*padded<=1100000&&report.heightCells<255,GroundReason::TileCapacity,"tile grid or compact clearance range exceeded");
  AllocationScope allocation(scratch,mesh->resident);
  Require(mesh->definition->scene.placements.size()<=1000000,GroundReason::InvalidInput,"placement count exceeded");
  auto* initializingNav=dtAllocNavMesh();
  dtNavMeshParams navParams{};
  navParams.orig[0]=float(bounds.minimum.x); navParams.orig[2]=float(bounds.minimum.z);
  navParams.tileWidth=navParams.tileHeight=float(settings.tileSize);
  // Detour hashes world tile coordinates independently of its resident slot index.
  navParams.maxTiles=int(count);
  navParams.maxPolys=int(settings.maximumPolygonsPerTile);
  dtStatus initialized=0;
  try { initialized=initializingNav->init(&navParams); }
  catch (const NativeBudgetExceeded&) {
    // Pinned dtNavMesh::init writes m_maxTiles before allocation/zeroing its
    // tile array. Its destructor is unsafe if init throws at either allocation.
    // No constructed non-POD children exist yet: free object storage now;
    // resident Budget cleans raw backing blocks after other owners unwind.
    dtFree(initializingNav); throw;
  }
  mesh->nav.reset(initializingNav);
  backend(dtStatusSucceed(initialized),"Detour tiled mesh initialization");
  report.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();
}
void GroundBake::Impl::PrepareSource() {
  const auto& scene=mesh->definition->scene;
  const auto& terrain=mesh->definition->terrain;
  const auto& settings=mesh->settings;
  const auto& tiles=mesh->tiles;
  const auto& bounds=mesh->definition->bounds;
  auto& report=mesh->report;
  boundStorage.reset(rcAlloc(scene.placements.size()*sizeof(Bounds),RC_ALLOC_TEMP));
  backend(scene.placements.empty()||bool(boundStorage),"placement bounds allocation");
  auto* placementBounds=static_cast<Bounds*>(boundStorage.get());
  std::uint64_t vertexVisits=0;
  std::uint64_t validatedTriangles=0;
  const double border=report.borderCells*settings.cellSize;
  const Bounds sector{{mesh->coverage.minimum.x-border,0,mesh->coverage.minimum.z-border},
      {bounds.minimum.x+(tiles.x+tiles.width)*settings.tileSize+border,0,
       bounds.minimum.z+(tiles.z+tiles.height)*settings.tileSize+border}};
  Reservation reachStorage(scratch,scene.models.size()*sizeof(double));
  std::vector<double> modelReach;
  modelReach.reserve(scene.models.size());
  for (const auto& model:scene.models) {
    double largestCoordinate=0;
    for (const auto& vertex:model.mesh.vertices) {
      Require(++vertexVisits<=10000000,GroundReason::TriangleBudget,"source vertex validation budget exhausted");
      Require(Finite(vertex)&&std::abs(vertex.x)<=1e7&&std::abs(vertex.y)<=1e7&&std::abs(vertex.z)<=1e7,
          GroundReason::InvalidInput,"nonfinite/out-of-range source vertex");
      largestCoordinate=std::max({largestCoordinate,std::abs(vertex.x),std::abs(vertex.y),std::abs(vertex.z)});
    }
    // A validated rigid rotation preserves length to 1e-5. Twice the
    // largest component bounds all three coordinates after rotation.
    modelReach.push_back(2*largestCoordinate);
    for (const auto& t:model.mesh.triangles) {
      Require(++validatedTriangles<=settings.maximumTriangleVisits,GroundReason::TriangleBudget,"source triangle validation budget exhausted");
      Require(t.a<model.mesh.vertices.size()&&t.b<model.mesh.vertices.size()&&t.c<model.mesh.vertices.size(),
          GroundReason::InvalidInput,"invalid source triangle index");
    }
  }
  for (std::size_t i=0;i<scene.placements.size();++i) {
    const auto& placement=scene.placements[i];

    Require(placement.model<scene.models.size(),GroundReason::InvalidInput,"invalid placement model index");
    try { ValidatePlacement(placement); } catch (...) { throw GroundNavigationError(GroundReason::InvalidInput,"invalid placement matrix"); }
    new (placementBounds+i) Bounds(EmptyBounds());
    if (placement.kinematic) continue; // Carved at its current native pose below.
    const auto& source=scene.models[placement.model].mesh;
    report.sourceTriangles+=source.triangles.size();
    vertexVisits+=source.vertices.size();
    Require(vertexVisits<=10000000,GroundReason::TriangleBudget,"placement bounds vertex budget exhausted");
    const double reach=modelReach[placement.model];
    const auto& m=placement.transform;
    const Point3 origin{m[0][3],m[1][3],m[2][3]};
    const Bounds coarse{{origin.x-reach,0,origin.z-reach},{origin.x+reach,0,origin.z+reach}};
    if (!Overlap(coarse,sector) && std::max({std::abs(origin.x),std::abs(origin.y),std::abs(origin.z)})+reach<=1e7)
      continue;
    for (auto vertex:source.vertices) {
      vertex=TransformPoint(placement,vertex);
      Require(Finite(vertex)&&std::abs(vertex.x)<=1e7&&std::abs(vertex.y)<=1e7&&std::abs(vertex.z)<=1e7,
          GroundReason::InvalidInput,"out-of-range placed vertex");
      Include(placementBounds[i],vertex);
    }
  }
  if (!terrain.samples.empty()) {
    double ignored=0;
    try { Require(SampleTerrainHeight(terrain,0,0,ignored),GroundReason::InvalidInput,"invalid source terrain"); }
    catch (const std::exception&) { throw GroundNavigationError(GroundReason::InvalidInput,"invalid source terrain"); }
    report.sourceTriangles+=std::uint64_t(terrain.width)*terrain.height*2;
  }
  Require(!scene.waterHeight||Finite(*scene.waterHeight),GroundReason::InvalidInput,"nonfinite water height");
}
void GroundBake::Impl::BuildTile(unsigned x,unsigned z,unsigned* remaining,bool first) {
  const auto& scene=mesh->definition->scene;
  const auto& terrain=mesh->definition->terrain;
  const auto& bounds=mesh->definition->bounds;
  const auto& settings=mesh->settings;
  auto& report=mesh->report;
  const double border=report.borderCells*settings.cellSize;
  Bounds tile{{bounds.minimum.x+x*settings.tileSize-border,0,bounds.minimum.z+z*settings.tileSize-border},
      {bounds.minimum.x+(x+1)*settings.tileSize+border,0,bounds.minimum.z+(z+1)*settings.tileSize+border}};
  const bool carve=std::any_of(footprints.begin(),footprints.end(),[&](const Carve& f){return Overlap(tile,f.bounds);});
  // Store only tiles derived entirely from permanent geometry on disk.
  const double padding=settings.cellSize*.5;
  auto paddedTile=tile;
  paddedTile.minimum.x-=padding; paddedTile.minimum.z-=padding;
  paddedTile.maximum.x+=padding; paddedTile.maximum.z+=padding;
  const bool hasMover=std::any_of(mesh->mechanismBounds.begin(),mesh->mechanismBounds.end(),
      [&](const Bounds& b){return Overlap(b,paddedTile);});
  auto* tileArchive=carve || hasMover ? nullptr : archive;
  const GroundTileArchive::Tile key{x,z,settings.maximumPolygonsPerTile,cookKey};
  if (remaining) {
    // The installed level pack defines the schedule. Private cache hits
    // cost one full turn, exactly like fresh Recast or a traffic cut.
    const auto cost=tileArchive ? tileArchive->PreparedBytes(key) : 0;
    if (!cost || cost>*remaining) {
      *remaining=0;
      if (!first) return;
    } else *remaining-=cost;
  }
  using TileData=Owner<void,dtFree>;
  const auto install=[&](TileData tileData,int bytes,unsigned polys) {
    auto* data=static_cast<unsigned char*>(tileData.get());
    if (data) {
      Hash(report.contentHash,data,std::size_t(bytes));
      backend(dtStatusSucceed(mesh->nav->addTile(data,bytes,DT_TILE_FREE_DATA,0,nullptr)),"cooked tile insertion");
      tileData.release();
      report.polygons+=polys; report.maximumTilePolygons=std::max(report.maximumTilePolygons,polys);
    } else ++report.emptyTiles;
  };
  if (tileArchive) {
    unsigned char* data=nullptr; int bytes=0; unsigned polys=0;
    bool bundled=false;
    if (tileArchive->Read(key,data,bytes,polys,&bundled)) {
      ++report.tiles; report.columns+=padded*padded;
      if (bundled) ++report.packagedTiles;
      install(TileData(data,dtFree),bytes,polys);
      ++report.loadedTiles;
      return;
    }
  }
  // An unavailable spill file can require a new bake. Never run two
  // such bakes or start one at the end of a batch of cached tiles.
  if (remaining) {
    *remaining=0;
    if (!first) return;
  }
  ++report.tiles; report.columns+=padded*padded;
  if (!prepared) {
    const auto start=std::chrono::steady_clock::now();
    PrepareSource();
    report.sourceMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    prepared=true;
  }
  const auto* placementBounds=static_cast<const Bounds*>(boundStorage.get());
  const auto visitsBeforeTile=report.triangleVisits;
  const auto rasterizedBeforeTile=report.rasterizedTriangles;
  std::unique_ptr<Reservation> terrainStorage;
  TriangleMesh terrainMesh; // Destroy buffers before releasing their reservation.
  if (!terrain.samples.empty()&&tile.maximum.x>0&&tile.minimum.x<terrain.width*terrain.cellSize&&
      tile.maximum.z>-double(terrain.height)*terrain.cellSize&&tile.minimum.z<0) {
    const auto loX=unsigned((std::max)(0.0,std::floor(tile.minimum.x/terrain.cellSize)));
    const auto loRow=unsigned((std::max)(0.0,std::floor(-tile.maximum.z/terrain.cellSize)));
    const auto hiX=unsigned((std::min)(double(terrain.width),std::ceil(tile.maximum.x/terrain.cellSize)));
    const auto hiRow=unsigned((std::min)(double(terrain.height),std::ceil(-tile.minimum.z/terrain.cellSize)));
    if (hiX>loX&&hiRow>loRow) {
      const auto w=hiX-loX,h=hiRow-loRow;
      const std::size_t bytes=std::size_t(w+1)*(h+1)*sizeof(Point3)+std::size_t(w)*h*2*sizeof(Triangle);
      terrainStorage=std::make_unique<Reservation>(scratch,bytes);
      terrainMesh=BuildTerrainMesh(terrain,{loX,loRow,w,h});
    }
  }
  const auto swimFloor=SwimFloor(mesh->profile,scene.waterHeight);
  auto triangles=[&](auto visit) {
    auto accept=[&](const std::array<Point3,3>& triangle,bool swimming=false) {
      Require(++report.triangleVisits<=settings.maximumTriangleVisits,GroundReason::TriangleBudget,"triangle visit budget exhausted");
      auto box=EmptyBounds(); for (auto p:triangle) Include(box,p);
      if (Overlap(box,tile)&&GoodTriangle(triangle)) visit(triangle,swimming);
    };
    for (const auto& t:terrainMesh.triangles) {
      const std::array<Point3,3> triangle{terrainMesh.vertices[t.a],terrainMesh.vertices[t.b],terrainMesh.vertices[t.c]};
      accept(triangle);
      if (swimFloor) ClipAtHeight(triangle,*swimFloor,false,[&](auto wet) {
        for (auto& p:wet) p.y=*swimFloor;
        accept(wet,true);
      });
    }
    for (std::size_t i=0;i<scene.placements.size();++i) if (Overlap(placementBounds[i],tile)) {
      const auto& placement=scene.placements[i]; const auto& model=scene.models[placement.model].mesh;
      for (const auto& t:model.triangles) accept({TransformPoint(placement,model.vertices[t.a]),
          TransformPoint(placement,model.vertices[t.b]),TransformPoint(placement,model.vertices[t.c])});
    }
  };
  auto extent=EmptyBounds();
  triangles([&](const auto& triangle,bool) { for (auto point:triangle) Include(extent,point); });
  if (extent.minimum.y>extent.maximum.y) {
    if (tileArchive) tileArchive->Write(key,nullptr,0);
    ++report.emptyTiles; return;
  }
  rcConfig config{};
  config.cs=float(settings.cellSize); config.ch=float(settings.cellHeight);
  config.walkableSlopeAngle=float(mesh->slope*180/3.14159265358979323846);
  config.walkableHeight=int(report.heightCells); config.walkableClimb=int(report.climbCells);
  config.walkableRadius=int(report.radiusCells); config.borderSize=int(report.borderCells);
  config.tileSize=int(tileCells); config.width=config.height=int(padded); config.maxVertsPerPoly=6;
  config.maxSimplificationError=0; config.detailSampleDist=config.cs*6; config.detailSampleMaxError=config.ch;
  config.bmin[0]=float(tile.minimum.x); config.bmin[2]=float(tile.minimum.z);
  config.bmax[0]=float(tile.maximum.x); config.bmax[2]=float(tile.maximum.z);
  config.bmin[1]=float(std::floor(extent.minimum.y/settings.cellHeight)*settings.cellHeight-2*settings.cellHeight);
  config.bmax[1]=float(std::ceil(extent.maximum.y/settings.cellHeight)*settings.cellHeight+height+4*settings.cellHeight);
  Require((double(config.bmax[1])-config.bmin[1])/settings.cellHeight<RC_SPAN_MAX_HEIGHT,
      GroundReason::UnsupportedVerticalRange,"tile height exceeds Recast span range");
  rcContext context(false);
  Owner<rcHeightfield,rcFreeHeightField> field(rcAllocHeightfield(),rcFreeHeightField);
  backend(bool(field),"heightfield allocation");
  backend(rcCreateHeightfield(&context,*field,config.width,config.height,config.bmin,config.bmax,config.cs,config.ch),"heightfield creation");
  const bool dryFloor=scene.waterHeight && !swimFloor &&
      !(IsChassis(mesh->profile.motion) && mesh->profile.chassis.canDriveSubmerged);
  const auto rasterize=[&](const std::array<Point3,3>& triangle,bool swimming,bool submerged) {
    float vertices[9]; for (unsigned i=0;i<3;++i) {
      vertices[3*i]=float(triangle[i].x); vertices[3*i+1]=float(triangle[i].y); vertices[3*i+2]=float(triangle[i].z);
    }
    const int indices[]={0,1,2}; unsigned char area=0;
    // Recast uses normal.y > cos(limit). For zero slope even an upward
    // horizontal triangle compares equal and would disappear.
    if (mesh->slope==0) {
      const auto& a=triangle[0]; const auto& b=triangle[1]; const auto& c=triangle[2];
      if (a.y==b.y && a.y==c.y && (b.z-a.z)*(c.x-a.x)>(b.x-a.x)*(c.z-a.z)) area=RC_WALKABLE_AREA;
    } else rcMarkWalkableTriangles(&context,config.walkableSlopeAngle,vertices,3,indices,1,&area);
    if (swimming) area=kSwimming;
    if (submerged) area=RC_NULL_AREA;
    backend(rcRasterizeTriangle(&context,vertices,vertices+3,vertices+6,area,*field,config.walkableClimb),"triangle rasterization");
    ++report.rasterizedTriangles;
  };
  triangles([&](const auto& triangle,bool swimming) {
    if (dryFloor) {
      const auto below=[&](Point3 p){return PhysicsWorld::FloorIsSubmerged(p.y,*scene.waterHeight);};
      const auto count=std::count_if(triangle.begin(),triangle.end(),below);
      if (count==3) { rasterize(triangle,false,true); return; }
      if (count) {
        // Classify the source face before the raster rounds its height.
        // A shallow bed and the dry bank can otherwise occupy the same voxel.
        const double shore=*scene.waterHeight-PhysicsWorld::ContactSkin;
        ClipAtHeight(triangle,shore,false,[&](const auto& wet){rasterize(wet,false,true);});
        ClipAtHeight(triangle,shore,true,[&](const auto& dry){rasterize(dry,false,false);});
        return;
      }
    }
    rasterize(triangle,swimming,false);
  });
  rcFilterLowHangingWalkableObstacles(&context,config.walkableClimb,*field);
  std::uint32_t spans=0,walkableBefore=0,walkableAfter=0;
  for (int i=0;i<field->width*field->height;++i) for (auto* span=field->spans[i];span;span=span->next) {
    Require(++spans<=settings.maximumSpansPerTile,GroundReason::SpanCapacity,"tile span budget exhausted");
    if (span->area!=RC_NULL_AREA) ++walkableBefore;
  }
  // The ledge test compares the highest and lowest of *opposite* neighbours.
  // On a continuous ramp those points can be two cells apart. Connectivity
  // still uses the single-neighbour climb below.
  const int ledgeClimb=mesh->profile.motion!=MotionKind::Character ? std::max(config.walkableClimb,
      int(std::ceil(2*settings.cellSize*std::tan(mesh->slope)/settings.cellHeight))) : config.walkableClimb;
  rcFilterLedgeSpans(&context,config.walkableHeight,ledgeClimb,*field);
  for (int i=0;i<field->width*field->height;++i) for (auto* span=field->spans[i];span;span=span->next)
    if (span->area!=RC_NULL_AREA) ++walkableAfter;
  report.walkableBeforeLedges+=walkableBefore;
  report.ledgeFilteredSpans+=walkableBefore-walkableAfter;
  rcFilterWalkableLowHeightSpans(&context,config.walkableHeight,*field);
  Owner<rcCompactHeightfield,rcFreeCompactHeightfield> compact(rcAllocCompactHeightfield(),rcFreeCompactHeightfield);
  backend(bool(compact),"compact heightfield allocation");
  backend(rcBuildCompactHeightfield(&context,config.walkableHeight,config.walkableClimb,*field,*compact),"compact heightfield build");
  field.reset();
  if (scene.waterHeight && extent.minimum.y<=*scene.waterHeight+kPadding &&
      !(IsChassis(mesh->profile.motion) && mesh->profile.chassis.canDriveSubmerged)) {
    const auto mask=[&](unsigned begin,unsigned end,double limit) {
      for (unsigned i=begin;i<end;++i)
        if (config.bmin[1]+compact->spans[i].y*double(config.ch)<=limit) compact->areas[i]=RC_NULL_AREA;
    };
    if (!swimFloor) mask(0,compact->spanCount,*scene.waterHeight-PhysicsWorld::ContactSkin);
    else for (int z=0;z<compact->height;++z) for (int x=0;x<compact->width;++x) {
      const double px=config.bmin[0]+(x+.5)*config.cs,pz=config.bmin[2]+(z+.5)*config.cs;
      const bool wetTerrain=px>=0 && px<terrain.width*terrain.cellSize && pz<=0 && pz>-double(terrain.height)*terrain.cellSize;
      const auto cell=compact->cells[z*compact->width+x];
      mask(cell.index,cell.index+cell.count,wetTerrain ? *swimFloor-kPadding : *scene.waterHeight+kPadding);
    }
  }
  if (carve) for (const auto& f:footprints) {
    if (!Overlap(tile,f.bounds)) continue;
    // Remove floors from which this body would overlap the blocker in Y.
    // Ordinary erosion below supplies the horizontal clearance exactly once.
    const auto bottom=float(std::max(f.bounds.minimum.y,double(compact->bmin[1])));
    const auto top=float(std::min(f.bounds.maximum.y,double(compact->bmax[1])));
    if (bottom<=top) rcMarkConvexPolyArea(&context,f.footprint.data(),4,bottom,top,RC_NULL_AREA,*compact);
  }
  if (hasMover) for (const auto& b:mesh->mechanismBounds) {
    if (!Overlap(b,paddedTile)) continue;
    const double low=std::max(double(compact->bmin[1]),b.minimum.y-height-kPadding-settings.cellHeight);
    const double high=std::min(double(compact->bmax[1]),b.maximum.y+kPadding+settings.cellHeight);
    if (low>high) continue;
    const float bottom[]={float(b.minimum.x-padding),float(low),float(b.minimum.z-padding)};
    const float top[]={float(b.maximum.x+padding),float(high),float(b.maximum.z+padding)};
    rcMarkBoxArea(&context,bottom,top,RC_NULL_AREA,*compact);
  }
  // The immutable scene and cook key determine the compact span layout.
  // Compare every area byte, including stacked floors, before erosion or
  // region building can change it. Even sub-cell motion can close a lane.
  std::vector<unsigned char> traffic;
  if (archive && carve && !settings.triangulateDenseContours && compact->spanCount>0 &&
      unsigned(compact->spanCount)<=GroundTileArchive::trafficTileLimit) {
    unsigned char* data=nullptr; int bytes=0; unsigned polygons=0;
    if (archive->ReadTraffic(key,compact->areas,compact->spanCount,data,bytes,polygons)) {
      install(TileData(data,dtFree),bytes,polygons);
      ++report.reusedTrafficTiles;
      return;
    }
    try { traffic.assign(compact->areas,compact->areas+compact->spanCount); }
    catch (const std::bad_alloc&) { /* Optional. Finish the uncached tile. */ }
  }
  backend(rcErodeWalkableArea(&context,config.walkableRadius,*compact),"walkable erosion");
  backend(rcBuildDistanceField(&context,*compact),"distance field");
  // Recast chamfer distances increase by two per cell along an axis.
  if (turnCells) {
    for (int i=0;i<compact->spanCount;++i)
      if (compact->areas[i]!=RC_NULL_AREA && compact->dist[i]<2*turnCells)
        compact->areas[i]=kCloseToWall;
    // Region partitioning needs distances to the new area boundaries.
    backend(rcBuildDistanceField(&context,*compact),"vehicle clearance regions");
  }
  backend(rcBuildRegions(&context,*compact,config.borderSize,0,0),"walkable regions");
  Owner<rcContourSet,rcFreeContourSet> contours(rcAllocContourSet(),rcFreeContourSet);
  Owner<rcPolyMesh,rcFreePolyMesh> polys(rcAllocPolyMesh(),rcFreePolyMesh);
  Owner<rcPolyMeshDetail,rcFreePolyMeshDetail> detail(rcAllocPolyMeshDetail(),rcFreePolyMeshDetail);
  backend(contours&&polys&&detail,"polygon storage allocation");
  backend(rcBuildContours(&context,*compact,0,0,*contours),"contour build");
  int verticesPerPolygon=6;
  if (settings.triangulateDenseContours) {
    // Recast triangulates first and then repeatedly scans every polygon pair
    // for the next convex merge. Keep the same contours and original triangles
    // on complex tiles when the triangle upper bound fits Detour's slots.
    unsigned largest=0;
    std::uint64_t triangleBound=0;
    for (int i=0;i<contours->nconts;++i) {
      const auto vertices=unsigned(contours->conts[i].nverts);
      largest=std::max(largest,vertices);
      if (vertices>2) triangleBound+=vertices-2;
    }
    if (largest>48 && triangleBound<=settings.maximumPolygonsPerTile) verticesPerPolygon=3;
  }
  if (verticesPerPolygon==3) ++report.triangulatedTiles;
  backend(rcBuildPolyMesh(&context,*contours,verticesPerPolygon,*polys),"polygon build");
  if (polys->npolys>int(settings.maximumPolygonsPerTile)||polys->nverts>=65535) {
    std::size_t overlappingPlacements=0;
    for (std::size_t i=0;i<scene.placements.size();++i)
      if (Overlap(placementBounds[i],tile)) ++overlappingPlacements;
    std::uint64_t contourVertices=0,rawContourVertices=0;
    for (int i=0;i<contours->nconts;++i) {
      contourVertices+=contours->conts[i].nverts;
      rawContourVertices+=contours->conts[i].nrverts;
    }
    // Capture the rejected tile before native owners unwind. No changed
    // capacity, simplification, coverage, or second bake on this failure.
    char diagnostic[1536];
    std::snprintf(diagnostic,sizeof(diagnostic),
        "tile polygon/reference capacity exceeded: tile_x=%u tile_z=%u polygons=%d vertices=%d "
        "polygon_cap=%u vertex_limit_exclusive=65535 ref_bytes=%zu tile_slots=%u "
        "cell_size=%.17g cell_height=%.17g padded_columns=%d "
        "padded_xz=[%.17g,%.17g,%.17g,%.17g] y_bounds=[%.17g,%.17g] "
        "overlapping_placements=%zu terrain_triangles=%zu triangle_visits=%llu rasterized_triangles=%llu "
        "spans=%u compact_spans=%d contours=%d contour_vertices=%llu raw_contour_vertices=%llu "
        "walkable_before_ledges=%u ledge_filtered_spans=%u "
        "scratch_live_bytes=%zu scratch_peak_bytes_bake=%zu resident_live_bytes=%zu resident_peak_bytes=%zu",
        x,z,polys->npolys,polys->nverts,settings.maximumPolygonsPerTile,sizeof(dtPolyRef),mesh->TileCount(),
        settings.cellSize,settings.cellHeight,config.width,
        tile.minimum.x,tile.maximum.x,tile.minimum.z,tile.maximum.z,
        double(config.bmin[1]),double(config.bmax[1]),overlappingPlacements,terrainMesh.triangles.size(),
        static_cast<unsigned long long>(report.triangleVisits-visitsBeforeTile),
        static_cast<unsigned long long>(report.rasterizedTriangles-rasterizedBeforeTile),
        spans,compact->spanCount,contours->nconts,
        static_cast<unsigned long long>(contourVertices),static_cast<unsigned long long>(rawContourVertices),
        walkableBefore,walkableBefore-walkableAfter,scratch.used,scratch.peak,mesh->resident.used,mesh->resident.peak);
    throw GroundNavigationError(GroundReason::TileCapacity,diagnostic);
  }
  if (!polys->npolys) {
    if (tileArchive) tileArchive->Write(key,nullptr,0);
    if (!traffic.empty()) archive->WriteTraffic(key,std::move(traffic),nullptr,0,0);
    ++report.emptyTiles; return;
  }
  backend(rcBuildPolyMeshDetail(&context,*polys,*compact,config.detailSampleDist,config.detailSampleMaxError,*detail),"detail mesh build");
  for (int i=0;i<polys->npolys;++i) polys->flags[i]=1;
  dtNavMeshCreateParams params{};
  params.verts=polys->verts; params.vertCount=polys->nverts; params.polys=polys->polys;
  params.polyAreas=polys->areas; params.polyFlags=polys->flags; params.polyCount=polys->npolys; params.nvp=polys->nvp;
  params.detailMeshes=detail->meshes; params.detailVerts=detail->verts; params.detailVertsCount=detail->nverts;
  params.detailTris=detail->tris; params.detailTriCount=detail->ntris;
  params.walkableHeight=float(height+2*kPadding); params.walkableRadius=float(mesh->radius+kPadding);
  params.walkableClimb=float(report.climbCells*settings.cellHeight);
  params.cs=config.cs; params.ch=config.ch; params.tileX=int(x); params.tileY=int(z); params.buildBvTree=true;
  std::copy(polys->bmin,polys->bmin+3,params.bmin); std::copy(polys->bmax,polys->bmax+3,params.bmax);
  unsigned char* data=nullptr; int bytes=0;
  backend(dtCreateNavMeshData(&params,&data,&bytes),"Detour tile data build");
  TileData tileData(data,dtFree);
  if (tileArchive) tileArchive->Write(key,data,bytes);
  if (!traffic.empty()) archive->WriteTraffic(key,std::move(traffic),data,bytes,unsigned(polys->npolys));
  install(std::move(tileData),bytes,unsigned(polys->npolys));
}

GroundBake::GroundBake(std::shared_ptr<const WorldDefinition> definition,const BodyDefinition& profile,
    GroundTileRect tiles,const GroundBakeSettings& settings,const GroundTileArchive* archive,const PhysicsWorld* liveWorld) try
    :impl_(std::make_unique<Impl>(std::move(definition),profile,tiles,settings,archive,liveWorld)) {}
catch (const NativeBudgetExceeded&) {
  throw GroundNavigationError(GroundReason::AllocationCapacity,"native navigation allocation budget exhausted");
} catch (const std::bad_alloc&) {
  throw GroundNavigationError(GroundReason::AllocationCapacity,"navigation adapter allocation failed");
}
GroundBake::GroundBake(GroundBake&&) noexcept=default;
GroundBake& GroundBake::operator=(GroundBake&&) noexcept=default;
GroundBake::~GroundBake()=default;
bool GroundBake::HasTraffic() const {
  Require(bool(impl_),GroundReason::InvalidInput,"inactive ground bake");
  return !impl_->mesh->settings.obstacles.empty();
}
GroundBakeCheckpoint GroundBake::Checkpoint() const {
  const auto count=Report().tiles;
  const auto& mesh=*impl_->mesh;
  return {mesh.tiles,mesh.settings,mesh.mechanismBounds,count};
}
GroundBake::GroundBake(std::shared_ptr<const WorldDefinition> definition,const BodyDefinition& profile,
    const GroundBakeCheckpoint& saved,const GroundTileArchive* archive,const PhysicsWorld& world)
    :GroundBake(std::move(definition),profile,saved.area,saved.grid,archive,&world) {
  auto& mesh=*impl_->mesh;
  Require(saved.tilesBuilt<=mesh.TileCount() && (mesh.hasMechanisms || saved.movingSurfaces.empty()),
      GroundReason::InvalidInput,"invalid ground bake checkpoint");
  for (const auto& b:saved.movingSurfaces)
    Require(Finite(b.minimum) && Finite(b.maximum) && b.minimum.x<=b.maximum.x && b.minimum.y<=b.maximum.y &&
        b.minimum.z<=b.maximum.z && Overlap(b,mesh.mechanismRegion),GroundReason::InvalidInput,"invalid saved mechanism bounds");
  mesh.mechanismBounds=saved.movingSurfaces;
  if (saved.tilesBuilt) Advance(saved.tilesBuilt);
}
const GroundBakeReport& GroundBake::Report() const {
  Require(bool(impl_),GroundReason::InvalidInput,"inactive ground bake");
  return impl_->mesh->report;
}
bool GroundBake::AdvanceQueued(unsigned maximumTiles,unsigned maximumBytes) {
  Require(maximumBytes>0,GroundReason::InvalidInput,"empty ground bake byte quota");
  // A single-tile turn needs no pack lookup to decide the next tile.
  if (maximumTiles==1 && impl_ && !Finished()) {
    ++impl_->mesh->report.queueTurns;
    return Advance(1);
  }
  return AdvanceSlice(maximumTiles,maximumBytes);
}
bool GroundBake::Advance(std::uint32_t maximumTiles) { return AdvanceSlice(maximumTiles,0); }
bool GroundBake::AdvanceSlice(std::uint32_t maximumTiles,unsigned batchBytes) try {
  Require(impl_ && maximumTiles,GroundReason::InvalidInput,"invalid ground bake slice");
  auto& mesh=*impl_->mesh;
  const auto& tiles=mesh.tiles;
  auto& report=mesh.report;
  const auto began=std::chrono::steady_clock::now();
  AllocationScope allocation(impl_->scratch,mesh.resident);
  const unsigned total=mesh.TileCount();
  if (batchBytes && report.tiles<total) ++report.queueTurns;
  unsigned remaining=batchBytes ? batchBytes : 1;
  for (unsigned i=0;i<maximumTiles && report.tiles<total && remaining;++i) {
    const auto next=report.tiles;
    const auto tileBegin=std::chrono::steady_clock::now();
    const auto tile=mesh.settings.selectedTiles.empty() ? GroundTileIndex{tiles.x+next%tiles.width,tiles.z+next/tiles.width} :
        mesh.settings.selectedTiles[next];
    impl_->BuildTile(tile.x,tile.z,batchBytes ? &remaining : nullptr,i==0);
    if (report.tiles==next) break;
    const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-tileBegin).count();
    report.maximumTileMilliseconds=std::max(report.maximumTileMilliseconds,elapsed);
  }
  if (report.tiles==total) {
    impl_->boundStorage.reset();
    Require(impl_->scratch.used==0,GroundReason::BackendFailure,"native scratch lifetime mismatch");
  }
  report.scratchPeakBytes=impl_->scratch.peak;
  report.residentBytes=mesh.resident.used;
  report.milliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();
  return report.tiles==total;
} catch (const NativeBudgetExceeded&) {
  impl_.reset();
  throw GroundNavigationError(GroundReason::AllocationCapacity,"native navigation allocation budget exhausted");
} catch (const std::bad_alloc&) {
  impl_.reset();
  throw GroundNavigationError(GroundReason::AllocationCapacity,"navigation adapter allocation failed");
} catch (...) {
  impl_.reset();
  throw;
}
bool GroundBake::Finished() const {
  return impl_ && impl_->mesh->report.tiles==impl_->mesh->TileCount();
}
GroundNavMesh GroundBake::CompletedMesh() const {
  Require(Finished(),GroundReason::InvalidInput,"ground bake is incomplete");
  return GroundNavMesh(impl_->mesh);
}
GroundNavMesh GroundBake::TakeMesh() {
  auto result=CompletedMesh();
  impl_.reset();
  return result;
}
GroundNavMesh BakeGroundNavigation(std::shared_ptr<const WorldDefinition> definition,
    const BodyDefinition& profile,GroundTileRect tiles,const GroundBakeSettings& settings,
    const std::function<void(const GroundBakeReport&)>& progress,GroundTileArchive* archive,const PhysicsWorld* liveWorld) {
  GroundBake bake(std::move(definition),profile,tiles,settings,archive,liveWorld);
  do {
    if (progress) progress(bake.Report());
  } while (!bake.Advance(tiles.width));
  return bake.TakeMesh();
}

void SetCharacterDepartureBand(SpawnRequest& request,const CharacterSupport& support) {
  // On an incline the round foot touches uphill of the centre ray. Bound
  // their height difference by the radius and the steepest walkable grade.
  const double cosine=std::cos(request.body.character.slopeRadians);
  const double rise=request.body.dimensions.x*(1/cosine-cosine);
  request.maximumSlopeRadians=request.body.character.slopeRadians;
  request.supportMinimumY=support.point.y-rise-.025;
  request.supportMaximumY=support.point.y+.025;
}

SurfaceId SelectVehicleDeparture(const PhysicsWorld& world,SpawnRequest& request) {
  const auto motion=request.body.motion;
  if (!IsChassis(motion) && motion!=MotionKind::Drum) return 0;
  const double slope=motion==MotionKind::Drum ? request.body.drum.slopeRadians : request.body.chassis.slopeRadians;
  const auto p=request.pose.position;
  double floor=0;
  SurfaceId surface=0;
  // An overhead beam can lie inside the nominal suspension/grade band.
  // The current centre (or fitted retreat centre) is below that beam.
  const double high=std::min(p.y,request.supportMaximumY);
  const double minUp=std::cos(slope);
  const bool hit=world.SampleDriveSurface(p.x,p.z,request.supportMinimumY,high,
      floor,&surface,request.requiredSurface,request.terrainOnly,minUp);
  // A ray through a seam may reach the terrain below a supported axle.
  if (!request.terrainOnly && (!hit || world.IsTerrainSurface(surface))) {
    const double low=hit ? floor+PhysicsWorld::ContactSkin : request.supportMinimumY;
    if (const auto joint=SampleDeckJoint(world,p.x,p.z,low,high,minUp,request.requiredSurface)) {
      surface=joint->surface;
      floor=joint->height;
    }
  }
  if (!surface) return 0;
  request.centerSupportY=floor;
  request.terrainOnly=world.IsTerrainSurface(surface);
  request.requiredSurface=request.terrainOnly ? 0 : surface;
  return surface;
}

std::optional<Point3> FitWalkingLeg(const PhysicsWorld& world,BodyHandle walker,SpawnRequest request,
    Point3 from,Point3 to) {
  const auto& body=request.body;
  const double radius=body.dimensions.x;
  const double span=std::hypot(to.x-from.x,to.z-from.z);
  if (body.motion!=MotionKind::Character || !(radius>0.) || !std::isfinite(span)) return {};
  if (!span) return from;
  const double grade=std::tan(body.character.slopeRadians);
  const double stride=std::min(1.,radius/std::max(1.,grade));
  const double samples=std::ceil(span/stride);
  if (samples>=(std::numeric_limits<unsigned>::max)()) return {};
  const unsigned steps=static_cast<unsigned>(samples);
  const double cosine=std::cos(body.character.slopeRadians);
  const double gradeRise=span/steps*grade;
  const double climb=std::max(gradeRise,body.character.stepUp)+.025;
  const double drop=std::max(gradeRise,body.character.stepDown)+.025;
  const double rayDepth=(radius+PhysicsWorld::ContactSkin)/cosine-radius;
  const auto water=world.Definition()->scene.waterHeight;
  Point3 last=from;
  for (unsigned i=1;i<=steps;++i) {
    const double t=double(i)/steps;
    request.pose.position={from.x+t*(to.x-from.x),last.y,from.z+t*(to.z-from.z)};
    // The centre ray can hit below the capsule's bottom on a slope, while
    // the uphill contact on the sphere can lie above it.
    const double bottom=last.y-body.dimensions.y-radius;
    request.supportMinimumY=bottom-drop-rayDepth;
    request.supportMaximumY=bottom+climb+radius*(1-cosine);
    const auto fit=world.CheckPlacement(request);
    if (fit.status!=SpawnStatus::Created || !world.ClearCharacterSweep(walker,last,fit.pose.position)) return {};
    const double change=fit.pose.position.y-last.y;
    if (change>climb || -change>drop) return {};
    // Where the capsule can reach the water, check the actual floor rather
    // than its centre height. Walking polygons exclude submerged floors.
    const double fittedBottom=fit.pose.position.y-body.dimensions.y-radius;
    if (water && fittedBottom-rayDepth<=*water) {
      double floor=0;
      if (!world.SampleWalkingFloor(request.pose.position.x,request.pose.position.z,fittedBottom-rayDepth-.025,
          fittedBottom+.025,body.character.slopeRadians,floor) || PhysicsWorld::FloorIsSubmerged(floor,*water)) return {};
    }
    last=fit.pose.position;
  }
  return last;
}

namespace {
struct WalkingLink {
  enum class Mode { Ground, Swim, StepOff };
  BodyHandle walker;
  Point3 from;
  unsigned* previewSteps=nullptr;
  Mode mode=Mode::Ground;
};

bool ReachesWalkingPolygon(const PhysicsWorld& world,const WalkingLink& link,SpawnRequest candidate,
    Point3 fitted,double polygonY,double tolerance) {
  if (!link.previewSteps && std::hypot(fitted.x-link.from.x,fitted.z-link.from.z)<=kPadding) return true;
  const double halfCylinder=candidate.body.dimensions.y,radius=candidate.body.dimensions.x;
  const double slope=candidate.body.character.slopeRadians;
  std::optional<Point3> reached;
  if (link.mode==WalkingLink::Mode::StepOff) {
    // Reject a solid partition before spending the shared contact budget.
    if (!world.ClearSegment(link.walker,{},link.from,fitted)) return false;
  } else {
    candidate.requiredSurface=0; // Flush faces on one deck can have different IDs.
    candidate.terrainOnly=false;
    reached=FitWalkingLeg(world,link.walker,std::move(candidate),link.from,fitted);
  }
  if (!reached || std::abs(reached->y-fitted.y)>PhysicsWorld::ContactSkin) {
    if (!link.previewSteps || !world.PreviewWalkingApproach(link.walker,fitted,*link.previewSteps)) return false;
  }
  if (!link.previewSteps) return true;
  // The recovery query spans more than the original contact band. Match
  // this polygon to the floor below the sphere at the end of the walk.
  const double sphereY=fitted.y-halfCylinder;
  double floor=0;
  return world.SampleWalkingFloor(fitted.x,fitted.z,sphereY-(radius+kPadding)/std::cos(slope)-.025,
      sphereY-radius+.025,slope,floor) && std::abs(floor-polygonY)<=tolerance;
}

GroundEndpoint QueryEndpoint(const GroundNavMesh::Impl& mesh,const PhysicsWorld& world,
    const SpawnRequest& request,double snap,GroundEndpointUse use,const WalkingLink* link=nullptr,
    const GroundPathSearch::Impl* reached=nullptr) try {
  GroundEndpoint result;
  result.meshIdentity=mesh.report.identity;
  if (!world.UsesDefinition(mesh.definition)) { result.reason=GroundReason::IdentityMismatch; return result; }
  if (!SameProfile(mesh.profile,request.body)) { result.reason=GroundReason::InvalidProfile; return result; }
  if (!Inside(request.pose.position,mesh.definition->bounds)) { result.reason=GroundReason::OutOfBounds; return result; }
  if (!Inside(request.pose.position,mesh.coverage)) { result.reason=GroundReason::UnknownCoverage; return result; }
  if (!mesh.settings.selectedTiles.empty()) {
    const auto& origin=mesh.definition->bounds.minimum;
    const auto p=request.pose.position;
    const auto x=std::min(mesh.tileColumns-1,unsigned((p.x-origin.x)/mesh.settings.tileSize));
    const auto z=std::min(mesh.tileRows-1,unsigned((p.z-origin.z)/mesh.settings.tileSize));
    if (!mesh.ContainsTile(x,z)) { result.reason=GroundReason::UnknownCoverage; return result; }
  }
  const bool arrival=use==GroundEndpointUse::ArrivalArea;
  const bool walkingArea=arrival && request.body.motion==MotionKind::Character;
  if (arrival) {
    if (!Finite(snap) || snap<0 || request.mode!=SpawnMode::Grounded) return result;
    if (walkingArea && (snap==0 || request.terrainOnly==bool(request.requiredSurface))) return result;
    snap=std::min(snap,mesh.settings.tileSize);
  }
  const bool transit=use==GroundEndpointUse::SurfaceTransit || (arrival && !walkingArea);
  const bool swimming=link && link->mode==WalkingLink::Mode::Swim;
  if (transit || walkingArea) {
    // Validate the projected position below. Vehicles can roll over a
    // crease unsuitable for a stationary spawn. Pedestrians still need a
    // full capsule fit on the specified layer, even at the edge of a disc.
    if ((transit && !IsChassis(request.body.motion) && request.body.motion!=MotionKind::Drum) ||
        !Finite(request.pose.position) || !Finite(request.supportMinimumY) || !Finite(request.supportMaximumY) ||
        request.supportMinimumY>=request.supportMaximumY) return result;
  } else if (!link || (!link->previewSteps && !swimming)) {
    const auto original=world.CheckPlacement(request);
    result.blockingUnit=original.blockingUnit;
    result.reason=PlacementReason(original.status); if (result.reason!=GroundReason::None) return result;
  }
  Budget budget{Pool::Query,1*kMiB};
  if (reached) budget.limit=std::min(budget.limit,reached->budget.limit-reached->budget.used);
  AllocationScope allocation(budget,budget);
  QueryOwner query(dtAllocNavMeshQuery(),dtFreeNavMeshQuery);
  if (!query||dtStatusFailed(query->init(mesh.nav.get(),64))) { result.reason=GroundReason::AllocationCapacity; return result; }
  // Raster spans bound a whole XZ cell, not only the query point. This is a
  // navigation-height tolerance; it never widens the requested physical band.
  const double slope=mesh.slope;
  const double tolerance=2*mesh.settings.cellHeight+
      std::sqrt(2.0)*mesh.settings.cellSize*std::tan(slope);
  // The upright sphere's contact on a slope lies above the center ray hit:
  // COM_y=rayY+halfCylinder+(r+skin)/cos; contactY=COM_y-halfCylinder-r*cos.
  // Check both the ray and that physical contact against the candidate's band.
  const double contactRise=request.body.motion!=MotionKind::Character ? mesh.vehicleSupportRise :
      mesh.radius*(1/std::cos(slope)-std::cos(slope))+kPadding/std::cos(slope);
  const float center[]={float(request.pose.position.x),float((request.supportMinimumY+request.supportMaximumY)*.5),float(request.pose.position.z)};
  // The contact band describes this foot position. A nearby polygon on the
  // same terrain can be uphill or downhill by the grade over the snap distance.
  const bool walkingOnTerrain=link && !swimming && request.terrainOnly;
  const double grade=walkingOnTerrain ? std::tan(slope) : 0.;
  const float horizontalExtent=float(snap+mesh.settings.cellSize);
  const float extents[]={horizontalExtent,float((request.supportMaximumY-request.supportMinimumY)*.5+tolerance+snap*grade),horizontalExtent};
  std::array<dtPolyRef,256> refs{}; int count=0; dtQueryFilter filter;
  const auto status=query->queryPolygons(center,extents,&filter,refs.data(),&count,int(refs.size()));
  if (dtStatusFailed(status)) { result.reason=GroundReason::BackendFailure; return result; }
  if (dtStatusDetail(status,DT_BUFFER_TOO_SMALL)) { result.reason=GroundReason::EndpointCapacity; return result; }
  bool found=false; double bestDistance=(std::numeric_limits<double>::max)(),layerY=0;
  for (int i=0;i<count;++i) {
    if (reached && !reached->query->isInClosedList(refs[i])) continue;
    float projected[3]; bool over=false;
    if (dtStatusFailed(query->closestPointOnPoly(refs[i],center,projected,&over))) continue;
    const double dx=projected[0]-request.pose.position.x,dz=projected[2]-request.pose.position.z;
    const double distance=dx*dx+dz*dz;
    double rankDistance=distance;
    if (link && link->previewSteps) {
      const double x=projected[0]-link->from.x,z=projected[2]-link->from.z;
      rankDistance=x*x+z*z;
      if (rankDistance>bestDistance) continue;
    }
    if (distance>snap*snap+1e-12) continue;
    const double rise=walkingOnTerrain ? std::sqrt(distance)*grade : 0.;
    const double candidateLow=request.supportMinimumY-rise,candidateHigh=request.supportMaximumY+rise;
    if (projected[1]<candidateLow-tolerance||projected[1]>candidateHigh+tolerance) continue;
    if (!Inside({projected[0],projected[1],projected[2]},mesh.coverage)) continue;
    SurfaceId surface=0;
    if (transit) {
      double y=0;
      double low=std::max(request.supportMinimumY,double(projected[1])-tolerance);
      double high=std::min(request.supportMaximumY,double(projected[1])+tolerance);
      // Two storeys can share a surface ID. Bound the change in height
      // by the actual distance to this polygon, not the full search radius.
      if (request.requiredSurface && request.centerSupportY) {
        const double reach=std::sqrt(distance)*std::tan(slope)+PhysicsWorld::ContactSkin;
        low=std::max(low,*request.centerSupportY-reach);
        high=std::min(high,*request.centerSupportY+reach);
        if (low>=high) continue;
      }
      // A road mesh can have a ceiling above a different navigable floor.
      // Only an upward face within the vehicle's grade limit supports transit.
      const double minUp=std::cos(slope);
      if (!world.SampleDriveSurface(projected[0],projected[2],low,high,y,&surface,request.requiredSurface,request.terrainOnly,minUp)) {
        // Projection onto a polygon can land exactly between the two meshes.
        if (!request.requiredSurface || request.terrainOnly || !IsChassis(request.body.motion) ||
            !SampleDeckJoint(world,projected[0],projected[2],low,high,minUp,request.requiredSurface)) continue;
        surface=request.requiredSurface;
      }
      if (!request.requiredSurface && !world.IsTerrainSurface(surface)) continue;
    } else if (swimming) {
      unsigned char area=0;
      const Point3 swimCenter{projected[0],projected[1]+request.body.dimensions.y+mesh.radius,projected[2]};
      if (dtStatusFailed(mesh.nav->getPolyArea(refs[i],&area)) || area!=kSwimming ||
          !world.ClearCharacterSweep(link->walker,link->from,swimCenter)) continue;
    } else {
      auto candidate=request;
      candidate.pose.position.x=projected[0]; candidate.pose.position.z=projected[2];
      candidate.supportMinimumY=(std::max)(candidateLow,double(projected[1])-tolerance-mesh.vehicleSupportRise);
      candidate.supportMaximumY=(std::min)(candidateHigh,double(projected[1])+tolerance+contactRise);
      if (candidate.supportMinimumY>=candidate.supportMaximumY) continue;
      const auto placement=world.CheckPlacement(candidate);
      if (placement.status!=SpawnStatus::Created) continue;
      if (link && !ReachesWalkingPolygon(world,*link,std::move(candidate),placement.pose.position,projected[1],tolerance))
        continue;
      surface=placement.surface;
    }
    if ((!surface && !swimming) || (request.requiredSurface && request.requiredSurface!=surface)) continue;
    // Grounded placement proves support in the explicitly intersected band.
    // COM-halfHeight is NOT the surface height on a tilted support plane.
    // The terrain is a height field. Neighbouring projected points can be
    // metres apart vertically on a hillside, but cannot be separate storeys.
    if (found && (!link || !link->previewSteps) && !request.terrainOnly && std::abs(projected[1]-layerY)>tolerance*2) {
      result.reason=GroundReason::AmbiguousLayer; result.polygon=0; return result;
    }
    if (!found||rankDistance<bestDistance||(rankDistance==bestDistance&&refs[i]<result.polygon)) {
      found=true; bestDistance=rankDistance; layerY=projected[1];
      result.point={projected[0],projected[1],projected[2]}; result.surface=surface; result.polygon=refs[i];
    }
  }
  result.reason=found ? GroundReason::None : GroundReason::NoPolygon;
  return result;
} catch (const NativeBudgetExceeded&) {
  GroundEndpoint result; result.reason=GroundReason::AllocationCapacity; return result;
}

// The side of a grounded capsule can rest on a lip too narrow to have
// a polygon. Test a step away from the contact with the character solver:
// fitting successive standing poses alone can miss a brief loss of support.
GroundEndpoint WalkingEdgeExit(const GroundNavMesh::Impl& mesh,const PhysicsWorld& world,SpawnRequest request,
    WalkingLink link,Point3 contact,double offset,double snap,GroundEndpoint failure) {
  const auto& body=request.body;
  const double bottom=link.from.y-body.dimensions.x-body.dimensions.y;
  request.requiredSurface=0;
  request.supportMinimumY=bottom-body.character.stepDown-.025;
  request.supportMaximumY=contact.y+.025;
  unsigned steps=256;
  link.previewSteps=&steps;
  link.mode=WalkingLink::Mode::StepOff;
  // Reserve a quarter of the snap for polygon projection. A truncated
  // cell straight ahead can still have a usable neighbour on either side.
  const double reach=.75*snap;
  const double dx=reach*(link.from.x-contact.x)/offset,dz=reach*(link.from.z-contact.z)/offset;
  for (double turn:{0.,-1.,1.}) {
    const double scale=turn==0 ? 1. : .7071067811865475;
    request.pose.position.x=link.from.x+(dx-turn*dz)*scale;
    request.pose.position.z=link.from.z+(dz+turn*dx)*scale;
    const auto exit=QueryEndpoint(mesh,world,request,snap-reach,GroundEndpointUse::Placement,&link);
    if (exit.reason==GroundReason::UnknownCoverage) failure=exit;
    else if (exit.reason!=GroundReason::NoPolygon && exit.reason!=GroundReason::OutOfBounds) return exit;
    if (!steps) return {GroundReason::WorkBudget};
  }
  return failure;
}

// Probe a small patch beyond each face. A train can be long and the nearest
// shoulder may be walled off. Querying the whole bounding circle in one go
// would also spend the polygon budget on unrelated streets.
GroundEndpoint WalkingTrafficExit(const GroundNavMesh::Impl& mesh,const PhysicsWorld& world,SpawnRequest request,
    WalkingLink link,double snap,GroundEndpoint failure) {
  unsigned previewSteps=1024; // Shared across all faces, obstacles and polygons in this query.
  link.previewSteps=&previewSteps;
  const auto center=link.from;
  const double halfHeight=request.body.dimensions.y+mesh.radius;
  const double cellDiagonal=std::sqrt(2.)*mesh.settings.cellSize;
  const double clearance=(mesh.report.radiusCells+1)*mesh.settings.cellSize;
  // Normal departure can require a tight snap. At a parked hull the shoulder
  // may lie laterally along the face, one body radius from its projection.
  const double patch=std::max(snap,mesh.radius)+cellDiagonal;
  const auto& gait=request.body.character;
  const double low=request.supportMinimumY,high=request.supportMaximumY;
  request.requiredSurface=0;
  request.terrainOnly=false;
  GroundEndpoint best=failure;
  double shortest=std::numeric_limits<double>::infinity();
  for (const auto& obstacle:mesh.settings.obstacles) {
    const auto a=obstacle.base[0];
    if (center.y+halfHeight<a.y || center.y-halfHeight>obstacle.top) continue;
    struct Axis { double x,z,length,along; };
    const auto axis=[&](Point3 end) {
      const double dx=end.x-a.x,dz=end.z-a.z,length=std::hypot(dx,dz);
      return Axis{dx/length,dz/length,length,((center.x-a.x)*dx+(center.z-a.z)*dz)/length};
    };
    const std::array<Axis,2> axes={axis(obstacle.base[1]),axis(obstacle.base[3])};
    const auto withinMargin=[&](const Axis& v){return std::min(v.along,v.length-v.along)>=-clearance-cellDiagonal;};
    if (!withinMargin(axes[0]) || !withinMargin(axes[1])) continue;
    struct Probe { double distance; Point3 point; };
    std::array<Probe,4> probes;
    std::size_t count=0;
    for (const auto& v:axes) for (double delta:{-clearance-v.along,v.length+clearance-v.along})
      probes[count++]={std::abs(delta),{center.x+v.x*delta,center.y,center.z+v.z*delta}};
    std::sort(probes.begin(),probes.end(),[](const Probe& a,const Probe& b){return a.distance<b.distance;});
    for (const auto& probe:probes) {
      if (probe.distance-patch>shortest) break;
      request.pose.position=probe.point;
      const double rise=(probe.distance+patch)*std::tan(gait.slopeRadians);
      request.supportMinimumY=low-rise-gait.stepDown;
      request.supportMaximumY=high+rise+gait.stepUp;
      const auto exit=QueryEndpoint(mesh,world,request,patch,GroundEndpointUse::Placement,&link);
      if (exit.reason==GroundReason::None) {
        const double distance=std::hypot(exit.point.x-center.x,exit.point.z-center.z);
        if (distance<shortest || (distance==shortest && exit.polygon<best.polygon)) {
          shortest=distance; best=exit;
        }
      } else if (exit.reason==GroundReason::AllocationCapacity || exit.reason==GroundReason::EndpointCapacity ||
                 exit.reason==GroundReason::BackendFailure) {
        if (best.reason!=GroundReason::None) best=exit;
      } else if (exit.reason==GroundReason::UnknownCoverage && best.reason==failure.reason) {
        best=exit;
      }
    }
  }
  if (!previewSteps && best.reason==failure.reason) best.reason=GroundReason::WorkBudget;
  return best;
}
} // namespace

GroundEndpoint ResolveGroundEndpoint(const GroundNavMesh& owner,const PhysicsWorld& world,
    const SpawnRequest& request,double snap,GroundEndpointUse use) {
  if (!owner.impl_ || !Finite(snap) || snap<0 || request.mode!=SpawnMode::Grounded) return {};
  if (use!=GroundEndpointUse::ArrivalArea &&
      (snap>2 || (use!=GroundEndpointUse::Placement && use!=GroundEndpointUse::SurfaceTransit))) return {};
  return QueryEndpoint(*owner.impl_,world,request,snap,use);
}

GroundEndpoint ResolveWalkingDeparture(const GroundNavMesh& mesh,const PhysicsWorld& world,BodyHandle walker,double snap) {
  if (!mesh.impl_ || !Finite(snap) || snap<0 || snap>2) return {};
  SpawnRequest request;
  BodyState live;
  CharacterSupport foot;
  if (!world.Read(walker,live) || !world.ReadDefinition(walker,request.body) || !world.ReadCharacterSupport(walker,foot))
    return {GroundReason::InvalidProfile};
  request.pose=live.pose;
  bool swimming=false;
  if (world.ReadSwimming(walker,swimming) && swimming) {
    const auto floor=SwimFloor(request.body,world.Definition()->scene.waterHeight);
    if (!floor) return {GroundReason::NoSupport};
    request.supportMinimumY=*floor-kPadding;
    request.supportMaximumY=*floor+mesh.impl_->settings.cellHeight;
    const WalkingLink link{walker,live.pose.position,nullptr,WalkingLink::Mode::Swim};
    const auto start=QueryEndpoint(*mesh.impl_,world,request,snap,GroundEndpointUse::Placement,&link);
    if (start.reason==GroundReason::None || !foot.grounded) return start;
  }
  if (!foot.grounded) return {GroundReason::NoSupport};
  request.terrainOnly=world.IsTerrainSurface(foot.surface);
  request.requiredSurface=request.terrainOnly ? 0 : foot.surface;
  SetCharacterDepartureBand(request,foot);
  WalkingLink link{walker,live.pose.position};
  const auto locate=[&](const SpawnRequest& probe,double reach) {
    return QueryEndpoint(*mesh.impl_,world,probe,reach,GroundEndpointUse::Placement,&link);
  };
  const auto start=locate(request,snap);
  if (start.reason==GroundReason::AmbiguousLayer) {
    // Two projections near the foot can lie at different heights on one
    // sloping model. Match each to the actual floor reachable by this body.
    unsigned previewSteps=256;
    link.previewSteps=&previewSteps;
    return locate(request,snap);
  }
  const auto missing=[](GroundReason r) { return r==GroundReason::NoSupport || r==GroundReason::NoPolygon; };
  if (!missing(start.reason) && start.reason!=GroundReason::Occupied) return start;
  // At a ramp toe the foot can rest uphill of the capsule's centre ray.
  const double offset=std::hypot(link.from.x-foot.point.x,link.from.z-foot.point.z);
  if (missing(start.reason) && offset>=.001 && offset<=request.body.dimensions.x+kPadding) {
    auto toe=request;
    toe.pose.position.x=foot.point.x;
    toe.pose.position.z=foot.point.z;
    toe.supportMaximumY+=offset*std::tan(request.maximumSlopeRadians);
    const auto anchor=locate(toe,snap);
    if (!missing(anchor.reason) && anchor.reason!=GroundReason::Occupied) return anchor;
    if (!request.terrainOnly && start.reason==GroundReason::NoSupport && snap>kPadding) {
      const auto exit=WalkingEdgeExit(*mesh.impl_,world,request,link,foot.point,offset,snap,start);
      if (exit.reason!=GroundReason::NoSupport) return exit;
    }
  }
  return WalkingTrafficExit(*mesh.impl_,world,std::move(request),link,snap,start);
}

GroundPathSearch BeginGroundPath(const GroundNavMesh& owner,const GroundEndpoint& start,
    const GroundEndpoint& goal,const GroundQueryLimits& limits) try {
  auto search=std::make_unique<GroundPathSearch::Impl>();
  search->filter.setAreaCost(kCloseToWall,3.f);
  search->limits=limits; search->start=start; search->goal=goal;
  auto& result=search->result; result.start=start.point; result.goal=goal.point;
  if (!owner.impl_) return GroundPathSearch(std::move(search));
  search->mesh=owner.impl_; result.meshIdentity=owner.impl_->report.identity;
  if (start.reason!=GroundReason::None||goal.reason!=GroundReason::None) {
    result.reason=start.reason!=GroundReason::None ? start.reason : goal.reason; return GroundPathSearch(std::move(search));
  }
  if (start.meshIdentity!=result.meshIdentity||goal.meshIdentity!=result.meshIdentity) {
    result.reason=GroundReason::IdentityMismatch; return GroundPathSearch(std::move(search));
  }
  // Native node-pool hashSize is nextPow2(nodes/4); fewer than four nodes
  // would produce a zero-sized hash table in the pinned implementation.
  if (limits.nodes<4||limits.nodes>65535||!limits.pathEntries||limits.pathEntries>32768||!limits.maximumExpansions||
      !limits.allocationBytes||limits.allocationBytes>8*kMiB||!Finite(start.point)||!Finite(goal.point)||
      !owner.impl_->nav->isValidPolyRef(dtPolyRef(start.polygon))||!owner.impl_->nav->isValidPolyRef(dtPolyRef(goal.polygon)))
    return GroundPathSearch(std::move(search));
  search->budget.limit=limits.allocationBytes; AllocationScope allocation(search->budget,search->budget);
  search->query.reset(dtAllocNavMeshQuery());
  if (!search->query||dtStatusFailed(search->query->init(owner.impl_->nav.get(),int(limits.nodes)))) {
    result.reason=GroundReason::AllocationCapacity; return GroundPathSearch(std::move(search));
  }
  const auto onPolygon=[&](const GroundEndpoint& endpoint) {
    if (!Inside(endpoint.point,owner.impl_->coverage)) return false;
    const float point[]={float(endpoint.point.x),float(endpoint.point.y),float(endpoint.point.z)};
    float closest[3];
    if (dtStatusFailed(search->query->closestPointOnPoly(dtPolyRef(endpoint.polygon),point,closest,nullptr))) return false;
    const double values[]={endpoint.point.x,endpoint.point.y,endpoint.point.z};
    for (unsigned i=0;i<3;++i) {
      // Resolve returns float polygon coordinates promoted to double. Allow a
      // few operations' rounding, never a whole voxel or an arbitrary snap.
      const double tolerance=4*std::numeric_limits<float>::epsilon()*(1+std::abs(values[i]));
      if (std::abs(double(closest[i])-values[i])>tolerance) return false;
    }
    return true;
  };
  if (!onPolygon(start)||!onPolygon(goal)) return GroundPathSearch(std::move(search));
  try {
    const std::size_t storage=std::size_t(limits.pathEntries)*(sizeof(std::uint64_t)+sizeof(Point3));
    search->resultStorage=std::make_unique<Reservation>(search->budget,storage);
    result.corridor.reserve(limits.pathEntries); result.corners.reserve(limits.pathEntries);
  } catch (const std::bad_alloc&) { result.reason=GroundReason::AllocationCapacity; return GroundPathSearch(std::move(search)); }
    catch (const GroundNavigationError&) { result.reason=GroundReason::AllocationCapacity; return GroundPathSearch(std::move(search)); }
  const float from[]={float(start.point.x),float(start.point.y),float(start.point.z)};
  const float to[]={float(goal.point.x),float(goal.point.y),float(goal.point.z)};
  const auto status=search->query->initSlicedFindPath(dtPolyRef(start.polygon),dtPolyRef(goal.polygon),from,to,&search->filter);
  result.nativeDetails=status&DT_STATUS_DETAIL_MASK;
  result.status=dtStatusFailed(status) ? GroundPathStatus::Rejected : GroundPathStatus::Pending;
  result.reason=dtStatusFailed(status) ? GroundReason::BackendFailure : GroundReason::None;
  return GroundPathSearch(std::move(search));
} catch (const NativeBudgetExceeded&) {
  auto search=std::make_unique<GroundPathSearch::Impl>();
  search->result.reason=GroundReason::AllocationCapacity;
  return GroundPathSearch(std::move(search));
}

const GroundPathResult& AdvanceGroundPath(GroundPathSearch& owner,std::uint32_t maximumExpansions,
    const GroundArrivalArea* arrival) try {
  Require(bool(owner.impl_),GroundReason::InvalidInput,"moved-from navigation query");
  auto& search=*owner.impl_; auto& result=search.result;
  if (result.status!=GroundPathStatus::Pending) return result;
  auto reject=[&](GroundReason reason)->const GroundPathResult& {
    result.status=GroundPathStatus::Rejected; result.reason=reason; return result;
  };
  if (!maximumExpansions||maximumExpansions>256) return reject(GroundReason::InvalidInput);
  AllocationScope allocation(search.budget,search.budget);
  const auto remaining=search.limits.maximumExpansions-result.expansions;
  if (!remaining) return reject(GroundReason::WorkBudget);
  int done=0;
  auto status=search.query->updateSlicedFindPath(int((std::min)(remaining,maximumExpansions)),&done);
  result.expansions+=unsigned(done); result.nativeDetails|=status&DT_STATUS_DETAIL_MASK;
  if (dtStatusFailed(status)) return reject(GroundReason::BackendFailure);
  if (dtStatusDetail(status,DT_OUT_OF_NODES)) return reject(GroundReason::NodeCapacity);
  if (dtStatusInProgress(status)) {
    if (result.expansions>=search.limits.maximumExpansions) return reject(GroundReason::WorkBudget);
    return result;
  }
  // A wall can cut the ordered disc in two. After exhausting A* we
  // already know which side is reachable and have its parent chains.
  // Keep all native capacity failures above this point as failures.
  dtPolyRef alternate=0;
  if (arrival && search.start.polygon!=search.goal.polygon &&
      !search.query->isInClosedList(dtPolyRef(search.goal.polygon))) {
    const auto end=QueryEndpoint(*search.mesh,arrival->world,arrival->request,arrival->radius,
        GroundEndpointUse::ArrivalArea,nullptr,&search);
    if (end.reason==GroundReason::None) {
      alternate=dtPolyRef(end.polygon);
      search.goal=end;
    } else if (end.reason!=GroundReason::NoPolygon) return reject(end.reason);
  }
  const auto capacity=search.limits.pathEntries;
  Owner<void,dtFree> pathStorage(dtAlloc(std::size_t(capacity)*sizeof(dtPolyRef),DT_ALLOC_TEMP),dtFree);
  Owner<void,dtFree> pointStorage(dtAlloc(std::size_t(capacity)*3*sizeof(float),DT_ALLOC_TEMP),dtFree);
  if (!pathStorage||!pointStorage) return reject(GroundReason::AllocationCapacity);
  auto* path=static_cast<dtPolyRef*>(pathStorage.get()); int count=0;
  status=alternate ? search.query->finalizeSlicedFindPathPartial(&alternate,1,path,&count,int(capacity)) :
      search.query->finalizeSlicedFindPath(path,&count,int(capacity));
  result.nativeDetails|=status&DT_STATUS_DETAIL_MASK;
  if (dtStatusFailed(status)) return reject(GroundReason::BackendFailure);
  if (dtStatusDetail(status,DT_OUT_OF_NODES)) return reject(GroundReason::NodeCapacity);
  if (dtStatusDetail(status,DT_BUFFER_TOO_SMALL)) return reject(GroundReason::PathCapacity);
  if (!count) return reject(GroundReason::BackendFailure);
  const bool full=!dtStatusDetail(status,DT_PARTIAL_RESULT)&&path[count-1]==dtPolyRef(search.goal.polygon);
  float from[]={float(search.start.point.x),float(search.start.point.y),float(search.start.point.z)};
  float to[]={float(search.goal.point.x),float(search.goal.point.y),float(search.goal.point.z)};
  if (!full&&dtStatusFailed(search.query->closestPointOnPoly(path[count-1],to,to,nullptr))) return reject(GroundReason::BackendFailure);
  auto* points=static_cast<float*>(pointStorage.get()); int pointCount=0;
  status=search.query->findStraightPath(from,to,path,count,points,nullptr,nullptr,&pointCount,int(capacity));
  result.nativeDetails|=status&DT_STATUS_DETAIL_MASK;
  if (dtStatusFailed(status)) return reject(GroundReason::BackendFailure);
  if (dtStatusDetail(status,DT_BUFFER_TOO_SMALL)) return reject(GroundReason::PathCapacity);
  if (dtStatusDetail(status,DT_PARTIAL_RESULT)) return reject(GroundReason::BackendFailure);
  for (int i=0;i<count;++i) result.corridor.push_back(path[i]);
  for (int i=0;i<pointCount;++i) result.corners.push_back({points[3*i],points[3*i+1],points[3*i+2]});
  if (alternate && !full) return reject(GroundReason::BackendFailure);
  result.goal=search.goal.point;
  result.alternateArrival=alternate!=0;
  result.status=full ? GroundPathStatus::Full : GroundPathStatus::Partial;
  result.reason=!full && search.ReachedUnloadedTile() ? GroundReason::UnknownCoverage : GroundReason::None;
  return result;
} catch (const NativeBudgetExceeded&) {
  auto& result=owner.impl_->result;
  result.status=GroundPathStatus::Rejected; result.reason=GroundReason::AllocationCapacity;
  return result;
}
} // namespace rr2nw::navigation
