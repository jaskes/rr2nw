#include "LegacyUnitProfilesInternal.h"
#include <cmath>
#include <cstring>

#define LAST_H__VIEW
#include "game.h"
#include "scene.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include "obase/vehicle/vs_zav.h"

extern SEmvAttrs g_emvAttr0, g_emvAttr1, g_emvAttrDragon;
extern SWheelsAttrs g_walkAttr0, g_tankAttr1, g_tankAttr2, g_tankAttr3;
extern SWheelsAttrs g_tankAttr4, g_tankAttr5, g_dead;

namespace rr2nw::physics::legacy_profiles {
namespace {
void Wheels(LegacyUnitProfile& profile, const SWheelsAttrs& p) {
  if (p.eAccelControl != VAE_WHEELS_AC_THROTTLE && p.eAccelControl != VAE_WHEELS_AC_WALK)
    throw std::runtime_error("legacy unit profile: unknown Wheels acceleration mode");
  profile.motionSource = "Vehicle.CVesselWheels";
#define FIELD(member) Add(profile, "vessel." #member, p.member)
  FIELD(eAccelControl); FIELD(fMass); FIELD(fRadius); FIELD(g); FIELD(fHead);
  FIELD(bAllowStrafe); FIELD(bFollowInclination); FIELD(bAutoStop); FIELD(bJump);
  FIELD(bSwimming); FIELD(bFlyControl); FIELD(fMaxSpeed); FIELD(fMaxBackSpeed);
  FIELD(fForceageFactor); FIELD(fMaxStrafeSpeed); FIELD(fMaxStrafeTime); FIELD(fMaxSpeedTime); FIELD(fStopTime);
  FIELD(fMaxTurnSpeed); FIELD(fMaxTurnSpeedTime); FIELD(fTurnStopTime);
  FIELD(fFrictionFactor); FIELD(fSideFrictionFactor); FIELD(fBrakingFrictionFactor);
  FIELD(fSideStopTime); FIELD(fMaxClimbAngle); FIELD(fMinSlideAngle); FIELD(fStepUp);
  FIELD(fNormalRessoreWay); FIELD(fMaxRessoreWay); FIELD(fRessoreFrictionFactor);
  FIELD(fInclinationTime); FIELD(fInclFrictionFactor); FIELD(fMaxInclineAngle);
  FIELD(fSwimmingSpeed); FIELD(fSwimmingStrafeSpeed); FIELD(fSwimmingAccelTime);
  FIELD(fMaxJumpHeight); FIELD(fMaxJumpDist); FIELD(fJumpTimeOut);
  // Do not export solver caches (_f*). A retail zero response time produces
  // infinity there as an instantaneous clamp; it is not a new controller limit.
#undef FIELD
}
void Air(LegacyUnitProfile& profile, const SEmvAttrs& p) {
  switch (p.eGravityMode) {
    case VAE_EMV_GM_EMV: profile.motionSource = "Vehicle.CVesselEmv.Emv"; break;
    case VAE_EMV_GM_PLANE: profile.motionSource = "Vehicle.CVesselEmv.Plane"; break;
    default: throw std::runtime_error("legacy unit profile: unknown Emv gravity mode");
  }
#define FIELD(member) Add(profile, "vessel." #member, p.member)
  FIELD(eGravityMode); FIELD(fMass); FIELD(fRadius); FIELD(g);
  FIELD(fMaxSpeed); FIELD(fMaxBackSpeed); FIELD(fMaxSpeedTime);
  FIELD(fHorzStrafeSpeed); FIELD(fVertStrafeSpeed); FIELD(fMaxTurnSpeed);
  FIELD(fMaxTurnSpeedTime); FIELD(fMaxTurnStopTime); FIELD(fMaxRaiseSpeed);
  FIELD(fMaxRaiseSpeedTime); FIELD(fMaxRaiseStopTime); FIELD(fInclinationTime);
  FIELD(fInclineFrictionCoeff); FIELD(fMaxIncline); FIELD(fAxisRotTime);
  FIELD(fAxisRotFrictionCoeff); FIELD(fAxisRotControlCoeff);
  FIELD(RFront); FIELD(RSide); FIELD(RVert); FIELD(fMinFlyingSpeed);
  FIELD(fMaxFallSpeed); FIELD(fFallInclineTime); FIELD(fFallAngle);
  FIELD(fMaxPossibleHeight); FIELD(fGroundInclinationTime);
  FIELD(fGroundInclinationFrictionFactor); FIELD(fMinSlidingAngle); FIELD(fMaxSlidingSpeed);
#undef FIELD
}
}  // namespace

void VehicleAttribute(LegacyUnitProfile& profile, SimulationContext& context,
                      const std::string& name) {
  auto* attribute = dynamic_cast<AttributeVehicle*>(&Attribute(context, name));
  if (!attribute) throw std::runtime_error("legacy unit profile: wrong VehicleAttr type: " + name);
  profile.linkedVehicleAttribute = name;
  profile.vesselProfile = attribute->m_dynamic;
  ReadNumbers(profile, *attribute, {"m_type"},
      {"m_timeInc", "m_radius", "m_radius0", "m_centerOffsetY", "m_bornY",
       "m_outOfsX", "m_outOfsZ"});
  if (attribute->m_taxiName[0]) {
    profile.linkedTaxiAttribute = Name(context, attribute->m_taxiID);
    if (profile.linkedTaxiAttribute != attribute->m_taxiName)
      throw std::runtime_error("legacy unit profile: Vehicle Taxi reference mismatch");
  }
  const auto& dynamic = profile.vesselProfile;
  if (dynamic == "Emveshka") Air(profile, g_emvAttr0);
  else if (dynamic == "Emveshka1") Air(profile, g_emvAttr1);
  else if (dynamic == "Dragon") Air(profile, g_emvAttrDragon);
  else if (dynamic == "TankGenn0") Wheels(profile, g_walkAttr0);
  else if (dynamic == "TankGenn1") Wheels(profile, g_tankAttr1);
  else if (dynamic == "TankGenn2") Wheels(profile, g_tankAttr2);
  else if (dynamic == "TankGenn3") Wheels(profile, g_tankAttr3);
  else if (dynamic == "TankGenn4") Wheels(profile, g_tankAttr4);
  else if (dynamic == "TankGenn5") Wheels(profile, g_tankAttr5);
  else if (dynamic == "Dead") Wheels(profile, g_dead);
  else throw std::runtime_error("legacy unit profile: unknown vessel " + dynamic + " for " + name);
}

LegacyUnitProfile Vehicle(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* vehicle = dynamic_cast<::Vehicle*>(&object);
  if (!vehicle) throw std::runtime_error("legacy unit profile: " + key.name + " is not Vehicle");
  const double vesselMass = vehicle->VesselMass(); // Null-safe; getMatrix is not.
  if (!std::isfinite(vesselMass) || vesselMass <= 0)
    throw std::runtime_error("legacy unit profile: unresolved Vehicle vessel for " + key.name);
  LegacyUnitProfile profile;
  profile.key = key;
  profile.liveAttribute=vehicle->m_vehicleAttrID.id;
  profile.attribute = Name(context, vehicle->m_vehicleAttrID);
  VehicleAttribute(profile, context, profile.attribute);
  if (!profile.linkedTaxiAttribute.empty())
    LinkedTaxiGeometry(profile, context, profile.linkedTaxiAttribute);
  profile.subjectOrigin = Point(vehicle->getPosition());
  profile.vesselOrigin = Point(vehicle->Pos());
  profile.vesselOriginKnown = true;
  CFVector3 center;
  double radius=0;
  if (vehicle->ReadWheelSphere(center,radius)) profile.wheelSphere=LegacyWheelSphere{Point(center),radius};
  if (profile.wheelSphere.has_value()!=(profile.motionSource=="Vehicle.CVesselWheels"))
    throw std::runtime_error("legacy unit profile: active vessel disagrees with "+profile.vesselProfile);
  CFMatrix3x4 rotation;
  vehicle->getMatrix(rotation); // Transposes the vessel's view-space rotation.
  Orientation(profile, rotation);
  profile.legacyCollisionCenter = Point(vehicle->getCenter());
  profile.legacyCollisionRadius = vehicle->getRadius();
  profile.legacyInterfaceMass = vehicle->getMass();
  profile.dead = ::Vehicle::m_dead;
  Add(profile, "runtime.vesselMass", vesselMass);
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
