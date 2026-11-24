#pragma once
#include "LegacyMovementProfiles.h"
#include "kernel/h/Krtypes.h"
#include <map>
#include <optional>
#include <stdexcept>

class ct_Subject;
class Skin;
class Vehicle;

namespace rr2nw::physics {

struct LegacyModelTemplate { LegacyUnitFamily family; std::string model,motion; LegacyMovementProfile movement; };
using LegacyBodyTemplates=std::map<std::string,LegacyModelTemplate>;
LegacyBodyTemplates BuildLegacyBodyTemplates(SimulationContext& context,const std::vector<LegacyUnitProfile>& people,
    const std::vector<LegacyUnitProfile>& taxis);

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
};
Point3 DriverEye(const StaticPlacement& model,const LegacyBodyBinding& binding);
Point3 PassengerCenterAtSeat(const Pose& car,const LegacyBodyBinding& binding,Point3 viewOffset);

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
  // Apply one accepted spawn/despawn at the event boundary. Later spawns
  // reuse the immutable rest geometry captured when the level opened.
  bool Activate(const LegacyUnitProfile& source,bool waitForActor=false);
  bool Remove(std::int32_t liveOwner);
  // Publish all accepted poses at one fixed-tick boundary, after validating
  // every current Arena owner. A freshly spawned owner has no prior pose.
  void Publish(double time);
  const LegacyBodyBinding* Binding(std::int32_t liveOwner) const;
  bool ReadPlayerView(std::int32_t liveOwner,Point3& view) const;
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
