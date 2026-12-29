#pragma once

#include "PhysicsWorld.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace rr2nw::navigation {
using physics::Point3;

enum class GroundReason {
  None, InvalidInput, InvalidProfile, IdentityMismatch, DynamicGeometryUnsupported,
  UnsupportedVerticalRange, AllocationCapacity, TileCapacity, SpanCapacity,
  TriangleBudget, WorkBudget, NodeCapacity, PathCapacity, EndpointCapacity,
  OutOfBounds, NoSupport, Occupied, AmbiguousLayer, NoPolygon, UnknownCoverage,
  BackendFailure
};
const char* GroundReasonName(GroundReason reason);
class GroundNavigationError : public std::runtime_error {
 public:
  GroundNavigationError(GroundReason reason,const char* message);
  GroundReason Reason() const noexcept { return reason_; }
 private:
  GroundReason reason_;
};

// Tile coordinates relative to WorldDefinition.bounds.minimum X/Z.
struct GroundTileRect { std::uint32_t x=0,z=0,width=1,height=1; };
struct GroundTileIndex {
  std::uint32_t x=0,z=0;
  bool operator<(GroundTileIndex other) const { return z==other.z ? x<other.x : z<other.z; }
};
struct GroundBakeSettings {
  double cellSize=.125,cellHeight=.05,tileSize=64;
  std::size_t scratchBytes=64u*1024u*1024u,residentBytes=64u*1024u*1024u;
  std::uint32_t maximumTiles=64,maximumSpansPerTile=1000000;
  std::uint64_t maximumTriangleVisits=10000000;
  std::uint32_t maximumPolygonsPerTile=4096;
  bool triangulateDenseContours=false;
  // Empty selects the entire rectangle. Otherwise use distinct tiles in row order.
  std::vector<GroundTileIndex> selectedTiles;
  // Occupied footprints observed on the current leg. Only overlapping tiles
  // are rebuilt, and their temporary contents never enter the disk archive.
  std::vector<physics::GroundObstacle> obstacles;
};
// Retry a chassis route with less width lost to whole-cell erosion.
// The world-space tile boundaries and the vehicle envelope stay fixed.
void RefineChassisGrid(GroundBakeSettings& grid,const physics::Bounds& hull);
std::vector<GroundTileIndex> GroundTileCorridor(GroundTileRect bounds,GroundTileIndex from,
    GroundTileIndex to,unsigned paddingTiles,unsigned maximumTiles);
// Keep the tiles touching the convex hull of the two endpoint squares.
std::vector<GroundTileIndex> GroundTileSpan(const std::vector<GroundTileIndex>& corridor,
    GroundTileIndex from,GroundTileIndex to);
struct GroundBakeReport {
  std::uint64_t identity=0,contentHash=0,sourceTriangles=0,triangleVisits=0;
  std::uint64_t rasterizedTriangles=0,columns=0;
  std::uint64_t walkableBeforeLedges=0,ledgeFilteredSpans=0;
  std::uint32_t tiles=0,emptyTiles=0,polygons=0,maximumTilePolygons=0;
  std::uint32_t loadedTiles=0,packagedTiles=0,triangulatedTiles=0,reusedTrafficTiles=0,queueTurns=0;
  std::uint32_t radiusCells=0,heightCells=0,climbCells=0,borderCells=0;
  std::uint32_t nativeReferenceBytes=0;
  std::size_t scratchPeakBytes=0,residentBytes=0;
  double milliseconds=0,sourceMilliseconds=0,maximumTileMilliseconds=0;
  bool fullWorldCoverage=false;
};
struct GroundMemoryUsage {
  std::size_t scratchBytes=0,residentBytes=0,queryBytes=0,trackedAllocations=0;
  std::uint64_t refusedAllocations=0,rolledBackAllocations=0;
};
GroundMemoryUsage ReadGroundNavigationMemory();

struct GroundEndpoint {
  GroundReason reason=GroundReason::InvalidInput;
  Point3 point{0,0,0}; // Navigation support point, never the capsule COM.
  physics::SurfaceId surface=0;
  std::uint64_t meshIdentity=0,polygon=0;
  physics::UnitId blockingUnit=0;
};
// SurfaceTransit resolves a passing vehicle's target on the requested native
// surface, or on terrain if no ID is supplied. Arrival requires real contacts.
// ArrivalArea projects within an explicit order radius, up to one tile.
// Vehicles use the transit checks. A pedestrian must fit the capsule on
// the specified layer at the projected position. The original order owns arrival.
enum class GroundEndpointUse { Placement, SurfaceTransit, ArrivalArea };
struct GroundQueryLimits {
  std::uint32_t nodes=16384,pathEntries=4096,maximumExpansions=65536;
  std::size_t allocationBytes=8u*1024u*1024u;
};
enum class GroundPathStatus { Pending, Full, Partial, Rejected };
// Supply the same fixed order on every slice. Only a completed search
// that cannot reach its primary polygon needs to inspect this area.
// The query never retains the world or the order between calls.
struct GroundArrivalArea {
  const physics::PhysicsWorld& world;
  physics::SpawnRequest request;
  double radius;
};
struct GroundPathResult {
  GroundPathStatus status=GroundPathStatus::Rejected;
  GroundReason reason=GroundReason::InvalidInput;
  std::uint32_t nativeDetails=0,expansions=0;
  std::uint64_t meshIdentity=0;
  std::vector<std::uint64_t> corridor;
  std::vector<Point3> corners;
  Point3 start{0,0,0},goal{0,0,0};
  bool alternateArrival=false; // Reached another polygon in the specified area.
};
struct GroundBoundary {
  Point3 floor,outward;
};

class GroundPathSearch;
class GroundTileArchive;
enum class GroundSectorMatch { Incompatible, Current, ObstaclesMoved };
class GroundNavMesh {
 public:
  struct Impl;
  GroundNavMesh(GroundNavMesh&&) noexcept;
  GroundNavMesh& operator=(GroundNavMesh&&) noexcept;
  ~GroundNavMesh();
  GroundNavMesh(const GroundNavMesh&)=delete;
  const GroundBakeReport& Report() const;
  GroundSectorMatch Match(const physics::BodyDefinition& profile,GroundTileRect area,const GroundBakeSettings& settings,
      const physics::PhysicsWorld* liveWorld=nullptr) const;
  bool Covers(const physics::BodyDefinition& profile,GroundTileRect area,const GroundBakeSettings& settings,
      const physics::PhysicsWorld* liveWorld=nullptr) const { return Match(profile,area,settings,liveWorld)==GroundSectorMatch::Current; }
  bool PathClearOfMovedSurfaces(const GroundPathResult& path,const physics::PhysicsWorld& world,
      const std::vector<physics::GroundObstacle>& traffic={}) const;
  // Exposed edges of the final convex polygon. Excludes portals and tile seams.
  std::vector<GroundBoundary> WalkingBoundaries(const GroundPathResult& path) const;
 private:
  explicit GroundNavMesh(std::shared_ptr<Impl> impl);
  std::shared_ptr<Impl> impl_;
  friend class GroundBake;
  friend GroundEndpoint ResolveWalkingDeparture(const GroundNavMesh&,const physics::PhysicsWorld&,
      physics::BodyHandle,double);
  friend GroundEndpoint ResolveGroundEndpoint(const GroundNavMesh&,const physics::PhysicsWorld&,
      const physics::SpawnRequest&,double,GroundEndpointUse);
  friend GroundPathSearch BeginGroundPath(const GroundNavMesh&,const GroundEndpoint&,
      const GroundEndpoint&,const GroundQueryLimits&);
};
// All native state stays with this job. Advance processes tiles in stable row
// order. The live mechanism bounds are captured at construction; the archive,
// when supplied, must outlive the job. An unfinished mesh cannot be queried.
struct GroundBakeCheckpoint {
  GroundTileRect area;
  GroundBakeSettings grid;
  std::vector<physics::Bounds> movingSurfaces;
  std::uint32_t tilesBuilt=0;
};
class GroundBake {
 public:
  GroundBake(std::shared_ptr<const physics::WorldDefinition> definition,const physics::BodyDefinition& profile,
      GroundTileRect tiles,const GroundBakeSettings& settings,const GroundTileArchive* archive=nullptr,
      const physics::PhysicsWorld* liveWorld=nullptr);
  GroundBake(std::shared_ptr<const physics::WorldDefinition> definition,const physics::BodyDefinition& profile,
      const GroundBakeCheckpoint& saved,const GroundTileArchive* archive,const physics::PhysicsWorld& world);
  GroundBake(GroundBake&&) noexcept;
  GroundBake& operator=(GroundBake&&) noexcept;
  ~GroundBake();
  bool Advance(std::uint32_t maximumTiles);
  // One shared runtime queue turn. Offline cooks and checkpoint replay
  // still request an exact tile count with Advance.
  bool AdvanceQueued(unsigned maximumTiles=12,unsigned maximumBytes=256*1024);
  const GroundBakeReport& Report() const;
  bool HasTraffic() const;
  GroundBakeCheckpoint Checkpoint() const;
  // A driver may need several ticks to test entries against a finished sector.
  bool Finished() const;
  GroundNavMesh CompletedMesh() const;
  GroundNavMesh TakeMesh();
 private:
  bool AdvanceSlice(std::uint32_t maximumTiles,unsigned batchBytes);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
class GroundPathSearch {
 public:
  struct Impl;
  GroundPathSearch(GroundPathSearch&&) noexcept;
  GroundPathSearch& operator=(GroundPathSearch&&) noexcept;
  ~GroundPathSearch();
  GroundPathSearch(const GroundPathSearch&)=delete;
 private:
  explicit GroundPathSearch(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
  friend GroundPathSearch BeginGroundPath(const GroundNavMesh&,const GroundEndpoint&,
      const GroundEndpoint&,const GroundQueryLimits&);
  friend const GroundPathResult& AdvanceGroundPath(GroundPathSearch&,std::uint32_t,const GroundArrivalArea*);
};

GroundNavMesh BakeGroundNavigation(std::shared_ptr<const physics::WorldDefinition> definition,
    const physics::BodyDefinition& profile,GroundTileRect tiles,const GroundBakeSettings& settings={},
    const std::function<void(const GroundBakeReport&)>& progress={},GroundTileArchive* archive=nullptr,
    const physics::PhysicsWorld* liveWorld=nullptr);
void SetCharacterDepartureBand(physics::SpawnRequest& request,const physics::CharacterSupport& support);
// Select the running face below a vehicle centre within the caller's height band.
physics::SurfaceId SelectVehicleDeparture(const physics::PhysicsWorld& world,physics::SpawnRequest& request);
// Fit the same capsule at successive supported poses and sweep between them.
// The returned point is its centre at the far end of the straight leg.
std::optional<Point3> FitWalkingLeg(const physics::PhysicsWorld& world,physics::BodyHandle walker,
    physics::SpawnRequest request,Point3 from,Point3 to);
GroundEndpoint ResolveWalkingDeparture(const GroundNavMesh& mesh,const physics::PhysicsWorld& world,
    physics::BodyHandle walker,double maximumHorizontalSnap=.125);
GroundEndpoint ResolveGroundEndpoint(const GroundNavMesh& mesh,const physics::PhysicsWorld& world,
    const physics::SpawnRequest& request,double maximumHorizontalSnap=.125,
    GroundEndpointUse use=GroundEndpointUse::Placement);
GroundPathSearch BeginGroundPath(const GroundNavMesh& mesh,const GroundEndpoint& start,
    const GroundEndpoint& goal,const GroundQueryLimits& limits={});
const GroundPathResult& AdvanceGroundPath(GroundPathSearch& search,std::uint32_t maximumExpansions=256,
    const GroundArrivalArea* arrival=nullptr);
} // namespace rr2nw::navigation
