#include "LegacyUnitProfilesInternal.h"
#include "obase/tank/Tank.h"

namespace rr2nw::physics::legacy_profiles {
LegacyUnitProfile TankArchetype(SimulationContext& context,const std::string& name) {
  auto* attr=dynamic_cast<AttributeTank*>(&Attribute(context,name));
  if (!attr) throw std::runtime_error("legacy unit profile: invalid TankAttr "+name);
  LegacyUnitProfile profile;
  profile.key={LegacyUnitFamily::Tank,name,0};
  profile.attribute=name;
  ReadNumbers(profile, *attr, {"m_type", "m_isCannon"},
      {"massa", "maxPower", "refriction", "maxSpeed", "minSpeed", "rotSpeed",
       "maxRotSpeed", "stopAngle", "stopRadius", "deaxelerate", "rotRefrict",
       "stopSpeed", "stopPower", "powerDeltaTime", "m_obstH", "m_radius", "m_mvTimeInc"});
  profile.motionSource = "Tank.model_drive";
  profile.model=attr->m_skin;
  Geometry(profile,SkinModel(context,profile.model));
  Add(profile,"effective.powerDelta",attr->powerDelta);
  return profile;
}
LegacyUnitProfile Tank(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* tank = dynamic_cast<::Tank*>(&object);
  if (!tank || !tank->m_attr)
    throw std::runtime_error("legacy unit profile: unresolved Tank " + key.name);
  auto profile=TankArchetype(context,Name(context,tank->m_tankAttrID));
  profile.key=key;
  profile.liveAttribute=tank->m_tankAttrID.id;
  if (&Attribute(context,profile.attribute)!=tank->m_attr)
    throw std::runtime_error("legacy unit profile: Tank attribute pointer disagrees with its ID");
  if (SkinModel(context, profile.model) != tank->m_skin.Model())
    throw std::runtime_error("legacy unit profile: Tank model reference mismatch");
  profile.subjectOrigin = Point(tank->getPosition());
  profile.modelOrigin = profile.subjectOrigin;
  profile.modelOriginKnown = true;
  CFMatrix3x4 rotation;
  tank->getMatrix(rotation); // Writes only this local matrix.
  Orientation(profile, rotation);
  profile.legacyCollisionCenter = Point(tank->getCenter());
  profile.legacyCollisionRadius = tank->getRadius();
  profile.legacyInterfaceMass = tank->getMass();
  profile.dead = tank->m_damage <= 0;
  Add(profile, "pose.heading", tank->m_angle);
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
