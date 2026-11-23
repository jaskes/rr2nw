#include "LegacyUnitProfilesInternal.h"
#define LAST_H__SCENE
#include "game.h"
#include "obase/taxi/Taxi.h"
#include "obase/taxi/TaxiSubjectState.h"
#include "kernel/h/context.h"

namespace rr2nw::physics::legacy_profiles {
void LinkedTaxiGeometry(LegacyUnitProfile& profile, SimulationContext& context,
                        const std::string& name) {
  auto* attribute = dynamic_cast<AttributeTaxi*>(&Attribute(context, name));
  if (!attribute || !attribute->m_cacheSkin)
    throw std::runtime_error("legacy unit profile: unresolved linked Taxi model " + name);
  profile.model = Name(context, attribute->m_skinID);
  if (profile.model != attribute->m_skinName || SkinModel(context, profile.model) != attribute->m_cacheSkin)
    throw std::runtime_error("legacy unit profile: linked Taxi skin identity mismatch");
  Geometry(profile, attribute->m_cacheSkin);
  Add(profile, "linked_taxi.m_yOffset", attribute->m_yOffset);
}

LegacyUnitProfile Taxi(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* taxi = dynamic_cast<::Taxi*>(&object);
  if (!taxi || !taxi->m_attr || !taxi->runtimeReady())
    throw std::runtime_error("legacy unit profile: unresolved Taxi " + key.name);
  LegacyUnitProfile profile;
  profile.key = key;
  profile.liveAttribute=taxi->m_taxiAttrID.id;
  profile.attribute = Name(context, taxi->m_taxiAttrID);
  if (&Attribute(context, profile.attribute) != taxi->m_attr)
    throw std::runtime_error("legacy unit profile: Taxi attribute pointer disagrees with its ID");
  const std::string vehicleAttribute = Name(context, taxi->getAttributeForVehicle());
  if (vehicleAttribute != taxi->m_attr->m_attrForVehicleName)
    throw std::runtime_error("legacy unit profile: Taxi Vehicle reference mismatch");
  VehicleAttribute(profile, context, vehicleAttribute);
  // Parked vehicles share source dynamics with their resolved VehicleAttr;
  // this does not select their new controller or enable a running engine.
  profile.motionSource = "Taxi.parked/" + profile.motionSource;
  profile.model = Name(context, taxi->m_attr->m_skinID);
  if (profile.model != taxi->m_attr->m_skinName || taxi->m_skin.Model() != taxi->m_attr->m_cacheSkin ||
      SkinModel(context, profile.model) != taxi->m_skin.Model())
    throw std::runtime_error("legacy unit profile: Taxi model reference mismatch");
  profile.subjectOrigin = Point(taxi->getPosition());
  profile.modelOrigin = profile.subjectOrigin;
  profile.modelOrigin.y += taxi->m_attr->m_yOffset;
  profile.modelOriginKnown = true;
  STaxiDebugSpawnPlacement parking;
  if (taxi->inspectDebugSpawnPlacement(&parking) && parking.ready)
    profile.requestedParking=Point(parking.requestedPosition);
  // The dynamic interface exposes identity/up constants, not this parked pose.
  Orientation(profile, taxi->GetDir());
  Geometry(profile, taxi->m_skin.Model());
  profile.legacyCollisionCenter = Point(taxi->getCenter());
  profile.legacyCollisionRadius = taxi->getRadius();
  profile.legacyInterfaceMass = taxi->getMass();
  profile.dead = taxi->m_damage <= 0;
  Add(profile, "m_yOffset", taxi->m_attr->m_yOffset);
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
