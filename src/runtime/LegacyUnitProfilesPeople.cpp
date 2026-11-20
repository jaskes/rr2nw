#include "LegacyUnitProfilesInternal.h"
#include "obase/people/People.h"
#include "kernel/h/context.h"

namespace rr2nw::physics::legacy_profiles {
LegacyUnitProfile People(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* people = dynamic_cast<::People*>(&object);
  if (!people) throw std::runtime_error("legacy unit profile: " + key.name + " is not People");
  if (!PeopleAttributeExists(people->m_peopleAttrID))
    throw std::runtime_error("legacy unit profile: invalid PeopleAttr owner for " + key.name);
  LegacyUnitProfile profile;
  profile.key = key;
  profile.attribute = Name(context, people->m_peopleAttrID);
  auto& attribute = Attribute(context, profile.attribute);
  ReadNumbers(profile, attribute,
      {"m_onLand", "m_allwaysVertical", "m_isRaceCar", "m_smeshable"},
      {"m_timeInc", "m_speed", "m_rollSpeed", "m_addRoll", "m_centerHeight",
       "m_maxDeep", "m_enableRadius", "m_maxRadius", "m_axel0", "m_axel1",
       "m_axel2", "m_axel3", "m_maxOutDist"});
  if (!attribute.searchItem("m_skinName"))
    throw std::runtime_error("legacy unit profile: People model field missing");
  profile.model = attribute.get_str("m_skinName");
  if (SkinModel(context, profile.model) != people->m_skin.Model())
    throw std::runtime_error("legacy unit profile: People model reference mismatch");
  switch (attribute.get_int("m_onLand")) {
    case 0: profile.motionSource = "People.NO_LAND"; break;
    case 1: profile.motionSource = "People.ON_LAND"; break;
    case 2: profile.motionSource = "People.ON_WATER"; break;
    case 3: profile.motionSource = "People.ON_OBJ"; break;
    default: throw std::runtime_error("legacy unit profile: unknown People movement mode for " + key.name);
  }
  profile.subjectOrigin = Point(people->getPosition());
  profile.modelOrigin = profile.subjectOrigin;
  profile.modelOrigin.y += attribute.get_double("m_centerHeight");
  profile.modelOriginKnown = true;
  CFMatrix3x4 rotation;
  // Same rotation as People::render, with no render callback/interpolation.
  rotation.LoadIdentity().RotateOzL(people->m_rotateOz)
      .RotateOxL(people->m_rotateOx).RotateOyL(people->m_rotateOy);
  Orientation(profile, rotation);
  Geometry(profile, people->m_skin.Model());
  profile.legacyCollisionCenter = Point(people->getCenter());
  profile.legacyCollisionRadius = people->getRadius();
  profile.legacyInterfaceMass = people->getMass();
  profile.dead = people->m_killed != KILL_NONE;
  profile.notCreated = people->m_isNotCreate != 0;
  Add(profile, "pose.heading", people->m_hAngle);
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
