#pragma once
#include "LegacyTerrain.h"
#include <array>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>

namespace rr2nw::physics {
using UnitId = std::uint64_t;
using SurfaceId = std::uint32_t;
struct Quaternion { double x=0, y=0, z=0, w=1; };
Point3 RotateVector(Quaternion rotation,Point3 local);
Quaternion InterpolateRotation(Quaternion from,Quaternion to,double fraction);
struct Pose { Point3 position{0,0,0}; Quaternion rotation; };
struct BodyHandle { UnitId unit=0; std::uint64_t generation=0; };
struct Bounds {
  Point3 minimum,maximum;
  bool operator==(const Bounds& b) const {
    return minimum.x==b.minimum.x && minimum.y==b.minimum.y && minimum.z==b.minimum.z &&
        maximum.x==b.maximum.x && maximum.y==b.maximum.y && maximum.z==b.maximum.z;
  }
};
// Horizontal projection of an occupied body, in winding order. All four
// base points are at the bottom of its conservative vertical interval.
struct GroundObstacle {
  std::array<Point3,4> base{};
  double top=0;
  Bounds Envelope() const;
};

// A proved box whose caps may move in its fixed local basis. Zero extent on
// any axis means no collision, while retaining the surface's stable identity.
struct BoxSurfaceDefinition {
  Pose pose;
  Point3 halfExtents{0,0,0};
  double maximumPointSpeed=20;
};
struct BoxSurfaceUpdate { SurfaceId surface=0; Pose pose; Point3 halfExtents{0,0,0}; };
struct RigidSurfaceUpdate { SurfaceId surface=0; Pose pose; };
enum class SurfaceAnimationFailureReason { None, Occupied, Invalid, SpeedLimit, OutOfBounds };
struct SurfaceAnimationFailure { SurfaceAnimationFailureReason reason=SurfaceAnimationFailureReason::None; SurfaceId surface=0; };
// Shared validated matrix-to-pose conversion at the legacy boundary.
Pose PoseForPlacement(const StaticPlacement& placement);

struct WorldDefinition {
  StaticScene scene;
  LegacyTerrain terrain; // Empty for analytic fixtures.
  std::vector<BoxSurfaceDefinition> boxSurfaces;
  Bounds bounds{{0,-10000,-10000},{10000,10000,0}};
  std::string identity;
};

// Hull vertices are relative to the chosen COM. Wheeled/tracked bodies use
// suspension for support. Fixed drums use local +X axes and a common bottom
// tangent in the rest pose.
struct SupportDrum { double y,z,radius,halfWidth; };
struct VehicleHull;
std::shared_ptr<const VehicleHull> PrepareVehicleHull(const std::vector<std::vector<Point3>>& hulls,
    std::optional<std::array<SupportDrum,2>> rearAndFront=std::nullopt);
struct HullDisplacement { double volume; Point3 center; };
// Volume in cubic metres and local centre of buoyancy of the upright hull.
HullDisplacement DisplacementAtDraft(const VehicleHull& hull,double draft);
// The lowest vertices must include all four corners of a symmetric landing
// footprint. The full compound, including both skids, also collides in flight.
std::shared_ptr<const VehicleHull> PrepareSkidHull(const std::vector<std::vector<Point3>>& hulls);
// Irregular rigid landing gear bears on its actual sole vertices.
std::shared_ptr<const VehicleHull> PrepareLandingHull(const std::vector<std::vector<Point3>>& hulls);
// A rigid implement may share the vehicle weight with its sprung wheels.
std::shared_ptr<const VehicleHull> PrepareChassisHull(const std::vector<std::vector<Point3>>& hulls,
    std::size_t groundBearingPart);
// Solid foot plates may share load with the suspension on a crest.
std::shared_ptr<const VehicleHull> PrepareFootedHull(const std::vector<std::vector<Point3>>& hulls,
    std::initializer_list<std::size_t> footParts);
enum class ShapeKind { Box, Capsule, VehicleHull };
enum class MotionKind { Rigid, Character, Wheeled, Tracked, Hover, Plane, Boat, Drum, Fixed };
struct CharacterProfile {
  double speed=3.5, acceleration=14, slopeRadians=0.6981317007977318;
  double stepUp=0.3, stepDown=0.2;
  double maximumSpeedFactor=1.;
};
struct ChassisAxle {
  // For a pair, x is half the lateral spacing. A single wheel uses its signed x.
  Point3 attachment{0,0,0};
  double radius=0.5,width=0.2;
  bool single=false;
  unsigned WheelCount() const { return single ? 1u : 2u; }
  double WheelX(bool positive) const { return single || positive ? attachment.x : -attachment.x; }
};
struct ChassisProfile {
  static constexpr float WheelVelocityResponseSeconds=.25f;
  static constexpr float PadVelocityResponseSeconds=.25f;
  // Fraction of the mean belt speed added to one side and removed
  // from the other at full steering lock, except during a pivot.
  static constexpr double TrackSpeedSplit=.8;
  // Two to six distinct axles, rear to front. Individual height/radius/width;
  // wheels may extend beyond the hull. Placement proves effective COM support.
  std::vector<ChassisAxle> axles;
  // Articulated trailing soles carry weight without acting as fixed tyres.
  unsigned trailingSupportAxles=0;
  double SteeringWheelbase() const {
    return axles.back().attachment.z-axles.at(trailingSupportAxles).attachment.z;
  }
  // The planner and wheel controller refer to the midpoint of the fixed
  // axle and a virtual front wheel on the vehicle centreline.
  double MinimumTurnRadius() const;
  double SteeringLimit() const;
  double AxleSteerAngle(std::size_t index) const;
  double PadDriveAcceleration() const;
  double suspensionMinimum=0.15, suspensionMaximum=0.45, restCompression=0.15;
  double speed=8, reverseSpeed=5, acceleration=8, brakeAcceleration=20;
  double gravity=9.81;
  double steeringRadians=0.5235987755982988;
  double trackLateralFriction=0.5;
  bool articulatedPads=false; // Loaded feet or articulated tread sections apply traction at their contacts.
  std::optional<double> strafeSpeed; // Articulated feet may have a separate lateral speed.
  double pivotTurnRate=1;
  double slopeRadians=.6108652381980153;
  std::optional<double> stanceLeanRadians; // Additional body lean while powered feet bear on a slope.
  bool uprightOnFeet=false; // Independent biped legs level the torso while bearing on the ground.
  bool holdStraightHeading=false; // Differential steering keeps the ordered heading during a straight drive.
  bool canDriveSubmerged=false; // The chassis can travel on solid ground below the waterline.
  double boostFactor=1.; // Held drive boost from the occupied vessel profile.
};
bool IsChassis(MotionKind kind);
bool IsFlight(MotionKind kind);
bool SameChassis(const ChassisProfile& a,const ChassisProfile& b);
struct FlightProfile {
  double speed=30, reverseSpeed=15, strafeSpeed=30, climbSpeed=30;
  double acceleration=60, response=4, turnRate=1.5707963267948966, angularAcceleration=6;
  double gravity=9.81, minimumFlyingSpeed=10;
  bool liftingRotor=false; // Collective and cyclic govern the thrust of a lifting rotor.
  double RotorHorizontalAcceleration() const;
  double RotorAttitudeResponse() const;
};
// A rigid two-drum chassis turns through differential traction on the drums.
struct DrumProfile {
  double speed=6,reverseSpeed=5,acceleration=8,brakeAcceleration=20;
  double turnRate=.5,angularAcceleration=3,angularBrake=6;
  double slopeRadians=.6108652381980153,traction=2.1;
};
enum class FlightGround { Airborne, Touching, Supported };
struct WingControls {
  double loadFactor=1; // Signed acceleration perpendicular to the wing, in g.
  double rudder=0;     // Signed fraction of available slip-control force.
  bool operator==(const WingControls& other) const {
    return loadFactor==other.loadFactor && rudder==other.rudder;
  }
};
struct FlightIntent {
  // Local +Z forward, +X right, +Y up. A lifting rotor uses the level
  // heading frame and takes yaw from attitude; cyclic determines its tilt.
  Point3 velocity{0,0,0};
  Quaternion attitude;
  bool powered=true;
  std::optional<WingControls> wing; // Explicit bank and pitch in attitude, throttle target in velocity.z.
};
struct BoatProfile {
  double draft=0.5, minimumDepth=0.7;
  double speed=6, reverseSpeed=2, acceleration=8, response=4;
  double turnRate=0.8, angularAcceleration=3;
  double linearDrag=0.5, angularDrag=0.1;
  bool submersible=false;
};
struct BoatTrim {
  double immersion=0,target=0,maximum=0,beam=0;
  double reverseSpeed=0,acceleration=0,turnRate=0;
};
struct BoatEncounter {
  Point3 velocity;
  double seconds;
  UnitId unit;
};
enum class WaterObstacles { All, LevelOnly };
struct BodyContacts {
  std::vector<SurfaceId> surfaces;
  std::vector<UnitId> units;
};
struct HullOverlap {
  SurfaceId surface;
  UnitId unit;
  Point3 point;
  double depth;
};
struct SwimProfile {
  bool enabled=false;
  double speed=10, strafeSpeed=10, verticalSpeed=10, acceleration=20, response=4;
  double turnRate=1.5707963267948966, angularAcceleration=6;
  double referenceHeight=0, hysteresis=0.05;
};
struct BodyDefinition {
  UnitId unit=0;
  std::uint32_t profile=0;
  ShapeKind shape=ShapeKind::Box;
  // Box: half extents. Capsule: x=radius, y=half cylinder, z=radius.
  // A zero half cylinder uses a native sphere with the same radius.
  // VehicleHull uses its prepared geometry for extents and ground contact.
  Point3 dimensions{0.5,0.5,0.5};
  double mass=100, friction=0.6;
  MotionKind motion=MotionKind::Rigid;
  CharacterProfile character;
  ChassisProfile chassis;
  FlightProfile flight;
  BoatProfile boat;
  SwimProfile swim;
  std::shared_ptr<const VehicleHull> vehicleHull;
  DrumProfile drum;
};
// Complete local collision/suspension envelope available to a ground planner.
std::optional<Bounds> GroundVehicleBounds(const BodyDefinition& body);
enum class SpawnMode { Grounded, Airborne, Waterborne };
enum class SpawnStatus { Created, Invalid, DuplicateUnit, OutOfBounds, NoSupport, Occupied, Capacity };
struct SpawnRequest {
  BodyDefinition body;
  Pose pose;
  SpawnMode mode=SpawnMode::Grounded;
  // Explicit search band; marker height alone never selects a bridge layer.
  double supportMinimumY=0, supportMaximumY=0;
  double maximumSlopeRadians=0.6981317007977318;
  double maximumSupportGap=0.02;
  SurfaceId requiredSurface=0;
  bool terrainOnly=false;
  std::optional<double> centerSupportY; // Selected road level at the centre of the footprint.
  // For a walker step, try the previous up direction and pose.position.y
  // before solving the suspension again. The requested heading is fixed.
  std::optional<Point3> previousWalkerUp;
};
struct SpawnResult { SpawnStatus status=SpawnStatus::Invalid; BodyHandle body; SurfaceId surface=0; };
struct PlacementResult {
  SpawnStatus status=SpawnStatus::Invalid;
  // After ground/water fitting, the proposed pose is available even when
  // the subsequent bounds or volume check rejects it.
  Pose pose;
  SurfaceId surface=0;
  UnitId blockingUnit=0; // A live unit occupying the fitted hull, when identified.
  unsigned wheelCasts=0; // Suspension queries spent on this fit, including failed attempts.
};
// Rigid velocities are instantaneous native values. Character linearVelocity
// is observed world displacement / TickSeconds for the last completed tick,
// zero before its first tick; impulses do not rewrite this historical sample.
// It includes platform carry and stair corrections, not ballistic momentum.
struct BodyState { Pose pose; Point3 linearVelocity, angularVelocity; };
// Optional midpoint readback for a single isolated driver. Both substeps
// still execute in exactly the same order as in the populated client.
struct SoloDriverSample {
  BodyHandle actor;
  BodyState state;
  double speed=0,steering=0;
};
struct CharacterSupport {
  bool grounded=false;
  SurfaceId surface=0;
  Point3 point{0,0,0},normal{0,0,0},velocity{0,0,0};
};
struct FootStance {
  bool left=false,right=false,heel=false,toe=false;
  void Include(double x,double z) {
    left|=x<0; right|=x>0; heel|=z<0; toe|=z>0;
  }
  bool SpansBody() const { return left && right && heel && toe; }
};
struct WheelState {
  double rotation, angularVelocity, steering, suspensionLength;
  bool contact;
  SurfaceId surface=0; // Zero without a registered world support.
  bool bearing=false; // Loaded contact with upward reaction. A side impact is still a contact.
  Point3 forceArm{}; // World-space lever arm of the native suspension force.
  Point3 contactPoint{}; // World-space tyre or foot contact, valid when contact is true.
  Point3 contactNormal{}; // World-space normal at that contact.
};
// Registered traction contacts in the last native substep. Both IDs are
// zero if this drum has no drive contact. The chassis can still be resting
// on a crest. Equal nonzero IDs identify a single support surface.
struct DrumSupport {
  SurfaceId lowestId=0,highestId=0;
  // Relative inclination of road and chassis, divided by drum radius.
  // This approaches zero when the chassis is parallel to the road.
  float normalChangePerMetre=0;
  bool operator==(const DrumSupport& other) const {
    return lowestId==other.lowestId && highestId==other.highestId && normalChangePerMetre==other.normalChangePerMetre;
  }
};
struct WorldLimits { unsigned bodies=16384, pairs=32768, contacts=16384; };

// Opaque exact-backend checkpoint for this process/geometry identity. Disk save
// serialization and legacy gameplay transactions are separate integration work.
class WorldSnapshot {
 public:
  bool Empty() const { return !data_; }
 private:
  struct Data;
  std::shared_ptr<const Data> data_;
  friend class PhysicsWorld;
};

// Single-threaded simulation owner. All mutations occur between fixed ticks.
// No legacy pointers, Jolt types or unrestricted SetPosition escape this API.
class PhysicsWorld {
 public:
  static constexpr unsigned TicksPerSecond=40;
  static constexpr double TickSeconds=1.0/TicksPerSecond;
  static constexpr double ContactSkin=.001;
  // A road flush with the water plane has zero depth. Allow the same
  // millimetre of separation used for physical support queries.
  static constexpr bool FloorIsSubmerged(double floor,double waterline) {
    return waterline-floor>ContactSkin;
  }
  explicit PhysicsWorld(std::shared_ptr<const WorldDefinition> definition, WorldLimits limits={});
  ~PhysicsWorld();
  PhysicsWorld(const PhysicsWorld&)=delete;
  PhysicsWorld& operator=(const PhysicsWorld&)=delete;

  // Synchronous, independent read-only queries at one frozen tick boundary.
  // The owner consumes results in index order after every job has joined.
  unsigned QueryLanes() const;
  void ReadBatch(unsigned count,const std::function<void(unsigned)>& query) const;
  SpawnResult Spawn(const SpawnRequest& request);
  // Intentional script exit. Keep the same live body and heading, fit the
  // destination with its full profile, and clear motion only after admission.
  SpawnStatus PlaceAtExit(BodyHandle handle,Point3 center,double supportCeiling);
  // Read-only geometry/support check. Created means feasible, without creating
  // a body or reserving capacity. An existing request.body.unit is ignored.
  // A new grounded character also waits if one chassis encloses its
  // stance. Existing characters and level-only fits skip this spawn rule.
  PlacementResult CheckPlacement(const SpawnRequest& request) const;
  // Rank a possible wheeled turn on an already selected layer. A missing
  // estimate is inconclusive. Always use full placement before moving.
  std::optional<Pose> EstimateWheeledPose(const SpawnRequest& request) const;
  // Fit against the level and its mechanisms, independently of traffic.
  PlacementResult CheckLevelPlacement(const SpawnRequest& request) const;
  bool PlacementClearOfLevel(const SpawnRequest& request) const { return CheckLevelPlacement(request).status==SpawnStatus::Created; }
  // Find a grounded door-side exit. The returned request can be passed to
  // Spawn immediately. Both the passenger's path out and final volume must
  // be clear. The occupied vehicle remains present throughout the query.
  SpawnStatus FindPassengerExit(BodyHandle vehicle,const BodyDefinition& passenger,
      Point3 passengerCenterAtSeat,Point3 preferredLocalDirection,SpawnRequest& exit,
      SpawnMode mode=SpawnMode::Grounded) const;
  // Replace a destroyed carrier with its passenger at the cabin when every
  // door is obstructed. Other bodies and world geometry still block placement.
  SpawnResult ReleasePassengerAtSeat(BodyHandle carrier,const BodyDefinition& passenger,Point3 seat);
  bool Remove(BodyHandle handle);
  BodyHandle Find(UnitId unit) const;
  bool Read(BodyHandle handle, BodyState& state) const;
  bool ReadDefinition(BodyHandle handle,BodyDefinition& definition) const;
  // World-space occupied envelope for planning around a live body.
  bool ReadObstacle(BodyHandle handle,GroundObstacle& obstacle) const;
  // Last native character support, never COM-minus-height. Grounded requires
  // an allowed world surface; another Unit is not a support. Before the first
  // controller update this may be ungrounded even after a Grounded spawn.
  bool ReadCharacterSupport(BodyHandle handle,CharacterSupport& support) const;
  bool ReadVehicleGrounded(BodyHandle vehicle,bool& grounded) const;
  // Distinguishes first contact with a floor from a load-bearing landing.
  std::optional<FlightGround> ReadRotorGround(BodyHandle vehicle) const;
  bool CanReachCabin(BodyHandle passenger,BodyHandle vehicle,Point3 passengerCenterAtSeat,double activationDistance) const;
  // Test a finite segment against both sides of level surfaces and all bodies
  // except the participants. The second handle can be empty.
  bool ClearSegment(BodyHandle owner,BodyHandle other,Point3 from,Point3 to) const;
  bool ClearFireLine(BodyHandle shooter,BodyHandle target,Point3 muzzle,Point3 aim) const {
    return ClearSegment(shooter,target,muzzle,aim);
  }
  bool ApplyImpulse(BodyHandle handle, Point3 impulse);
  bool TurnFixedMount(BodyHandle handle,double radiansPerSecond);
  // World-space velocity intent; the character controller owns acceleration,
  // gravity and accepted position. Unsupported motion kinds reject the command.
  bool MoveCharacter(BodyHandle handle, Point3 desiredVelocity);
  // Magnitude of the stored horizontal intent, zero without a walking motor.
  double WalkingCommandSpeed(BodyHandle handle) const;
  BodyHandle BlockingWalkingContact(BodyHandle walker,Point3 direction) const;
  bool ClearCharacterSweep(BodyHandle handle,Point3 from,Point3 to) const;
  // Simulate a short grounded approach against the current scene without moving
  // live bodies. The caller shares a substep budget across departure candidates.
  bool PreviewWalkingApproach(BodyHandle walker,Point3 fittedCenter,unsigned& remainingSteps) const;
  // Follow one horizontal command until the first lower, dry landing.
  // A fitted departure tests a future stance from rest instead of using
  // the current position and velocity. Neither preview moves the walker.
  // Return the fitted end of the braking strip as a steering target.
  std::optional<Point3> PreviewWalkingDescent(BodyHandle walker,Point3 velocity,
      double minimumCenterY,double distance,std::optional<Point3> departure={}) const;
  // All character collision shapes are upright and rotationally symmetric.
  bool SetCharacterHeading(BodyHandle handle,double yaw);
  // Signed local forward speed; steering [-1,1], positive yaw turns +Z to +X.
  // Zero speed brakes. Tracks and drive drums can pivot with nonzero steering.
  // When boost is held, chassis speed and power scale from their nominal values.
  bool Drive(BodyHandle handle, double speed, double steering,double sideSpeed=0,bool boost=false);
  // Commanded local translation. A driver can request motion while physically blocked.
  bool ReadChassisTravel(BodyHandle handle,Point3& localVelocity) const;
  // The drive refuses a stationary pivot if another unit occupies its turning circle.
  bool CanPivotInTraffic(BodyHandle handle) const;
  bool BlocksChassisPivot(BodyHandle obstacle,BodyHandle vehicle) const;
  // Test the same unit interlocks after driving straight along the local Z axis.
  bool CanDriveToPivot(BodyHandle handle,double travel) const;
  // Check the initial step in body space against the live drive's traffic clearance.
  bool CanStartChassisTravel(BodyHandle handle,Point3 localTravel) const;
  // Wheeled vehicles test the hull and loaded tyre geometry against the
  // level, and the drive's full steering and suspension envelope against units.
  // Returns the distance to an opposing wall/unit, or abs(travel) if clear.
  // Turn curvature and continuation of the support layer are checked separately.
  bool ChassisHullClearance(BodyHandle handle,double travel,double maximumSlopeRadians,double& distance,
      UnitId* blockingUnit=nullptr,SurfaceId* blockingSurface=nullptr) const;
  // A planner may probe a fitted pose using the same shapes and clearance rules as the driver.
  bool ChassisHullClearance(BodyHandle handle,Point3 localTravel,double maximumSlopeRadians,double& distance,
      UnitId* blockingUnit=nullptr,SurfaceId* blockingSurface=nullptr,Point3* localNormal=nullptr,
      const Pose* from=nullptr,double margin=0) const;
  // Sweep the solid body between fitted poses. Walking support is checked separately.
  bool ClearHullMotion(BodyHandle handle,const Pose& from,const Pose& to,double clearance=0) const;
  bool ReadWheels(BodyHandle handle,std::vector<WheelState>& wheels) const;
  // Nominal braking in m/s², reduced for a descent shared by the loaded tyres.
  // Zero for an invalid wheel drive or a descent with no braking reserve.
  double WheelBrakingDeceleration(BodyHandle handle,bool reverse) const;
  // The optional geometry uses the same rear/front order as the contacts.
  bool ReadDrumSupports(BodyHandle handle,std::array<DrumSupport,2>& rearAndFront,
      std::array<SupportDrum,2>* geometry=nullptr) const;
  // Unwrapped angles about chassis-local +X, rear then front. Measured
  // against the actual support. An unloaded drum freewheels at its last
  // achieved angular speed. A new airborne drum starts at rest.
  bool ReadDrumRotation(BodyHandle handle,std::array<double,2>& rearAndFront) const;
  bool Fly(BodyHandle handle,const FlightIntent& intent);
  bool SteerHover(BodyHandle handle,Point3 worldVelocity,double heading);
  bool SteerHover(BodyHandle handle,Point3 worldVelocity,Quaternion attitude);
  // Linear COM translation with shortest-arc attitude interpolation.
  bool ClearHoverMotion(BodyHandle handle,const Pose& from,const Pose& to,double clearance=0) const;
  // With a fixed heading, sweep the actual hull. Otherwise reserve room for
  // all headings, so the pilot can turn in flight.
  bool ClearHoverLeg(BodyHandle handle,Point3 from,Point3 to,std::optional<double> heading={}) const;
  // Raise a free-flight patrol marker just enough for the turning hull and
  // its arrival margin above native terrain. Structures still block flight.
  Point3 FitHoverMarkerAboveTerrain(const BodyDefinition& body,Point3 center,double margin) const;
  // Shortest upright turn about the centre of mass, including intermediate poses.
  bool ClearHoverTurn(BodyHandle handle,Point3 center,double fromHeading,double toHeading) const;
  // Sweep the actual hull at an upright heading between two chart positions.
  // The waterline, draft and additional immersion determine the height.
  bool ClearWaterLeg(BodyHandle handle,Point3 from,Point3 to,double heading,double immersion=0,
      std::optional<double> arrivalImmersion={},WaterObstacles obstacles=WaterObstacles::All) const;
  bool ReadBoatTrim(BodyHandle handle,BoatTrim& trim) const;
  // Earliest overlap of the moving hull envelopes at their current waterlines.
  std::vector<BoatEncounter> BoatEncounters(BodyHandle ship,Point3 courseVelocity,double horizon,double sideMargin) const;
  // A traffic veto for recorded inputs. It never authorizes translation.
  bool ClearRecordedRoad(BodyHandle vehicle,double speed,double braking) const;
  // Can another vessel at this waterline reach the area swept during a pass?
  bool ClearBoatPassingArea(BodyHandle ship,UnitId oncoming,double reach,double seconds) const;
  // Last completed native contact step. Intended for inspection on a failure.
  bool ReadContacts(BodyHandle handle,BodyContacts& contacts,bool includeSurfaces=true) const;
  // Inspect a proposed pose using the same solid-body test as hover navigation.
  bool InspectHullOverlaps(BodyHandle handle,const Pose& pose,std::vector<HullOverlap>& contacts) const;
  // Lowest unit ID occupying the proposed chassis envelope, excluding self.
  // Zero means no known traffic. This does not certify the road or the pose.
  UnitId ChassisTrafficAt(BodyHandle handle,const Pose& pose) const;
  bool SetBoatImmersion(BodyHandle handle,double depth);
  // Neutral underwater motion for amphibious chassis. Character swimmers use
  // MoveCharacter in world coordinates. Commands never move the body directly.
  bool Swim(BodyHandle handle,Point3 localVelocity,double steering);
  bool ReadSwimming(BodyHandle handle,bool& swimming) const;
  SurfaceId SurfaceForPlacement(std::size_t placement) const;
  bool IsTerrainSurface(SurfaceId surface) const;
  // Choose terrain or the first supporting layer below the supplied top,
  // then include the height variation across the body's footprint.
  bool SelectGroundLayer(SpawnRequest& request,bool terrainOnly) const;
  const Bounds& WorldBounds() const;
  // Highest world-surface hit below the top of an explicit vertical band.
  // Unit bodies are excluded. A positive minimumUp rejects steep top faces.
  bool SampleDriveSurface(double x,double z,double minimumY,double maximumY,double& height,SurfaceId* surface=nullptr,
      SurfaceId requiredSurface=0,bool terrainOnly=false,double minimumUp=0,double* surfaceUp=nullptr,
      Point3* surfaceNormal=nullptr) const;
  // Cast the tyre at the projected wheel centre in X/Z, within the expected road height band.
  bool SampleTyreSupport(const ChassisAxle& wheel,Point3 axis,Point3 road,double band,double minimumUp,double& height) const;
  bool SampleWalkingFloor(double x,double z,double minimumY,double maximumY,double slopeRadians,
      double& height,SurfaceId* surface=nullptr) const;
  SurfaceId SurfaceForBox(std::size_t box) const;
  bool ReadSurface(SurfaceId surface,BodyState& state) const;
  bool ReadSurfaceBox(SurfaceId surface,Point3& halfExtents) const;
  bool ReadSurfaceObstacle(SurfaceId surface,GroundObstacle& obstacle) const;
  // Live solid mechanism envelopes intersecting a sector, in surface ID order.
  std::vector<Bounds> MovingSurfaceBounds(const Bounds& region) const;
  // A waiting ship also watches other bodies in its channel for departure.
  std::vector<Bounds> PassageObstacleBounds(const Bounds& region,UnitId ship) const;
  // Atomic guarded geometry change between ticks, at most once per surface
  // per tick. Fixed orientation; growth/motion requires a clear swept box.
  // Resizing never pushes a passenger/crushes an occupant. Occupancy holds the
  // authored phase; invalid input must be reported. Shrinking releases support.
  // Exact zero extents use a non-colliding shape, never a thin solid slab.
  bool TryResizeSurfaces(const std::vector<BoxSurfaceUpdate>& updates);
  // One mechanism's parts are accepted together, or none are changed. Rigid
  // parts receive next-tick targets; guarded box changes occur at this boundary.
  // Only Occupied represents a waitable obstruction. Other refusal reasons
  // must not silently stall a permanently invalid authored mechanism.
  bool TryAnimateSurfaces(const std::vector<RigidSurfaceUpdate>& rigid,
                          const std::vector<BoxSurfaceUpdate>& boxes,
                          SurfaceAnimationFailure* failure=nullptr);
  // Authored endpoint for the next fixed tick, interpolated through kinematic
  // velocity. Bounds surface-point speed by the placement's maximumPointSpeed
  // and angular speed by 20 rad/s; absent commands stop the surface.
  // Accepts only placements explicitly marked kinematic in WorldDefinition.
  // Rotation is refused when its conservative swept bounds are occupied by a
  // Unit below the surface's highest plane. An authored mechanism must hold its
  // animation on this refusal; horizontal yaw can carry top-plane passengers.
  bool MoveSurface(SurfaceId surface,const Pose& target);
  void Tick(SoloDriverSample* capture=nullptr); // Two 12.5 ms substeps. Throws on solver capacity failure.
  std::uint64_t TickNumber() const;
  std::size_t UnitCount() const;
  // Bind a derived navigation/query dataset to this exact immutable world.
  bool UsesDefinition(const std::shared_ptr<const WorldDefinition>& definition) const;
  std::shared_ptr<const WorldDefinition> Definition() const;
  WorldSnapshot Capture() const;
  // A disk checkpoint resolves the level's immutable body templates again
  // in the receiving process. Unit IDs and slot generations belong to the
  // saved world. The caller supplies the compatible game build identity.
  using BodyProfileLookup=std::function<std::optional<BodyDefinition>(std::uint32_t,std::uint64_t)>;
  // Cross-component checks inspect the fully restored candidate before it
  // replaces the live world. A rejected candidate invalidates no live handles.
  using RestoreCheck=std::function<bool(const PhysicsWorld&)>;
  std::vector<std::uint8_t> CaptureArchive(std::uint64_t buildIdentity) const;
  bool RestoreArchive(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,const BodyProfileLookup& lookup,
      const RestoreCheck& beforeCommit={});
  // Builds and validates a replacement before committing. Invalidates handles;
  // stable UnitIds remain and adapters must resolve them through Find().
  bool Restore(const WorldSnapshot& snapshot);
  bool SamePhysicalState(const WorldSnapshot& snapshot) const;

 private:
  PlacementResult PlacementIgnoring(const SpawnRequest& request,UnitId ignore,bool levelOnly=false) const;
  SpawnResult SpawnIgnoring(const SpawnRequest& request,UnitId ignore);
  struct Impl;
  explicit PhysicsWorld(std::unique_ptr<Impl> impl);
  bool Restore(const WorldSnapshot& snapshot,const RestoreCheck& beforeCommit);
  std::unique_ptr<Impl> impl_;
};
}
