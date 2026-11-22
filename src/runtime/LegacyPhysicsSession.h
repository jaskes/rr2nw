#pragma once
#include "LegacyMovementProfiles.h"
#include <map>
#include <stdexcept>

namespace rr2nw::physics {

struct LegacyBodyBinding {
  UnitId unit;
  LegacyUnitFamily family;
  // Local model COM for rendered units. The walking player uses a world-space
  // view offset from its upright collision sphere at this startup boundary.
  Point3 modelCOM{},viewOffset{};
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
  PhysicsWorld& World() { return world_; }
  // Apply one accepted spawn/despawn at the event boundary. Later spawns
  // reuse the immutable rest geometry captured when the level opened.
  void Activate(const LegacyUnitProfile& source);
  bool Remove(std::int32_t liveOwner);
  const LegacyBodyBinding* Binding(std::int32_t liveOwner) const;
  bool ReadPlayerView(std::int32_t liveOwner,Point3& view) const;
private:
  PhysicsWorld world_;
  struct ModelTemplate { LegacyUnitFamily family; std::string model,motion; LegacyMovementProfile movement; };
  std::map<std::string,ModelTemplate> templates_;
  std::map<std::int32_t,LegacyBodyBinding> bindings_;
  UnitId nextUnit_=1;
};

}
