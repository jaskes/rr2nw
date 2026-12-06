#include "LegacyPhysicsSession.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "obase/people/People.h"
#include "obase/taxi/Taxi.h"
#include "obase/tank/Tank.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"

namespace rr2nw::physics {
Point3 DriverEye(const StaticPlacement& model,const LegacyBodyBinding& binding) {
  auto eye=TransformPoint(model,{0,binding.seatHeight,0});
  eye.y-=binding.subjectToModelY;
  return eye;
}
namespace {
CFVector3 Vector(Point3 p) { return {p.x,p.y,p.z}; }
struct Publication {
  LegacyBodyBinding* binding=nullptr;
  ct_Subject* subject=nullptr;
  BodyState state{};
  CFMatrix3x4 orientation;
  CFVector3 position;
  CharacterSupport support{};
  bool swimming=false;
  Point3 eyeOffset{};
  double yaw=0,pitch=0,roll=0,gunYaw=0;
  std::array<double,2> drumAngles{};
};

double NextGunYaw(People& actor,const LegacyBodyBinding& binding,const BodyState& state) {
  if (!binding.published) return binding.gunYaw;
  double desired=0;
  CFVector3 aim,muzzle;
  bool hold=false;
  if (actor.trackPhysicalTarget(aim,hold,&muzzle)) {
    const auto target=aim-muzzle;
    const double lateral=target*Vector(RotateVector(state.pose.rotation,{1,0,0}));
    const double forward=target*Vector(RotateVector(state.pose.rotation,{0,0,1}));
    if (std::hypot(lateral,forward)<1e-6) return binding.gunYaw;
    desired=std::atan2(lateral,forward);
  }
  constexpr double circle=6.283185307179586;
  const double limit=std::abs(binding.turnRate)*PhysicsWorld::TickSeconds;
  const double step=std::remainder(desired-binding.gunYaw,circle);
  return std::remainder(binding.gunYaw+std::clamp(step,-limit,limit),circle);
}

void PrepareDriver(const PhysicsWorld& world,Publication& frame) {
  const auto& b=*frame.binding;
  const auto model=LegacyModelPlacement(frame.state.pose,b.modelCOM);
  for (unsigned r=0;r<3;++r) {
    for (unsigned c=0;c<3;++c) frame.orientation.m[r][c]=model.transform[r][c];
    frame.orientation.m[r][3]=0;
  }
  // Taxi subject -> model includes a world-Y drawing offset. The retail
  // seat height is measured along the vehicle's physical up direction.
  frame.position=Vector(DriverEye(model,b));
  if (!ct_Arena::containsSubjectPosition(frame.position) ||
      !world.ReadVehicleGrounded(world.Find(b.unit),frame.support.grounded) || !world.ReadSwimming(world.Find(b.unit),frame.swimming))
    throw std::runtime_error("invalid occupied vehicle pose");
}
void CommitDriver(Vehicle& player,Publication& frame) {
  player.PublishDriverState(frame.orientation,frame.position,Vector(frame.state.linearVelocity),frame.support.grounded,frame.swimming);
  const auto offset=frame.position-Vector(frame.state.pose.position);
  frame.binding->viewOffset={offset.x,offset.y,offset.z};
}
void PublishTank(Tank& actor,const BodyState& state,const CFVector3& previous,double time,double elapsed) {
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  actor.m_normal=Vector(RotateVector(state.pose.rotation,{0,1,0}));
  actor.m_angle=std::atan2(forward.z,forward.x);
  actor.m_speed=Vector(forward)*Vector(state.linearVelocity);
  actor.m_lastMovePos=previous;
  actor.m_lastMoveTimeStamp=time;
  actor.m_lastDeltaT=elapsed;
}
}

void LegacyPhysicsSession::PublishDriver(Vehicle& player,LegacyBodyBinding& binding,const BodyState& state) {
  Publication frame;
  frame.binding=&binding; frame.state=state;
  PrepareDriver(world_,frame);
  CommitDriver(player,frame);
}

void LegacyPhysicsSession::BindGunMount(std::int32_t id,LegacyBodyBinding& binding) const {
  auto& actor=static_cast<People&>(ResolveOwner(id,binding));
  if (actor.isShooter()) binding.gun=FindSkinGunMount(actor.m_askin);
}

void LegacyPhysicsSession::BindDrumSkin(std::int32_t id,LegacyBodyBinding& binding) const {
  auto& actor=static_cast<People&>(ResolveOwner(id,binding));
  binding.drumSkin=SkinWithDriveAxles(actor.m_askin,.9,-4.25,1.5,2.8);
  if (!binding.drumSkin)
    throw std::runtime_error("retail Roller lacks its two baseline axle modifiers");
}

void LegacyPhysicsSession::ReleaseSkin(std::int32_t id,const LegacyBodyBinding& binding) const {
  if ((!binding.drumSkin && !binding.gun.skin) || !binding.published || g_arena.getContext()!=&context_) return;
  const KR_ObjectID owner(id,binding.slot);
  auto* object=static_cast<KR_Object*>(context_.queryInterface(owner,IUnknownIID));
  auto* actor=dynamic_cast<People*>(object);
  if (actor && actor->m_vehicleAnimation.source && (actor->m_vehicleAnimation.source==binding.drumSkin ||
      actor->m_vehicleAnimation.source==binding.gun.skin))
    actor->m_vehicleAnimation.Release(actor->m_skin);
}

LegacyPhysicsSession::~LegacyPhysicsSession() {
  for (const auto& entry:bindings_) ReleaseSkin(entry.first,entry.second);
}

ct_Subject& LegacyPhysicsSession::ResolveOwner(std::int32_t owner,const LegacyBodyBinding& binding) const {
  if (g_arena.getContext()!=&context_) throw std::runtime_error("physics session no longer owns the Arena");
  const KR_ObjectID id(owner,binding.slot);
  auto* object=static_cast<KR_Object*>(context_.queryInterface(id,IUnknownIID));
  switch (binding.family) {
    case LegacyUnitFamily::Vehicle: {
      auto* actor=dynamic_cast<Vehicle*>(object);
      if (actor && actor->m_vehicleAttrID.id==binding.attribute && !Vehicle::m_dead) return *actor;
      break;
    }
    case LegacyUnitFamily::People: {
      auto* actor=dynamic_cast<People*>(object);
      if (actor && actor->m_peopleAttrID.id==binding.attribute && !actor->m_isNotCreate && actor->m_killed==KILL_NONE) return *actor;
      break;
    }
    case LegacyUnitFamily::Taxi: {
      auto* actor=dynamic_cast<Taxi*>(object);
      if (actor && actor->m_taxiAttrID.id==binding.attribute && actor->m_damage>0) return *actor;
      break;
    }
    case LegacyUnitFamily::Tank: {
      auto* actor=dynamic_cast<Tank*>(object);
      if (actor && actor->m_tankAttrID.id==binding.attribute && actor->m_damage>0) return *actor;
      break;
    }
  }
  throw std::runtime_error("missing or changed live physics owner "+std::to_string(owner));
}

void LegacyPhysicsSession::Publish(double time) {
  if (g_arena.getContext()!=&context_ || !std::isfinite(time))
    throw std::runtime_error("physics publication outside its Arena or time domain");
  const auto tick=world_.TickNumber();
  if (publishedTick_ && (tick!=*publishedTick_+1 || std::abs(time-publishedTime_-PhysicsWorld::TickSeconds)>1e-7))
    throw std::runtime_error("physics publication requires one fixed step since the last accepted pose");
  std::vector<Publication> ready;
  ready.reserve(bindings_.size());
  for (auto& entry:bindings_) {
    auto& binding=entry.second;
    auto& frame=ready.emplace_back();
    frame.binding=&binding;
    const auto handle=world_.Find(binding.unit);
    if (!world_.Read(handle,frame.state)) throw std::runtime_error("missing physical body at publication");
    frame.subject=&ResolveOwner(entry.first,binding);
    if (binding.parkedAttribute) PrepareDriver(world_,frame);
    else if (binding.family==LegacyUnitFamily::Vehicle) {
      auto* actor=static_cast<Vehicle*>(frame.subject);
      CFVector3 center;
      double radius=0;
      if (!actor->ReadWheelSphere(center,radius) || !world_.ReadCharacterSupport(handle,frame.support) ||
          !world_.ReadSwimming(handle,frame.swimming))
        throw std::runtime_error("walking player changed before physics publication");
      const auto offset=actor->Pos()-center;
      frame.eyeOffset={offset.x,offset.y,offset.z};
      frame.position=Vector(frame.state.pose.position)+offset;
    } else {
      const auto model=LegacyModelPlacement(frame.state.pose,binding.modelCOM);
      for (unsigned r=0;r<3;++r) {
        for (unsigned c=0;c<3;++c) frame.orientation.m[r][c]=model.transform[r][c];
        frame.orientation.m[r][3]=0;
      }
      frame.position={model.transform[0][3],model.transform[1][3]-binding.subjectToModelY,model.transform[2][3]};
      if (binding.family==LegacyUnitFamily::People) {
        auto& actor=*static_cast<People*>(frame.subject);
        if (binding.gun.skin) {
          if (!SkinMatchesSource(actor.m_askin,binding.gun.skin)) throw std::runtime_error("patrol gun skin changed before publication");
          frame.gunYaw=NextGunYaw(actor,binding,frame.state);
        }
        if (binding.drumSkin && (!SkinMatchesSource(actor.m_askin,binding.drumSkin) ||
            !world_.ReadDrumRotation(handle,frame.drumAngles)))
          throw std::runtime_error("physical axles changed before publication");
        frame.orientation.RestoreEuler(CFMatrix3x4::AXIS_OY,frame.yaw,CFMatrix3x4::AXIS_OX,frame.pitch,
            CFMatrix3x4::AXIS_OZ,frame.roll);
      }
    }
    if (!std::isfinite(frame.position.y) || !ct_Arena::containsSubjectPosition(frame.position))
      throw std::runtime_error("accepted pose is outside the Arena subject grid");
  }
  // Resolve every slot, attribute, body, transform and grid coordinate before
  // any setter updates the spatial index. The commit sends no Arena events.
  for (auto& frame:ready) {
    auto& binding=*frame.binding;
    if (binding.parkedAttribute) CommitDriver(*static_cast<Vehicle*>(frame.subject),frame);
    else if (binding.family==LegacyUnitFamily::Vehicle) {
      auto* actor=static_cast<Vehicle*>(frame.subject);
      actor->PublishWalkingState(Vector(frame.state.pose.position),Vector(frame.state.linearVelocity),
          frame.support.grounded,frame.support.grounded ? Vector(frame.support.normal) : CFVector3(0,1,0),frame.swimming);
      binding.viewOffset=frame.eyeOffset;
    } else {
      frame.subject->ct_Subject::setPosition(frame.position);
      if (binding.family==LegacyUnitFamily::People) {
        auto* actor=static_cast<People*>(frame.subject);
        actor->m_rotateOy=frame.yaw; actor->m_rotateOx=frame.pitch; actor->m_rotateOz=frame.roll;
        actor->m_hAngle=binding.headingOffset-1.5707963267948966-frame.yaw;
        actor->m_dir=Vector(frame.state.linearVelocity);
        actor->m_lastMovePos=binding.published ? Vector(binding.publishedPosition) : frame.position;
        actor->m_lastMoveTimeStamp=time;
        actor->m_lastMoveDeltaT=binding.published ? PhysicsWorld::TickSeconds : 0;
        if (binding.gun.skin) {
          binding.previousGunYaw=binding.gunYaw;
          binding.gunYaw=frame.gunYaw;
          actor->m_vehicleAnimation.PublishGun(binding.gun,actor->m_skin,binding.previousGunYaw,binding.gunYaw);
        }
        if (binding.drumSkin)
          actor->m_vehicleAnimation.Publish(*binding.drumSkin,actor->m_skin,-frame.drumAngles[1],-frame.drumAngles[0]);
      } else if (binding.family==LegacyUnitFamily::Tank) {
        PublishTank(*static_cast<Tank*>(frame.subject),frame.state,
            binding.published ? Vector(binding.publishedPosition) : frame.position,time,
            binding.published ? PhysicsWorld::TickSeconds : 0.);
      } else {
        auto* actor=static_cast<Taxi*>(frame.subject);
        actor->m_taxiDir=frame.orientation;
        actor->SetDir(frame.orientation);
      }
    }
    binding.published=true;
    binding.publishedPosition={frame.position.x,frame.position.y,frame.position.z};
  }
  publishedTick_=tick;
  publishedTime_=time;
}

void LegacyPhysicsSession::PlaceTank(Tank& actor,LegacyUnitProfile source,Point3 marker,double time) {
  source.modelOrigin=source.subjectOrigin=marker;
  const auto existing=Binding(source.liveOwner);
  if (existing) {
    const auto& model=templates_.at(source.attribute).movement;
    const auto request=GroundSpawnAtLegacyMarker(world_,source,model);
    if (!request) throw LegacySpawnFailure(source,SpawnStatus::NoSupport,nullptr,false);
    const auto placed=world_.PlaceAtExit(world_.Find(existing->unit),request->pose.position,*request->centerSupportY+.001);
    if (placed!=SpawnStatus::Created) throw LegacySpawnFailure(source,placed,&*request,false);
  } else Activate(source);
  auto& binding=bindings_.at(source.liveOwner);
  BodyState state;
  if (!world_.Read(world_.Find(binding.unit),state)) throw std::logic_error("missing placed Tank");
  const auto pose=LegacyModelPlacement(state.pose,binding.modelCOM);
  const CFVector3 position(pose.transform[0][3],pose.transform[1][3],pose.transform[2][3]);
  actor.ct_Subject::setPosition(position);
  PublishTank(actor,state,position,time,0);
  binding.published=true;
  binding.publishedPosition={position.x,position.y,position.z};
}

void LegacyPhysicsSession::ApplyTankOrders(const std::function<bool(UnitId)>& hasRoute) {
  for (const auto& [id,binding]:bindings_) {
    if (binding.family!=LegacyUnitFamily::Tank) continue;
    const auto& actor=static_cast<const Tank&>(ResolveOwner(id,binding));
    if (!actor.FixedMount() && hasRoute(binding.unit) && !actor.TurningToFire()) continue;
    const auto handle=world_.Find(binding.unit);
    // Arena headings increase from +X towards +Z. Positive physical yaw
    // turns from +Z towards +X.
    const double error=std::remainder(actor.m_angle-actor.m_needAng,2*3.14159265358979323846);
    const double rate=actor.m_attr->rotSpeed;
    const double yaw=std::clamp(2.*error,-rate,rate);
    const double speed=.5*actor.m_attr->maxSpeed*std::clamp(actor.m_needPow,0.,1.)*(std::max)(0.,std::cos(error));
    if (!(actor.FixedMount() ? world_.TurnFixedMount(handle,yaw) : world_.Drive(handle,speed,rate>0 ? yaw/rate : 0)))
      throw std::runtime_error("physical Tank rejected its motion order");
  }
}
}
