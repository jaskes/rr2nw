#include "LegacyUnitProfilesInternal.h"
#include "obase/people/People.h"
#include "obase/people/PeopleRouteMotion.h"
#include "kernel/h/context.h"
#include "i/route.i"
#include "message/peopmsg.h"
#include <cmath>

namespace rr2nw::physics::legacy_profiles {
LegacyPeopleRoute PeopleRoute(SimulationContext& context,KR_Object& object) {
  const auto* people=dynamic_cast<const ::People*>(&object);
  if (!people) throw std::runtime_error("route owner is not People");
  auto* route=static_cast<IRouteObject*>(context.queryInterface(people->m_routeID,IRouteObjectIID));
  if (!route) throw std::runtime_error("People route is unbound");
  const int count=route->GetNodeCnt();
  if (count<2 || people->m_previousRouteNode<0 || people->m_previousRouteNode>=count ||
      people->m_curNode<0 || people->m_curNode>=count) throw std::runtime_error("invalid active route segment");
  LegacyPeopleRoute result;
  result.name=Name(context,people->m_routeID);
  result.previous=people->m_previousRouteNode;
  result.next=people->m_curNode;
  result.backSpaceNode=people->m_startBackSpaceNode;
  const auto restart=PeopleRouteRestartNode(count,result.backSpaceNode);
  if (restart>=0) result.repeatFrom=std::size_t(restart);
  result.startDelay=people->m_startMoveDelay;
  KR_Event events[2];
  const auto pending=[&](int label) {
    const auto found=context.copyEvents(label,people->getObjectID(),events,2);
    if (found<0 || found>1) throw std::runtime_error("ambiguous People movement schedule");
    return found==1;
  };
  if (pending(pe_EV_STARTMOVE)) result.pendingStartTime=events[0].timeStamp;
  result.moveScheduled=pending(pe_EVC_MOVE);
  result.nodes.reserve(count);
  for (int i=0;i<count;++i) {
    const auto p=Point(route->GetNode(i));
    if (!(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))) throw std::runtime_error("nonfinite route node");
    result.nodes.push_back(p);
  }
  return result;
}
LegacyUnitProfile PeopleArchetype(SimulationContext& context,const std::string& name) {
  LegacyUnitProfile profile;
  profile.key = {LegacyUnitFamily::People,name,0};
  profile.attribute = name;
  auto& attribute = Attribute(context, profile.attribute);
  ReadNumbers(profile, attribute,
      {"m_onLand", "m_allwaysVertical", "m_isRaceCar", "m_smeshable"},
      {"m_timeInc", "m_speed", "m_rollSpeed", "m_addRoll", "m_centerHeight",
       "m_maxDeep", "m_enableRadius", "m_maxRadius", "m_axel0", "m_axel1",
       "m_axel2", "m_axel3", "m_maxOutDist"});
  if (!attribute.searchItem("m_skinName"))
    throw std::runtime_error("legacy unit profile: People model field missing");
  profile.model = attribute.get_str("m_skinName");
  switch (attribute.get_int("m_onLand")) {
    case 0: profile.motionSource = "People.NO_LAND"; break;
    case 1: profile.motionSource = "People.ON_LAND"; break;
    case 2: profile.motionSource = "People.ON_WATER"; break;
    case 3: profile.motionSource = "People.ON_OBJ"; break;
    default: throw std::runtime_error("legacy unit profile: unknown People movement mode for " + name);
  }
  Geometry(profile,SkinModel(context,profile.model));
  return profile;
}
LegacyUnitProfile People(SimulationContext& context, KR_Object& object, const LegacyUnitKey& key) {
  auto* people = dynamic_cast<::People*>(&object);
  if (!people || !PeopleAttributeExists(people->m_peopleAttrID))
    throw std::runtime_error("legacy unit profile: invalid People owner or attribute for " + key.name);
  auto profile=PeopleArchetype(context,Name(context,people->m_peopleAttrID));
  profile.key=key;
  profile.liveAttribute=people->m_peopleAttrID.id;
  if (SkinModel(context,profile.model)!=people->m_skin.Model())
    throw std::runtime_error("legacy unit profile: People model reference mismatch");
  profile.subjectOrigin = Point(people->getPosition());
  profile.modelOrigin = profile.subjectOrigin;
  profile.modelOrigin.y += LegacySourceValue(profile,"m_centerHeight");
  profile.modelOriginKnown = true;
  CFMatrix3x4 rotation;
  // Same rotation as People::render, with no render callback/interpolation.
  rotation.LoadIdentity().RotateOzL(people->m_rotateOz)
      .RotateOxL(people->m_rotateOx).RotateOyL(people->m_rotateOy);
  Orientation(profile, rotation);
  profile.legacyCollisionCenter = Point(people->getCenter());
  profile.legacyCollisionRadius = people->getRadius();
  profile.legacyInterfaceMass = people->getMass();
  profile.dead = people->m_killed != KILL_NONE;
  profile.notCreated = people->m_isNotCreate != 0;
  Add(profile, "pose.heading", people->m_hAngle);
  return profile;
}
}  // namespace rr2nw::physics::legacy_profiles
