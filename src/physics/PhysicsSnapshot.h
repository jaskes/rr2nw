#pragma once
#include "PhysicsWorld.h"
#include "WaterMotion.h"
#include <Jolt/Physics/Body/BodyID.h>
#include <map>

namespace rr2nw::physics {
struct BoxSurfaceState {
  Point3 halfExtents;
  std::optional<std::uint64_t> updatedAt;
};

struct UnitRecord {
  BodyDefinition definition; JPH::BodyID body;
  std::uint64_t generation,poseResetTick;
  FlightIntent flight; BoatIntent boat; SwimIntent swim;
  bool swimming=false;
  float boatBuoyancy=0;
  double drumSpeed=0,drumSteer=0;
  double permittedSpeed=0,permittedSteer=0; // Recomputed before every native substep.
  std::array<DrumSupport,2> drumSupports{};
  std::array<double,2> drumRotation{};
  std::array<double,2> drumAngleStep{};
  std::array<JPH::Vec3,2> drumNormals{JPH::Vec3::sZero(),JPH::Vec3::sZero()}; // Substep scratch.
  std::optional<std::array<double,2>> rotorStation; // World X/Z of a hands-off hover.
  std::optional<double> straightHeading; // World azimuth held by differential steering.
};
struct SavedCharacter { UnitId unit; Point3 desired,measuredVelocity; std::string state; };
struct SavedChassis { UnitId unit; double speed,steering,sideSpeed; bool boost=false; };

struct WorldSnapshot::Data {
  std::shared_ptr<const WorldDefinition> definition;
  WorldLimits limits;
  std::vector<UnitRecord> units;
  std::vector<std::uint8_t> sequences;
  std::vector<SavedCharacter> characters;
  std::vector<SavedChassis> chassis;
  std::map<SurfaceId,std::optional<Pose>> surfaceTargets;
  std::map<SurfaceId,BoxSurfaceState> boxSurfaces;
  std::string backend;
  std::uint64_t tick=0;
  std::vector<std::uint8_t> Encode(std::uint64_t buildIdentity) const;
  bool Decode(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
      const PhysicsWorld::BodyProfileLookup& lookup);
};
}
