#include "LegacyPhysicsSession.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
SpawnRequest PlayerSpawn(const LegacyUnitProfile& source,UnitId id) {
  if (source.attribute!="Vehicle.Attr.default" || source.vesselProfile!="TankGenn0" ||
      source.motionSource!="Vehicle.CVesselWheels" || !source.wheelSphere || !source.vesselOriginKnown)
    throw std::runtime_error("unsupported occupied vehicle: "+source.attribute);
  const auto& sphere=*source.wheelSphere;
  const auto value=[&](const char* field){ return LegacySourceValue(source,field); };
  SpawnRequest request;
  auto& body=request.body;
  body.unit=id; body.profile=3001;
  body.motion=MotionKind::Character;
  body.shape=ShapeKind::Capsule;
  body.dimensions={sphere.radius,0,sphere.radius};
  body.mass=value("runtime.vesselMass");
  body.character.speed=value("vessel.fMaxSpeed");
  body.character.acceleration=body.character.speed/value("vessel.fMaxSpeedTime");
  body.character.slopeRadians=value("vessel.fMaxClimbAngle")*3.14159265358979323846/180;
  body.character.stepUp=std::min(sphere.radius,value("vessel.fStepUp"));
  // Suspension travel belongs to the old wheel solver. A walking player who
  // leaves a ledge descends under gravity.
  body.character.stepDown=0;
  auto& swim=body.swim;
  swim.enabled=value("vessel.bSwimming")!=0;
  if (swim.enabled) {
    swim.speed=value("vessel.fSwimmingSpeed"); swim.strafeSpeed=value("vessel.fSwimmingStrafeSpeed");
    swim.verticalSpeed=swim.strafeSpeed;
    swim.acceleration=swim.speed/value("vessel.fSwimmingAccelTime");
  }
  const double yaw=std::atan2(source.forward.x,source.forward.z);
  request.pose={sphere.center,{0,std::sin(yaw*.5),0,std::cos(yaw*.5)}};
  request.supportMinimumY=sphere.center.y-sphere.radius-3;
  request.supportMaximumY=sphere.center.y-sphere.radius+2;
  request.maximumSlopeRadians=body.character.slopeRadians;
  return request;
}

std::optional<LegacyMovementProfile> PeopleTemplate(SimulationContext& context,const LegacyUnitProfile& source) {
  if (source.attribute=="peop.attr.vhl_roll") return PrepareLegacyRollerPlacement(context,source,1);
  if (source.attribute=="peop.attr.war_t07" || source.attribute=="peop.attr.Jeep.P1")
    return PrepareLegacyJeepPlacement(context,source,1);
  if (source.attribute=="peop.attr.war_t04" || source.attribute=="peop.attr.Robot.P2")
    return PrepareLegacyHeavyWalker(context,source,1);
  return SelectLegacyMovementProfile(source,1);
}
}

LegacySpawnFailure::LegacySpawnFailure(const LegacyUnitProfile& source,SpawnStatus reason)
    :std::runtime_error("physics spawn refused "+source.key.name+"/"+std::to_string(source.key.occurrence)+
        " ("+source.attribute+"), status="+std::to_string(int(reason))),owner(source.key),status(reason) {}

LegacyPhysicsSession::LegacyPhysicsSession(std::shared_ptr<const WorldDefinition> definition,SimulationContext& context)
    :world_(std::move(definition)),context_(context) {
  for (const auto& source:BuildLegacyPeopleArchetypes(context)) {
    if (auto profile=PeopleTemplate(context,source))
      templates_.emplace(source.attribute,ModelTemplate{source.key.family,source.model,source.motionSource,std::move(*profile)});
  }
  for (const auto& source:BuildLegacyUnitProfiles(context)) {
    if (source.key.family==LegacyUnitFamily::Taxi && !templates_.count(source.attribute))
      templates_.emplace(source.attribute,ModelTemplate{source.key.family,source.model,source.motionSource,PrepareLegacyParkedProfile(context,source,1)});
    if (!source.dead && !source.notCreated) Activate(source);
  }
}

void LegacyPhysicsSession::Activate(const LegacyUnitProfile& source) {
  if (source.liveOwner==-1 || source.liveSlot<0 || source.liveAttribute==-1 || source.dead || source.notCreated || !nextUnit_)
    throw std::runtime_error("invalid physical owner activation: "+source.key.name);
  LegacyBodyBinding binding{nextUnit_,source.key.family};
  binding.slot=source.liveSlot;
  binding.attribute=source.liveAttribute;
  ResolveOwner(source.liveOwner,binding);
  SpawnRequest request;
  if (binding.family==LegacyUnitFamily::Vehicle) {
    request=PlayerSpawn(source,binding.unit);
    walkingBody_=request.body;
    const auto eye=source.vesselOrigin,center=source.wheelSphere->center;
    binding.viewOffset={eye.x-center.x,eye.y-center.y,eye.z-center.z};
    standingViewOffset_=binding.viewOffset;
  } else {
    const auto it=templates_.find(source.attribute);
    if (it==templates_.end() || it->second.family!=binding.family || it->second.model!=source.model ||
        it->second.motion!=source.motionSource)
      throw std::runtime_error("missing physical template for "+source.key.name+"/"+source.attribute);
    const auto& profile=it->second.movement;
    if (profile.body.motion==MotionKind::Drum && binding.family==LegacyUnitFamily::People)
      BindDrumSkin(source.liveOwner,binding);
    binding.modelCOM=profile.modelCOM;
    binding.subjectToModelY=source.modelOrigin.y-source.subjectOrigin.y;
    if (binding.family==LegacyUnitFamily::Taxi) binding.seatHeight=LegacySourceValue(source,"m_bornY");
    if (binding.family==LegacyUnitFamily::People) {
      binding.headingOffset=LegacySourceValue(source,"m_addRoll");
      binding.turnRate=LegacySourceValue(source,"m_rollSpeed");
    }
    // People route nodes can be authored several metres above the walking
    // surface (3.8 m for the S25 soldiers). Keep the downward search bounded.
    const double below=binding.family==LegacyUnitFamily::People ? 5 : 3;
    request=GroundSpawnForLegacyModel(source,profile,source.modelOrigin.y-below,source.modelOrigin.y+2);
    request.body.unit=binding.unit;
  }
  const auto inserted=bindings_.emplace(source.liveOwner,binding);
  if (!inserted.second) throw std::runtime_error("duplicate physical owner activation: "+source.key.name);
  try {
    const auto result=world_.Spawn(request);
    if (result.status!=SpawnStatus::Created) throw LegacySpawnFailure(source,result.status);
  } catch (...) { bindings_.erase(inserted.first); throw; }
  ++nextUnit_;
}

bool LegacyPhysicsSession::Remove(std::int32_t liveOwner) {
  const auto it=bindings_.find(liveOwner);
  if (it==bindings_.end() || !world_.Remove(world_.Find(it->second.unit))) return false;
  if (it->second.parkedAttribute!=-1) drivenBody_.reset();
  ReleaseSkin(liveOwner,it->second);
  bindings_.erase(it);
  return true;
}

const LegacyBodyBinding* LegacyPhysicsSession::Binding(std::int32_t liveOwner) const {
  const auto found=bindings_.find(liveOwner);
  return found==bindings_.end() ? nullptr : &found->second;
}
bool LegacyPhysicsSession::ReadPlayerView(std::int32_t liveOwner,Point3& view) const {
  const auto* binding=Binding(liveOwner);
  BodyState state;
  if (!binding || binding->family!=LegacyUnitFamily::Vehicle || !world_.Read(world_.Find(binding->unit),state))
    return false;
  const auto p=state.pose.position,d=binding->viewOffset;
  view={p.x+d.x,p.y+d.y,p.z+d.z};
  return true;
}
}
