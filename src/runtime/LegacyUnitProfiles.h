#pragma once

#include "WorldGeometry.h"
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

class SimulationContext;
class KR_ObjectID;

namespace rr2nw::physics {

enum class LegacyUnitFamily { People, Tank, Vehicle, Taxi };
struct LegacyUnitKey {
  LegacyUnitFamily family;
  std::string name;
  // Snapshot-local occurrence among equal names, ordered by current object ID.
  // Legacy names repeat. This is NOT a persistent UnitId across load/rebuild.
  // Discard after roster changes; it carries no lifetime/generation token.
  std::uint32_t occurrence = 0;
};

// Source fields retain their legacy names and units. They are evidence for a
// calibrated controller table, not automatically usable PhysicsWorld settings.
struct LegacySourceNumber {
  std::string name;
  double value;
};
struct LegacyModelBounds {
  bool available = false;
  Point3 minimum{}, maximum{}, center{};
  double radius = 0, radiusFromOrigin = 0;
  std::uint32_t vertices = 0;
  std::uint32_t firstBaseBodies = 0;
  std::uint64_t vertexFingerprint = 0;
};
struct LegacyWheelSphere { Point3 center; double radius; };
struct LegacyUnitProfile {
  LegacyUnitKey key;
  std::int32_t liveOwner=-1; // Current Arena ID, invalidated when the Arena is rebuilt.
  std::int32_t liveSlot=-1,liveAttribute=-1;
  std::string attribute, model, linkedVehicleAttribute, linkedTaxiAttribute;
  // Describes the existing algorithm, never guesses wheels/tracks from a name.
  std::string motionSource, vesselProfile;
  std::vector<LegacySourceNumber> numbers;
  LegacyModelBounds bounds;
  Point3 subjectOrigin{}, modelOrigin{}; // World-space origins, before interpolation.
  bool freeParkingHeading=false; // The two-coordinate Taxi event omits the heading.
  std::optional<Point3> requestedParking; // XYZ from the original Taxi placement event.
  // Vehicle::Pos() is distinct from the subject origin: initial SetPos writes
  // the sphere center to its master, whereas ApplyStep later publishes the
  // head/view position. Neither is the occupied model's proved origin.
  Point3 vesselOrigin{};
  bool vesselOriginKnown = false;
  // The live CVesselWheels collision sphere, independent of subject, camera,
  // visual model and the defaults currently loaded from VESSELS.CFG.
  std::optional<LegacyWheelSphere> wheelSphere;
  Point3 legacyCollisionCenter{}; // Local center reported by IDynamicObject.
  double legacyCollisionRadius = 0, legacyInterfaceMass = 0;
  // Columns of the model-to-world rotation. Model forward is local -Z.
  Point3 modelRight{}, modelUp{}, modelBack{};
  Point3 forward{}; // world-space forward, equal to -modelBack
  // Vehicle has no rendered hull: its linked parked Taxi model does not prove
  // the occupied model origin. Its sphere center remains explicit above.
  bool modelOriginKnown = false;
  bool dead = false, notCreated = false;
};

const char* LegacyUnitFamilyName(LegacyUnitFamily family);
double LegacySourceValue(const LegacyUnitProfile& source,const char* field);
// Exact basis change from legacy model -Z forward to controller +Z forward.
Point3 LegacyModelToPhysicsLocal(Point3 point);

// Read-only, all-or-nothing source extraction. Throws with owner/field context
// for unknown families, mismatched real types, unresolved links or invalid data.
// A key resolves only in the exact current family roster. The builder reads the
// enumerated objects directly; it never resolves an owner by name alone.
// Geometry is the decoded highest-detail pose at the call boundary, not an
// animation envelope. Call at startup before rendering for a startup catalogue.
LegacyUnitProfile ExtractLegacyUnitProfile(
    SimulationContext& context, const LegacyUnitKey& key);
struct LegacyPeopleRoute {
  std::string name;
  std::vector<Point3> nodes;
  int previous=0,next=0,backSpaceNode=0;
  std::optional<std::size_t> repeatFrom;
  std::optional<double> pendingStartTime;
  double startDelay=0;
  bool moveScheduled=false;
};
LegacyPeopleRoute ReadLegacyPeopleRoute(SimulationContext& context,const LegacyUnitKey& key);
std::vector<LegacyUnitProfile> BuildLegacyUnitProfiles(SimulationContext& context);
LegacyUnitProfile ReadLiveUnitProfile(SimulationContext& context,const KR_ObjectID& id,LegacyUnitFamily family);
// Includes loaded attributes whose first owner is created later by a mission.
// Archetypes have geometry and settings but no live owner or placement.
std::vector<LegacyUnitProfile> BuildLegacyPeopleArchetypes(SimulationContext& context);
std::vector<LegacyUnitProfile> BuildLegacyTaxiArchetypes(SimulationContext& context);
std::vector<LegacyUnitProfile> BuildLegacyTankArchetypes(SimulationContext& context);
void WriteLegacyUnitProfileCatalog(
    std::ostream& output, const std::vector<LegacyUnitProfile>& profiles);

}  // namespace rr2nw::physics
