#pragma once
#include "PhysicsWorld.h"

namespace rr2nw::physics::archive { struct Writer; struct Reader; }
namespace rr2nw::navigation {
enum class VehiclePathUse { Destination, Transit, Retreat, PullForward, PlannedDestination, ForwardArc, ReverseArc };
struct VehicleRouteMarker {
  physics::Point3 position,localOffsetToCenter;
};
struct WalkerStep { physics::Point3 center; double heading; };
struct SteeringArc { physics::Point3 axleEnd; double heading,curvature; };
struct VehicleRetreatLane {
  physics::Point3 start,corner,end;
  double radius,bottomOffset,topOffset,exitLength;
};
struct VehiclePathPoint {
  physics::Point3 center;
  double radius,verticalTolerance;
  physics::SurfaceId requiredSurface=0;
  bool terrainOnly=false; // A terrain layer can span multiple native tile bodies.
  VehiclePathUse use=VehiclePathUse::Destination;
  std::optional<VehicleRouteMarker> marker; // Horizontal destination of the model origin.
  std::optional<WalkerStep> step; // Recovery pose for this traversal; the marker still owns arrival.
  std::optional<SteeringArc> arc; // Fitted reference for the fixed axle in the selected gear.
  physics::Point3 CenterAt(physics::Quaternion orientation) const;
  std::optional<double> ArrivalHeight(const physics::LegacyTerrain& terrain,physics::Point3 target) const;
  bool FitsArrivalHeight(const physics::LegacyTerrain& terrain,physics::Point3 parked,double targetHeight,
      physics::Point3 stanceUp={0,1,0}) const;
};
struct VehicleObstruction {
  physics::UnitId unit=0;
  physics::SurfaceId surface=0;
  bool behind=false;
};
std::optional<VehiclePathPoint> FindVehicleRetreat(const physics::PhysicsWorld& world,physics::BodyHandle handle,
    const physics::BodyDefinition& body,const physics::BodyState& state,VehicleObstruction blocker,bool terrainOnly=false);
std::optional<VehiclePathPoint> FindStraightPassingPlace(const physics::PhysicsWorld& world,physics::BodyHandle handle,
    const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course,bool forward,bool terrainOnly);
// A support estimate for choosing who offers to yield first. Never authorizes motion.
bool HasTrackedShoulder(const physics::PhysicsWorld& world,physics::BodyHandle handle,
    const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course,bool forward,bool terrainOnly);
// A belt drive may also reverse at an angle if the straight retreat
// leaves it in the priority lane. The returned point uses normal steering.
std::optional<VehiclePathPoint> FindTrackedPassingPlace(const physics::PhysicsWorld& world,physics::BodyHandle handle,
    const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course,bool terrainOnly);
// A walker can back into a confined marker after turning on a supported patch.
struct WalkerWallApproach { VehiclePathPoint turnSite; WalkerStep arrival; };
// Each sample checks at most one stance. A straight hull sweep can
// defer the attempt before the first support fit at a retreat site.
// No result can mean either a pending search or an exhausted search.
class WalkerWallSearch {
 public:
  static std::optional<WalkerWallSearch> Begin(const physics::PhysicsWorld& world,physics::BodyHandle handle,
      const physics::BodyDefinition& body,const physics::BodyState& state,const VehiclePathPoint& point);
  std::optional<WalkerWallApproach> Advance(const physics::PhysicsWorld& world,physics::BodyHandle handle,
      const physics::BodyDefinition& body,const VehiclePathPoint& point,unsigned samples);
  bool Finished() const { return turn_>headings; }
  void WriteState(physics::archive::Writer& out) const;
  static WalkerWallSearch ReadState(physics::archive::Reader& in,const physics::BodyDefinition& body,
      const VehiclePathPoint& point);
 private:
  WalkerWallSearch()=default;
  static constexpr unsigned headings=16;
  enum class Pass : std::uint8_t { Initial, Deferred, Exhaustive };
  Pass pass_=Pass::Initial;
  struct Trial;
  std::array<double,headings+1> Turns() const;
  Trial Plan(const VehiclePathPoint& point,double turn) const;
  physics::Point3 origin_{},away_{};
  double heading_=0,radius_=0,room_=0;
  unsigned turn_=0,back_=0,sample_=0;
  bool checkingArrival_=true,inset_=false;
  physics::Pose previous_;
};
std::optional<WalkerWallApproach> FindWalkerWallApproach(const physics::PhysicsWorld& world,physics::BodyHandle handle,
    const physics::BodyDefinition& body,const physics::BodyState& state,const VehiclePathPoint& point);
struct VehiclePathTraversal {
  std::size_t firstTarget=0;
  // After the last point, repeat this suffix. A period needs at least two
  // points; an absent repeatFrom requests a physical stop at the final point.
  std::optional<std::size_t> repeatFrom;
};
enum class VehicleFollowStatus { Driving, Arrived, Stalled, Invalid };
struct VehicleDriveDemand { double speed=0,steering=0,lateralSpeed=0; };
struct WalkerAim { double steering; bool holdPosition; };
// Tracks an ordered list of independently accepted world-space body centers.
// The caller owns path planning and ticks the physics world. A stalled path
// brakes the vehicle so the planner can supply a different approach.
struct RecordedLeg;
class GroundVehicleFollower {
  struct Cursor {
    std::size_t next=0;
    std::optional<std::size_t> previous;
    std::uint64_t progressTick=0;
    std::optional<std::uint64_t> updated;
    double bestDistance=0,shuntSteer=0;
    double markerBias=0; // Signed fraction of a through marker's radius on tracks.
    double bestPivotError=3.141592653589793;
    double bestShuntError=0; // Heading error for a wheeled arc, distance left for a track departure.
    physics::Point3 shuntPosition{};
    std::uint64_t shuntTick=0;
    bool alternateShunt=false;
    bool checkDeparture=true;
    bool reverseForClearance=false;
    bool reverse=false,chooseGear=true,shunting=false,repeating=false;
    VehicleObstruction obstacle;
    VehicleFollowStatus status=VehicleFollowStatus::Invalid;
  };
 public:
  class Checkpoint {
    friend class GroundVehicleFollower;
    Cursor cursor_;
    std::shared_ptr<const std::vector<VehiclePathPoint>> path_;
    std::uint64_t tick_=0;
  };
  // A driver can submit the same speed and steering request via the ordinary
  // player controls. Observations and collision queries still use the live body.
  GroundVehicleFollower(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal,VehicleDriveDemand& demand);
  GroundVehicleFollower(physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal={});
  ~GroundVehicleFollower();
  GroundVehicleFollower(const GroundVehicleFollower&)=delete;
  VehicleFollowStatus Update(std::optional<WalkerAim> weaponAim={},std::optional<double> turnLimit={},
      RecordedLeg* recorded=nullptr);
  VehicleFollowStatus Hold(double steering=0);
  // Patrol markers at a fork can lead down a single lane and back.
  std::optional<std::size_t> WalkerSpurExit(const std::vector<physics::Point3>& course,
      std::size_t previous,std::size_t entry,std::optional<std::size_t> repeat) const;
  // No limit off the approach, a speed in m/s while closing, zero to hold.
  std::optional<double> MergeSpeedLimit(physics::BodyHandle leader,physics::Point3 from,
      physics::Point3 marker,physics::Point3 exit,bool leaving) const;
  std::optional<double> TurnbackSpeedLimit(physics::BodyHandle leader,physics::Point3 marker,bool leaving) const;
  bool WaitAtSpur(physics::Point3 entry,const GroundVehicleFollower& other,bool inside) const;
  std::optional<VehicleRetreatLane> RetreatLane(double bodyRadius,physics::BodyHandle priority) const;
  bool Approaches(const VehicleRetreatLane& lane,physics::Point3 destination,double speed) const;
  bool HasClearApproach(const VehiclePathPoint& marker);
  // A missing polygon can leave a short physical lane outside the eroded
  // mesh. Only for a stationary point order with an identified floor.
  static bool CanApproachOffMesh(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const VehiclePathPoint& stop);
  bool OnRetreatTurn() const;
  VehicleFollowStatus ParkOutside(const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course);
  std::size_t Next() const { return cursor_.next; }
  const physics::ChassisProfile& Chassis() const { return chassis_; }
  const std::vector<VehiclePathPoint>& Path() const { return *path_; }
  bool AtDestination();
  bool Shunting() const { return cursor_.shunting; }
  VehicleObstruction Obstruction() const { return cursor_.obstacle; }
  Checkpoint Capture() const;
  // Restore the paired world snapshot first. Rebind this course to its UnitId.
  bool Restore(const Checkpoint& checkpoint);
  void WriteState(physics::archive::Writer& out) const;
  // Resolve the saved UnitId in the candidate before the owning world swaps it in.
  static std::unique_ptr<GroundVehicleFollower> ReadState(physics::archive::Reader& in,
      physics::PhysicsWorld& owner,const physics::PhysicsWorld& candidate,physics::UnitId expected);
 private:
  void Start();
  std::optional<double> TurnSpeedLimit(double distance) const;
  bool HasStraightFinish(const physics::BodyState& state,const physics::BodyDefinition& body);
  bool HasStraightLane(const physics::BodyState& state,const physics::BodyDefinition& body,
      const VehiclePathPoint& stop);
  struct ArrivalLayer {
    bool onLayer=false,acrossJoint=false;
    double lowest=0,highest=0;
    void Include(const physics::PhysicsWorld& world,const VehiclePathPoint& goal,double x,double z,double floor);
    bool Fits(const physics::PhysicsWorld& world,const VehiclePathPoint& goal,double x,double z) const;
  };
  bool FitsArrivalPlane(const physics::BodyState& state,const std::vector<physics::Point3>& changes,
      double rise,double tolerance) const;
  bool HasGradedApproach(const physics::BodyState& state,const physics::BodyDefinition& body,
      const VehiclePathPoint& goal);
  bool Submit(double speed,double steering,double lateralSpeed=0);
  GroundVehicleFollower(const physics::PhysicsWorld& owner,physics::BodyHandle vehicle,
      std::vector<VehiclePathPoint> points,double cruise,VehiclePathTraversal traversal,physics::Point3 start,
      physics::PhysicsWorld* motor,VehicleDriveDemand* demand);
  bool Configure(const physics::BodyDefinition& profile);
  const physics::PhysicsWorld& world_;
  physics::PhysicsWorld* motor_;
  VehicleDriveDemand* demand_;
  physics::BodyHandle vehicle_;
  std::shared_ptr<const std::vector<VehiclePathPoint>> path_;
  VehiclePathTraversal traversal_;
  std::vector<double> cornerSpeedSquared_,repeatSpeedSquared_;
  std::vector<physics::WheelState> wheels_;
  std::vector<double> rollerTravel_;
  physics::ChassisProfile chassis_;
  physics::MotionKind motion_=physics::MotionKind::Wheeled;
  bool amphibious_=false;
  std::optional<double> waterline_; // Surface boundary for this drive on this map.
  double turnRate_=0,brakeAcceleration_=0,slopeRadians_=0;
  physics::Point3 start_{};
  double cruise_=0;
  double halfWidth_=0;
  double turnClearance_=0;
  Cursor cursor_;
  VehicleFollowStatus Stop(VehicleFollowStatus status);
  bool CheckDepartureRoad(const physics::BodyState& state,const VehiclePathPoint& point);
  double SupportedStepDistance(const physics::BodyState& state,physics::Point3 tangent,double distance,
      const VehiclePathPoint* arrival=nullptr);
  void ReserveTurningRoom(const physics::Pose& pose,physics::Point3 goal,double reach,double headway,
      double& clearance,VehicleObstruction& obstacle) const;
  VehicleFollowStatus Drive(const physics::BodyState& state,double target,double steering,double speed,double sideTarget,
      VehicleDriveDemand* submitted=nullptr);
  enum class ArrivalSupport { Missing, Approach, Ready };
  ArrivalSupport CheckArrivalSupport(const VehiclePathPoint& point,const physics::BodyState& state,double targetHeight);
  bool FitsLoadedTyres(const physics::Pose& pose,double ride,double tolerance) const;
  bool FitsTerrainStance(const VehiclePathPoint& point,const physics::Pose& pose) const;
  bool BeginPivotDeparture(const physics::BodyState& state,physics::Point3 goal);
  double PivotDepartureSpeed(const physics::BodyState& state);
};
}
