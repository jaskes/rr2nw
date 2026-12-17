#pragma once
#include "LegacyUnitProfiles.h"
#include "PhysicsWorld.h"
#include <optional>

namespace rr2nw::physics {
inline constexpr double LegacyAirMarkerRadius=.55;
inline constexpr double LegacyGroundPatrolRadius=1.;
inline constexpr double LegacyGroundPatrolVerticalTolerance=.8;
SpawnRequest LegacyPlayerSpawn(const LegacyUnitProfile& source,UnitId id,const PhysicsWorld& world);
struct LegacyMovementProfile {
  const char* name;
  BodyDefinition body;
  Point3 modelCOM; // Chosen physical center in the legacy model's local basis.
  double soleY=0;  // Local model height at ground contact in the rest pose.
  bool fixedGuideway=false;
};

// Initial, explicitly selected real-model profiles. Call against the decoded
// baseline before renderer animation mutates its shared vertices. This maps
// geometry/control settings only; it never activates a hidden/dead legacy unit.
// Unknown identities return nullopt; changed known assets/settings throw.
std::optional<LegacyMovementProfile> SelectLegacyMovementProfile(
    const LegacyUnitProfile& source,UnitId unit);

// Parked and mission versions of the retail Roller share rigid geometry. This
// supplies both the parked hull and the mission guide's contact-driven motor.
LegacyMovementProfile PrepareLegacyRollerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
// Three decoded blocking assemblies and four cylinder tyre contacts.
LegacyMovementProfile PrepareLegacyJeepPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyTrackedPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyWalkerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyCrawlerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyCartPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
std::optional<LegacyMovementProfile> SelectLegacyRoadVehicle(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyRaceBarrier(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyShipPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyHighwayGroundPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
std::optional<LegacyMovementProfile> SelectLegacyHoverPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
LegacyMovementProfile PrepareLegacyParkedProfile(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
std::optional<LegacyMovementProfile> SelectLegacyParkedProfile(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit);
std::optional<LegacyMovementProfile> ShareLegacyChassis(SimulationContext& context,
    const LegacyUnitProfile& source,const LegacyUnitProfile& donor,const LegacyMovementProfile& rig);
LegacyMovementProfile PrepareLegacyFixedGun(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit);

// Exact model(-Z forward) <-> body(+Z forward) mapping. Grounded placement may
// subsequently change body height; publish the accepted body pose through the
// inverse mapping, never by copying the old subject position over physics.
Pose PhysicsPoseForLegacyModel(const LegacyUnitProfile& source,Point3 modelCOM);
StaticPlacement LegacyModelPlacement(const Pose& bodyPose,Point3 modelCOM);
// A grounded spawn requests horizontal heading. Support fitting owns pitch,
// roll and final height, including for a source already inclined by legacy.
SpawnRequest GroundSpawnForLegacyModel(const LegacyUnitProfile& source,const LegacyMovementProfile& profile,
    double minimumY,double maximumY);
// Retail ground patrols locate the subject, which can be offset from its chassis.
// Follow the support beneath the marker to the mass centre, including across mesh seams.
bool SampleLegacyPatrolFloor(const PhysicsWorld& world,Point3 marker,Point3 center,const BodyDefinition& body,
    double rideHeight,double& floor,SurfaceId* surface=nullptr);
std::optional<SpawnRequest> FindParkingPlace(const PhysicsWorld& world,const SpawnRequest& request,Point3 origin,SurfaceId support);
std::optional<SpawnRequest> FitPatrolStart(const PhysicsWorld& world,const SpawnRequest& request,Point3 marker,Point3 modelCOM);
SpawnRequest WaterSpawnForLegacyModel(const LegacyUnitProfile& source,const LegacyMovementProfile& profile);
std::optional<SpawnRequest> GroundSpawnAtLegacyMarker(const PhysicsWorld& world,const LegacyUnitProfile& source,
    const LegacyMovementProfile& profile);
}
