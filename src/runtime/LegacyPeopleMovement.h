#pragma once
#include "LegacyPhysicsSession.h"
#include "kernel/h/ArenaMovement.h"
#include "GroundVehicleFollower.h"
#include "WheeledManeuver.h"
#include "PatrolTurn.h"
#include "PatrolRecording.h"
#include "PatrolWalk.h"
#include "GroundCharacterFollower.h"
#include "HoverFollower.h"
#include "PlaneFollower.h"
#include "WaterFollower.h"
#include "GroundNavigation.h"
#include "GroundTileArchive.h"
#include <list>
#include <set>

class People;
namespace rr2nw::physics {
enum class UnitRoutine { MoveTo, FollowRoute, Patrol, GuardPost, LeadAlongRoute, FollowUnit };
enum class GuideStatus : std::uint8_t { Leading, Waiting, CompanionLost };
navigation::GuidewayFileSource LevelNavigationFiles(const std::filesystem::path& level);
constexpr unsigned maxDepartureTicks=60*PhysicsWorld::TicksPerSecond;
std::uint64_t ScheduledPatrolKey(const LegacyPeopleRoute& route,const BodyDefinition& body,
    const LegacyBodyBinding& binding,double cruise);
struct LegacyRouteObservation {
  KR_ObjectID owner;
  UnitId unit,blocker;
  SurfaceId surface;
  std::string name;
  int previous,next;
  Point3 center;
  bool finished,blocked,yielding;
  UnitRoutine routine;
  GuideStatus guideStatus;
  Quaternion rotation;
  double cruise;
};
class LegacyPeopleMovement {
public:
  LegacyPeopleMovement(std::shared_ptr<const WorldDefinition> level,LegacyPhysicsSession& session);
  void Start(People& actor);
  bool DriveTo(Tank& actor,Point3 destination,double radius,double groupSpeed);
  PointMotion MoveTo(const KR_ObjectID& unit,std::uint64_t sequence,Point3 destination,double radius,PointDuty duty);
  bool LeadAlongRoute(const KR_ObjectID& guide,const KR_ObjectID& companion,GuideSpacing spacing);
  bool FollowUnit(const KR_ObjectID& unit,std::uint64_t sequence,const KR_ObjectID& leader,double clearance);
  std::optional<Point3> OrderedDestination(UnitId unit) const;
  bool HasIndividualOrder(UnitId unit) const;
  PointMotion ReadPointOrder(UnitId unit,std::uint64_t sequence) const;
  bool HasOrder(UnitId unit) const { return routes_.count(unit)!=0; }
  void Stop(std::int32_t owner);
  void AimWithoutRoute(std::int32_t owner,const CFVector3* target);
  void Update();
  unsigned Detours(std::int32_t owner) const;
  std::vector<Point3> GroundApproach(BodyHandle unit,Point3 destination,double radius,std::optional<Point3> blockedToward);
  std::vector<LegacyRouteObservation> ObserveRoutes() const;
  std::vector<navigation::PatrolTurnSource> PatrolBends() const;
  navigation::PatrolWalks& WalkingCoverage() { return walks_; }
private:
  using DispatchKey=std::pair<std::uint64_t,std::uint64_t>;
  void UpdateDepartures(std::uint64_t tick);
  struct Route {
    People* actor=nullptr;
    Tank* tank=nullptr;
    std::uint64_t pointOrder=0;
    PointDuty duty=PointDuty::MoveTo;
    struct Guide {
      UnitId companion;
      GuideSpacing spacing;
      GuideStatus status;
      bool CanAdvance(const PhysicsWorld& world,BodyHandle self);
    };
    struct Follow {
      UnitId leader;
      double clearance;
      std::uint64_t nextProbe=0;
      unsigned slot=0;
      bool waiting=true;
    };
    std::optional<Follow> follow;
    std::optional<Guide> guide;
    PointMotion pointFailure=PointMotion::Blocked;
    bool Patrol() const { return actor && !pointOrder; }
    bool WalkingPrefix() const;
    bool AwaitingWheeledDetour(BodyHandle peer) const;
    UnitRoutine Routine() const;
    bool AtPoint(const PhysicsWorld& world,BodyHandle handle,Point3 position) const;
    std::optional<PointMotion> PointStatus(const PhysicsWorld& world,BodyHandle handle) const;
    double arrivalRadius=LegacyGroundPatrolRadius;
    KR_ObjectID Owner() const;
    int Previous() const;
    int Next() const;
    void SetNextPatrolNode(std::size_t node);
    void SetTrace();
    void RestartLeg();
    void KeepAuthoredMarker(std::size_t approach,const navigation::VehiclePathPoint& original);
    LegacyPeopleRoute source;
    std::vector<navigation::VehiclePathPoint> path;
    std::vector<std::optional<std::size_t>> nodes;
    std::optional<std::size_t> repeat;
    std::unique_ptr<navigation::GroundVehicleFollower> vehicle;
    std::optional<navigation::GroundBake> groundBake;
    std::optional<navigation::WheeledDetourSearch> detourSearch;
    std::optional<navigation::WalkerWallSearch> wallSearch;
    std::optional<navigation::WheeledMarkerSearch> markerSearch;
    std::optional<navigation::PatrolTurnCheck> patrolTurn;
    bool usingPatrolTurn=false;
    // Derived cache only. Phase comes from live state on every tick,
    // including the first one after restoring a slot.
    std::optional<bool> recordedCourse;
    std::optional<navigation::WheeledTurnaround> turnaround;
    std::optional<navigation::WheeledApproachSearch> steeringSearch;
    void CancelSearches() {
      groundBake.reset();
      detourSearch.reset();
      wallSearch.reset();
      markerSearch.reset();
      patrolTurn.reset();
      usingPatrolTurn=false;
      turnaround.reset();
      steeringSearch.reset();
    }
    navigation::HoverFollower hover;
    // Derived from the native heightfield. Archives retain the authored path.
    std::optional<std::size_t> fittedHoverMarker;
    double fittedHoverHeight=0;
    navigation::WaterFollower ship;
    BodyHandle blocker;
    navigation::VehicleObstruction bumper;
    std::map<UnitId,GroundObstacle> blockedBy;
    std::optional<navigation::GroundPassingPlace> passing;
    UnitId trafficOwner=0;
    int trafficNode=-1;
    unsigned passingLeg=0;
    Bounds waitingRegion{};
    std::vector<Bounds> waitingObstacles;
    MotionKind motion=MotionKind::Rigid;
    FlightProfile flight;
    std::vector<navigation::PlaneLeg> wingCourse;
    bool walkingChassis=false;
    double speed=0;
    std::size_t target=1;
    unsigned detourAttempts=0,detours=0;
    bool prepared=false,finished=false,blocked=false,trace=false;
    std::optional<DispatchKey> dispatch;
    std::uint64_t retryTick=0,progressTick=0,departure=0;
    double bestDistance=0;
  };
  using Routes=std::map<UnitId,Route>;
 public:
  class RestoredRoutes {
    friend class LegacyPeopleMovement;
    explicit RestoredRoutes(const LegacyPeopleMovement* target):target(target) {}
    const LegacyPeopleMovement* target;
    std::uint64_t tick=0;
    Routes routes;
   public:
    RestoredRoutes(RestoredRoutes&&)=default;
    RestoredRoutes& operator=(RestoredRoutes&&)=default;
  };
  std::vector<std::uint8_t> CaptureRoutes(std::uint64_t arenaFingerprint) const;
  std::optional<RestoredRoutes> PrepareRoutes(std::uint64_t arenaFingerprint,const std::vector<std::uint8_t>& bytes,
      const PhysicsWorld& candidate,const LegacyPhysicsSession::RestoredBindings& bindings) const;
  void CommitRoutes(RestoredRoutes&& prepared);
 private:
  PointMotion InstallPointOrder(const KR_ObjectID& id,const LegacyBodyBinding& binding,std::uint64_t sequence,
      Point3 destination,double radius,PointDuty duty,std::optional<Route::Follow> follow);
  void UpdateFollowing(Route& route,BodyHandle handle);
  void Prepare(Route& route,const LegacyBodyBinding& binding,BodyHandle handle,const navigation::GroundNavMesh* ready);
  void BuildWaypoints(Route& route,const LegacyBodyBinding& binding,const BodyDefinition& body,const BodyState& state);
  enum class Entry { Marker, MarkerRegion, FitTurn };
  struct MarkerFit {
    navigation::WheeledDetourSearch search;
    unsigned remaining=768;
    bool checked=false;
    std::optional<navigation::VehiclePathPoint> region;
  };
  void BuildRoute(Route& route,const LegacyBodyBinding& binding,BodyHandle handle,const navigation::GroundNavMesh* ready,
      Entry entry,MarkerFit& fit,const navigation::GroundNavigationError* failedCorridor=nullptr);
  void BeginThroughMarker(Route& route,BodyHandle handle,int incoming);
  void AdvanceThroughMarker(Route& route,BodyHandle handle);
  void BeginSteeringSearch(Route& route,BodyHandle handle);
  bool AdvanceSteeringSearch(Route& route,const LegacyBodyBinding& binding,BodyHandle handle);
  void Retry(Route& route,BodyHandle handle);
  static bool SameOrderNumber(double stored,double polled);
  void WaitForPassage(Route& route,BodyHandle handle);
  void QueueWheeledTurn(UnitId unit,const Route& route,std::map<UnitId,double>& limits) const;
  bool WaitAtWalkerSpur(const Route& route) const;
  bool TryEarlyPassage(Route& route,BodyHandle handle,bool onFirstStop=false);
  bool OfferPassingPlace(Route& yielding,BodyHandle handle,Route& driver,BodyHandle vehicle);
  bool YieldToDrivenChassis(Route& route,BodyHandle handle);
  bool BeginPassing(Route& route,BodyHandle handle,const navigation::GroundPassingPlace& place,int node,const char* driver);
  void SelectPassingPlace(Route& route,BodyHandle handle,const Route& driver,const GroundObstacle& footprint,bool turning);
  bool YieldToVehicle(Route& route,BodyHandle handle);
  bool TryResumeAfterPassing(Route& driver,BodyHandle vehicle,const Route& yielding,BodyHandle peer);
  const navigation::GroundNavMesh& RouteMesh(const BodyDefinition& body,navigation::GroundTileRect area,
      const navigation::GroundBakeSettings& settings);
  std::shared_ptr<const WorldDefinition> level_;
  navigation::GroundTileArchive archive_;
  LegacyPhysicsSession& session_;
  std::map<DispatchKey,unsigned> departures_;
  std::optional<navigation::PatrolRecording> recording_;
  navigation::PatrolWalks walks_;
  // The Arena reallocates object IDs on load. UnitId also defines the
  // evaluation order for interacting drivers before and after a checkpoint.
  Routes routes_;
  std::list<navigation::GroundNavMesh> meshes_;
};
}
