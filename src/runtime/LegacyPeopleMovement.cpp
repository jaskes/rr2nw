#include "LegacyPeopleMovement.h"
#include "DeckJoint.h"
#include "PhysicsArchiveIO.h"
#include "PhysicsFingerprint.h"
#include <fstream>
#include "PlaneFollower.h"
#include "TerrainRoute.h"
#include "LegacyUnitProfilesInternal.h"
#include "RecoveredModRuntime.h"
#include "obase/people/People.h"
#include "obase/tank/Tank.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

namespace rr2nw::physics {
using namespace navigation;
namespace {
double FootprintDiagonal(const BodyDefinition& body) {
  const auto bounds=GroundVehicleBounds(body);
  return bounds ? std::hypot(bounds->maximum.x-bounds->minimum.x,bounds->maximum.z-bounds->minimum.z) :
      2*body.dimensions.x;
}

bool StoppedForTraffic(const PhysicsWorld& world,BodyHandle handle) {
  BodyState state;
  return world.Read(handle,state) && std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.15;
}
// Diagnostic only. An ordinal and a route name tie a slow search to a fixed
// tick without using elapsed time to schedule any work.
struct RouteProfile {
  const char* value=std::getenv("RR2NW_PROFILE_ROUTES");
  unsigned long long first=0,last=0;
  bool detailed=value && std::sscanf(value,"%llu:%llu",&first,&last)==2;
};
const RouteProfile routeProfile;
class RouteWorkTimer {
  using Clock=std::chrono::steady_clock;
  const char* operation_;
  const std::string& name_;
  std::uint64_t tick_;
  std::optional<Clock::time_point> start_;
public:
  RouteWorkTimer(const char* operation,const std::string& name,std::uint64_t tick)
      :operation_(operation),name_(name),tick_(tick) {
    if (routeProfile.value) start_=Clock::now();
  }
  ~RouteWorkTimer() {
    if (!start_) return;
    const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-*start_).count();
    if (routeProfile.detailed && tick_>=routeProfile.first && tick_<=routeProfile.last)
      std::printf("ROUTE %llu %s %s %.5f\n",static_cast<unsigned long long>(tick_),name_.c_str(),operation_,ms);
    if (ms>=5.) echo("Movement slow route %s tick %llu work %s ms %.2f",name_.c_str(),
        static_cast<unsigned long long>(tick_),operation_,ms);
  }
};

void FaceCharacter(PhysicsWorld& world,BodyHandle handle,const BodyState& state,double dx,double dz,double turnRate) {
  if (std::hypot(dx,dz)<.001) return;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  const double turn=std::remainder(std::atan2(dx,dz)-yaw,6.283185307179586);
  const double limit=std::abs(turnRate)*PhysicsWorld::TickSeconds;
  if (!world.SetCharacterHeading(handle,yaw+std::clamp(turn,-limit,limit)))
    throw std::runtime_error("walking turn refused");
}
double WalkerSteering(const BodyState& state,double dx,double dz,double turnRate) {
  if (turnRate<=0 || std::hypot(dx,dz)<.001) return 0.;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double error=std::remainder(std::atan2(dx,dz)-std::atan2(forward.x,forward.z),6.283185307179586);
  return std::clamp(2*error/turnRate,-1.,1.);
}
GroundTileRect RouteTiles(const WorldDefinition& level,const std::vector<VehiclePathPoint>& path,
    std::size_t count,double tile,double margin) {
  const auto& b=level.bounds;
  const int columns=int(std::ceil((b.maximum.x-b.minimum.x)/tile));
  const int rows=int(std::ceil((b.maximum.z-b.minimum.z)/tile));
  int x0=columns,z0=rows,x1=0,z1=0;
  for (std::size_t i=0;i<count;++i) {
    const auto& point=path[i];
    const int x=int(std::floor((point.center.x-b.minimum.x)/tile));
    const int z=int(std::floor((point.center.z-b.minimum.z)/tile));
    if (x<0 || x>=columns || z<0 || z>=rows) throw GroundNavigationError(GroundReason::OutOfBounds,"route node outside the level");
    const double localX=point.center.x-b.minimum.x,localZ=point.center.z-b.minimum.z;
    x0=(std::min)(x0,int(std::floor((localX-margin)/tile)));
    z0=(std::min)(z0,int(std::floor((localZ-margin)/tile)));
    x1=(std::max)(x1,int(std::floor((localX+margin)/tile)));
    z1=(std::max)(z1,int(std::floor((localZ+margin)/tile)));
  }
  x0=(std::max)(0,x0); z0=(std::max)(0,z0);
  x1=(std::min)(columns-1,x1); z1=(std::min)(rows-1,z1);
  return {unsigned(x0),unsigned(z0),unsigned(x1-x0+1),unsigned(z1-z0+1)};
}
// Both ends have already passed the level bounds check in RouteTiles.
GroundTileIndex TileAt(const WorldDefinition& level,Point3 p,double size) {
  return {unsigned((p.x-level.bounds.minimum.x)/size),unsigned((p.z-level.bounds.minimum.z)/size)};
}
void SelectLegCorridor(const WorldDefinition& level,Point3 from,Point3 to,GroundTileRect area,
    unsigned padding,GroundBakeSettings& grid,bool fitPadding,bool longChassisLeg=false) {
  const auto start=TileAt(level,from,grid.tileSize),end=TileAt(level,to,grid.tileSize);
  // On the coarse chassis retry, keep the requested side lanes through a
  // long leg. Grow the sparse strip only, never the enclosing rectangle.
  const auto limit=longChassisLeg ? (std::max)(grid.maximumTiles,256u) : grid.maximumTiles;
  for (;;) {
    try {
      grid.selectedTiles=GroundTileCorridor(area,start,end,padding,limit);
      grid.maximumTiles=(std::max)(grid.maximumTiles,static_cast<unsigned>(grid.selectedTiles.size()));
      return;
    } catch (const GroundNavigationError& error) {
      if (!fitPadding || padding==0 || error.Reason()!=GroundReason::TileCapacity) throw;
      --padding;
    }
  }
}
// A return path can go around a wall through streets on the other side
// of the patrol loop. Keep the full widened sector and spend only its
// unused tile budget on those streets. The route is a coverage hint:
// no marker or direction of travel is taken from the hint.
void IncludePatrolStreets(const WorldDefinition& level,const LegacyPeopleRoute& route,
    GroundTileRect& area,GroundBakeSettings& grid) {
  if (!route.repeatFrom || *route.repeatFrom>=route.nodes.size()) return;
  const auto first=*route.repeatFrom,count=route.nodes.size()-first;
  if (count<3 || count>grid.maximumTiles || route.previous<int(first) || route.next<int(first)) return;
  const auto& b=level.bounds;
  const GroundTileRect bounds{0,0,unsigned(std::ceil((b.maximum.x-b.minimum.x)/grid.tileSize)),
      unsigned(std::ceil((b.maximum.z-b.minimum.z)/grid.tileSize))};
  std::set<GroundTileIndex> tiles;
  for (unsigned z=area.z;z<area.z+area.height;++z)
    for (unsigned x=area.x;x<area.x+area.width;++x) tiles.insert({x,z});
  const auto original=tiles.size();
  std::optional<GroundTileIndex> previous;
  for (std::size_t i=0;i<=count;++i) {
    const auto p=route.nodes[first+i%count];
    if (!(p.x>=b.minimum.x && p.x<b.maximum.x && p.z>=b.minimum.z && p.z<b.maximum.z)) return;
    const auto next=TileAt(level,p,grid.tileSize);
    if (previous) {
      if (previous->x==next.x && previous->z==next.z) continue;
      try {
        const auto band=GroundTileCorridor(bounds,*previous,next,0,grid.maximumTiles);
        tiles.insert(band.begin(),band.end());
      } catch (const GroundNavigationError& error) {
        if (error.Reason()!=GroundReason::TileCapacity) throw;
        return;
      }
      if (tiles.size()>grid.maximumTiles) return;
    }
    previous=next;
  }
  if (tiles.size()==original) return;
  unsigned left=area.x,right=area.x+area.width-1;
  for (const auto tile:tiles) { left=(std::min)(left,tile.x); right=(std::max)(right,tile.x); }
  const auto top=tiles.begin()->z;
  area={left,top,right-left+1,tiles.rbegin()->z-top+1};
  grid.selectedTiles.assign(tiles.begin(),tiles.end());
}
GroundQueryLimits ResidentQueryLimits(const GroundNavMesh& mesh) {
  GroundQueryLimits limits;
  limits.nodes=std::clamp(mesh.Report().polygons,limits.nodes,(std::min)(limits.maximumExpansions,65535u));
  return limits;
}
std::vector<Point3> FindApproach(const GroundNavMesh& mesh,const PhysicsWorld& world,BodyHandle unit,
    SpawnRequest request,SurfaceId surface,Point3 destination,double radius,const std::optional<Point3>& blockedToward,
    const std::vector<GroundObstacle>& obstacles) {
  const bool walking=request.body.motion==MotionKind::Character;
  const auto use=walking ? GroundEndpointUse::Placement : GroundEndpointUse::SurfaceTransit;
  const auto start=walking ? ResolveWalkingDeparture(mesh,world,unit,1.) : ResolveGroundEndpoint(mesh,world,request,1.,use);
  if (start.reason!=GroundReason::None) {
    const auto p=request.pose.position;
    std::ostringstream message;
    message.precision(15);
    message<<"approach departure at "<<p.x<<','<<p.y<<','<<p.z<<" on surface "<<surface
        <<" in height band ["<<request.supportMinimumY<<','<<request.supportMaximumY<<"]: "<<GroundReasonName(start.reason);
    if (blockedToward) {
      message<<" while routing around "<<blockedToward->x<<','<<blockedToward->y<<','<<blockedToward->z
          <<" with "<<obstacles.size()<<" traffic footprints";
      for (const auto& obstacle:obstacles) {
        message<<" footprint";
        for (const auto point:obstacle.base) message<<' '<<point.x<<','<<point.y<<','<<point.z;
      }
    }
    throw GroundNavigationError(start.reason,message.str().c_str());
  }
  const double bearing=std::atan2(request.pose.position.z-destination.z,request.pose.position.x-destination.x);
  request.terrainOnly=false; request.requiredSurface=0;
  request.supportMinimumY=destination.y-5; request.supportMaximumY=destination.y+2;
  // Destinations may be the centre of a vehicle above its road. Use the
  // support below that centre as the height reference for perimeter points.
  // A point near a deck edge must not silently become a street far below it.
  auto anchor=request;
  anchor.pose.position=destination;
  if (world.SelectGroundLayer(anchor,false)) {
    const double rise=radius*std::tan(anchor.maximumSlopeRadians);
    request.supportMinimumY=anchor.supportMinimumY-rise;
    request.supportMaximumY=(std::min)(request.supportMaximumY,anchor.supportMaximumY+rise);
  }
  GroundReason lastReason=GroundReason::NoSupport;
  bool partial=false,missingCoverage=false;
  std::optional<Point3> closestPartial;
  const auto distance=[&](Point3 p){return std::hypot(p.x-destination.x,p.z-destination.z);};
  GroundQueryLimits limits;
  for (int sector:{0,1,-1,2,-2,3,-3,4}) {
    const double angle=bearing+sector*.7853981633974483;
    request.pose.position={destination.x+radius*std::cos(angle),destination.y,destination.z+radius*std::sin(angle)};
    auto endpoint=request;
    if (!world.SelectGroundLayer(endpoint,false) || *endpoint.centerSupportY<request.supportMinimumY) continue;
    const auto goal=ResolveGroundEndpoint(mesh,world,endpoint,1.,use);
    if (goal.reason!=GroundReason::None) { lastReason=goal.reason; continue; }
    for (;;) {
      auto search=BeginGroundPath(mesh,start,goal,limits);
      const GroundPathResult* path;
      do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
      if (path->status==GroundPathStatus::Full) return path->corners;
      if (path->status==GroundPathStatus::Partial && !path->corners.empty() &&
          (!closestPartial || distance(path->corners.back())<distance(*closestPartial))) {
        closestPartial=path->corners.back();
      }
      partial|=path->status==GroundPathStatus::Partial;
      missingCoverage|=path->reason==GroundReason::UnknownCoverage;
      lastReason=path->reason;
      // A dense but already resident region can exceed the default node pool.
      // Size the retry from its actual polygons; keep the byte and expansion caps.
      if (lastReason!=GroundReason::NodeCapacity) break;
      const auto retry=ResidentQueryLimits(mesh);
      if (retry.nodes<=limits.nodes) break;
      limits=retry;
    }
  }
  if (missingCoverage) lastReason=GroundReason::UnknownCoverage;
  std::ostringstream failure;
  failure<<(partial ? "partial approach: " : "approach destination: ")<<GroundReasonName(lastReason);
  if (closestPartial) failure<<" reached "<<closestPartial->x<<','<<closestPartial->y<<','<<closestPartial->z
      <<" distance_left="<<distance(*closestPartial);
  throw GroundNavigationError(lastReason,failure.str().c_str());
}
GroundBakeSettings GroundGrid(double cellSize,double cellHeight=.05) {
  GroundBakeSettings grid;
  grid.cellSize=cellSize; grid.cellHeight=cellHeight;
  // Keep the original 256 m square work area and voxel precision. A
  // 128-column tile keeps dense building interiors within Detour capacity.
  grid.tileSize=128*cellSize;
  const auto side=static_cast<unsigned>(256/grid.tileSize);
  grid.maximumTiles=side*side;
  return grid;
}
bool HoldMovement(PhysicsWorld& world,BodyHandle unit,MotionKind motion,double steering=0) {
  if (motion==MotionKind::Character) return world.MoveCharacter(unit,{});
  if (motion==MotionKind::Hover) {
    BodyState state;
    return world.Read(unit,state) && world.Fly(unit,{{},state.pose.rotation,true});
  }
  // Cancelling a wing pilot releases its controls. The aircraft continues
  // gliding with its current momentum until it receives a new order.
  if (motion==MotionKind::Plane) {
    FlightIntent glide;
    glide.powered=false;
    return world.Fly(unit,glide);
  }
  // An unprepared route has issued no controls. A fixed mount has no drive.
  return motion==MotionKind::Rigid || motion==MotionKind::Fixed || world.Drive(unit,0,steering);
}

std::optional<VehiclePathPoint> PointGoal(const PhysicsWorld& world,const BodyDefinition& body,
    const LegacyBodyBinding& binding,Point3 marker,double radius) {
  VehiclePathPoint goal{marker,radius,.8};
  if (body.motion==MotionKind::Hover) {
    double land=0;
    if (!SampleTerrainHeight(world.Definition()->terrain,marker.x,marker.z,land) || marker.y<=land) return {};
    return goal;
  }
  if (body.motion==MotionKind::Boat) {
    const auto water=world.Definition()->scene.waterHeight;
    if (!water || std::abs(marker.y-*water)>.05) return {};
    goal.center.y=*water+binding.subjectToModelY+binding.modelCOM.y;
    return goal;
  }
  // A low road and the bridge overhead are different destinations.
  const double low=marker.y-.125,high=marker.y+.125;
  double floor=0;
  SurfaceId surface=0;
  if (body.motion==MotionKind::Character) {
    if (!world.SampleWalkingFloor(marker.x,marker.z,low,high,body.character.slopeRadians,floor,&surface)) return {};
  } else if (!world.SampleDriveSurface(marker.x,marker.z,low,high,floor,&surface)) {
    // Keep the order's height band even when the centre ray falls through a road joint.
    if (!IsChassis(body.motion)) return {};
    const auto joint=SampleDeckJoint(world,marker.x,marker.z,low,high,std::cos(body.chassis.slopeRadians));
    if (!joint) return {};
    floor=joint->height;
    surface=joint->surface;
  }
  goal.terrainOnly=world.IsTerrainSurface(surface);
  goal.requiredSurface=goal.terrainOnly ? 0 : surface;
  goal.center.y=floor+binding.modelCOM.y-binding.soleY;
  if (body.motion==MotionKind::Wheeled) goal.marker=VehicleRouteMarker{marker,{0,0,0}};
  return goal;
}
}

GuidewayFileSource LevelNavigationFiles(const std::filesystem::path& level) {
  return [directory=level/"Navigation"](const std::filesystem::path& name) {
    char resolved[4096]{};
    const auto requested=(directory/name).string();
    return RecoveredModRuntime_ResolveBaseReadPath(requested.c_str(),resolved,sizeof(resolved)) ?
        std::filesystem::path(resolved) : std::filesystem::path{};
  };
}

std::uint64_t ScheduledPatrolKey(const LegacyPeopleRoute& route,const BodyDefinition& body,
    const LegacyBodyBinding& binding,double cruise) {
  archive::Writer key;
  // Version the driver contract independently of the slot format. Dispatch
  // depends on the ordered course and entry, never on a runtime unit ID.
  key(std::uint32_t{1},BodyProfileFingerprint(body),binding.modelCOM,binding.soleY,binding.terrainOnly,
      cruise,LegacyGroundPatrolRadius,route.previous,route.next,route.startDelay);
  key.Count(route.repeatFrom.value());
  key.Count(route.nodes.size());
  for (const auto& p:route.nodes) key(p);
  return archive::Checksum(key.bytes,key.bytes.size());
}

namespace {
constexpr unsigned dispatchTolerance=PhysicsWorld::TicksPerSecond/4;
using Departures=std::map<std::pair<std::uint64_t,std::uint64_t>,unsigned>;

Departures ReadDepartures(const std::filesystem::path& path,std::uint64_t geometry) {
  std::ifstream file(path,std::ios::binary|std::ios::ate);
  if (!file || file.tellg()<28 || file.tellg()>65536) return {};
  std::vector<std::uint8_t> data(static_cast<std::size_t>(file.tellg()));
  if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()),data.size())) return {};
  try {
    auto in=archive::Reader::Open(data);
    if (in.Scalar<std::uint32_t>()!=0x32484353 || in.Scalar<std::uint64_t>()!=geometry ||
        in.Scalar<std::uint32_t>()!=PhysicsWorld::TicksPerSecond) return {};
    Departures result;
    const auto count=in.Count(3000);
    for (unsigned i=0;i<count;++i) {
      std::uint64_t key,start;
      unsigned ticks;
      in(key,start,ticks);
      if (ticks>maxDepartureTicks || !result.emplace(std::make_pair(key,start),ticks).second) return {};
    }
    if (in.pos==in.end && result.size()>=2) return result;
  } catch (const archive::BadArchive&) {}
  return {};
}
}

LegacyPeopleMovement::LegacyPeopleMovement(std::shared_ptr<const WorldDefinition> level,LegacyPhysicsSession& session)
    :level_(std::move(level)),archive_(level_,GroundTileArchive::UserDirectory(),
        LevelNavigationFiles(level_->identity)),session_(session),
        departures_(ReadDepartures(LevelNavigationFiles(level_->identity)("patrol.schedule"),archive_.Geometry())),
        recording_(PatrolRecording::Load(LevelNavigationFiles(level_->identity)("patrol.motion"),archive_.Geometry())),
        walks_(PatrolWalks::Load(LevelNavigationFiles(level_->identity)("patrol.walk"),archive_.Geometry())) {
  using Clock=std::chrono::steady_clock;
  const auto began=Clock::now();
  std::vector<std::filesystem::path> files;
  for (const auto ext:{".navpack",".nav"}) {
    std::vector<std::string> targets;
    if (!RecoveredModRuntime_ListLevelFiles("Navigation",ext,&targets,nullptr)) return;
    for (const auto& target:targets) {
      const std::filesystem::path path=target;
      if (path.parent_path()=="Navigation") files.push_back(path.filename());
    }
  }
  MEMORYSTATUSEX memory{sizeof(memory)};
  const auto limit=[](const char* name,unsigned fallback) {
    if (const char* text=std::getenv(name)) {
      const auto end=text+std::char_traits<char>::length(text);
      unsigned value=0;
      const auto parsed=std::from_chars(text,end,value);
      if (parsed.ec==std::errc{} && parsed.ptr==end) return value;
    }
    return fallback;
  };
  const auto worlds=(std::max)(1u,limit("RR2NW_NAV_WORLDS",1));
  auto budget=GlobalMemoryStatusEx(&memory) ? GroundTileArchive::PayloadBudget(
      (std::min)(memory.ullAvailPhys,memory.ullAvailPageFile),memory.ullAvailVirtual,
      sizeof(void*)==8,worlds) : std::uint64_t{0};
  // A lower ceiling permits a reproducible spill test. Never increase the
  // allocation even when the environment asks for more than is available.
  const auto cap=limit("RR2NW_NAV_LIMIT_MIB",UINT_MAX);
  if (cap!=UINT_MAX) budget=(std::min)(budget,std::uint64_t(cap)<<20);
  archive_.Preload(files,static_cast<std::size_t>(budget));
  const auto stats=archive_.Stats();
  echo("Movement navigation memory worlds %u budget %llu available %llu virtual %llu spill_bytes %llu",
      worlds,static_cast<unsigned long long>(budget),memory.ullAvailPhys,memory.ullAvailVirtual,
      static_cast<unsigned long long>(stats.spilledBytes));
  echo("Movement navigation preload packed %llu loose %llu local %llu resident %llu bytes %llu spill %llu time_ms %.2f",
      static_cast<unsigned long long>(stats.packed),static_cast<unsigned long long>(stats.loose),
      static_cast<unsigned long long>(stats.local),static_cast<unsigned long long>(stats.resident),
      static_cast<unsigned long long>(stats.bytes),static_cast<unsigned long long>(stats.spilled),
      std::chrono::duration<double,std::milli>(Clock::now()-began).count());
}

KR_ObjectID LegacyPeopleMovement::Route::Owner() const { return actor ? actor->getObjectID() : tank->getObjectID(); }
int LegacyPeopleMovement::Route::Previous() const { return Patrol() ? actor->m_previousRouteNode : (finished ? 1 : 0); }
int LegacyPeopleMovement::Route::Next() const { return Patrol() ? actor->m_curNode : 1; }
bool LegacyPeopleMovement::Route::WalkingPrefix() const {
  return pointOrder && motion==MotionKind::Character && !finished && !repeat && path.size()>=2 &&
      nodes.size()==path.size() && !nodes.back() && path.back().use==VehiclePathUse::Transit;
}
void LegacyPeopleMovement::Route::SetNextPatrolNode(std::size_t node) {
  actor->m_curNode=int(node);
  const auto p=source.nodes[node];
  actor->m_stateNextNode[0]=actor->m_nextNode=CFVector3(p.x,p.y,p.z);
}
void LegacyPeopleMovement::Route::SetTrace() {
  const auto* names=std::getenv("RR2NW_ROUTE_TRACE");
  if (!names) return;
  std::string_view rest(names);
  while (!rest.empty()) {
    const auto comma=rest.find(',');
    if (rest.substr(0,comma)==source.name) { trace=true; return; }
    if (comma==rest.npos) break;
    rest.remove_prefix(comma+1);
  }
}
void LegacyPeopleMovement::Route::RestartLeg() {
  // The actor owns progress through the mission. Only the disposable
  // approach from the current pose belongs to the motion planner.
  CancelSearches();
  vehicle.reset();
  prepared=false;
  source.previous=Previous();
  source.next=Next();
  path.clear(); nodes.clear(); repeat.reset(); target=1;
}
void LegacyPeopleMovement::Route::KeepAuthoredMarker(std::size_t approach,const VehiclePathPoint& original) {
  const auto node=nodes.at(approach);
  nodes[approach].reset();
  nodes.insert(nodes.begin()+approach+1,node);
  path.insert(path.begin()+approach+1,original);
  if (repeat && *repeat>approach) ++*repeat;
}

UnitRoutine LegacyPeopleMovement::Route::Routine() const {
  if (follow) return UnitRoutine::FollowUnit;
  if (guide) return UnitRoutine::LeadAlongRoute;
  if (duty==PointDuty::GuardPost) return UnitRoutine::GuardPost;
  if (!Patrol()) return UnitRoutine::MoveTo;
  return source.repeatFrom ? UnitRoutine::Patrol : UnitRoutine::FollowRoute;
}

bool LegacyPeopleMovement::Route::AtPoint(const PhysicsWorld& world,BodyHandle handle,Point3 position) const {
  const auto goal=source.nodes.back();
  const double horizontal=std::hypot(position.x-goal.x,position.z-goal.z);
  if (horizontal>arrivalRadius) return false;
  if (vehicle) return vehicle->AtDestination();
  if (motion==MotionKind::Hover) return std::hypot(horizontal,position.y-goal.y)<=arrivalRadius;
  if (motion==MotionKind::Character) {
    CharacterSupport contact;
    const auto& target=path.back();
    return world.ReadCharacterSupport(handle,contact) && contact.grounded &&
        std::abs(position.y-target.center.y)<=target.verticalTolerance &&
        (target.terrainOnly ? world.IsTerrainSurface(contact.surface) : contact.surface==target.requiredSurface);
  }
  return true;
}

bool LegacyPeopleMovement::Route::Guide::CanAdvance(const PhysicsWorld& world,BodyHandle unit) {
  BodyState self,other;
  if (!world.Read(unit,self)) throw std::logic_error("guide lost its body");
  if (!world.Read(world.Find(companion),other)) status=GuideStatus::CompanionLost;
  else {
    const auto a=self.pose.position,b=other.pose.position;
    const auto distance=std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);
    if (distance>spacing.waitBeyond) status=GuideStatus::Waiting;
    else if (distance<=spacing.resumeWithin) status=GuideStatus::Leading;
  }
  return status==GuideStatus::Leading;
}

// A finished unit displaced from its goal needs a fresh approach if the
// caller repeats the order. Observation alone must never restart it.
std::optional<PointMotion> LegacyPeopleMovement::Route::PointStatus(const PhysicsWorld& world,BodyHandle handle) const {
  if (!finished) {
    if (blocked) return passing || !blockedBy.empty() || !waitingObstacles.empty() ? PointMotion::Waiting : pointFailure;
    if (motion==MotionKind::Hover && hover.Waiting(world.TickNumber())) return PointMotion::Waiting;
    return PointMotion::Moving;
  }
  BodyState actual;
  if (!world.Read(handle,actual)) return PointMotion::Rejected;
  if (AtPoint(world,handle,actual.pose.position)) return PointMotion::Arrived;
  return {};
}

PointMotion LegacyPeopleMovement::ReadPointOrder(UnitId unit,std::uint64_t sequence) const {
  const auto it=routes_.find(unit);
  if (!sequence || it==routes_.end() || it->second.pointOrder!=sequence || it->second.follow) return PointMotion::Rejected;
  const auto& world=session_.World();
  return it->second.PointStatus(world,world.Find(unit)).value_or(PointMotion::Blocked);
}

bool LegacyPeopleMovement::LeadAlongRoute(const KR_ObjectID& id,const KR_ObjectID& companion,GuideSpacing spacing) {
  const auto* actor=session_.Binding(id.id);
  const auto* partner=session_.Binding(companion.id);
  if (!actor || actor->slot!=id.getCachePos() || !partner || partner->slot!=companion.getCachePos() ||
      actor->unit==partner->unit || !(spacing.resumeWithin>0 && spacing.resumeWithin<spacing.waitBeyond) ||
      !std::isfinite(spacing.waitBeyond)) return false;
  const auto it=routes_.find(actor->unit);
  if (it==routes_.end() || it->second.duty==PointDuty::GuardPost || it->second.follow || it->second.finished) return false;
  auto& route=it->second;
  auto& world=session_.World();
  BodyDefinition body;
  if (!world.ReadDefinition(world.Find(actor->unit),body) || (body.motion!=MotionKind::Character &&
      !IsChassis(body.motion) && body.motion!=MotionKind::Boat && body.motion!=MotionKind::Hover &&
      body.motion!=MotionKind::Drum)) return false;
  route.departure=0;
  route.dispatch.reset();
  route.motion=body.motion;
  route.walkingChassis=body.chassis.articulatedPads;
  if (!route.guide || route.guide->companion!=partner->unit)
    route.guide=Route::Guide{partner->unit,spacing,GuideStatus::Leading};
  else route.guide->spacing=spacing;
  return true;
}

bool LegacyPeopleMovement::SameOrderNumber(double stored,double polled) {
  // The SCI lexer and a native caller can round a decimal to adjacent doubles.
  return stored==polled || std::nextafter(stored,polled)==polled;
}

PointMotion LegacyPeopleMovement::MoveTo(const KR_ObjectID& id,std::uint64_t sequence,Point3 destination,double radius,PointDuty duty) {
  const auto* binding=session_.Binding(id.id);
  if (!binding || binding->slot!=id.getCachePos() || !sequence || !std::isfinite(radius) || radius<=0 ||
      (duty!=PointDuty::MoveTo && duty!=PointDuty::GuardPost))
    return PointMotion::Rejected;
  const auto& bounds=level_->bounds;
  const auto in=[](double v,double low,double high){return v>=low && v<=high;};
  if (!in(destination.x,bounds.minimum.x,bounds.maximum.x) || !in(destination.y,bounds.minimum.y,bounds.maximum.y) ||
      !in(destination.z,bounds.minimum.z,bounds.maximum.z)) return PointMotion::Rejected;
  auto& world=session_.World();
  const auto handle=world.Find(binding->unit);
  const auto old=routes_.find(binding->unit);
  if (old!=routes_.end() && old->second.pointOrder>=sequence) {
    const auto& r=old->second;
    const auto goal=r.source.nodes.back();
    if (r.follow || r.pointOrder!=sequence || r.duty!=duty || !SameOrderNumber(r.arrivalRadius,radius) ||
        !SameOrderNumber(goal.x,destination.x) || !SameOrderNumber(goal.y,destination.y) || !SameOrderNumber(goal.z,destination.z))
      return PointMotion::Rejected;
    if (const auto status=r.PointStatus(world,handle)) return *status;
  }
  return InstallPointOrder(id,*binding,sequence,destination,radius,duty,std::nullopt);
}

PointMotion LegacyPeopleMovement::InstallPointOrder(const KR_ObjectID& id,const LegacyBodyBinding& binding,std::uint64_t sequence,
    Point3 destination,double radius,PointDuty duty,std::optional<Route::Follow> follow) {
  auto& world=session_.World();
  const auto handle=world.Find(binding.unit);
  BodyState state;
  BodyDefinition body;
  if (!world.Read(handle,state) || !world.ReadDefinition(handle,body) ||
      (body.motion!=MotionKind::Character && !IsChassis(body.motion) && body.motion!=MotionKind::Drum &&
       body.motion!=MotionKind::Boat && body.motion!=MotionKind::Hover)) return PointMotion::Rejected;
  auto& context=*g_arena.getContext();
  auto* object=static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID));
  Route order;
  order.actor=dynamic_cast<People*>(object);
  order.tank=dynamic_cast<Tank*>(object);
  if (order.actor) order.speed=order.actor->movementSpeed();
  else if (order.tank && order.tank->m_attr) order.speed=.5*order.tank->m_attr->maxSpeed;
  if (!(order.speed>0)) return PointMotion::Rejected;
  if ((!follow || !follow->waiting) && !PointGoal(world,body,binding,destination,radius))
    return body.motion==MotionKind::Hover ? PointMotion::Rejected : PointMotion::NoSupport;
  order.source.name=legacy_profiles::Name(context,id);
  order.source.nodes={state.pose.position,destination};
  order.source.next=1;
  order.arrivalRadius=radius;
  order.pointOrder=sequence;
  order.duty=duty;
  order.follow=follow;
  order.motion=body.motion;
  order.walkingChassis=body.chassis.articulatedPads;
  order.SetTrace();
  Stop(id.id);
  routes_.emplace(binding.unit,std::move(order));
  return PointMotion::Moving;
}

bool LegacyPeopleMovement::HasIndividualOrder(UnitId unit) const {
  const auto entry=routes_.find(unit);
  return entry!=routes_.end() && entry->second.pointOrder!=0;
}

std::optional<Point3> LegacyPeopleMovement::OrderedDestination(UnitId unit) const {
  const auto entry=routes_.find(unit);
  if (entry==routes_.end() || !entry->second.tank || entry->second.pointOrder) return {};
  return entry->second.source.nodes.back();
}

bool LegacyPeopleMovement::DriveTo(Tank& tank,Point3 destination,double radius,double groupSpeed) {
  const auto id=tank.getObjectID();
  const auto& binding=*session_.Binding(id.id);
  const auto p=tank.getPos();
  const auto distance=std::hypot(destination.x-p.x,destination.z-p.z);
  const bool fixed=tank.FixedMount();
  const double cruise=fixed ? 0. : (std::min)(groupSpeed,.5*tank.m_attr->maxSpeed);
  if (!fixed && cruise<=0) { Stop(id.id); return false; }
  auto order=routes_.find(binding.unit);
  if (order!=routes_.end()) {
    const auto& r=order->second;
    const auto goal=r.source.nodes.back();
    const bool same=!r.pointOrder && r.tank==&tank && goal.x==destination.x && goal.y==destination.y && goal.z==destination.z &&
        r.arrivalRadius==radius && r.speed==cruise;
    if (same && !fixed) {
      if (!r.finished) return false;
      if (distance<=radius && r.vehicle && r.vehicle->AtDestination()) return true;
    }
    if (!same || !fixed) { Stop(id.id); order=routes_.end(); }
  }
  if (order==routes_.end()) {
    Route r;
    r.tank=&tank;
    r.source.name=legacy_profiles::Name(*g_arena.getContext(),id);
    r.source.nodes={{p.x,p.y,p.z},destination};
    r.source.next=1;
    r.arrivalRadius=radius;
    r.speed=cruise;
    if (fixed) r.motion=MotionKind::Fixed;
    r.SetTrace();
    order=routes_.emplace(binding.unit,std::move(r)).first;
  }
  if (!fixed) return false;
  double terrain=0,floor=0;
  order->second.finished=distance<=radius && SampleTerrainHeight(level_->terrain,destination.x,destination.z,terrain) &&
      session_.World().SampleDriveSurface(destination.x,destination.z,terrain-.1,(std::max)(terrain+.1,destination.y+2.),floor) &&
      std::abs(p.y+binding.soleY*tank.m_normal.y-floor)<=.8;
  return order->second.finished;
}

void LegacyPeopleMovement::Start(People& actor) {
  const auto id=actor.getObjectID();
  const auto* binding=session_.Binding(id.id);
  // The spawn can schedule its private patrol departure well after the
  // visible actor receives an individual order. An explicit new patrol
  // removes the old binding before it schedules this callback.
  if (binding && HasIndividualOrder(binding->unit)) return;
  Stop(id.id);
  if (!actor.m_attr || actor.movementSpeed()<=0) return;
  if (!binding) throw std::logic_error("visible route owner has no physical body");
  Route order;
  order.actor=&actor;
  order.source=legacy_profiles::PeopleRoute(*g_arena.getContext(),actor);
  order.SetTrace();
  if ((!departures_.empty() || order.trace) && order.Routine()==UnitRoutine::Patrol) {
    auto& world=session_.World();
    BodyDefinition body;
    if (world.ReadDefinition(world.Find(binding->unit),body) && body.motion==MotionKind::Wheeled) {
      const auto key=ScheduledPatrolKey(order.source,body,*binding,actor.movementSpeed());
      const auto tick=world.TickNumber();
      if (order.trace)
        echo("Movement dispatch %s tick %llu key %llu geometry %llu count %u",order.source.name.c_str(),
            static_cast<unsigned long long>(tick),static_cast<unsigned long long>(key),
            static_cast<unsigned long long>(archive_.Geometry()),unsigned(departures_.size()));
      // Arena can stagger otherwise identical spawns over nearby ticks.
      // The cooker reserves this uncertainty on both ends of every visit.
      const auto first=tick>dispatchTolerance ? tick-dispatchTolerance : 0;
      const auto plan=departures_.lower_bound({key,first});
      const auto end=departures_.upper_bound({key,tick+dispatchTolerance});
      if (plan!=end && std::next(plan)==end) {
        order.dispatch=plan->first;
        order.departure=plan->second ? tick+plan->second : 0;
        order.motion=body.motion;
        echo("Movement route %s scheduled start %llu departure %llu",order.source.name.c_str(),
            static_cast<unsigned long long>(tick),static_cast<unsigned long long>(tick+plan->second));
      }
    }
  }
  routes_.emplace(binding->unit,std::move(order));
}

void LegacyPeopleMovement::Stop(std::int32_t owner) {
  const auto* binding=session_.Binding(owner);
  if (!binding) return;
  const auto found=routes_.find(binding->unit);
  if (found==routes_.end()) return;
  const auto handle=session_.World().Find(binding->unit);
  HoldMovement(session_.World(),handle,found->second.motion);
  routes_.erase(found);
}

void LegacyPeopleMovement::AimWithoutRoute(std::int32_t owner,const CFVector3* target) {
  const auto* binding=session_.Binding(owner);
  if (!binding || binding->gun.skin || HasOrder(binding->unit)) return;
  auto& world=session_.World();
  const auto handle=world.Find(binding->unit);
  BodyState state;
  BodyDefinition body;
  if (!world.Read(handle,state) || !world.ReadDefinition(handle,body))
    throw std::logic_error("stationary shooter lost its body");
  const double dx=target ? target->x-state.pose.position.x : 0.;
  const double dz=target ? target->z-state.pose.position.z : 0.;
  if (body.motion==MotionKind::Character) FaceCharacter(world,handle,state,dx,dz,binding->turnRate);
  else if (body.chassis.articulatedPads && !world.Drive(handle,0,WalkerSteering(state,dx,dz,binding->turnRate)))
    throw std::logic_error("stationary walker rejected its turn");
}

unsigned LegacyPeopleMovement::Detours(std::int32_t owner) const {
  const auto* binding=session_.Binding(owner);
  if (!binding) return 0;
  const auto found=routes_.find(binding->unit);
  return found==routes_.end() ? 0 : found->second.detours;
}
std::vector<PatrolTurnSource> LegacyPeopleMovement::PatrolBends() const {
  std::vector<PatrolTurnSource> result;
  const auto& world=session_.World();
  for (const auto& [unit,r]:routes_) {
    if (r.motion!=MotionKind::Wheeled || r.Routine()!=UnitRoutine::Patrol || r.detourAttempts || r.passing ||
        !r.prepared || r.nodes.size()!=r.path.size()) continue;
    BodyDefinition body;
    if (!world.ReadDefinition(world.Find(unit),body)) continue;
    PatrolWindow lane;
    for (std::size_t start=1;start+lane.size()<=r.path.size();++start) {
      if (!std::all_of(r.nodes.begin()+start,r.nodes.begin()+start+lane.size(),
          [](const auto& node){return node.has_value();})) continue;
      std::copy_n(r.path.begin()+start,lane.size(),lane.begin());
      if (IsClimbingBend(lane,body.chassis))
        result.push_back({level_,body,r.speed,lane});
    }
  }
  return result;
}

std::vector<LegacyRouteObservation> LegacyPeopleMovement::ObserveRoutes() const {
  std::vector<LegacyRouteObservation> observed;
  auto& world=session_.World();
  for (const auto& [unit,r]:routes_) {
    BodyState state;
    if (!world.Read(world.Find(unit),state)) throw std::runtime_error("route observation lost its physical body");
    observed.push_back({r.Owner(),unit,r.blocker.unit,r.bumper.surface,r.source.name,
        r.Previous(),r.Next(),state.pose.position,r.finished,r.blocked,bool(r.passing),r.Routine(),
        r.guide ? r.guide->status : GuideStatus::Leading,state.pose.rotation,r.actor ? r.actor->movementSpeed() : r.speed});
  }
  return observed;
}

const GroundNavMesh& LegacyPeopleMovement::RouteMesh(const BodyDefinition& body,GroundTileRect area,
    const GroundBakeSettings& settings) {
  for (auto it=meshes_.begin();it!=meshes_.end();++it) {
    if (it->Covers(body,area,settings,&session_.World())) {
      meshes_.splice(meshes_.begin(),meshes_,it);
      return meshes_.front();
    }
  }
  // Reserve at least half the resident pool for the next bake.
  std::size_t retained=0;
  for (const auto& mesh:meshes_) retained+=mesh.Report().residentBytes;
  while (meshes_.size()>=8 || retained>settings.residentBytes/2) {
    retained-=meshes_.back().Report().residentBytes;
    meshes_.pop_back();
  }
  meshes_.push_front(BakeGroundNavigation(level_,body,area,settings,{},&archive_,&session_.World()));
  const auto& report=meshes_.front().Report();
  echo("Movement navigation profile %u tiles %u loaded %u bytes %u time_ms %.1f source_ms %.1f",body.profile,
      report.tiles,report.loadedTiles,unsigned(report.residentBytes),report.milliseconds,report.sourceMilliseconds);
  return meshes_.front();
}

std::vector<Point3> LegacyPeopleMovement::GroundApproach(BodyHandle unit,Point3 destination,double radius,std::optional<Point3> blockedToward) {
  auto& world=session_.World();
  SpawnRequest request;
  BodyState state;
  if (!world.ReadDefinition(unit,request.body) || !world.Read(unit,state)) return {};
  const bool walking=request.body.motion==MotionKind::Character;
  request.pose=state.pose;
  SurfaceId surface=0;
  if (walking) {
    CharacterSupport foot;
    if (!world.ReadCharacterSupport(unit,foot)) return {};
    if (foot.grounded) {
      SetCharacterDepartureBand(request,foot);
      surface=foot.surface;
      request.terrainOnly=world.IsTerrainSurface(surface);
      request.requiredSurface=request.terrainOnly ? 0 : surface;
    } else {
      bool swimming=false;
      if (!world.ReadSwimming(unit,swimming) || !swimming) return {};
    }
  } else {
    if (!IsChassis(request.body.motion) && request.body.motion!=MotionKind::Drum) return {};
    const auto p=state.pose.position;
    const auto bounds=GroundVehicleBounds(request.body);
    request.supportMinimumY=p.y+(bounds ? bounds->minimum.y : -request.body.dimensions.y)-3.5;
    request.supportMaximumY=p.y;
    surface=SelectVehicleDeparture(world,request);
    if (!surface) return {};
  }
  auto settings=walking ? GroundGrid(.125) : GroundGrid(.25,.1);
  const std::vector<VehiclePathPoint> span{{state.pose.position},{destination}};
  const double margin=radius+(walking ? 12. : 32.);
  if (blockedToward) {
    const auto start=state.pose.position;
    const double dx=blockedToward->x-start.x,dz=blockedToward->z-start.z;
    const double distance=std::hypot(dx,dz);
    auto probe=state.pose;
    if (distance>.01) {
      const double reach=(std::min)(distance,2*request.body.dimensions.x+.5);
      probe.position.x+=dx*reach/distance;
      probe.position.z+=dz*reach/distance;
      std::vector<HullOverlap> overlaps;
      world.InspectHullOverlaps(unit,probe,overlaps);
      for (const auto& o:overlaps) {
        GroundObstacle obstacle;
        if (o.unit && world.ReadObstacle(world.Find(o.unit),obstacle)) settings.obstacles.push_back(obstacle);
      }
    }
  }
  const auto find=[&](GroundTileRect tiles) {
    std::optional<GroundNavMesh> detour;
    if (!settings.obstacles.empty())
      detour=BakeGroundNavigation(level_,request.body,tiles,settings,{},&archive_,&world);
    const auto& mesh=detour ? *detour : RouteMesh(request.body,tiles,settings);
    return FindApproach(mesh,world,unit,request,surface,destination,radius,blockedToward,settings.obstacles);
  };
  const auto search=[&](GroundTileRect tiles,double padding,bool fitPadding=false,bool longLeg=false) {
    settings.selectedTiles.clear();
    if (std::uint64_t(tiles.width)*tiles.height>settings.maximumTiles)
      SelectLegCorridor(*level_,state.pose.position,destination,tiles,
          unsigned(std::ceil(padding/settings.tileSize)),settings,fitPadding,longLeg);
    return find(tiles);
  };
  const auto area=RouteTiles(*level_,span,2,settings.tileSize,margin);
  const double nativeCellSize=settings.cellSize;
  try {
    return search(area,margin,true);
  } catch (const GroundNavigationError& e) {
    // Even a fully baked rectangle can cut off a detour at its outer edge.
    // Widen once. Keep the fine grid whenever the larger area fits.
    const bool sparse=std::uint64_t(area.width)*area.height>settings.maximumTiles;
    if (e.Reason()!=GroundReason::UnknownCoverage && !(sparse && e.Reason()==GroundReason::TileCapacity)) throw;
    const auto hull=GroundVehicleBounds(request.body);
    if (hull && IsChassis(request.body.motion) && e.Reason()==GroundReason::UnknownCoverage)
      RefineChassisGrid(settings,*hull);
    const double wideMargin=(std::max)(margin,4*settings.tileSize);
    const auto wideArea=RouteTiles(*level_,span,2,settings.tileSize,wideMargin);
    if (std::uint64_t(wideArea.width)*wideArea.height<=settings.maximumTiles) {
      if (wideArea.width==area.width && wideArea.height==area.height && settings.cellSize==nativeCellSize) throw;
      return search(wideArea,wideMargin);
    }
    // Keep four cells across a capsule or three across a chassis at the
    // coarser scale, as in the vehicle point-order planner.
    if (walking) {
      if (request.body.dimensions.x<4*settings.cellSize) {
        const auto guided=SelectTerrainCorridor(*level_,request.body,state.pose.position,destination,settings);
        if (!guided) throw;
        return find(*guided);
      }
    } else {
      // A long, thin field can lose a ramp beside the direct corridor.
      // Widen before falling back to a coarser resolution.
      settings.maximumTiles*=2;
      try { return search(wideArea,wideMargin,true); }
      catch (const GroundNavigationError& wide) {
        if (wide.Reason()!=GroundReason::UnknownCoverage && wide.Reason()!=GroundReason::TileCapacity) throw;
      }
      settings.maximumTiles/=2;
      if (!hull || hull->maximum.x-hull->minimum.x<6*nativeCellSize) throw;
    }
  }
  settings.cellSize=2*nativeCellSize;
  settings.tileSize*=2;
  const double wideMargin=(std::max)(margin,2*settings.tileSize);
  const auto wider=RouteTiles(*level_,span,2,settings.tileSize,wideMargin);
  try { return search(wider,wideMargin,true,!walking); }
  catch (const GroundNavigationError& error) {
    if (!walking || (error.Reason()!=GroundReason::UnknownCoverage && error.Reason()!=GroundReason::TileCapacity)) throw;
    const auto guided=SelectTerrainCorridor(*level_,request.body,state.pose.position,destination,settings);
    if (!guided) throw;
    return find(*guided);
  }
}

namespace {
std::vector<Point3> PassingCourse(const LegacyPeopleRoute& source,std::size_t next,const GroundObstacle& footprint) {
  std::vector<Point3> lane;
  const auto bounds=footprint.Envelope();
  lane.push_back({.5*(bounds.minimum.x+bounds.maximum.x),source.nodes.at(next).y,.5*(bounds.minimum.z+bounds.maximum.z)});
  // Include turns inside the meeting area, even when several short original
  // markers define one corner. Stop after one circuit or after leaving it.
  const double horizon=PassingSightDistance(footprint);
  double distance=0;
  for (std::size_t i=0;i<source.nodes.size() && distance<horizon;++i) {
    const auto point=source.nodes[next];
    distance+=std::hypot(point.x-lane.back().x,point.z-lane.back().z);
    lane.push_back(point);
    if (++next==source.nodes.size()) {
      if (!source.repeatFrom) break;
      next=*source.repeatFrom;
    }
  }
  return lane;
}
}
void LegacyPeopleMovement::WaitForPassage(Route& r,BodyHandle handle) {
  r.CancelSearches();
  auto& world=session_.World();
  r.blocked=true;
  GroundObstacle vehicle;
  if (r.blocker.unit && world.ReadObstacle(r.blocker,vehicle)) r.blockedBy[r.blocker.unit]=vehicle;
  BodyState state;
  BodyDefinition body;
  if (!world.Read(handle,state) || !world.ReadDefinition(handle,body))
    throw std::runtime_error("waiting route lost its physical body");
  const auto a=state.pose.position,b=r.source.nodes.at(r.Next());
  const double margin=FootprintDiagonal(body);
  r.waitingRegion={{(std::min)(a.x,b.x)-margin,world.WorldBounds().minimum.y,(std::min)(a.z,b.z)-margin},
      {(std::max)(a.x,b.x)+margin,world.WorldBounds().maximum.y,(std::max)(a.z,b.z)+margin}};
  r.waitingObstacles=world.PassageObstacleBounds(r.waitingRegion,r.motion==MotionKind::Boat ||
      (r.pointOrder && r.motion==MotionKind::Hover) ? handle.unit : 0);
  r.retryTick=world.TickNumber()+40;
  if (r.motion!=MotionKind::Character && !IsChassis(r.motion)) return;
  for (auto& [unit,other]:routes_) {
    if (other.finished) continue;
    const auto neighbour=world.Find(unit);
    // Either participant may see the obstruction first. A pedestrian stopped
    // by a wall can still step aside for the vehicle waiting behind them.
    if (r.motion==MotionKind::Character && IsChassis(other.motion) &&
        (r.blocker.unit==neighbour.unit || (other.blocked && other.blocker.unit==handle.unit))) {
      if (OfferPassingPlace(r,handle,other,neighbour)) break;
    } else if (IsChassis(r.motion) && other.motion==MotionKind::Character && other.blocked &&
               r.blocker.unit==neighbour.unit) {
      OfferPassingPlace(other,neighbour,r,handle);
      break;
    } else if (r.bumper.unit==neighbour.unit && other.passing && other.trafficOwner==handle.unit &&
               other.passingLeg==2 && (other.walkingChassis || other.motion==MotionKind::Wheeled)) {
      // A berth clear of the original lane can obstruct the next turn or
      // reverse. Refit the shoulder from the two current poses.
      GroundObstacle footprint;
      if (world.ReadObstacle(handle,footprint)) SelectPassingPlace(other,neighbour,r,footprint,true);
      break;
    } else if (IsChassis(r.motion) && IsChassis(other.motion) && !r.passing && !other.passing) {
      const bool seesOther=r.blocker.unit==neighbour.unit;
      const bool seesUs=other.blocker.unit==handle.unit;
      if (!(seesOther && seesUs)) {
        // A side neighbour can pin a pivot without appearing in the
        // forward cast. Check that body when the peer is already waiting
        // or has tried a detour and is still blocking us.
        if (!other.blocked && (!seesOther || !other.detourAttempts || !StoppedForTraffic(world,neighbour))) continue;
        const bool blocksTurn=(seesOther && !other.blocker.unit && other.motion==MotionKind::Tracked && world.BlocksChassisPivot(handle,neighbour)) ||
            (seesUs && !r.blocker.unit && r.motion==MotionKind::Tracked && world.BlocksChassisPivot(neighbour,handle));
        if (!blocksTurn) continue;
      }
      // A walker can step sideways while a wheeled vehicle needs a turn.
      // For two tracked vehicles, try the more promising shoulder first.
      // Both drivers use the same unit ID tie-break and keep both options.
      bool giveWay=r.walkingChassis!=other.walkingChassis ? r.walkingChassis : handle.unit>neighbour.unit;
      if (r.motion==MotionKind::Tracked && other.motion==MotionKind::Tracked && !r.walkingChassis && !other.walkingChassis) {
        const auto shoulder=[&](const Route& candidate,BodyHandle self,const Route& driver,BodyHandle peer) {
          const auto* binding=session_.Binding(candidate.Owner().id);
          GroundObstacle traffic;
          return binding && world.ReadObstacle(peer,traffic) &&
              HasTrackedShoulder(world,self,traffic,PassingCourse(driver.source,driver.Next(),traffic),
                  candidate.bumper.behind,binding->terrainOnly);
        };
        const bool ours=shoulder(r,handle,other,neighbour);
        const bool theirs=shoulder(other,neighbour,r,handle);
        if (ours!=theirs) giveWay=ours;
      }
      if (giveWay ? OfferPassingPlace(r,handle,other,neighbour) : OfferPassingPlace(other,neighbour,r,handle)) break;
      if (giveWay ? OfferPassingPlace(other,neighbour,r,handle) : OfferPassingPlace(r,handle,other,neighbour)) break;
    }
  }
}

bool LegacyPeopleMovement::Route::AwaitingWheeledDetour(BodyHandle peer) const {
  return motion==MotionKind::Wheeled && !finished && !blocked && !prepared && !groundBake &&
      detourAttempts==1 && bumper.unit==peer.unit && blocker.unit==peer.unit &&
      blocker.generation==peer.generation;
}

bool LegacyPeopleMovement::TryEarlyPassage(Route& r,BodyHandle handle,bool onFirstStop) {
  // Two stopped drivers can otherwise carve one another into separate
  // detours. The first to pull away invalidates the other driver's search.
  // Negotiate once, while braking or when the later stop overlaps the
  // first driver's incomplete sector.
  if (!r.blocker.unit || r.blocker.unit==handle.unit) return false;
  const auto& world=session_.World();
  const auto waiting=[&](const Route& route,BodyHandle peer) {
    return route.retryTick>=world.TickNumber() && route.AwaitingWheeledDetour(peer);
  };
  const auto neighbour=world.Find(r.blocker.unit);
  if (!waiting(r,neighbour)) return false;
  const auto it=routes_.find(neighbour.unit);
  if (it==routes_.end()) return false;
  auto& other=it->second;
  if (onFirstStop) {
    // The second driver may report the stop after its peer has already
    // queued a detour. Negotiate once, before that search yields a route.
    if (other.groundBake && (r.trace || other.trace))
      echo("Movement route %s stopped during %s bake tick %llu tiles %u",r.source.name.c_str(),
          other.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),other.groundBake->Report().tiles);
    if (!other.groundBake || other.groundBake->Finished() || !other.groundBake->HasTraffic() ||
        other.detourAttempts!=1 || other.prepared || other.blocked || other.finished ||
        other.blocker.unit!=handle.unit || other.blocker.generation!=handle.generation ||
        other.bumper.unit!=handle.unit || other.blockedBy.size()!=1 || !other.blockedBy.count(handle.unit) ||
        !r.blockedBy.empty()) return false;
    const auto eligible=[](const Route& route) {
      return route.Routine()==UnitRoutine::Patrol && route.motion==MotionKind::Wheeled &&
          route.source.next==route.Next() && route.source.previous==route.Previous() &&
          !route.bumper.behind && !route.bumper.surface && !route.passing && !route.departure &&
          !route.vehicle && !route.walkingChassis && !route.turnaround && !route.patrolTurn &&
          !route.detourSearch && !route.steeringSearch && !route.markerSearch && !route.wallSearch;
    };
    if (!eligible(r) || !eligible(other)) return false;
  } else if (!waiting(other,handle)) return false;
  if (!StoppedForTraffic(world,handle) || !StoppedForTraffic(world,neighbour)) return false;
  if (onFirstStop) {
    // A saved blocker is not evidence that the vehicles still face each other.
    const auto sees=[&](BodyHandle a,BodyHandle b) {
      BodyDefinition body;
      double distance=0;
      UnitId unit=0;
      return world.ReadDefinition(a,body) &&
          world.ChassisHullClearance(a,8,body.chassis.slopeRadians,distance,&unit) && unit==b.unit;
    };
    if (!sees(handle,neighbour) || !sees(neighbour,handle)) return false;
  }
  // Use the same right of way as WaitForPassage. If there is no room
  // on that side, leave both normal detour attempts intact.
  const bool yield=handle.unit>neighbour.unit;
  auto& driver=yield ? other : r;
  const auto priority=yield ? neighbour : handle;
  const auto yielding=yield ? handle : neighbour;
  if (!OfferPassingPlace(yield ? r : other,yielding,driver,priority)) return false;
  // BeginPassing discarded the yielding unit's search. If it was the
  // priority driver's job, replace only its sole cut after an agreement.
  if (onFirstStop && yield) {
    driver.groundBake.reset();
    driver.blockedBy.erase(yielding.unit);
  }
  // The priority set for this tick was collected before the agreement.
  // Do not let a second driver due in this same tick start its own search.
  driver.retryTick=(std::max)(driver.retryTick,world.TickNumber()+1);
  if (r.trace || other.trace)
    echo("Movement route %s early passage unit %llu yielding to unit %llu node %d tick %llu",
        driver.source.name.c_str(),static_cast<unsigned long long>(yielding.unit),
        static_cast<unsigned long long>(priority.unit),driver.Next(),
        static_cast<unsigned long long>(world.TickNumber()));
  return true;
}

bool LegacyPeopleMovement::OfferPassingPlace(Route& yielding,BodyHandle handle,Route& driver,BodyHandle vehicle) {
  GroundObstacle footprint;
  if (yielding.passing || !session_.World().ReadObstacle(vehicle,footprint)) return false;
  SelectPassingPlace(yielding,handle,driver,footprint,false);
  if (!yielding.passing) return false;
  yielding.blocked=true;
  yielding.trafficOwner=vehicle.unit;
  yielding.blocker=vehicle;
  yielding.blockedBy[vehicle.unit]=footprint;
  // Wake the waiting driver when the agreed passing manoeuvre clears space,
  // including a neighbour first seen by the yielding party.
  if (driver.blocked && !driver.blockedBy.count(handle.unit)) {
    GroundObstacle neighbour;
    if (session_.World().ReadObstacle(handle,neighbour)) driver.blockedBy.emplace(handle.unit,std::move(neighbour));
  }
  return true;
}

void LegacyPeopleMovement::SelectPassingPlace(Route& r,BodyHandle handle,const Route& driver,
    const GroundObstacle& footprint,bool turning) {
  auto& world=session_.World();
  const RouteWorkTimer timer("passing",r.source.name,world.TickNumber());
  const auto from=driver.source.nodes.at(driver.Previous());
  const auto to=driver.source.nodes.at(driver.Next());
  const Point3 direction{to.x-from.x,0,to.z-from.z};
  const auto lane=IsChassis(r.motion) ? PassingCourse(driver.source,driver.Next(),footprint) : std::vector<Point3>{};
  std::optional<GroundPassingPlace> plan;
  if (IsChassis(r.motion) && !r.walkingChassis) {
    BodyState state;
    GroundObstacle own;
    if (!world.Read(handle,state) || !world.ReadObstacle(handle,own)) return;
    const auto* binding=session_.Binding(r.Owner().id);
    const double span=std::hypot(direction.x,direction.z);
    if (span<.01 || !binding) return;
    std::optional<VehiclePathPoint> shoulder;
    if (r.motion==MotionKind::Wheeled)
      shoulder=FindWheeledPassingPlace(world,handle,footprint,lane,r.bumper.behind,binding->terrainOnly);
    if (!shoulder)
      shoulder=FindStraightPassingPlace(world,handle,footprint,lane,r.bumper.behind,binding->terrainOnly);
    if (!shoulder && r.motion==MotionKind::Tracked && !r.bumper.behind)
      shoulder=FindTrackedPassingPlace(world,handle,footprint,lane,binding->terrainOnly);
    std::vector<VehiclePathPoint> steps;
    if (shoulder) steps.push_back(*shoulder);
    else if (r.motion==MotionKind::Wheeled && !r.bumper.behind)
      steps=FindWheeledPassingRetreat(world,handle,footprint,lane,binding->terrainOnly);
    if (steps.empty()) return;
    const Point3 forward{direction.x/span,0,direction.z/span};
    double reach=0;
    for (const auto p:own.base)
      reach=(std::max)(reach,std::hypot(p.x-state.pose.position.x,p.z-state.pose.position.z));
    plan=GroundPassingPlace{state.pose.position,steps.back().center,forward,reach+.35};
    // A belt retreat from a visible bumper can move at manoeuvring
    // speed. Keep the slower approach when pinned from the side.
    const bool facing=r.bumper.unit && r.bumper.unit==r.blocker.unit;
    const double limit=r.motion==MotionKind::Tracked && facing ? 3. : 2.;
    r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,std::move(steps),(std::min)(r.speed,limit));
  } else {
    const auto find=[&](bool pivot) { return r.walkingChassis ? FindWalkerPassingPlace(world,handle,footprint,direction,pivot,lane) :
      FindCharacterPassingPlace(world,handle,footprint,direction,pivot); };
    plan=find(turning);
    if (!plan && turning) plan=find(false);
  }
  if (plan) BeginPassing(r,handle,*plan,driver.Next(),driver.source.name.c_str());
}

bool LegacyPeopleMovement::BeginPassing(Route& r,BodyHandle handle,const GroundPassingPlace& place,int node,const char* driver) {
  auto& world=session_.World();
  if (r.walkingChassis) {
    BodyState state;
    if (!world.Read(handle,state)) throw std::runtime_error("yielding walker lost its body");
    const auto forward=RotateVector(state.pose.rotation,{0,0,1});
    const double heading=std::atan2(forward.x,forward.z);
    std::vector<VehiclePathPoint> steps;
    for (const auto center:{place.via,place.destination}) {
      if (std::hypot(center.x-state.pose.position.x,center.z-state.pose.position.z)<.05) continue;
      steps.push_back({center,.2,.6});
      steps.back().step=WalkerStep{center,heading};
    }
    if (steps.empty()) return false;
    r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,std::move(steps),r.speed);
  }
  // A neighbour can request a passing manoeuvre before our turn in
  // the search queue. The old departure pose no longer applies.
  r.CancelSearches();
  r.passing=place;
  r.trafficNode=node;
  r.passingLeg=0; r.retryTick=r.progressTick=world.TickNumber();
  if (!IsChassis(r.motion)) r.bestDistance=std::numeric_limits<double>::infinity();
  echo("Movement route %s unit %llu yielding to %s node %d at %.2f %.2f",r.source.name.c_str(),
      static_cast<unsigned long long>(handle.unit),driver,r.trafficNode,
      place.destination.x,place.destination.z);
  return true;
}

bool LegacyPeopleMovement::YieldToDrivenChassis(Route& r,BodyHandle handle) {
  if (!r.blocker.unit || (!r.walkingChassis && r.motion!=MotionKind::Character)) return false;
  const auto commander=r.actor ? r.actor->m_commanderID : r.tank->m_commander;
  Point3 course;
  GroundObstacle footprint;
  const auto& world=session_.World();
  if (!session_.FriendlyDriverCourse(r.blocker,handle.unit,commander,course) || !world.ReadObstacle(r.blocker,footprint)) return false;
  // The driver's input supplies the direction even when both bodies are stopped.
  // The projected width includes the chassis at its actual heading during a strafe.
  const auto plan=r.walkingChassis ? FindWalkerPassingPlace(world,handle,footprint,course) :
      FindCharacterPassingPlace(world,handle,footprint,course);
  if (!plan || !BeginPassing(r,handle,*plan,-1,"player")) return false;
  r.trafficOwner=r.blocker.unit;
  return true;
}

bool LegacyPeopleMovement::TryResumeAfterPassing(Route& driver,BodyHandle vehicle,const Route& yielding,BodyHandle peer) {
  if (!yielding.passing || yielding.passingLeg!=2 || yielding.trafficOwner!=vehicle.unit ||
      yielding.trafficNode!=driver.Next() || driver.passing || driver.finished ||
      driver.blocker.unit!=peer.unit || driver.blocker.generation!=peer.generation) return false;
  auto& world=session_.World();
  const bool tracked=driver.Patrol() && driver.motion==MotionKind::Tracked && !driver.walkingChassis;
  // Early negotiation holds the driver before its first detour. Starting
  // that detour after the road clears can back it into the next vehicle.
  const bool early=driver.Patrol() && yielding.motion==MotionKind::Wheeled &&
      driver.AwaitingWheeledDetour(peer) && !driver.bumper.behind && driver.blockedBy.empty();
  if (early || driver.blocked || (tracked && driver.groundBake && driver.groundBake->HasTraffic())) {
    // Only remove the sole blocker after measuring the parked hull against
    // the original course. The ordinary driver still checks road and traffic.
    GroundObstacle traffic,parked;
    BodyState parkedState;
    const bool sole=early || (tracked && driver.bumper.unit==peer.unit &&
        driver.blockedBy.size()==1 && driver.blockedBy.count(peer.unit));
    const bool cleared=sole && world.ReadObstacle(vehicle,traffic) &&
        world.ReadObstacle(peer,parked) && world.Read(peer,parkedState) &&
        ClearPassingCourse(parked,parkedState.pose.position,parkedState.pose.position,traffic,
            PassingCourse(driver.source,driver.Next(),traffic));
    if (driver.trace || yielding.trace)
      echo("Movement route %s parked peer %llu tick %llu early %d sole %d clear %d",driver.source.name.c_str(),
          static_cast<unsigned long long>(peer.unit),static_cast<unsigned long long>(world.TickNumber()),
          int(early),int(sole),int(cleared));
    if (early && !cleared) return false;
    driver.RestartLeg();
    driver.blocked=false;
    driver.waitingObstacles.clear();
    if (cleared) {
      driver.blockedBy.clear();
      driver.blocker={}; driver.bumper={};
    }
    driver.detourAttempts=cleared ? 0 : 1;
    driver.retryTick=world.TickNumber()+1;
    echo("Movement route %s %s node %d after unit %llu parked tick %llu",driver.source.name.c_str(),
        cleared ? "resuming" : "replanning",
        driver.Next(),static_cast<unsigned long long>(peer.unit),static_cast<unsigned long long>(world.TickNumber()));
    return true;
  }
  if (!driver.detourAttempts || !driver.prepared || !driver.vehicle || !driver.Patrol()) return false;
  const auto marker=std::find_if(driver.nodes.begin()+driver.target,driver.nodes.end(),
      [](const auto& node){return node.has_value();});
  if (marker==driver.nodes.end() || **marker!=std::size_t(driver.Next()) ||
      !driver.vehicle->HasClearApproach(driver.path[marker-driver.nodes.begin()])) return false;
  if (!world.Drive(vehicle,0,0)) throw std::runtime_error("passing driver could not hold position");
  driver.RestartLeg();
  driver.blockedBy.erase(peer.unit);
  driver.blocker={}; driver.bumper={};
  driver.detourAttempts=0;
  driver.retryTick=world.TickNumber()+1;
  echo("Movement route %s resuming node %d after unit %llu parked tick %llu",driver.source.name.c_str(),
      driver.Next(),static_cast<unsigned long long>(peer.unit),static_cast<unsigned long long>(world.TickNumber()));
  return true;
}

bool LegacyPeopleMovement::YieldToVehicle(Route& r,BodyHandle handle) {
  auto& world=session_.World();
  BodyState state;
  GroundObstacle traffic;
  if (!world.Read(handle,state)) throw std::runtime_error("yielding unit lost its body");
  const auto owner=routes_.find(r.trafficOwner);
  const bool manual=r.trafficNode<0;
  if ((!manual && (owner==routes_.end() || owner->second.finished)) || r.trafficOwner!=r.blocker.unit) return false;
  if (!world.ReadObstacle(r.blocker,traffic)) return false;
  // The priority vehicle may turn at its next marker before its rear clears
  // the pedestrian. If that turn is blocked by this pedestrian, move again.
  const bool newLeg=!manual && owner->second.Next()!=r.trafficNode;
  if (!manual && (newLeg || world.TickNumber()%20==0)) {
    const auto& driver=owner->second;
    // A priority vehicle can turn away before its rear crosses the original
    // meeting plane. Its new leg can no longer conflict if its entire body is
    // in front of ours on that leg's axis and the destination lies ahead.
    GroundObstacle own;
    if (world.ReadObstacle(handle,own)) {
      const auto center=traffic.Envelope();
      const auto target=driver.source.nodes.at(driver.Next());
      const double dx=target.x-.5*(center.minimum.x+center.maximum.x);
      const double dz=target.z-.5*(center.minimum.z+center.maximum.z);
      const double span=std::hypot(dx,dz);
      if (span>.01) {
        const auto project=[&](Point3 point) {return (point.x*dx+point.z*dz)/span;};
        const auto before=[&](Point3 a,Point3 b){return project(a)<project(b);};
        const double rear=project(*std::min_element(traffic.base.begin(),traffic.base.end(),before));
        const double nose=project(*std::max_element(own.base.begin(),own.base.end(),before));
        if (rear>nose+.35) {
          // A held driver cannot have passed us. Near a gate the vector from
          // its hull centre back to the marker can even point up the oncoming
          // lane. Keep the agreed crossing plane until a new leg in that case.
          const bool sameLane=!newLeg && r.motion==MotionKind::Wheeled && driver.motion==MotionKind::Wheeled;
          const bool waiting=sameLane && r.passingLeg!=2 && driver.AwaitingWheeledDetour(handle);
          const auto& axis=r.passing->trafficDirection;
          const double alignment=(dx*axis.x+dz*axis.z)/span;
          if (r.trace) echo("Movement route %s passing projection tick %llu span %.3f gap %.3f waiting %d alignment %.3f",
              r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),span,rear-nose,int(waiting),alignment);
          if (!waiting && (!sameLane || alignment>0)) return false;
        }
      }
    }
    if (newLeg && driver.blocker.unit==handle.unit) SelectPassingPlace(r,handle,driver,traffic,true);
  }
  const auto& place=*r.passing;
  const auto& direction=place.trafficDirection;
  const auto passed=[&](Point3 corner) {
    return (corner.x-place.destination.x)*direction.x+(corner.z-place.destination.z)*direction.z>place.rearClearance;
  };
  if (std::all_of(traffic.base.begin(),traffic.base.end(),passed)) {
    if (r.trace) echo("Movement route %s rear cleared passing plane tick %llu",r.source.name.c_str(),
        static_cast<unsigned long long>(world.TickNumber()));
    return false;
  }
  if (IsChassis(r.motion)) {
    const bool parking=!manual && r.vehicle->OnRetreatTurn();
    const auto status=parking ?
        r.vehicle->ParkOutside(traffic,PassingCourse(owner->second.source,owner->second.Next(),traffic)) : r.vehicle->Update();
    if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("yielding chassis lost its drive");
    if (r.trace && (world.TickNumber()%20==0 || (r.passingLeg!=2 && status!=VehicleFollowStatus::Driving)))
      echo("Movement route %s yielding tick %llu leg %d parking %d status %d x %.3f z %.3f",r.source.name.c_str(),
          static_cast<unsigned long long>(world.TickNumber()),int(r.passingLeg),int(parking),int(status),
          state.pose.position.x,state.pose.position.z);
    if (status==VehicleFollowStatus::Stalled && r.trace) {
      const auto p=state.pose.position;
      const auto hit=r.vehicle->Obstruction();
      echo("Movement route %s could not reach shoulder from %.2f %.2f toward %.2f %.2f blocker %llu surface %u",
          r.source.name.c_str(),p.x,p.z,place.destination.x,place.destination.z,
          static_cast<unsigned long long>(hit.unit),hit.surface);
    }
    if (status==VehicleFollowStatus::Arrived) {
      if (r.passingLeg!=2) {
        r.passingLeg=2;
        if (!manual) TryResumeAfterPassing(owner->second,r.blocker,r,handle);
      }
      if (manual) return false;
      // If parking did not free the driver and no further berth fitted,
      // neither participant can wake the other by holding still. Release
      // the agreement and let the parked vehicle resume its own order.
      const auto& driver=owner->second;
      if (driver.blocked && driver.blocker.unit && (driver.blocker.unit!=handle.unit ||
          (r.motion==MotionKind::Wheeled && driver.bumper.unit==handle.unit))) return false;
    }
    return status!=VehicleFollowStatus::Stalled;
  }
  if (r.passingLeg==2) return !manual;
  const auto target=r.passingLeg ? place.destination : place.via;
  const auto p=state.pose.position;
  const double x=target.x-p.x,z=target.z-p.z,dist=std::hypot(x,z);
  CharacterSupport support;
  if (dist<=.12 && std::abs(target.y-p.y)<.35 && world.ReadCharacterSupport(handle,support) && support.grounded) {
    if (!world.MoveCharacter(handle,{})) throw std::runtime_error("yielding pedestrian could not stop");
    ++r.passingLeg;
    if (r.passingLeg==2 && !manual) TryResumeAfterPassing(owner->second,r.blocker,r,handle);
    r.bestDistance=std::numeric_limits<double>::infinity(); r.progressTick=world.TickNumber();
  } else {
    if (dist+.05<r.bestDistance) { r.bestDistance=dist; r.progressTick=world.TickNumber(); }
    if (world.TickNumber()-r.progressTick>=80) return false;
    const double gain=dist>.001 ? (std::min)(r.speed/dist,2.) : 0;
    if (!world.MoveCharacter(handle,{gain*x,0,gain*z})) throw std::runtime_error("pedestrian passing command refused");
  }
  return true;
}

void LegacyPeopleMovement::Retry(Route& route,BodyHandle handle) {
  auto& world=session_.World();
  bool replanNextTick=false;
  BodyHandle waitingDriver;
  if (route.vehicle && route.vehicle->Next()<route.path.size()) {
    BodyState state;
    BodyDefinition body;
    double gap=0; UnitId blocker=0; SurfaceId surface=0;
    if (world.Read(handle,state) && world.ReadDefinition(handle,body) && world.ChassisHullClearance(handle,8,
        body.motion==MotionKind::Drum ? body.drum.slopeRadians : body.chassis.slopeRadians,gap,&blocker,&surface)) {
      const auto p=state.pose.position,t=route.path[route.vehicle->Next()].center;
      const bool wheeled=body.motion==MotionKind::Wheeled;
      if (wheeled || route.walkingChassis) {
        // Count stalls against the original marker, never an intermediate
        // detour point. A walker can sidestep, so require progress by a
        // full footprint diagonal before granting another approach.
        const auto goal=route.source.nodes.at(route.Next());
        const double remaining=std::hypot(goal.x-p.x,goal.z-p.z);
        const double span=wheeled ? body.chassis.SteeringWheelbase() : FootprintDiagonal(body);
        if (remaining+span<route.bestDistance) {
          if (wheeled || std::isfinite(route.bestDistance))
            route.detourAttempts=(std::min)(route.detourAttempts,1u);
          route.bestDistance=remaining;
        }
      }
      route.bumper=route.vehicle->Obstruction();
      if (!route.bumper.unit && !route.bumper.surface) route.bumper={blocker,0,false};
      // A unit can pin the side of a turning walker while its forward hull
      // cast is clear. Retain the actual neighbour for wait/resume handling.
      if (!route.bumper.unit && body.chassis.articulatedPads) {
        BodyContacts contacts;
        if (world.ReadContacts(handle,contacts,false) && !contacts.units.empty()) {
          route.bumper={contacts.units.front(),0,false};
          if (route.trace) {
            const auto other=routes_.find(route.bumper.unit);
            if (other!=routes_.end())
              echo("Movement route %s touching unit %llu on %s at node %d",route.source.name.c_str(),
                  static_cast<unsigned long long>(other->first),other->second.source.name.c_str(),other->second.Next());
          }
        }
      }
      // A kerb encountered during the detour does not remove the parked
      // vehicle from the road. Keep its live footprint until the marker.
      if (route.bumper.unit) route.blocker=world.Find(route.bumper.unit);
      if (route.walkingChassis && route.bumper.unit && !route.detourAttempts)
        waitingDriver=route.blocker;
      // A clear road with unsuitable ground cannot improve by waiting for
      // traffic. Brake now and plan from the live pose on the next tick.
      const bool staticStop=IsChassis(body.motion) && !body.chassis.articulatedPads &&
          !route.bumper.unit && !route.blocker.unit && route.blockedBy.empty();
      replanNextTick=!route.detourAttempts && (staticStop || (body.chassis.articulatedPads && route.bumper.surface));
      echo("Movement route %s stalled at %.2f %.2f %.2f aiming %.2f %.2f %.2f forward_gap %.2f blocker %llu surface %u tick %llu",
          route.source.name.c_str(),p.x,p.y,p.z,t.x,t.y,t.z,gap,static_cast<unsigned long long>(blocker),surface,
          static_cast<unsigned long long>(world.TickNumber()));
      if (route.trace && IsChassis(body.motion)) {
        double back=0;
        UnitId behind=0;
        SurfaceId rearSurface=0;
        if (world.ChassisHullClearance(handle,-8,body.chassis.slopeRadians,back,&behind,&rearSurface))
          echo("Movement route trace %s rear_gap %.2f blocker %llu surface %u",route.source.name.c_str(),
              back,static_cast<unsigned long long>(behind),rearSurface);
        std::vector<WheelState> wheels;
        if (world.ReadWheels(handle,wheels)) {
          std::ostringstream contact;
          const auto q=state.pose.rotation;
          const auto& goal=route.path[route.vehicle->Next()];
          const auto center=goal.CenterAt(q);
          const auto targetHeight=goal.ArrivalHeight(level_->terrain,center);
          for (const auto& wheel:wheels) if (wheel.bearing) {
            const auto arm=RotateVector({-q.x,-q.y,-q.z,q.w},wheel.forceArm);
            contact<<" ["<<wheel.surface<<' '<<world.IsTerrainSurface(wheel.surface)<<' '
                   <<arm.x<<' '<<arm.z<<' '<<wheel.contactNormal.y<<']';
          }
          const auto axis=RotateVector(q,{0,0,1});
          const double heading=std::atan2(axis.x,axis.z),targetHeading=std::atan2(center.x-p.x,center.z-p.z);
          BodyContacts collision;
          if (world.ReadContacts(handle,collision)) {
            std::ostringstream surfaces;
            for (auto id:collision.surfaces) surfaces<<' '<<id;
            echo("Movement route trace %s turn_error_deg %.2f yaw_rate %.3f hull_surfaces%s",
                route.source.name.c_str(),std::remainder(targetHeading-heading,6.283185307179586)*57.295779513,
                state.angularVelocity.y,surfaces.str().c_str());
          }
          const auto up=body.chassis.uprightOnFeet ? RotateVector(q,{0,1,0}) : Point3{0,1,0};
          echo("Movement route trace %s body_up_y %.3f goal_dxz %.3f goal_dy %.3f radius %.2f surface %u terrain %d height_ok %d minimum_up %.3f loaded supports [surface terrain local_x local_z normal_y]%s",
              route.source.name.c_str(),1-2*(q.x*q.x+q.z*q.z),std::hypot(center.x-p.x,center.z-p.z),
              center.y-p.y,goal.radius,goal.requiredSurface,int(goal.terrainOnly),
              int(targetHeight && goal.FitsArrivalHeight(level_->terrain,p,*targetHeight,up)),
              std::cos(body.chassis.slopeRadians),contact.str().c_str());
        }
      }
    }
  }
  route.RestartLeg();
  if (route.motion==MotionKind::Character) world.MoveCharacter(handle,{});
  route.retryTick=world.TickNumber()+(replanNextTick ? 1 : 40);
  // A fresh detour can still leave the same two vehicles nose to nose.
  // Only act on a previous stall if the stopped driver still sees this walker.
  if (waitingDriver.unit) {
    const auto it=routes_.find(waitingDriver.unit);
    if (it!=routes_.end()) {
      auto& driver=it->second;
      const auto waiting=[&] {
        if (driver.blocked) return true;
        return driver.vehicle && driver.vehicle->Obstruction().unit==handle.unit &&
            StoppedForTraffic(world,waitingDriver);
      };
      if (IsChassis(driver.motion) && !driver.walkingChassis && !driver.finished && !driver.passing &&
          driver.blocker.unit==handle.unit && driver.blocker.generation==handle.generation && waiting() &&
          OfferPassingPlace(route,handle,driver,waitingDriver)) return;
    }
  }
  if (++route.detourAttempts>3) {
    WaitForPassage(route,handle);
    echo("Movement route %s blocked at node %d after three detours",route.source.name.c_str(),route.Next());
  }
}

namespace {
struct UnmappedDeparture final:GroundNavigationError {
  explicit UnmappedDeparture(const char* message):GroundNavigationError(GroundReason::NoPolygon,message) {}
};
}

void LegacyPeopleMovement::Prepare(Route& r,const LegacyBodyBinding& binding,BodyHandle handle,const GroundNavMesh* ready) {
  // Share the work allowance between the through point and the turn.
  // If either yields, rebuild the waypoints and recheck traffic next tick.
  MarkerFit fit;
  if (r.detourSearch) {
    fit.search=*r.detourSearch;
    r.detourSearch.reset();
  }
  const auto blocker=r.blocker;
  const bool patrol=r.motion==MotionKind::Wheeled && r.Patrol() && r.detourAttempts;
  const bool traffic=patrol && blocker.unit && r.bumper.unit==blocker.unit &&
      session_.World().Find(blocker.unit).generation==blocker.generation;
  if (traffic || (patrol && r.detourAttempts==1 && !blocker.unit)) {
    // A corridor can approach the marker from a better heading than
    // the direct road. Try it before fitting a separate arrival turn.
    // With live traffic, keep the original marker on every retry.
    if (r.trace) echo("Movement route %s trying corridor to marker %d blocker %llu",r.source.name.c_str(),r.Next(),
        static_cast<unsigned long long>(blocker.unit));
    try {
      BuildRoute(r,binding,handle,ready,traffic ? Entry::Marker : Entry::MarkerRegion,fit);
      return;
    } catch (const UnmappedDeparture&) {
      // Refitting the destination cannot move the start or the retreat
      // behind the bumper. Recheck live traffic on the next retry.
      throw;
    } catch (const GroundNavigationError& error) {
      const auto reason=error.Reason();
      if (reason!=GroundReason::NoSupport && reason!=GroundReason::NoPolygon && reason!=GroundReason::AmbiguousLayer &&
          reason!=GroundReason::Occupied && reason!=GroundReason::UnknownCoverage && reason!=GroundReason::None) throw;
      // Discard the partial path and keep any newly identified blocker.
      // Fit the entry from the same physical pose, without spending a retry.
      if (r.trace) echo("Movement route %s fitting entry after corridor failed (%s)",
          r.source.name.c_str(),GroundReasonName(reason));
      r.path.clear(); r.nodes.clear(); r.repeat.reset();
      BuildRoute(r,binding,handle,ready,Entry::FitTurn,fit,&error);
      return;
    }
  }
  BuildRoute(r,binding,handle,ready,Entry::FitTurn,fit);
}

void LegacyPeopleMovement::BuildWaypoints(Route& r,const LegacyBodyBinding& binding,const BodyDefinition& body,const BodyState& state) {
  auto& world=session_.World();
  const auto com=binding.modelCOM;
  const double rideHeight=com.y-binding.soleY;
  r.path.push_back({state.pose.position,1,.8});
  r.nodes.push_back(std::size_t(r.source.previous));
  std::map<std::size_t,std::size_t> visited;
  std::size_t from=r.source.previous,to=r.source.next;
  while (!visited.count(to)) {
    const auto marker=r.source.nodes[to],prior=r.source.nodes[from];
    if (r.pointOrder) {
      const auto goal=PointGoal(world,body,binding,marker,r.arrivalRadius);
      if (!goal) throw GroundNavigationError(GroundReason::NoSupport,"no floor at the ordered height");
      r.path.push_back(*goal); r.nodes.push_back(to);
      break;
    }
    const double dx=marker.x-prior.x,dz=marker.z-prior.z,len=std::hypot(dx,dz);
    const double fx=len>.001 ? dx/len : 0,fz=len>.001 ? dz/len : 1;
    const double x=marker.x-com.z*fx-com.x*fz,z=marker.z-com.z*fz+com.x*fx;
    visited.emplace(to,r.path.size());
    if (IsFlight(body.motion)) {
      const Point3 center=binding.fixedGuideway ? Point3{marker.x,marker.y+binding.subjectToModelY,marker.z} :
          Point3{x,marker.y+binding.subjectToModelY+com.y,z};
      r.path.push_back({center,LegacyAirMarkerRadius,LegacyAirMarkerRadius});
    } else if (body.motion==MotionKind::Boat) {
      if (!level_->scene.waterHeight) throw GroundNavigationError(GroundReason::NoSupport,"no water on this level");
      const auto water=*level_->scene.waterHeight;
      r.path.push_back({{x,water+binding.subjectToModelY+com.y,z},.65,.8});
      r.path.back().marker=VehicleRouteMarker{marker,LegacyModelToPhysicsLocal(com)};
    } else {
      // Use the same object layer at spawn and on later visits to this marker.
      double land=0;
      if (!SampleTerrainHeight(level_->terrain,x,z,land)) {
        if (body.motion==MotionKind::Character && r.path.size()>1) break;
        throw GroundNavigationError(GroundReason::NoSupport,"route node has no support");
      }
      if (body.motion==MotionKind::Character) {
        VehiclePathPoint point{{x,land+rideHeight,z},.35,LegacyGroundPatrolVerticalTolerance,0,true};
        if (!binding.terrainOnly && !SelectWalkingPatrolFloor(world,body,r.path.back().center,land,marker.y,point)) {
          // Keep the supported part of a walking order. Recheck the next
          // marker from the last reached one, including after a slot load.
          if (r.trace) echo("Movement route %s has no walking support at node %u",r.source.name.c_str(),unsigned(to));
          if (r.path.size()>1) break;
          throw GroundNavigationError(GroundReason::NoSupport,"walking marker has no walkable floor");
        }
        r.path.push_back(point);
      } else {
        double floor=land;
        SurfaceId support=0;
        if (!binding.terrainOnly) {
          const bool onMarkerFloor=IsChassis(body.motion) &&
              SampleLegacyPatrolFloor(world,marker,{x,marker.y,z},body,rideHeight,floor,&support);
          if (!onMarkerFloor && !world.SampleDriveSurface(x,z,land-.1,(std::max)(land+.1,marker.y+2.),floor,&support))
            throw GroundNavigationError(GroundReason::NoSupport,"route node has no support");
        }
        const bool terrain=binding.terrainOnly || world.IsTerrainSurface(support);
        r.path.push_back({{x,floor+rideHeight,z},r.arrivalRadius,LegacyGroundPatrolVerticalTolerance,
            terrain ? 0 : support,terrain});
        r.path.back().marker=VehicleRouteMarker{marker,LegacyModelToPhysicsLocal(com)};
      }
    }
    r.nodes.push_back(to);
    from=to;
    if (++to==r.source.nodes.size()) {
      if (!r.source.repeatFrom) break;
      to=*r.source.repeatFrom;
    }
    if (visited.count(to)) r.repeat=visited.at(to);
  }
  if (r.repeat && *r.repeat==r.path.size()-1) r.repeat.reset();
  if (body.motion==MotionKind::Character && r.path.size()>1 && !r.path[1].marker)
    FitWalkingMarker(world,body,state.pose.position,r.path[1],
        r.Patrol() && !binding.terrainOnly ? WalkingMarkerPolicy::ObjectPatrol : WalkingMarkerPolicy::KeepLayer);
}

void LegacyPeopleMovement::BuildRoute(Route& r,const LegacyBodyBinding& binding,BodyHandle handle,
    const GroundNavMesh* ready,Entry entry,MarkerFit& fit,const GroundNavigationError* failedCorridor) {
  auto& world=session_.World();
  const RouteWorkTimer timer("prepare",r.source.name,world.TickNumber());
  const auto turn=std::exchange(r.turnaround,std::nullopt);
  BodyDefinition body;
  BodyState state;
  if (!world.ReadDefinition(handle,body) || !world.Read(handle,state))
    throw std::runtime_error("route owner lost its physical body");
  r.motion=body.motion;
  r.flight=body.flight;
  r.fittedHoverMarker.reset();
  r.walkingChassis=body.chassis.articulatedPads;
  if (binding.fixedGuideway) r.hover.SetPassageDirectory(archive_.Directory(),false,LevelNavigationFiles(level_->identity));
  if (r.actor) r.speed=r.actor->movementSpeed();
  r.recordedCourse.reset();
  if (r.motion==MotionKind::Plane) r.wingCourse=PlanPlaneCourse(r.source.nodes,r.source.repeatFrom,r.flight,r.speed);
  if (!r.wallSearch) BuildWaypoints(r,binding,body,state);
  else r.path.front().center=state.pose.position;
  const auto com=binding.modelCOM;
  const double rideHeight=com.y-binding.soleY;
  const auto deferFit=[&] {
    if (!world.Drive(handle,0,0)) throw std::runtime_error("detour search could not hold its vehicle");
    r.detourSearch=fit.search;
    r.path.clear(); r.nodes.clear(); r.repeat.reset();
    if (r.trace) echo("Movement route %s fitting detour tick %llu unit %llu",r.source.name.c_str(),
        static_cast<unsigned long long>(world.TickNumber()),static_cast<unsigned long long>(handle.unit));
  };
  std::optional<VehiclePathPoint> authoredThroughMarker;
  if (turn && !turn->Path().empty()) {
    // This prefix belongs to this visit only. Rebuild from the current
    // marker and keep all three steering targets outside the repeat range.
    const auto& arcs=turn->Path();
    r.path.insert(r.path.begin()+1,arcs.begin(),arcs.end());
    r.nodes.insert(r.nodes.begin()+1,arcs.size(),std::nullopt);
    if (r.repeat) *r.repeat+=arcs.size();
    if (r.trace) echo("Movement route %s turnaround to node %d tick %llu",r.source.name.c_str(),
        r.Next(),static_cast<unsigned long long>(world.TickNumber()));
  } else if (body.motion==MotionKind::Wheeled && !r.pointOrder && entry!=Entry::Marker && r.path.size()>2 && r.path[2].marker) {
    const auto after=r.path[2].marker->position;
    if (!r.detourAttempts) {
      // Starting or resuming a direct patrol needs no corridor. The driver
      // can already use the authored destination while checking the turn.
      r.markerSearch=WheeledMarkerSearch::Begin(level_->terrain,state.pose,r.path[1],after,false);
    } else {
      if (!fit.checked) {
        const RouteWorkTimer regionTimer("marker-fit",r.source.name,world.TickNumber());
        if (!fit.search.FitRegion(world,handle,body,state.pose,r.path[1],after,fit.remaining,fit.region))
          return deferFit();
        fit.checked=true;
      }
      if (const auto& region=fit.region) {
        authoredThroughMarker=r.path[1];
        r.path[1]=*region;
        if (r.trace) echo("Movement route %s fitted marker region at %.3f %.3f radius %.3f",
            r.source.name.c_str(),region->center.x,region->center.z,region->radius);
      }
    }
  }
  std::optional<WalkerWallApproach> approach;
  if (!ready && body.chassis.articulatedPads && r.detourAttempts && r.detourAttempts<3 && r.path.size()>1) {
    const RouteWorkTimer wallTimer("wall-fit",r.source.name,world.TickNumber());
    if (!r.wallSearch) {
      r.wallSearch=WalkerWallSearch::Begin(world,handle,body,state,r.path[1]);
      if (r.wallSearch) {
        if (r.trace) echo("Movement route %s walker search node %d tick %llu",r.source.name.c_str(),
            r.Next(),static_cast<unsigned long long>(world.TickNumber()));
        if (!world.Drive(handle,0,0)) throw std::runtime_error("wall search could not hold walker");
        return;
      }
    } else {
      const auto began=std::chrono::steady_clock::now();
      constexpr unsigned samplesPerTick=8;
      approach=r.wallSearch->Advance(world,handle,body,r.path[1],samplesPerTick);
      if (r.trace) echo("Movement route %s walker approach node %d found %d time_ms %.2f",r.source.name.c_str(),
          r.Next(),int(bool(approach)),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count());
      if (!r.wallSearch->Finished()) return;
      r.wallSearch.reset();
    }
  }
  // Try one short walk before baking around the blocker's full footprint.
  // A finished bake or another stall goes through the corridor search.
  std::optional<Point3> sidestep;
  if (!ready && body.motion==MotionKind::Character && r.detourAttempts==1 && r.blocker.unit && r.path.size()>1)
    sidestep=FindWalkingBypass(world,handle,r.blocker,r.path[1]);
  if (sidestep || approach) {
    // Transit points belong to this visit. Only the original node can
    // trigger a mission event or start another lap.
    auto& goal=r.path[1];
    if (approach) goal.step=approach->arrival;
    const auto via=sidestep ? VehiclePathPoint{*sidestep,body.dimensions.x*.5,goal.verticalTolerance,
        goal.requiredSurface,goal.terrainOnly,VehiclePathUse::Transit} : approach->turnSite;
    r.path.insert(r.path.begin()+1,via);
    r.nodes.insert(r.nodes.begin()+1,std::nullopt);
    if (r.repeat && *r.repeat>=1) ++*r.repeat;
    ++r.detours;
    if (r.trace && approach)
      echo("Movement route %s turning at %.2f %.2f for node %d heading %.3f",r.source.name.c_str(),
          via.center.x,via.center.z,r.Next(),approach->arrival.heading);
    if (r.trace && sidestep)
      echo("Movement walking bypass %s tick %llu node %d via %.4f %.4f %.4f",r.source.name.c_str(),
          static_cast<unsigned long long>(world.TickNumber()),r.Next(),sidestep->x,sidestep->y,sidestep->z);
  } else if (body.motion==MotionKind::Drum || r.detourAttempts ||
      (r.pointOrder && (IsChassis(body.motion) || body.motion==MotionKind::Character))) {
    GroundBakeSettings bake;
    bake.cellSize=.25; bake.cellHeight=.1;
    if (body.motion==MotionKind::Character) bake=GroundGrid(body.dimensions.x<1 ? .125 : .25);
    // Keep the authored rolling course through terrain creases. A stopped
    // suspension vehicle needs a bypass only to its next mission node.
    const bool wholeCourse=body.motion==MotionKind::Drum;
    const std::size_t count=wholeCourse ? r.path.size() : 2;
    std::optional<WheeledArrival> arrival;
    if (body.motion==MotionKind::Wheeled && entry==Entry::FitTurn) {
      std::optional<Point3> after;
      const RouteWorkTimer arrivalTimer("arrival-fit",r.source.name,world.TickNumber());
      if (r.path.size()>2) after=r.path[2].marker->position;
      if (!fit.remaining || !fit.search.FitArrival(world,handle,body,state.pose.position,r.path[1],after,
          r.pointOrder ? r.path[1].terrainOnly : binding.terrainOnly,fit.remaining,arrival)) return deferFit();
      // The traffic query just tested these same endpoints in this tick.
      if (failedCorridor && !arrival && (!authoredThroughMarker || fit.search.ParkingExhausted())) throw *failedCorridor;
      if (arrival) {
        r.path[1]=arrival->entry;
        if (r.trace) echo("Movement route %s entering fitted arrival to node %d at %.2f %.2f",
            r.source.name.c_str(),r.Next(),r.path[1].center.x,r.path[1].center.z);
      }
    }
    double margin=bake.tileSize;
    bool coarseChassis=false;
    GroundObstacle blockerBounds;
    const auto bounds=GroundVehicleBounds(body);
    const bool avoidUnit=r.blocker.unit && world.ReadObstacle(r.blocker,blockerBounds);
    bool avoidSurface=false;
    if (!avoidUnit && body.motion==MotionKind::Wheeled && bounds && r.bumper.surface &&
        world.ReadSurfaceObstacle(r.bumper.surface,blockerBounds)) {
      // A post can obstruct a bumper even when the navmesh admits the
      // centreline. Keep extended decks and building complexes in the mesh.
      const auto box=blockerBounds.Envelope();
      const double length=bounds->maximum.z-bounds->minimum.z;
      avoidSurface=box.maximum.x-box.minimum.x<=length && box.maximum.z-box.minimum.z<=length;
    }
    if (avoidUnit) r.blockedBy[r.blocker.unit]=blockerBounds;
    // A second collision on the same leg doesn't free the first vehicle's
    // lane. Resolve every observed participant at its current physical pose.
    for (auto it=r.blockedBy.begin();it!=r.blockedBy.end();) {
      if (world.ReadObstacle(world.Find(it->first),it->second)) ++it;
      else it=r.blockedBy.erase(it);
    }
    const bool avoid=!r.blockedBy.empty() || avoidSurface;
    if (!wholeCourse || avoid) {
      double reach=body.dimensions.x;
      if (bounds) {
        reach=std::hypot((std::max)(-bounds->minimum.x,bounds->maximum.x),
            (std::max)(-bounds->minimum.z,bounds->maximum.z));
      }
      margin=(std::max)(8.,2*reach)*(r.pointOrder ? 1+r.detourAttempts : r.detourAttempts);
      if (!wholeCourse && bounds) {
        bake.cellSize=reach>=4 ? .5 : .25;
        bake.tileSize=32;
        const auto& goal=r.path[1].center;
        const double leg=std::hypot(goal.x-state.pose.position.x,goal.z-state.pose.position.z);
        // Carving the encountered vehicle can close the direct street. Keep
        // neighbouring streets in the native-resolution search for a bypass.
        if (r.pointOrder && avoid && leg>4*bake.tileSize)
          margin=(std::max)(margin,4*bake.tileSize);
        // A long road may run around a ridge far outside the straight strip.
        // Search at the next coarser scale once the local bypass has failed.
        const auto side=static_cast<unsigned>(1024*bake.cellSize/bake.tileSize);
        bool exceedsFineGrid=false;
        if (r.pointOrder && r.pointFailure==PointMotion::SearchLimit && !avoid) {
          // A blocked street can require a detour several tiles wide even
          // when the two endpoints are close in a straight line.
          margin=(std::max)(margin,double(1u<<(std::min)(3u,r.detourAttempts))*bake.tileSize);
          const auto fine=RouteTiles(*level_,r.path,count,bake.tileSize,margin);
          exceedsFineGrid=std::uint64_t(fine.width)*fine.height>side*side;
        }
        if (!(r.pointOrder && avoid) && r.detourAttempts>=2 && (leg>4*bake.tileSize || exceedsFineGrid) &&
            bounds->maximum.x-bounds->minimum.x>=6*bake.cellSize) {
          bake.cellSize*=2; bake.tileSize*=2;
          coarseChassis=true;
          margin=(std::max)(margin,leg*.25);
        }
        // The first retry can cover a wider native-resolution street network.
        // Terrain allocation and triangle visit limits still apply per bake.
        bake.maximumTiles=side*side;
        if (r.pointOrder && (avoid || (r.pointFailure==PointMotion::SearchLimit && r.detourAttempts==1)))
          bake.maximumTiles*=2;
        if (!coarseChassis && (r.detourAttempts || avoid))
          RefineChassisGrid(bake,*bounds);
      }
    }
    // A vehicle detouring around another unit can back up against a building.
    // Keep the unit in the navigation mesh, but pull away from the actual bumper contact.
    const bool againstWall=(body.chassis.articulatedPads || body.motion==MotionKind::Wheeled) &&
        r.bumper.surface && !world.IsTerrainSurface(r.bumper.surface);
    const auto obstruction=r.bumper.unit || r.bumper.surface ? r.bumper : VehicleObstruction{r.blocker.unit,0,false};
    const auto retreat=(avoid || againstWall) ?
        FindVehicleRetreat(world,handle,body,state,obstruction,!r.pointOrder && binding.terrainOnly) : std::nullopt;
    auto area=RouteTiles(*level_,r.path,count,bake.tileSize,wholeCourse ? bake.tileSize : margin);
    // After a deferred bake the patrol tests the marker again. Include
    // both the marker region and the fitted entry so the two searches
    // cannot keep invalidating each other's coverage.
    if (failedCorridor && arrival)
      area=RouteTiles(*level_,{r.path.front(),arrival->arrival,arrival->entry},3,bake.tileSize,margin);
    bake.triangulateDenseContours=!avoid;
    // Like a point order, a single patrol leg need not bake the entire
    // rectangle on a long diagonal. Keep all drum markers in one mesh.
    const bool patrolLeg=r.Patrol() && !avoid && !wholeCourse;
    if ((r.pointOrder || patrolLeg) && std::uint64_t(area.width)*area.height>bake.maximumTiles) {
      const bool walk=body.motion==MotionKind::Character;
      const auto guided=walk && !avoid && r.detourAttempts && r.pointFailure==PointMotion::SearchLimit ?
          SelectTerrainCorridor(*level_,body,r.path.front().center,r.path[1].center,bake,r.detourAttempts>=2) : std::nullopt;
      if (guided) area=*guided;
      else {
        const unsigned padding=1u<<(std::min)(3u,r.detourAttempts);
        area=RouteTiles(*level_,r.path,count,bake.tileSize,(padding+1)*bake.tileSize);
        SelectLegCorridor(*level_,r.path.front().center,r.path[1].center,area,padding,bake,
            IsChassis(body.motion) || walk,coarseChassis);
      }
    }
    // Bind a prepared crossing only on the last static retry. Leave the
    // live endpoints, layer checks, collision tests and tile queue intact.
    std::optional<std::pair<GroundTileRect,GroundBakeSettings>> walkingFallback;
    if (walks_.Active() && patrolLeg && body.motion==MotionKind::Character && !r.pointOrder &&
        r.detourAttempts==3 && !r.passing && !r.blocker.unit && r.Routine()==UnitRoutine::Patrol) {
      const PatrolWalks::Leg leg{r.source.nodes.at(r.Previous()),r.source.nodes.at(r.Next()),
          binding.modelCOM,binding.soleY,r.arrivalRadius,binding.terrainOnly};
      auto trial=bake;
      const auto prepared=walks_.Select(world,handle,body,leg,r.path.front().center,r.path[1].center,trial);
      // A resumed regular bake (including an expanded rectangle) uses
      // 128 cells per tile. Never replace it with the failed 256/512 grid.
      if (prepared && (!ready || ready->Match(body,*prepared,trial,&world)!=GroundSectorMatch::Incompatible)) {
        walkingFallback.emplace(area,std::move(bake));
        bake=std::move(trial);
        area=*prepared;
        if (r.trace && !ready) echo("Movement walking coverage %s tick %llu from %d to %d tiles %u",
            r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),r.Previous(),r.Next(),
            unsigned(bake.selectedTiles.size()));
      }
    }
    // A temporary obstruction belongs to the current leg, never to the
    // remaining laps of a rolling patrol. Point orders keep their sparse grid.
    const bool splitCourse=avoid && wholeCourse && !r.pointOrder;
    const auto courseArea=area;
    if (splitCourse) area=RouteTiles(*level_,r.path,2,bake.tileSize,margin);
    for (const auto& [id,footprint]:r.blockedBy) bake.obstacles.push_back(footprint);
    if (avoidSurface) bake.obstacles.push_back(blockerBounds);
    const auto queueBake=[&] {
      r.groundBake.emplace(level_,body,area,bake,&archive_,&world);
      if (r.trace) echo("Movement route %s queued node %d tick %llu tiles %u",r.source.name.c_str(),r.Next(),
          static_cast<unsigned long long>(world.TickNumber()),bake.selectedTiles.empty() ?
          area.width*area.height : unsigned(bake.selectedTiles.size()));
      if (body.motion==MotionKind::Character) world.MoveCharacter(handle,{});
      else world.Drive(handle,0,0);
      r.path.clear(); r.nodes.clear(); r.repeat.reset();
    };
    // Test full coverage first, including when resuming a wider bake from
    // a save. Only trim the first sparse search without moving obstacles.
    const auto coverage=[&] { return ready ? ready->Match(body,area,bake,&world) : GroundSectorMatch::Incompatible; };
    const auto ordinaryWalk=[&] {
      walks_.RejectCoverage();
      if (r.trace) echo("Movement walking coverage %s rejected, restoring ordinary sector",r.source.name.c_str());
      area=walkingFallback->first;
      bake=std::move(walkingFallback->second);
      queueBake();
    };
    auto match=coverage();
    std::vector<GroundTileIndex> widerTiles;
    if (match==GroundSectorMatch::Incompatible && patrolLeg && IsChassis(body.motion) &&
        !body.chassis.articulatedPads && r.detourAttempts==1 && !failedCorridor && !retreat && !bake.selectedTiles.empty()) {
      auto span=GroundTileSpan(bake.selectedTiles,TileAt(*level_,r.path.front().center,bake.tileSize),
          TileAt(*level_,r.path[1].center,bake.tileSize));
      if (!span.empty() && span.size()<bake.selectedTiles.size()) {
        widerTiles=std::exchange(bake.selectedTiles,std::move(span));
        match=coverage();
      }
    }
    if (match==GroundSectorMatch::Incompatible) {
      queueBake();
      return;
    }
    // A missing endpoint or an incomplete path in the span says nothing
    // about the side streets. Restore the original band on the same attempt.
    const auto widen=[&] {
      bake.selectedTiles=std::move(widerTiles);
      queueBake();
    };
    // Moving traffic can invalidate a whole series of otherwise identical
    // requests. Charge that failure to the driver's bounded recovery policy.
    const auto staleCorridor=[&] {
      if (avoid) throw GroundNavigationError(GroundReason::Occupied,"traffic changed during route search");
      if (walkingFallback) ordinaryWalk();
      else queueBake();
    };
    const GroundNavMesh* course=ready;
    if (splitCourse) {
      auto grid=bake;
      grid.obstacles.clear();
      course=&RouteMesh(body,courseArea,grid);
    }
    const auto& mesh=*course;
    const auto goals=std::move(r.path);
    const auto nodes=std::move(r.nodes);
    // The repeat index addresses the authored goals. Publish an index into
    // the detour only once its corresponding marker has been appended.
    const auto repeat=std::exchange(r.repeat,std::nullopt);
    r.path={goals.front()}; r.nodes={nodes.front()};
    if (retreat) { r.path.push_back(*retreat); r.nodes.push_back({}); }
    std::optional<GroundArrivalArea> arrivalArea;
    bool projectedGoal=false;
    const auto resolve=[&](const GroundNavMesh& sector,std::size_t i) {
      const auto& point=!i && retreat ? *retreat : goals[i];
      SpawnRequest request;
      request.body=body;
      request.pose.position=point.center;
      // Allow the change in foot height across the walking footprint on a
      // grade. A broad band can select a second storey in the same mesh.
      const double band=body.motion==MotionKind::Character
          ? body.dimensions.x*std::tan(body.character.slopeRadians)+.1 : 3.5;
      request.supportMinimumY=point.center.y-rideHeight-band;
      request.supportMaximumY=point.center.y-rideHeight+band;
      request.requiredSurface=point.requiredSurface;
      if ((point.terrainOnly || (!i && !r.pointOrder && binding.terrainOnly)) && !world.SelectGroundLayer(request,true))
        throw GroundNavigationError(GroundReason::NoSupport,"route endpoint outside terrain");
      const bool walkingStart=i==0 && !retreat && body.motion==MotionKind::Character;
      if (!i && !walkingStart && !request.terrainOnly && !SelectVehicleDeparture(world,request))
        throw GroundNavigationError(GroundReason::NoSupport,"no road below vehicle departure");
      if (body.motion==MotionKind::Character) request.maximumSlopeRadians=body.character.slopeRadians;
      auto endpoint=walkingStart ? ResolveWalkingDeparture(sector,world,handle,2.) :
          ResolveGroundEndpoint(sector,world,request,2,body.motion==MotionKind::Character
          ? GroundEndpointUse::Placement : GroundEndpointUse::SurfaceTransit);
      // A point order owns a disc. A wall at its centre can still leave
      // enough space on the requested floor to approach and stop.
      if (i==1 && r.pointOrder && !r.follow && !arrival) {
        const bool walking=body.motion==MotionKind::Character;
        // A fitted walking stance can differ from the centre of the order.
        if (walking) request.pose.position=point.CenterAt(state.pose.rotation);
        const double floor=point.center.y-rideHeight;
        request.supportMinimumY=(std::max)(request.supportMinimumY,floor-point.verticalTolerance);
        request.supportMaximumY=(std::min)(request.supportMaximumY,floor+point.verticalTolerance);
        if ((endpoint.reason==GroundReason::NoPolygon && (walking || point.radius>2.)) ||
            (walking && endpoint.reason==GroundReason::Occupied)) {
          const auto stance=ResolveGroundEndpoint(sector,world,request,point.radius,GroundEndpointUse::ArrivalArea);
          // Preserve a live obstruction if no other stance was found.
          if (!walking || stance.reason==GroundReason::None) endpoint=stance;
          projectedGoal=endpoint.reason==GroundReason::None;
        }
        if (endpoint.reason==GroundReason::None)
          arrivalArea.emplace(GroundArrivalArea{world,std::move(request),point.radius});
      }
      if (endpoint.reason!=GroundReason::None) {
        if (endpoint.blockingUnit) r.blocker=world.Find(endpoint.blockingUnit);
        const auto message=std::string(i ? "destination " : "current position ")+std::to_string(nodes[i].value())+
            " at "+std::to_string(point.center.x)+","+std::to_string(point.center.y)+","+std::to_string(point.center.z)+
            " surface "+std::to_string(request.requiredSurface);
        if (entry!=Entry::FitTurn && !i && endpoint.reason==GroundReason::NoPolygon)
          throw UnmappedDeparture(message.c_str());
        throw GroundNavigationError(endpoint.reason,message.c_str());
      }
      return endpoint;
    };
    const auto limits=r.pointOrder && (avoid || r.pointFailure==PointMotion::SearchLimit) ?
        ResidentQueryLimits(mesh) : GroundQueryLimits{};
    std::vector<GroundEndpoint> endpoints;
    std::vector<VehiclePathPoint> parking;
    try {
      for (std::size_t i=0;i<count;++i) endpoints.push_back(resolve(mesh,i));
    } catch (const GroundNavigationError& error) {
      if (walkingFallback && (error.Reason()==GroundReason::NoPolygon ||
          error.Reason()==GroundReason::AmbiguousLayer || error.Reason()==GroundReason::EndpointCapacity ||
          error.Reason()==GroundReason::UnknownCoverage)) {
        ordinaryWalk();
        return;
      }
      if (!widerTiles.empty()) {
        widen();
        return;
      }
      if (error.Reason()==GroundReason::NoPolygon && r.pointOrder && !r.follow && !r.detourAttempts &&
          !avoid && !arrival && !retreat && GroundVehicleFollower::CanApproachOffMesh(world,handle,goals[1])) {
        parking.push_back(goals[1]);
        parking.back().use=VehiclePathUse::PlannedDestination;
      } else if (error.Reason()==GroundReason::NoPolygon && endpoints.size()==1 && !avoid && !arrival && body.motion==MotionKind::Wheeled) {
        const RouteWorkTimer parkingTimer("parking-fit",r.source.name,world.TickNumber());
        const auto goal=goals[1].center;
        const auto next=goals.size()>2 ? goals[2].center : goal;
        const auto prior=goals.size()>2 ? goal : state.pose.position;
        const auto heading=std::atan2(next.x-prior.x,next.z-prior.z);
        const bool terrain=r.pointOrder ? goals[1].terrainOnly : binding.terrainOnly;
        // The through marker and its exit define a fixed parking fan for
        // this attempt. FitTurn may yield several times after it fails.
        // Resolve the live corridor every time, without replaying the fan.
        if (entry==Entry::MarkerRegion && r.Routine()==UnitRoutine::Patrol &&
            goals.size()>2 && match==GroundSectorMatch::Current) {
          if (!fit.search.FitParking(mesh,endpoints.front(),limits,world,handle,body,goals[1],
              heading,rideHeight,terrain,fit.remaining,parking)) return deferFit();
        } else {
          parking=FindWheeledParkingLane(mesh,endpoints.front(),limits,world,handle,body,goals[1],
              heading,rideHeight,terrain);
        }
      }
      if (parking.empty()) {
        if (match!=GroundSectorMatch::ObstaclesMoved ||
            (error.Reason()!=GroundReason::NoPolygon && error.Reason()!=GroundReason::AmbiguousLayer)) throw;
        staleCorridor();
        return;
      }
    }
    for (std::size_t i=1;i<count+(wholeCourse && repeat ? 1 : 0);++i) {
      const bool wrap=i==goals.size();
      const auto target=wrap ? *repeat : i;
      if (i==1 && !parking.empty()) {
        r.path.insert(r.path.end(),parking.begin(),parking.end());
        r.nodes.insert(r.nodes.end(),parking.size(),std::nullopt);
        if (repeat && i==*repeat) {
          // A later lap starts from its own last marker. The approach from
          // today's departure belongs only to this traversal.
          r.repeat=r.path.size();
          r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
        } else r.nodes.back()=nodes[i];
        if (r.trace && parking.size()==1) echo("Movement route %s straight approach to node %d",r.source.name.c_str(),r.Next());
        if (r.trace && parking.size()>1) echo("Movement route %s backing into node %d from %.2f %.2f",r.source.name.c_str(),r.Next(),
            parking[parking.size()-2].center.x,parking[parking.size()-2].center.z);
        continue;
      }
      auto search=i==1 && splitCourse ? BeginGroundPath(*ready,resolve(*ready,0),resolve(*ready,target)) :
          BeginGroundPath(mesh,endpoints[i-1],endpoints[target],limits);
      const GroundPathResult* path;
      do { path=&AdvanceGroundPath(search,256,i==1 && arrivalArea ? &*arrivalArea : nullptr); }
      while (path->status==GroundPathStatus::Pending);
      if (walkingFallback && (path->status!=GroundPathStatus::Full || path->corners.empty())) {
        ordinaryWalk();
        return;
      }
      if (!widerTiles.empty() && path->status!=GroundPathStatus::Full) {
        widen();
        return;
      }
      if (match==GroundSectorMatch::ObstaclesMoved && (!splitCourse || i==1) &&
          (path->status==GroundPathStatus::Partial ||
          (path->status==GroundPathStatus::Full && !ready->PathClearOfMovedSurfaces(*path,world,bake.obstacles)))) {
        staleCorridor();
        return;
      }
      if (r.trace && path->status==GroundPathStatus::Partial && !path->corners.empty()) {
        const auto& start=endpoints[i-1];
        const auto& goal=endpoints[target];
        const auto end=path->corners.back();
        echo("Movement route trace %s partial from %.2f %.2f %.2f surface %u to %.2f %.2f %.2f surface %u; reached %.2f %.2f %.2f after %u expansions",
            r.source.name.c_str(),start.point.x,start.point.y,start.point.z,start.surface,goal.point.x,goal.point.y,goal.point.z,
            goal.surface,end.x,end.y,end.z,path->expansions);
      }
      // A traffic replan can lose streets used by the original route.
      // Try neighbouring tiles once before parking. A resumed, wider
      // mesh already contains the original rectangle, including after a load.
      const bool finalDetour=(patrolLeg && r.detourAttempts==3) ||
          (i==1 && arrivalArea && avoid && r.detourAttempts>=2);
      if (finalDetour && path->status==GroundPathStatus::Partial &&
          path->reason==GroundReason::UnknownCoverage && bake.selectedTiles.empty() &&
          mesh.Report().tiles==std::uint64_t(area.width)*area.height) {
        for (unsigned extra:{2u,1u}) {
          const auto wider=RouteTiles(*level_,goals,2,bake.tileSize,margin+extra*bake.tileSize);
          if (std::uint64_t(wider.width)*wider.height>bake.maximumTiles || mesh.Covers(body,wider,bake,&world)) continue;
          area=wider;
          if (patrolLeg && body.motion==MotionKind::Character && r.Routine()==UnitRoutine::Patrol)
            IncludePatrolStreets(*level_,r.source,area,bake);
          queueBake();
          return;
        }
      }
      if (i==1 && avoid && path->status==GroundPathStatus::Partial && path->reason==GroundReason::None)
        throw GroundNavigationError(GroundReason::Occupied,"obstruction disconnects the route");
      // A bounded search that touched an unloaded tile can still prove a
      // walkable leg. Require a tile of progress toward the actual order
      // before spending another search from the end of that leg.
      const auto distanceToGoal=[&](Point3 p) {
        return std::hypot(goals[target].center.x-p.x,goals[target].center.z-p.z);
      };
      // Two floors can be disconnected for ordinary steps but linked in
      // the downhill direction. Commit only to the next verified landing.
      // WalkingPrefix will search again there with the original goal.
      std::optional<WalkingDescent> descent;
      if (i==1 && r.pointOrder && !avoid && !retreat && match==GroundSectorMatch::Current)
        descent=PlanWalkingDescent(world,handle,body,state.pose.position,goals[target].center,
            r.speed,mesh,*path,endpoints[target]);
      const bool prefix=r.pointOrder && body.motion==MotionKind::Character && r.detourAttempts>=2 &&
          match==GroundSectorMatch::Current && path->status==GroundPathStatus::Partial &&
          path->reason==GroundReason::UnknownCoverage && path->corners.size()>=2 &&
          distanceToGoal(path->corners.back())+bake.tileSize+1.<distanceToGoal(state.pose.position);
      if ((!prefix && !descent && path->status!=GroundPathStatus::Full) || path->corners.empty())
        throw GroundNavigationError(path->reason,"incomplete route");
      if (i==1 && avoid) echo("Movement route %s planned past unit %llu surface %u to node %d with %u corners retreat_m %.2f",
          r.source.name.c_str(),static_cast<unsigned long long>(r.blocker.unit),r.bumper.surface,int(*nodes[target]),unsigned(path->corners.size()),
          retreat ? std::hypot(retreat->center.x-state.pose.position.x,retreat->center.z-state.pose.position.z) : 0.);
      const auto p0=path->corners.front();
      const bool approachStart=i==1 && !retreat && body.motion==MotionKind::Character &&
          std::hypot(p0.x-state.pose.position.x,p0.z-state.pose.position.z)>.35;
      // Keep a displaced approach as a steering point before the original order.
      const bool useApproach=i==1 && !descent && (projectedGoal || path->alternateArrival);
      if (useApproach && r.trace) echo("Movement route %s arrival area at %.2f %.2f %.2f radius %.2f alternate %d expansions %u",
          r.source.name.c_str(),path->goal.x,path->goal.y,path->goal.z,goals[i].radius,
          int(path->alternateArrival),path->expansions);
      const bool walkingApproach=useApproach && body.motion==MotionKind::Character;
      const auto transitEnd=descent && !descent->departure ? 0 :
          path->corners.size()-(prefix || (useApproach && !walkingApproach) ? 0 : 1);
      for (std::size_t j=approachStart ? 0 : 1;j<transitEnd;++j) {
        const auto p=path->corners[j];
        // The last corner may sit against a wall. Hand over to the actual
        // stop as soon as its remaining radial clearance permits.
        const double cornerRadius=useApproach && j+1==transitEnd ?
            (std::max)(.35,goals[i].radius-distanceToGoal(p)) : .35;
        r.path.push_back({{p.x,p.y+rideHeight,p.z},cornerRadius,.8,0,false,VehiclePathUse::Transit});
        r.nodes.push_back({});
      }
      if (descent) {
        if (descent->departure) {
          const auto a=*descent->departure;
          if (r.trace) echo("Movement walking order %s approach to %.3f %.3f %.3f tick %llu",
              r.source.name.c_str(),a.x,a.y,a.z,static_cast<unsigned long long>(world.TickNumber()));
          r.path.push_back({a,body.dimensions.x*.25,.1,descent->support,false,VehiclePathUse::Transit});
          r.nodes.push_back({});
        }
        const auto b=descent->landing;
        if (r.trace) echo("Movement walking order %s descent to %.3f %.3f %.3f tick %llu",
            r.source.name.c_str(),b.x,b.y,b.z,static_cast<unsigned long long>(world.TickNumber()));
        r.path.push_back({b,body.dimensions.x,.1,0,false,VehiclePathUse::Transit});
        r.nodes.push_back({});
      } else if (!wrap && !prefix) {
        if (repeat && i==*repeat) r.repeat=r.path.size();
        if (i==1 && arrival) {
          r.path.push_back(arrival->entry); r.nodes.push_back({});
          r.path.push_back(arrival->turnStart); r.nodes.push_back({});
          r.path.push_back(arrival->turnEnd); r.nodes.push_back({});
          r.path.push_back(arrival->arrival); r.nodes.push_back(nodes[i]);
        } else {
          r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
          auto& stop=r.path.back();
          stop.use=VehiclePathUse::PlannedDestination;
          if (walkingApproach) {
            if (!stop.marker) stop.marker=VehicleRouteMarker{stop.center,{}};
            stop.center.x=path->goal.x;
            stop.center.z=path->goal.z;
          }
        }
      }
    }
    for (std::size_t i=count;i<goals.size();++i) {
      if (repeat && i==*repeat) r.repeat=r.path.size();
      r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
    }
    BeginSteeringSearch(r,handle);
    if (r.detourAttempts && r.path.size()>goals.size()) ++r.detours;
  }
  if (authoredThroughMarker) {
    // The fitted approach steers. The original marker owns the script event,
    // including its orientation-dependent height on terrain and its support layer.
    const auto marker=std::find(r.nodes.begin()+1,r.nodes.end(),std::size_t(r.source.next));
    if (marker==r.nodes.end()) throw std::logic_error("wheeled approach lost its mission marker");
    r.KeepAuthoredMarker(std::size_t(marker-r.nodes.begin()),*authoredThroughMarker);
  }
  if (r.trace && r.detourAttempts) for (std::size_t i=0;i<r.path.size() && (i<2 || !r.nodes[i-1]);++i) {
    const auto p=r.path[i].center;
    echo("Movement route trace %s point %u at %.2f %.2f %.2f reverse %d",r.source.name.c_str(),unsigned(i),p.x,p.y,p.z,int(r.path[i].use==VehiclePathUse::Retreat));
  }
  if (body.motion!=MotionKind::Character && !IsFlight(body.motion) && body.motion!=MotionKind::Boat)
    r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{1,r.repeat});
  if (!r.detourAttempts || (body.motion!=MotionKind::Wheeled && !r.walkingChassis))
    r.bestDistance=std::numeric_limits<double>::infinity();
  r.progressTick=world.TickNumber();
  r.prepared=true;
}

void LegacyPeopleMovement::BeginThroughMarker(Route& r,BodyHandle handle,int incoming) {
  // Only direct authored legs need fitting here. A detour or a previously
  // fitted steering point already guides the vehicle to its original marker.
  if (!r.nodes[r.target] || r.path[r.target].use!=VehiclePathUse::Destination) return;
  const auto node=*r.nodes[r.target];
  auto& world=session_.World();
  BodyState state;
  if (!world.Read(handle,state)) throw std::runtime_error("lost wheeled route owner");
  if (incoming>=0) {
    const auto& points=r.source.nodes;
    auto turn=WheeledTurnaround::Begin(r.vehicle->Chassis(),state.pose,points.at(incoming),
        points.at(r.Previous()),points.at(node));
    if (turn) {
      r.RestartLeg();
      r.turnaround=std::move(turn);
      return;
    }
  }
  auto after=node+1;
  if (after==r.source.nodes.size()) {
    if (!r.source.repeatFrom) return;
    after=*r.source.repeatFrom;
  }
  if (incoming>=0 && !r.detourAttempts && !r.passing && !r.blocker.unit && r.Routine()==UnitRoutine::Patrol &&
      r.target>=4 && r.target+1<r.nodes.size() && r.nodes[r.target+1]) {
    PatrolWindow lane{};
    lane[3]=r.path[r.target];
    lane[4]=r.path[r.target+1];
    auto index=r.target;
    for (int i=2;i>=0;--i) {
      while (index && !r.nodes[index-1]) --index;
      if (!index) break;
      lane[i]=r.path[--index];
    }
    BodyDefinition body;
    if (IsClimbingBend(lane,r.vehicle->Chassis()) && world.ReadDefinition(handle,body)) {
      const auto key=PatrolTurnKey(archive_.Geometry(),body,r.speed,lane);
      const auto file=LevelNavigationFiles(level_->identity)(PatrolTurnFile(key));
      if (const auto plan=PatrolTurn::Load(file,key,body.chassis,lane[3].radius)) {
        r.patrolTurn.emplace().plan=*plan;
        if (r.trace) echo("Movement route %s prepared turn %llu to node %d tick %llu",r.source.name.c_str(),
            static_cast<unsigned long long>(key),int(node),static_cast<unsigned long long>(world.TickNumber()));
      }
    }
  }
  r.markerSearch=WheeledMarkerSearch::Begin(level_->terrain,state.pose,r.path[r.target],r.source.nodes[after],true);
}

void LegacyPeopleMovement::AdvanceThroughMarker(Route& r,BodyHandle handle) {
  auto& world=session_.World();
  BodyDefinition body;
  if (!world.ReadDefinition(handle,body)) throw std::runtime_error("lost wheeled route owner");
  const auto original=r.path[r.target];
  const RouteWorkTimer timer("through-fit",r.source.name,world.TickNumber());
  // One easy turn can take fewer casts than a single pose at a deck edge.
  // Count suspension queries so flat roads keep their immediate response.
  constexpr unsigned castBudget=1536;
  const auto region=r.markerSearch->Advance(world,handle,body,original,castBudget);
  if (!r.markerSearch->Finished()) return;
  r.markerSearch.reset();
  if (!region) return;
  // The driver kept moving during the search. Never pull it back into a
  // smaller steering disc after it has already entered the mission disc.
  BodyState state;
  if (!world.Read(handle,state)) throw std::runtime_error("lost wheeled route owner");
  const auto here=original.CenterAt(state.pose.rotation);
  if (std::hypot(state.pose.position.x-here.x,state.pose.position.z-here.z)<=original.radius) return;
  const auto node=*r.nodes[r.target];
  r.path[r.target]=*region;
  r.KeepAuthoredMarker(r.target,original);
  r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{r.target,r.repeat});
  if (r.trace) echo("Movement route %s fitted through marker %d radius %.3f",r.source.name.c_str(),int(node),region->radius);
}

void LegacyPeopleMovement::BeginSteeringSearch(Route& r,BodyHandle handle) {
  if (r.motion!=MotionKind::Wheeled || r.target>=r.path.size()) return;
  // A hull touching the wall has no clearance to start a turning arc.
  // Complete the straight retreat and fit the turn from its actual stopped pose.
  const auto use=r.path[r.target].use;
  if (use==VehiclePathUse::Retreat || use==VehiclePathUse::PullForward) return;
  auto& world=session_.World();
  BodyState state;
  BodyDefinition body;
  if (!world.Read(handle,state) || !world.ReadDefinition(handle,body)) throw std::runtime_error("steering search lost its vehicle");
  const auto marker=std::find_if(r.nodes.begin()+r.target,r.nodes.end(),[](const auto& n){return n.has_value();});
  const auto last=std::size_t(marker-r.nodes.begin());
  if (r.detourAttempts<2) {
    const WheeledCorridor leg{r.path,r.target,last};
    if (!r.markerSearch && leg.NeedsSteering(body,state)) r.steeringSearch.emplace(world,handle,state,last);
    return;
  }
  const auto via=WheeledApproachTarget(body.chassis,state.pose,r.path,r.target,last);
  if (via) r.steeringSearch.emplace(world,handle,state,*via);
}
bool LegacyPeopleMovement::AdvanceSteeringSearch(Route& r,const LegacyBodyBinding& binding,BodyHandle handle) {
  auto& world=session_.World();
  const RouteWorkTimer timer("steering",r.source.name,world.TickNumber());
  BodyDefinition body;
  if (!world.ReadDefinition(handle,body)) throw std::runtime_error("steering search lost its vehicle");
  const auto via=r.steeringSearch->Target();
  const auto began=std::chrono::steady_clock::now();
  const WheeledCorridor leg{r.path,r.target,via};
  const bool bypass=r.detourAttempts<2;
  auto arcs=r.steeringSearch->Advance(world,handle,body,r.path.at(via),
      r.pointOrder ? r.path.at(via).terrainOnly : binding.terrainOnly,3,bypass ? &leg : nullptr);
  if (r.trace) echo("Movement route %s steering search tick %llu time_ms %.3f",r.source.name.c_str(),
      static_cast<unsigned long long>(world.TickNumber()),
      std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count());
  if (!arcs) return false;
  r.steeringSearch.reset();
  if (r.trace) echo("Movement route %s fitted %u steering arcs to corner %u at %.2f %.2f",
      r.source.name.c_str(),unsigned(arcs->size()),unsigned(via),r.path[via].center.x,r.path[via].center.z);
  // A shortcut over a bend can be impossible even when the first
  // waypoint is reachable. Retry once through the existing tick queue.
  if (!bypass && arcs->empty() && via>r.target && !r.nodes[r.target] && r.path[r.target].use==VehiclePathUse::Transit) {
    BodyState state;
    if (!world.Read(handle,state)) throw std::runtime_error("steering retry lost its vehicle");
    r.steeringSearch.emplace(world,handle,state,r.target);
    return false;
  }
  if (!arcs->empty()) {
    if (r.nodes[r.target]) ++r.detours;
    r.path.erase(r.path.begin()+r.target,r.path.begin()+via);
    r.nodes.erase(r.nodes.begin()+r.target,r.nodes.begin()+via);
    r.path.insert(r.path.begin()+r.target,arcs->begin(),arcs->end());
    r.nodes.insert(r.nodes.begin()+r.target,arcs->size(),std::nullopt);
    if (r.repeat && *r.repeat>=via) *r.repeat=*r.repeat-via+r.target+arcs->size();
  }
  // The waiting interval belongs to planning, not to the new driver's progress deadline.
  r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{r.target,r.repeat});
  return true;
}

void LegacyPeopleMovement::QueueWheeledTurn(UnitId unit,const Route& r,std::map<UnitId,double>& limits) const {
  if (r.motion!=MotionKind::Wheeled || !r.Patrol() || r.finished || r.passing || r.blocked) return;
  // Reaching the marker resets the retry counter. The planner's stop
  // can be the marker itself or the fitted approach just before it.
  const bool justMerged=r.target && r.target<=r.nodes.size() && r.nodes[r.target-1] &&
      (r.path[r.target-1].use==VehiclePathUse::PlannedDestination ||
       (r.target>=2 && !r.nodes[r.target-2] && r.path[r.target-2].use==VehiclePathUse::PlannedDestination));
  const auto& road=r.source.nodes;
  const auto gate=std::size_t(r.Next());
  const auto exit=gate+1<road.size() ? gate+1 : r.source.repeatFrom.value_or(gate);
  const auto a=road.at(r.Previous()),b=road.at(gate),c=road.at(exit);
  // Distinct patrols can traverse the same physical corner with shifted
  // indices. A square or sharper turn needs reversing room even before
  // either car has encountered an obstacle.
  const bool sharp=r.vehicle && exit!=gate && (b.x-a.x)*(c.x-b.x)+(b.z-a.z)*(c.z-b.z)<=0;
  if (!sharp && !r.detourAttempts && !justMerged) return;
  const auto restrictSpeed=[&](UnitId id,std::optional<double> speed) {
    if (!speed) return;
    auto [it,added]=limits.emplace(id,*speed);
    if (!added) it->second=(std::min)(it->second,*speed);
  };
  for (const auto& [peer,other]:routes_) {
    if (peer==unit || other.motion!=MotionKind::Wheeled || !other.Patrol() || other.finished ||
        other.passing || other.blocked) continue;
    if (sharp) {
      const auto same=[](Point3 p,Point3 q) {
        return std::abs(p.y-q.y)<.1 && std::hypot(p.x-q.x,p.z-q.z)<.1;
      };
      const auto from=other.source.nodes.at(other.Previous()),to=other.source.nodes.at(other.Next());
      const bool leaving=same(from,b) && same(to,c);
      if (leaving || (same(from,a) && same(to,b)))
        restrictSpeed(unit,r.vehicle->MergeSpeedLimit(session_.World().Find(peer),a,b,c,leaving));
    }
    if (other.source.name!=r.source.name) continue;
    const bool sameLeg=other.Next()==r.Next() && other.Previous()==r.Previous();
    const bool leaving=other.Previous()==r.Next();
    if (r.detourAttempts && r.vehicle && (sameLeg || leaving))
      restrictSpeed(unit,r.vehicle->TurnbackSpeedLimit(session_.World().Find(peer),r.source.nodes.at(r.Next()),leaving));

    // A detouring leader can also cut back across a direct approach.
    // Keep that approach clear while the leader manoeuvres at the merge.
    const bool departing=r.Previous()==other.Next();
    if (!other.vehicle || (!departing && !(r.detourAttempts && sameLeg))) continue;
    const auto& points=other.source.nodes;
    const auto approach=std::size_t(other.Next());
    const auto after=approach+1<points.size() ? approach+1 : other.source.repeatFrom.value_or(approach);
    restrictSpeed(peer,other.vehicle->MergeSpeedLimit(session_.World().Find(unit),points.at(other.Previous()),
        points.at(approach),points.at(after),departing));
  }
}

bool LegacyPeopleMovement::WaitAtWalkerSpur(const Route& r) const {
  const auto direct=[](const Route& route) {
    return route.walkingChassis && route.Patrol() && route.vehicle && !route.finished &&
        !route.passing && !route.blocked && !route.detourAttempts;
  };
  if (!direct(r)) return false;
  const auto& course=r.source;
  const auto gate=std::size_t(r.Next());
  const auto exit=r.vehicle->WalkerSpurExit(course.nodes,r.Previous(),gate,course.repeatFrom);
  if (!exit) return false;
  for (const auto& [unit,other]:routes_) {
    if (&other==&r || !direct(other) || other.source.name!=course.name) continue;
    const auto next=std::size_t(other.Next());
    // On a loop the turn can cross the last marker. Exclude the lead-in
    // before the repeat point, even if its indices precede the exit.
    const bool inside=gate<*exit ? next>gate && next<=*exit :
        next>gate || (course.repeatFrom && next>=*course.repeatFrom && next<=*exit);
    if (!inside && (next!=gate || other.Previous()!=r.Previous())) continue;
    if (r.vehicle->WaitAtSpur(course.nodes[gate],*other.vehicle,inside)) return true;
  }
  return false;
}

void LegacyPeopleMovement::UpdateDepartures(std::uint64_t tick) {
  if (departures_.empty()) return;
  // A slot covers the complete activation group, including the driver
  // leaving immediately. Losing any member releases the remaining holds.
  // After dispatch, traffic always uses the live priority and brake rules.
  std::set<DispatchKey> present;
  bool waiting=false,valid=true;
  for (auto& [unit,r]:routes_) if (r.dispatch) {
    if (r.departure<=tick) r.departure=0;
    waiting|=r.departure!=0;
    if (!present.insert(*r.dispatch).second || r.Routine()!=UnitRoutine::Patrol ||
        r.finished || r.blocked || r.passing) valid=false;
  }
  if (present.empty()) return;
  bool pending=false;
  for (const auto& [slot,delay]:departures_) {
    if (present.count(slot)) continue;
    if (tick>=slot.second && tick-slot.second>=dispatchTolerance) valid=false;
    else pending=true;
  }
  if (valid && (waiting || pending)) return;
  if (!valid && waiting) echo("Movement dispatch incomplete at tick %llu, releasing holds",static_cast<unsigned long long>(tick));
  for (auto& [unit,r]:routes_) {
    r.dispatch.reset();
    r.departure=0;
  }
}

void LegacyPeopleMovement::Update() {
  auto& world=session_.World();
  UpdateDepartures(world.TickNumber());
  // Recheck the physical arrival contract while on post. MoveTo can replace
  // this entry if an impulse or platform carried the guard outside its post.
  for (auto it=routes_.begin();it!=routes_.end();) {
    const auto unit=it->first;
    auto& r=(it++)->second;
    if (r.follow) UpdateFollowing(r,world.Find(unit));
    else if (r.duty==PointDuty::GuardPost && r.finished)
      MoveTo(r.Owner(),r.pointOrder,r.source.nodes.back(),r.arrivalRadius,r.duty);
  }
  // Keep the priority vehicle stationary until the yielding chassis is parked.
  std::set<UnitId> waitingForShoulder;
  std::set<UnitId> waitingForSpur;
  std::map<UnitId,double> turnLimits;
  const auto turnLimit=[&](UnitId unit)->std::optional<double> {
    const auto it=turnLimits.find(unit);
    if (it==turnLimits.end()) return {};
    return it->second;
  };
  struct Reservation { UnitId yielding,priority; VehicleRetreatLane lane; };
  std::vector<Reservation> retreats;
  std::vector<UnitId> steeringQueue,groundQueue,markerQueue,wallQueue;
  for (const auto& entry:routes_) {
    const auto& route=entry.second;
    QueueWheeledTurn(entry.first,route,turnLimits);
    if (WaitAtWalkerSpur(route)) waitingForSpur.insert(entry.first);
    if (route.steeringSearch || route.turnaround) steeringQueue.push_back(entry.first);
    if (route.markerSearch) markerQueue.push_back(entry.first);
    if (route.groundBake || route.detourSearch) groundQueue.push_back(entry.first);
    if (route.wallSearch) wallQueue.push_back(entry.first);
    if (IsChassis(route.motion) && route.passing) {
      if (route.passingLeg!=2) waitingForShoulder.insert(route.trafficOwner);
      if (const auto lane=route.vehicle->RetreatLane(route.passing->rearClearance,route.blocker))
        retreats.push_back({entry.first,route.trafficOwner,*lane});
    }
  }
  const auto steeringTurn=steeringQueue.empty() ? UnitId{} : steeringQueue[world.TickNumber()%steeringQueue.size()];
  const auto groundTurn=groundQueue.empty() ? UnitId{} : groundQueue[world.TickNumber()%groundQueue.size()];
  const auto wallTurn=wallQueue.empty() ? UnitId{} : wallQueue[world.TickNumber()%wallQueue.size()];
  const auto markerTurn=markerQueue.empty() ? UnitId{} : markerQueue[world.TickNumber()%markerQueue.size()];
  for (auto& entry:routes_) {
    auto& r=entry.second;
    const RouteWorkTimer unitTimer("update",r.source.name,world.TickNumber());
    const auto* binding=session_.Binding(r.Owner().id);
    if (!binding || binding->unit!=entry.first) throw std::logic_error("route lost its physical binding");
    const auto handle=world.Find(entry.first);
    const bool waitForCompanion=r.guide && !r.finished && !r.guide->CanAdvance(world,handle);
    if (r.motion==MotionKind::Fixed) continue;
    if (r.tank && r.tank->TurningToFire()) { r.progressTick=world.TickNumber(); continue; }
    if (!retreats.empty() && !r.passing && !r.finished && r.vehicle &&
        std::any_of(retreats.begin(),retreats.end(),[&](const Reservation& pass) {
          return pass.yielding!=entry.first && pass.priority!=entry.first &&
              r.vehicle->Approaches(pass.lane,r.source.nodes.at(r.Next()),r.speed);
        })) {
      if (r.vehicle->Hold()==VehicleFollowStatus::Invalid) throw std::runtime_error("approaching vehicle could not brake");
      r.progressTick=world.TickNumber();
      continue;
    }
    if (!r.passing && waitingForShoulder.count(entry.first)) {
      if (!world.Drive(handle,0,0)) throw std::runtime_error("priority vehicle could not wait for its lane");
      continue;
    }
    CFVector3 aim;
    bool hold=false;
    const bool tracking=r.actor && (binding->gun.skin || r.motion==MotionKind::Character || r.walkingChassis) &&
        r.actor->trackPhysicalTarget(aim,hold);
    if (tracking && binding->gun.skin && hold) {
      HoldMovement(world,handle,r.motion);
      r.progressTick=world.TickNumber();
      continue;
    }
    const bool aimWithBody=tracking && !binding->gun.skin;
    std::optional<WalkerAim> walkerAim;
    if (aimWithBody) {
      BodyState state;
      if (!world.Read(handle,state)) throw std::runtime_error("walking shooter lost body");
      const double dx=aim.x-state.pose.position.x,dz=aim.z-state.pose.position.z;
      if (r.walkingChassis) {
        const double steering=WalkerSteering(state,dx,dz,binding->turnRate);
        walkerAim=WalkerAim{steering,hold};
      } else {
        FaceCharacter(world,handle,state,dx,dz,binding->turnRate);
        if (hold) {
          if (!world.MoveCharacter(handle,{})) throw std::runtime_error("walking shooter could not stop");
          r.progressTick=world.TickNumber();
          continue;
        }
      }
    }
    // A stationary queue is temporary. Do not spend a detour attempt
    // trying to pass a driver held at this same turn.
    const auto limit=turnLimit(entry.first);
    bool waitForTurn=limit==0.;
    if (!turnLimits.empty() && !waitForTurn && r.vehicle && r.Patrol() && !r.passing &&
        !r.finished && !r.blocked && r.motion==MotionKind::Wheeled) {
      const auto hit=r.vehicle->Obstruction();
      if (!hit.behind && turnLimit(hit.unit)==0.) {
        const auto& ahead=routes_.at(hit.unit);
        waitForTurn=ahead.source.name==r.source.name && ahead.Next()==r.Next() && ahead.Previous()==r.Previous();
      }
    }
    // Dispatch only delays the first drive command. Live physics, weapons
    // and the ordinary priority/traffic checks stay in control throughout.
    if (r.departure || (waitForCompanion && !r.passing) || (r.follow && r.follow->waiting) ||
        waitForTurn || (!r.passing && waitingForSpur.count(entry.first))) {
      if (r.trace && waitForTurn)
        echo("Movement route %s waiting before turn node %d unit %llu tick %llu",r.source.name.c_str(),r.Next(),
            static_cast<unsigned long long>(entry.first),static_cast<unsigned long long>(world.TickNumber()));
      if (r.trace && waitingForSpur.count(entry.first) && world.TickNumber()%20==0)
        echo("Movement route %s waiting before spur node %d unit %llu tick %llu",r.source.name.c_str(),r.Next(),
            static_cast<unsigned long long>(entry.first),static_cast<unsigned long long>(world.TickNumber()));
      const double steer=walkerAim ? walkerAim->steering : 0.;
      const bool held=r.vehicle ? r.vehicle->Hold(steer)!=VehicleFollowStatus::Invalid : HoldMovement(world,handle,r.motion,steer);
      if (!held) throw std::runtime_error("unit could not hold position");
      r.progressTick=world.TickNumber();
      continue;
    }
    if (r.walkingChassis && ((walkerAim && walkerAim->holdPosition) || r.finished || (r.blocked && !r.passing) || world.TickNumber()<r.retryTick)) {
      // The drive retains its last command between ticks. Release the turn
      // on loss of sight even when the route has finished or is waiting.
      const double steering=walkerAim ? walkerAim->steering : 0.;
      if (r.vehicle) r.vehicle->Update(WalkerAim{steering,true});
      else if (!world.Drive(handle,0,steering)) throw std::runtime_error("walking shooter lost its drive");
      if (walkerAim && walkerAim->holdPosition) continue;
    }
    if (r.finished || world.TickNumber()<r.retryTick) continue;
    if (r.blocked) {
      const bool wasYielding=r.passing.has_value();
      if (!wasYielding && YieldToDrivenChassis(r,handle)) continue;
      if (wasYielding) {
        if (YieldToVehicle(r,handle)) continue;
        if (IsChassis(r.motion)) r.vehicle.reset();
        else world.MoveCharacter(handle,{});
        r.passing.reset();
        echo("Movement route %s resuming its route after yielding",r.source.name.c_str());
      }
      if (r.blockedBy.empty() && r.waitingObstacles.empty()) continue;
      const auto nearby=[](Point3 a,Point3 b){ return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z)<.5; };
      bool carMoved=false;
      for (auto it=r.blockedBy.begin();it!=r.blockedBy.end();) {
        GroundObstacle current;
        if (world.ReadObstacle(world.Find(it->first),current) &&
            std::equal(current.base.begin(),current.base.end(),it->second.base.begin(),nearby)) { ++it; continue; }
        it=r.blockedBy.erase(it);
        carMoved=true;
      }
      const bool obstacleMoved=!r.waitingObstacles.empty() &&
          r.waitingObstacles!=world.PassageObstacleBounds(r.waitingRegion,r.motion==MotionKind::Boat ||
              (r.pointOrder && r.motion==MotionKind::Hover) ? binding->unit : 0);
      if (!wasYielding && !carMoved && !obstacleMoved) { r.retryTick=world.TickNumber()+40; continue; }
      r.waitingObstacles.clear();
      r.blocked=false; r.detourAttempts=(carMoved || wasYielding || r.motion==MotionKind::Boat) ? 0 : 1;
      if (carMoved || wasYielding) { r.blocker={}; r.bumper={}; }
      r.RestartLeg();
    }
    if (!r.prepared) {
      if (TryEarlyPassage(r,handle)) continue;
      try {
        if (r.turnaround) {
          if (!world.Drive(handle,0,0)) throw std::runtime_error("turnaround could not hold its vehicle");
          if (entry.first!=steeringTurn) continue;
          const RouteWorkTimer timer("turnaround",r.source.name,world.TickNumber());
          BodyDefinition body;
          if (!world.ReadDefinition(handle,body)) throw std::runtime_error("lost turning vehicle");
          if (!r.turnaround->Advance(world,handle,body,r.source.nodes.at(r.Next()),
              LegacyModelToPhysicsLocal(binding->modelCOM).x,binding->terrainOnly)) continue;
        }
        if (r.wallSearch) {
          if (!world.Drive(handle,0,0)) throw std::runtime_error("wall search could not hold walker");
          if (entry.first!=wallTurn) continue;
        }
        if ((r.groundBake || r.detourSearch) && entry.first!=groundTurn) continue;
        if (r.groundBake && !r.groundBake->Finished()) {
          const RouteWorkTimer tileTimer("ground-tile",r.source.name,world.TickNumber());
          const auto before=r.groundBake->Report().tiles;
          // Removing a completed job also changes which other unit gets
          // the next turn. Keep that schedule independent of map coverage.
          const bool finished=r.groundBake->AdvanceQueued(1);
          if (r.trace || routeProfile.detailed) {
            const auto stats=archive_.Stats();
            echo("Movement tiles %s tick %llu start %u end %u ram %llu disk %llu",
                r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),
                before,r.groundBake->Report().tiles,static_cast<unsigned long long>(stats.memoryReads),
                static_cast<unsigned long long>(stats.diskReads));
          }
          if (!finished) continue;
          const bool traffic=r.groundBake->HasTraffic();
          const auto& report=r.groundBake->Report();
          if (routeProfile.value || r.trace) {
            const auto stats=archive_.Stats();
            echo("Movement sector %s tick %llu turns %u tiles %u ram %llu disk %llu",
                r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),
                report.queueTurns,report.tiles,static_cast<unsigned long long>(stats.memoryReads),
                static_cast<unsigned long long>(stats.diskReads));
          }
          if (traffic && std::getenv("RR2NW_PROFILE_ROUTES"))
            echo("Movement traffic tiles %s tick %llu total %u disk %u reused %u time_ms %.2f max_tile_ms %.2f",
                r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),
                report.tiles,report.loadedTiles,report.reusedTrafficTiles,report.milliseconds,report.maximumTileMilliseconds);
          if (report.packagedTiles && std::getenv("RR2NW_PROFILE_ROUTES"))
            echo("Movement packaged tiles %s count %u",r.source.name.c_str(),report.packagedTiles);
          echo("Movement ground navigation %s tiles %u loaded %u total_ms %.2f max_tile_ms %.2f",
              r.source.name.c_str(),report.tiles,report.loadedTiles,report.milliseconds,report.maximumTileMilliseconds);
        }
        // A yielded entry keeps the completed bake. A new bake requested
        // by Prepare replaces it, including when traffic invalidates a path.
        auto completed=std::exchange(r.groundBake,std::nullopt);
        std::optional<GroundNavMesh> ready;
        if (completed) ready.emplace(completed->CompletedMesh());
        Prepare(r,*binding,handle,ready ? &*ready : nullptr);
        if (r.detourSearch) r.groundBake=std::move(completed);
        if (!r.prepared) continue;
        if (r.pointOrder) r.pointFailure=PointMotion::Blocked;
      } catch (const GroundNavigationError& error) {
        r.CancelSearches();
        const auto reason=error.Reason();
        if (r.pointOrder) {
          switch (reason) {
            case GroundReason::None: // A partial corridor returned by Detour.
            case GroundReason::NoPolygon: r.pointFailure=PointMotion::NoPathInRepresentation; break;
            case GroundReason::NoSupport: r.pointFailure=PointMotion::NoSupport; break;
            case GroundReason::AllocationCapacity: case GroundReason::TileCapacity: case GroundReason::SpanCapacity:
            case GroundReason::TriangleBudget: case GroundReason::WorkBudget: case GroundReason::NodeCapacity:
            case GroundReason::PathCapacity: case GroundReason::EndpointCapacity: case GroundReason::UnknownCoverage:
              r.pointFailure=PointMotion::SearchLimit; break;
            default: r.pointFailure=PointMotion::Blocked; break;
          }
        }
        const bool retry=error.Reason()==GroundReason::Occupied || (r.blocker.unit && error.Reason()==GroundReason::NoPolygon) ||
            (error.Reason()==GroundReason::UnknownCoverage && (r.pointOrder ? r.detourAttempts<2 : r.detourAttempts!=0)) ||
            (r.pointOrder && (IsChassis(r.motion) || r.motion==MotionKind::Character) && r.detourAttempts<2 &&
                (reason==GroundReason::TileCapacity || reason==GroundReason::NodeCapacity)) ||
            (r.pointOrder && reason==GroundReason::None && r.detourAttempts<2);
        echo("Movement route %s %s: %s (%s)",r.source.name.c_str(),retry ? "retrying" : "blocked",
            error.what(),GroundReasonName(error.Reason()));
        if (retry) Retry(r,handle);
        else if (error.Reason()==GroundReason::NoPolygon || error.Reason()==GroundReason::NoSupport ||
            error.Reason()==GroundReason::None) WaitForPassage(r,handle);
        else r.blocked=true;
        continue;
      }
    }
    if (r.steeringSearch) {
      if (!world.Drive(handle,0,0)) throw std::runtime_error("steering search could not stop its vehicle");
      if (entry.first!=steeringTurn || !AdvanceSteeringSearch(r,*binding,handle)) continue;
    }
    if (r.markerSearch && entry.first==markerTurn) AdvanceThroughMarker(r,handle);
    if (r.patrolTurn && !r.markerSearch && r.vehicle) {
      const auto last=r.target+(r.nodes[r.target] ? 0u : 1u);
      if (r.passing || r.blocker.unit || r.detourAttempts || last>=r.nodes.size() || !r.nodes[last] ||
          r.Routine()!=UnitRoutine::Patrol || r.path[r.target].use!=VehiclePathUse::Destination) r.patrolTurn.reset();
      else {
        const RouteWorkTimer timer("patrol-turn",r.source.name,world.TickNumber());
        if (const auto points=r.patrolTurn->Advance(world,handle,r.path[last])) {
          r.patrolTurn.reset();
          if (r.trace) echo("Movement route %s checked turn %u arcs tick %llu",r.source.name.c_str(),
              unsigned(points->size()),static_cast<unsigned long long>(world.TickNumber()));
          if (!points->empty()) {
            r.path.erase(r.path.begin()+r.target,r.path.begin()+last);
            r.nodes.erase(r.nodes.begin()+r.target,r.nodes.begin()+last);
            r.path.insert(r.path.begin()+r.target,points->begin(),points->end());
            r.nodes.insert(r.nodes.begin()+r.target,points->size(),std::nullopt);
            if (r.repeat && *r.repeat>=last) *r.repeat=*r.repeat-last+r.target+points->size();
            r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{r.target,r.repeat});
            r.usingPatrolTurn=true;
          }
        }
      }
    }
    const auto before=r.target;
    const auto advance=[&] {
      if (r.target+1<r.path.size()) ++r.target;
      else if (r.repeat) r.target=*r.repeat;
      else r.finished=true;
    };
    if (r.vehicle) {
      RecordedLeg leg;
      if (recording_ && r.target<r.nodes.size() && !tracking && r.motion==MotionKind::Wheeled && r.Routine()==UnitRoutine::Patrol &&
          !r.passing && !r.blocker.unit && !r.detourAttempts && !r.markerSearch && !r.patrolTurn &&
          !r.usingPatrolTurn && !r.turnaround && r.nodes[r.target] && int(*r.nodes[r.target])==r.Next() &&
          r.source.nodes.size()==recording_->Markers() && r.source.repeatFrom==recording_->RepeatFrom()) {
        if (!r.recordedCourse) {
          BodyDefinition body;
          if (!world.ReadDefinition(handle,body)) throw std::runtime_error("lost recorded driver");
          // RestartLeg may have moved the planning cursor since activation.
          // Compare the whole ordered course with the recorded entry cursor.
          auto course=r.source;
          course.previous=recording_->From();
          course.next=recording_->To();
          r.recordedCourse=ScheduledPatrolKey(course,body,*binding,r.speed)==recording_->Key();
        }
        if (*r.recordedCourse) leg={&*recording_,r.Previous(),r.Next()};
      }
      const auto status=r.vehicle->Update(walkerAim,limit,leg.lap ? &leg : nullptr);
      if (r.trace && leg.decision!=RecordedLeg::Decision::NoMatch) {
        const char* event=leg.decision==RecordedLeg::Decision::Applied ? "replay" :
            leg.decision==RecordedLeg::Decision::Limited ? "replay-limited" : "replay-fallback";
        echo("Movement %s %s tick %llu node %d phase %u",event,r.source.name.c_str(),
            static_cast<unsigned long long>(world.TickNumber()),leg.next,leg.phase);
      }
      if (r.trace && world.TickNumber()%20==0 && r.vehicle->Next()<r.path.size()) {
        BodyState actual;
        if (world.Read(handle,actual)) {
          const auto p=actual.pose.position;
          const auto q=actual.pose.rotation;
          const double yaw=std::atan2(2*(q.x*q.z+q.w*q.y),1-2*(q.x*q.x+q.y*q.y));
          const auto speed=actual.linearVelocity.x*std::sin(yaw)+actual.linearVelocity.z*std::cos(yaw);
          echo("Movement route trace %s tick %llu target %u x %.3f z %.3f yaw %.3f speed %.3f shunt %d y %.3f node %d unit %llu",r.source.name.c_str(),
              static_cast<unsigned long long>(world.TickNumber()),unsigned(r.vehicle->Next()),p.x,p.z,yaw,speed,int(r.vehicle->Shunting()),p.y,r.Next(),
              static_cast<unsigned long long>(handle.unit));
          if (r.path[r.vehicle->Next()].step) {
            BodyContacts contacts;
            world.ReadContacts(handle,contacts);
            std::ostringstream contact;
            for (const auto id:contacts.surfaces) contact<<" surface "<<id;
            for (const auto id:contacts.units) contact<<" unit "<<id;
            echo("Movement route trace %s strafe %.3f turn %.3f requested_heading %.3f contacts%s",r.source.name.c_str(),
                actual.linearVelocity.x*std::cos(yaw)-actual.linearVelocity.z*std::sin(yaw),actual.angularVelocity.y,
                r.path[r.vehicle->Next()].step->heading,contact.str().c_str());
          }
        }
      }
      if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("invalid physical route owner");
      if (status==VehicleFollowStatus::Stalled) {
        const bool firstStop=r.motion==MotionKind::Wheeled && !r.detourAttempts &&
            r.Routine()==UnitRoutine::Patrol && !r.usingPatrolTurn && r.vehicle->Next()<r.path.size();
        Retry(r,handle);
        if (firstStop && r.detourAttempts==1 && r.blocker.unit)
          TryEarlyPassage(r,handle,true);
        continue;
      }
      r.finished=status==VehicleFollowStatus::Arrived;
      r.target=r.vehicle->Next();
      if (before!=r.target && !r.finished &&
          (r.path[before].use==VehiclePathUse::Retreat || r.path[before].use==VehiclePathUse::PullForward)) {
        // Parking can free the road while leaving too little space for
        // the turn. Recheck once from the actual end of the retreat.
        const auto peer=routes_.find(r.blocker.unit);
        if (peer!=routes_.end() && TryResumeAfterPassing(r,handle,peer->second,world.Find(peer->first))) continue;
        BeginSteeringSearch(r,handle);
      }
    } else if (r.motion==MotionKind::Plane) {
      BodyState aircraft;
      if (!world.Read(handle,aircraft)) throw std::runtime_error("lost patrol aircraft");
      // Original route points describe the subject origin. In a loop its
      // offset from the centre of mass rotates along with the fuselage.
      const auto arm=RotateVector(aircraft.pose.rotation,LegacyModelToPhysicsLocal(binding->modelCOM));
      auto& p=aircraft.pose.position;
      p={p.x-arm.x,p.y-arm.y-binding->subjectToModelY,p.z-arm.z};
      const auto omega=aircraft.angularVelocity;
      auto& v=aircraft.linearVelocity;
      v={v.x-omega.y*arm.z+omega.z*arm.y,v.y-omega.z*arm.x+omega.x*arm.z,v.z-omega.x*arm.y+omega.y*arm.x};
      const auto start=std::size_t(r.Previous()),end=std::size_t(r.Next());
      const auto& markers=r.source.nodes;
      const auto& planned=r.wingCourse.at(start);
      const auto successor=start+1<markers.size() ? start+1 : r.source.repeatFrom.value_or(start);
      const auto leg=end==successor ? planned : PatrolLeg(markers,r.source.repeatFrom,start,end);
      if (!world.Fly(handle,FlyPlaneLeg(leg,aircraft,r.flight,planned.cruise,r.wingCourse.at(end).cruise)))
        throw std::runtime_error("wing patrol command refused");
      // The simulation publishes the next pose after evaluating this command.
      // Pick the tick whose end is closest to the marker along the flight path.
      const double dt=PhysicsWorld::TickSeconds;
      if (std::hypot(p.x+v.x*dt-leg.end.x,p.y+v.y*dt-leg.end.y,p.z+v.z*dt-leg.end.z)<.55) {
        advance();
        if (r.finished) HoldMovement(world,handle,r.motion);
      }
    } else if (r.motion==MotionKind::Hover) {
      auto goal=r.path[r.target].center;
      if (r.Patrol() && !binding->fixedGuideway) {
        if (r.fittedHoverMarker!=r.target) {
          BodyDefinition body;
          if (!world.ReadDefinition(handle,body)) throw std::runtime_error("hover patrol lost its flight profile");
          r.fittedHoverHeight=world.FitHoverMarkerAboveTerrain(body,goal,LegacyAirMarkerRadius).y;
          r.fittedHoverMarker=r.target;
        }
        goal.y=r.fittedHoverHeight;
      }
      const auto loaded=r.hover.LoadedPassages();
      const auto status=r.hover.Update(world,handle,goal,r.speed,binding->fixedGuideway,
          binding->fixedGuideway && !r.pointOrder ? LegacyModelToPhysicsLocal(binding->modelCOM) : Point3{0,0,0},
          r.pointOrder ? r.arrivalRadius : LegacyAirMarkerRadius);
      if (r.hover.LoadedPassages()!=loaded)
        echo("Movement route %s using cooked guideway to node %d",r.source.name.c_str(),r.Next());
      if (status==HoverStatus::Invalid) throw std::runtime_error("invalid airborne route owner");
      if (r.pointOrder && !binding->fixedGuideway) {
        if (status==HoverStatus::Waiting && world.TickNumber()-r.progressTick>=120) {
          r.pointFailure=PointMotion::NoPathInRepresentation;
          WaitForPassage(r,handle);
        } else if (status==HoverStatus::Moving) r.progressTick=world.TickNumber();
      }
      if (status==HoverStatus::Arrived) advance();
    } else if (r.motion==MotionKind::Boat) {
      const auto began=r.trace ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
      const auto status=r.ship.Update(world,handle,r.path[r.target],r.speed);
      if (r.trace) {
        const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();
        if (elapsed>5.) echo("Movement route trace %s water tick %llu node %d time_ms %.2f",r.source.name.c_str(),
            static_cast<unsigned long long>(world.TickNumber()),r.Next(),elapsed);
      }
      if (status==VehicleFollowStatus::Stalled) {
        WaitForPassage(r,handle);
        echo("Movement route %s blocked: no water passage to node %d",r.source.name.c_str(),r.Next());
        continue;
      }
      if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("ship drive refused");
      if (status==VehicleFollowStatus::Arrived) advance();
    } else {
      BodyState state;
      if (!world.Read(handle,state)) throw std::runtime_error("walking route lost body");
      const auto goal=r.path[r.target].center,p=state.pose.position;
      const double dx=goal.x-p.x,dz=goal.z-p.z,d=std::hypot(dx,dz);
      CharacterSupport contact;
      if (!world.ReadCharacterSupport(handle,contact)) throw std::runtime_error("walking route lost support record");
      const auto& point=r.path[r.target];
      const auto arrival=point.CenterAt(state.pose.rotation);
      const double arrivalDistance=std::hypot(arrival.x-p.x,arrival.z-p.z);
      const bool onGoal=arrivalDistance<=point.radius && std::abs(arrival.y-p.y)<=point.verticalTolerance && contact.grounded &&
          (!point.requiredSurface || point.requiredSurface==contact.surface) &&
          (!point.terrainOnly || world.IsTerrainSurface(contact.surface));
      // A planned takeoff is the only transit pinned to a specific support.
      const bool takeoff=point.requiredSurface && r.target+2==r.path.size() && r.WalkingPrefix();
      const bool stopHere=takeoff || (r.pointOrder && r.target+1==r.path.size() && r.nodes[r.target]);
      const bool braking=stopHere && onGoal && std::hypot(state.linearVelocity.x-contact.velocity.x,
          state.linearVelocity.z-contact.velocity.z)>.01;
      if (onGoal && !braking) {
        if (takeoff) {
          // The stance may be slightly offset or the landing occupied since planning.
          BodyDefinition walker;
          if (!world.ReadDefinition(handle,walker)) throw std::runtime_error("walking route lost its profile");
          const auto& landing=r.path.back();
          const auto step=FindWalkingDescent(world,handle,walker,p,landing.center,r.speed);
          if (!step || std::abs(step->landing.y-landing.center.y)>landing.verticalTolerance ||
              std::hypot(step->landing.x-landing.center.x,step->landing.z-landing.center.z)>landing.radius) {
            Retry(r,handle);
            continue;
          }
        }
        if (r.target+1==r.path.size() && r.WalkingPrefix()) {
          if (r.trace) echo("Movement walking order %s reached partial route end at %.2f %.2f %.2f tick %llu",
              r.source.name.c_str(),p.x,p.y,p.z,static_cast<unsigned long long>(world.TickNumber()));
          r.path.clear(); r.nodes.clear(); r.repeat.reset(); r.target=1;
          r.prepared=false; r.detourAttempts=0; r.blocker={}; r.bumper={}; r.blockedBy.clear();
          world.MoveCharacter(handle,{});
          continue;
        }
        if (r.trace && r.Patrol() && r.nodes[r.target])
          echo("Movement walking patrol %s tick %llu node %u x %.4f y %.4f z %.4f error_m %.5f radius %.3f foot_y %.4f surface %u",
              r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),unsigned(*r.nodes[r.target]),
              p.x,p.y,p.z,arrivalDistance,point.radius,contact.point.y,contact.surface);
        advance();
        if (!r.finished && r.nodes[r.target]) {
          BodyDefinition walker;
          if (!world.ReadDefinition(handle,walker)) throw std::runtime_error("walking route lost its profile");
          FitWalkingMarker(world,walker,p,r.path[r.target],
              r.Patrol() && !binding->terrainOnly ? WalkingMarkerPolicy::ObjectPatrol : WalkingMarkerPolicy::KeepLayer);
        }
        if (r.trace && r.finished && r.pointOrder)
          echo("Movement walking order %s arrived at %.3f %.3f %.3f error_m %.3f radius %.3f surface %u",
              r.source.name.c_str(),p.x,p.y,p.z,arrivalDistance,point.radius,contact.surface);
        r.bestDistance=std::numeric_limits<double>::infinity();
        r.progressTick=world.TickNumber();
      } else if (d+.05<r.bestDistance) {
        r.bestDistance=d;
        r.progressTick=world.TickNumber();
      } else if (world.TickNumber()-r.progressTick>=80) {
        r.blocker=world.BlockingWalkingContact(handle,{dx,0,dz});
        if (r.trace) echo("Movement route %s pedestrian stalled at %.2f %.2f %.2f toward %.2f %.2f %.2f blocker %llu grounded %d surface %u foot_y %.3f required_surface %u terrain_only %d",
            r.source.name.c_str(),p.x,p.y,p.z,goal.x,goal.y,goal.z,static_cast<unsigned long long>(r.blocker.unit),
            int(contact.grounded),contact.surface,contact.point.y,point.requiredSurface,int(point.terrainOnly));
        Retry(r,handle);
        continue;
      }
      const auto target=r.path[r.target].center;
      const double ax=target.x-p.x,az=target.z-p.z,length=std::hypot(ax,az);
      double speed=0;
      if (!r.finished && !braking && length>.001) {
        double pace=r.speed;
        if (stopHere) {
          BodyDefinition walker;
          if (!world.ReadDefinition(handle,walker)) throw std::runtime_error("walking route lost its profile");
          pace=WalkingApproachSpeed(pace,walker.character.acceleration,length);
        }
        pace=(std::min)(pace,length/PhysicsWorld::TickSeconds);
        const auto allowed=WalkingRouteSpeed(world,handle,state,contact,target,pace);
        if (!allowed) {
          if (r.trace) echo("Movement route trace %s stopping before unsupported approach to node %d at %.3f %.3f %.3f foot %.3f surface %u aiming %.3f %.3f %.3f",
              r.source.name.c_str(),r.Next(),p.x,p.y,p.z,contact.point.y,contact.surface,target.x,target.y,target.z);
          Retry(r,handle);
          continue;
        }
        if (!aimWithBody) FaceCharacter(world,handle,state,ax,az,binding->turnRate);
        if (r.trace && *allowed<pace)
          echo("Movement walking descent %s tick %llu at %.4f %.4f %.4f speed %.3f grounded %d surface %u",
              r.source.name.c_str(),static_cast<unsigned long long>(world.TickNumber()),
              p.x,p.y,p.z,*allowed,int(contact.grounded),contact.surface);
        speed=*allowed/length;
      }
      if (!world.MoveCharacter(handle,{ax*speed,0,az*speed})) throw std::runtime_error("walking route command refused");
    }
    if (before!=r.target || r.finished) {
      r.markerSearch.reset();
      r.patrolTurn.reset();
      const int incoming=r.Previous();
      if (r.nodes[before]) {
        if (r.Patrol()) r.actor->m_previousRouteNode=int(*r.nodes[before]);
        if (r.blocker.unit) echo("Movement route %s reached node %d after obstruction by unit %llu",
            r.source.name.c_str(),r.Previous(),static_cast<unsigned long long>(r.blocker.unit));
        r.detourAttempts=0;
        r.bestDistance=std::numeric_limits<double>::infinity();
        r.blockedBy.clear();
        r.blocker={};
        r.bumper={};
      }
      if (r.Patrol() && r.motion==MotionKind::Character && r.finished) {
        const auto last=std::size_t(r.Previous());
        auto next=last+1;
        if (next==r.source.nodes.size()) next=r.source.repeatFrom.value_or(next);
        if (next<r.source.nodes.size() && next!=last) {
          r.source.previous=int(last);
          r.source.next=int(next);
          r.SetNextPatrolNode(next);
          r.path.clear(); r.nodes.clear(); r.repeat.reset(); r.target=1;
          r.finished=false; r.prepared=false;
        }
      } else if (r.Patrol() && !r.finished && r.target<r.nodes.size()) {
        auto next=r.target;
        while (!r.nodes[next]) {
          if (++next==r.nodes.size()) next=r.repeat.value();
        }
        r.SetNextPatrolNode(*r.nodes[next]);
        // Never repeat a helper fitted from this visit's axle pose.
        if (r.usingPatrolTurn && r.nodes[before]) {
          r.RestartLeg();
          continue;
        }
        // Fit the destination from the new heading after a turn. Only a
        // completed mission leg can request another turnaround.
        if (r.motion==MotionKind::Wheeled && (r.nodes[before] || (r.path[before].arc && !r.detourAttempts)))
          BeginThroughMarker(r,handle,r.nodes[before] ? incoming : -1);
      }
    }
  }
}
}
