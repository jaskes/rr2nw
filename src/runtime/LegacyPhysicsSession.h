#pragma once
#include "LegacyMovementProfiles.h"
#include <map>
#include <stdexcept>

class ct_Subject;
class Skin;

namespace rr2nw::physics {

struct LegacyBodyBinding {
  UnitId unit;
  LegacyUnitFamily family;
  // Local model COM for rendered units. The walking player uses a world-space
  // view offset from its upright collision sphere at this startup boundary.
  Point3 modelCOM{},viewOffset{};
  std::int32_t slot=-1,attribute=-1;
  double subjectToModelY=0,headingOffset=0,turnRate=0;
  bool published=false;
  Point3 publishedPosition{};
  Skin* drumSkin=nullptr;
};

struct LegacySpawnFailure : std::runtime_error {
  LegacySpawnFailure(const LegacyUnitProfile& source,SpawnStatus reason);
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
  // Apply one accepted spawn/despawn at the event boundary. Later spawns
  // reuse the immutable rest geometry captured when the level opened.
  void Activate(const LegacyUnitProfile& source);
  bool Remove(std::int32_t liveOwner);
  // Publish all accepted poses at one fixed-tick boundary, after validating
  // every current Arena owner. A freshly spawned owner has no prior pose.
  void Publish(double time);
  const LegacyBodyBinding* Binding(std::int32_t liveOwner) const;
  bool ReadPlayerView(std::int32_t liveOwner,Point3& view) const;
private:
  ct_Subject& ResolveOwner(std::int32_t id,const LegacyBodyBinding& binding) const;
  void BindDrumSkin(std::int32_t id,LegacyBodyBinding& binding) const;
  void ReleaseSkin(std::int32_t id,const LegacyBodyBinding& binding) const;
  PhysicsWorld world_;
  SimulationContext& context_;
  struct ModelTemplate { LegacyUnitFamily family; std::string model,motion; LegacyMovementProfile movement; };
  std::map<std::string,ModelTemplate> templates_;
  std::map<std::int32_t,LegacyBodyBinding> bindings_;
  UnitId nextUnit_=1;
  std::optional<std::uint64_t> publishedTick_;
  double publishedTime_=0;
};

}
