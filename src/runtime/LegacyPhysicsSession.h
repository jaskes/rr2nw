#pragma once
#include "LegacyMovementProfiles.h"
#include "obase/skin/SkinVehicleAnimation.h"
#include "kernel/h/Krtypes.h"
#include <map>
#include <functional>
#include <optional>
#include <stdexcept>

class ct_Subject;
class Skin;
class Vehicle;
class People;
class Tank;
struct SActiveWorldSnapshot;

namespace rr2nw::physics {

struct LegacyModelTemplate { LegacyUnitFamily family; std::string model,motion; LegacyMovementProfile movement; };
using LegacyBodyTemplates=std::map<std::string,LegacyModelTemplate>;
LegacyBodyTemplates BuildLegacyBodyTemplates(SimulationContext& context,const std::vector<LegacyUnitProfile>& people,
    const std::vector<LegacyUnitProfile>& taxis,const std::vector<LegacyUnitProfile>& tanks={});

struct LegacyBodyBinding {
  UnitId unit;
  LegacyUnitFamily family;
  // Local model COM for rendered units. The walking player uses a world-space
  // view offset from its upright collision sphere at this startup boundary.
  Point3 modelCOM{},viewOffset{};
  double soleY=0;
  bool terrainOnly=false;
  bool fixedGuideway=false;
  std::int32_t slot=-1,attribute=-1;
  double subjectToModelY=0,headingOffset=0,turnRate=0;
  double seatHeight=0;
  bool published=false;
  std::optional<KR_ObjectID> parkedAttribute; // Restore this Taxi variant on dismount.
  Point3 publishedPosition{};
  Skin* drumSkin=nullptr;
  SkinGunMount gun{};
  double previousGunYaw=0,gunYaw=0;
};
Point3 DriverEye(const StaticPlacement& model,const LegacyBodyBinding& binding);
Point3 PassengerCenterAtSeat(const PhysicsWorld& world,const Pose& car,const LegacyBodyBinding& binding,Point3 viewOffset,const BodyDefinition& passenger);

struct LegacySpawnFailure : std::runtime_error {
  LegacySpawnFailure(const LegacyUnitProfile& source,SpawnStatus reason,const SpawnRequest* request,bool clearOfLevel);
  LegacyUnitKey owner;
  SpawnStatus status;
};

// Construct between seance creation and the first animation update. The
// constructor either admits the complete active roster or destroys its
// private world. No legacy state is published during construction.
class LegacyPhysicsSession {
public:
  LegacyPhysicsSession(std::shared_ptr<const WorldDefinition> definition,SimulationContext& context);
  ~LegacyPhysicsSession();
  PhysicsWorld& World() { return world_; }
  const PhysicsWorld& World() const { return world_; }
  PhysicsWorld::BodyProfileLookup ProfilesForRestore() const;
  class RestoredBindings {
    friend class LegacyPhysicsSession;
    explicit RestoredBindings(const LegacyPhysicsSession* target):target(target) {}
    const LegacyPhysicsSession* target;
    struct Axles {
      People* owner;
      Skin* skin;
      std::array<double,2> previous,current;
      double previousWeight;
    };
    std::vector<Axles> axles;
    std::map<std::int32_t,LegacyBodyBinding> bindings;
    std::optional<BodyDefinition> drivenBody;
    Quaternion flightTarget{};
    UnitId nextUnit=0;
    std::uint64_t tick=0;
    double time=0;
  public:
    RestoredBindings(RestoredBindings&&)=default;
    RestoredBindings& operator=(RestoredBindings&&)=default;
    struct RouteOwner { People* actor; Tank* tank; bool guideway; };
    std::map<UnitId,RouteOwner> RouteOwners() const;
  };
  std::vector<std::uint8_t> CaptureBindings(const SActiveWorldSnapshot& arena) const;
  void ValidatePublishedPositions() const;
  // Resolve the reconstructed Arena owners against the staged physical world.
  // Commit only after the paired world and the other level components validate.
  std::optional<RestoredBindings> PrepareBindings(const SActiveWorldSnapshot& arena,
      const std::vector<std::uint8_t>& bytes,const PhysicsWorld& candidate) const;
  void CommitBindings(RestoredBindings&& prepared);
  // Apply one accepted spawn/despawn at the event boundary. Later spawns
  // reuse the immutable rest geometry captured when the level opened.
  bool Activate(const LegacyUnitProfile& source,bool waitForActor=false);
  void PlaceTank(Tank& actor,LegacyUnitProfile source,Point3 marker,double time);
  void ApplyTankOrders(const std::function<bool(UnitId)>& hasRoute);
  bool Remove(std::int32_t liveOwner);
  // Publish all accepted poses at one fixed-tick boundary, after validating
  // every current Arena owner. A freshly spawned owner has no prior pose.
  void Publish(double time);
  const LegacyBodyBinding* Binding(std::int32_t liveOwner) const;
  bool ReadPlayerView(std::int32_t liveOwner,Point3& view) const;
  bool FriendlyDriverCourse(BodyHandle driver,UnitId obstacle,const KR_ObjectID& commander,Point3& direction) const;
  bool CanBoard(const Vehicle& player,const KR_ObjectID& taxi) const;
  void Board(Vehicle& player,const KR_ObjectID& taxi);
  bool Dismount(Vehicle& player,double time);
  bool Eject(Vehicle& player,double time,bool destroyed=true);
  bool PlaceAtExit(Vehicle& player,Point3 viewpoint);
  void ApplyDriverInput(Vehicle& player,double time);
private:
  void PublishDriver(Vehicle& player,LegacyBodyBinding& binding,const BodyState& state);
  void PublishReleasedPassenger(Vehicle& player,BodyHandle foot,const StaticPlacement& model,Point3 velocity);
  BodyDefinition walkingBody_;
  Point3 standingViewOffset_{};
  std::optional<BodyDefinition> drivenBody_;
  Quaternion flightTarget_{};
  ct_Subject& ResolveOwner(std::int32_t id,const LegacyBodyBinding& binding) const;
  void BindGunMount(std::int32_t id,LegacyBodyBinding& binding) const;
  void BindDrumSkin(std::int32_t id,LegacyBodyBinding& binding) const;
  void ReleaseSkin(std::int32_t id,const LegacyBodyBinding& binding) const;
  PhysicsWorld world_;
  SimulationContext& context_;
  LegacyBodyTemplates templates_;
  std::map<std::int32_t,LegacyBodyBinding> bindings_;
  UnitId nextUnit_=1;
  std::optional<std::uint64_t> publishedTick_;
  double publishedTime_=0;
};

}
