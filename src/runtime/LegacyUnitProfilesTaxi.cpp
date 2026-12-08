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

LegacyUnitProfile TaxiArchetype(SimulationContext& context,const std::string& name) {
  auto* attr=dynamic_cast<AttributeTaxi*>(&Attribute(context,name));
  if (!attr) throw std::runtime_error("legacy unit profile: invalid TaxiAttr "+name);
  LegacyUnitProfile profile;
  profile.key={LegacyUnitFamily::Taxi,name,0};
  profile.attribute=name;
  const auto vehicle=Name(context,attr->m_attrForVehicle);
  if (vehicle!=attr->m_attrForVehicleName)
    throw std::runtime_error("legacy unit profile: Taxi Vehicle reference mismatch");
  VehicleAttribute(profile,context,vehicle);
  profile.motionSource="Taxi.parked/"+profile.motionSource;
  profile.model=Name(context,attr->m_skinID);
  if (profile.model!=attr->m_skinName || SkinModel(context,profile.model)!=attr->m_cacheSkin)
    throw std::runtime_error("legacy unit profile: Taxi skin identity mismatch");
  Geometry(profile,attr->m_cacheSkin);
  Add(profile,"m_yOffset",attr->m_yOffset);
  return profile;
}

LegacyUnitProfile Taxi(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* taxi = dynamic_cast<::Taxi*>(&object);
  if (!taxi || !taxi->m_attr || !taxi->runtimeReady())
    throw std::runtime_error("legacy unit profile: unresolved Taxi " + key.name);
  auto profile=TaxiArchetype(context,Name(context,taxi->m_taxiAttrID));
  profile.key = key;
  profile.liveAttribute=taxi->m_taxiAttrID.id;
  if (&Attribute(context, profile.attribute) != taxi->m_attr)
    throw std::runtime_error("legacy unit profile: Taxi attribute pointer disagrees with its ID");
  if (Name(context,taxi->getAttributeForVehicle())!=profile.linkedVehicleAttribute)
    throw std::runtime_error("legacy unit profile: Taxi Vehicle reference mismatch");
  if (taxi->m_skin.Model()!=taxi->m_attr->m_cacheSkin)
    throw std::runtime_error("legacy unit profile: Taxi model reference mismatch");
  profile.subjectOrigin = Point(taxi->getPosition());
  profile.modelOrigin = profile.subjectOrigin;
  profile.modelOrigin.y += taxi->m_attr->m_yOffset;
  profile.modelOriginKnown = true;
  profile.freeParkingHeading=taxi->freeParkingHeading();
  STaxiDebugSpawnPlacement parking;
  if (taxi->inspectDebugSpawnPlacement(&parking) && parking.ready)
    profile.requestedParking=Point(parking.requestedPosition);
  // The dynamic interface exposes identity/up constants, not this parked pose.
  Orientation(profile, taxi->GetDir());
  profile.legacyCollisionCenter = Point(taxi->getCenter());
  profile.legacyCollisionRadius = taxi->getRadius();
  profile.legacyInterfaceMass = taxi->getMass();
  profile.dead = taxi->m_damage <= 0;
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
