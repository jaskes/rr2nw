#include "LegacyPhysicsSession.h"
#define LAST_H__SCENE
#include "game.h"
#include "obase/taxi/Taxi.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include <cmath>

namespace rr2nw::physics {
namespace {
CFMatrix3x4 ModelDirection(const StaticPlacement& model) {
  CFMatrix3x4 direction;
  for (unsigned r=0;r<3;++r) {
    for (unsigned c=0;c<3;++c) direction.m[r][c]=model.transform[r][c];
    direction.m[r][3]=0;
  }
  return direction;
}
Quaternion Multiply(Quaternion a,Quaternion b) {
  return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
          a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
Quaternion Yaw(double angle) { return {0,std::sin(.5*angle),0,std::cos(.5*angle)}; }
double Heading(Quaternion q) {
  const auto nose=RotateVector(q,{0,0,1});
  return std::atan2(nose.x,nose.z);
}
}

bool LegacyPhysicsSession::FriendlyDriverCourse(BodyHandle driver,UnitId obstacle,const KR_ObjectID& commander,Point3& direction) const {
  if (!drivenBody_ || drivenBody_->unit!=driver.unit || !g_vehicle || !g_vehicle->isFriend(commander)) return false;
  Point3 travel;
  BodyState state;
  if (!world_.ReadChassisTravel(driver,travel) || !world_.Read(driver,state)) return false;
  // Only request space from the first body actually in the driver's way.
  // The swept distance is one second of the current forward and strafe command.
  double gap=0;
  UnitId hit=0;
  if (std::hypot(travel.x,travel.z)<.1 || !world_.ChassisHullClearance(driver,travel,drivenBody_->chassis.slopeRadians,gap,&hit,nullptr) ||
      hit!=obstacle) return false;
  direction=RotateVector(state.pose.rotation,travel);
  return true;
}

Point3 PassengerCenterAtSeat(const PhysicsWorld& world,const Pose& car,const LegacyBodyBinding& binding,Point3 viewOffset,
    const BodyDefinition& passenger) {
  const auto eye=DriverEye(LegacyModelPlacement(car,binding.modelCOM),binding);
  Point3 center{eye.x-viewOffset.x,eye.y-viewOffset.y,eye.z-viewOffset.z};
  if (viewOffset.y<=0) return center;
  // The seated eye can be lower than the standing eye on a ramp. Reduce
  // its offset only as far as the capsule needs to clear the actual floor.
  const double radius=passenger.dimensions.x+PhysicsWorld::ContactSkin;
  const double minimumUp=std::cos(passenger.character.slopeRadians);
  const double low=center.y-passenger.dimensions.y-radius/minimumUp;
  double height=0,normalY=0;
  if (world.SampleDriveSurface(center.x,center.z,low,eye.y,height,nullptr,0,false,minimumUp,&normalY))
    center.y=MinMax(height+passenger.dimensions.y+radius/normalY,center.y,eye.y);
  return center;
}

bool LegacyPhysicsSession::CanBoard(const Vehicle& player,const KR_ObjectID& taxi) const {
  const auto id=player.getObjectID();
  const auto* foot=Binding(id.id);
  const auto* parked=Binding(taxi.id);
  if (!foot || !parked || drivenBody_ || foot->slot!=id.getCachePos() || parked->slot!=taxi.getCachePos() ||
      foot->family!=LegacyUnitFamily::Vehicle || parked->family!=LegacyUnitFamily::Taxi) return false;
  const auto car=world_.Find(parked->unit);
  BodyState state;
  if (!world_.Read(car,state)) return false;
  return world_.CanReachCabin(world_.Find(foot->unit),car,PassengerCenterAtSeat(world_,state.pose,*parked,foot->viewOffset,walkingBody_),20);
}

void LegacyPhysicsSession::Board(Vehicle& player,const KR_ObjectID& taxi) {
  auto& occupant=bindings_.at(player.getObjectID().id);
  auto parked=bindings_.at(taxi.id);
  BodyDefinition body;
  BodyState state;
  if (!world_.ReadDefinition(world_.Find(parked.unit),body) || !world_.Read(world_.Find(parked.unit),state))
    throw std::logic_error("lost parked chassis during boarding");
  parked.parkedAttribute=static_cast<Taxi&>(ResolveOwner(taxi.id,parked)).taxiAttributeID();
  parked.attribute=player.m_vehicleAttrID.id;
  parked.family=LegacyUnitFamily::Vehicle;
  parked.slot=occupant.slot;
  PublishDriver(player,parked,state);
  if (!world_.Remove(world_.Find(occupant.unit))) throw std::logic_error("lost pedestrian during boarding");
  occupant=parked;
  bindings_.erase(taxi.id); // Arena removes its Taxi next. The chassis stays alive.
  drivenBody_=std::move(body);
  flightTarget_=state.pose.rotation;
}

bool LegacyPhysicsSession::Dismount(Vehicle& player,double time) {
  auto& seat=bindings_.at(player.getObjectID().id);
  if (!drivenBody_ || seat.attribute!=player.m_vehicleAttrID.id || !seat.parkedAttribute || !nextUnit_) return false;
  auto passenger=walkingBody_;
  passenger.unit=nextUnit_;
  const auto car=world_.Find(seat.unit);
  BodyState state;
  if (!world_.Read(car,state)) return false;
  SpawnRequest exit;
  const auto& attr=player.CurrentAttribute();
  // Authored X/Z offsets use the model basis (-X,-Z relative to the body).
  const auto start=PassengerCenterAtSeat(world_,state.pose,seat,standingViewOffset_,passenger);
  const Point3 side{-attr.m_outOfsX,0,-attr.m_outOfsZ};
  if (world_.FindPassengerExit(car,passenger,start,side,exit)!=SpawnStatus::Created) {
    if (drivenBody_->motion==MotionKind::Boat) {
      // Step overboard from the seat. The swimmer falls to the water while
      // the unoccupied boat keeps its physical owner and buoyancy.
      if (world_.FindPassengerExit(car,passenger,start,side,exit,SpawnMode::Airborne)!=SpawnStatus::Created) return false;
    } else {
      bool grounded=false;
      return world_.ReadVehicleGrounded(car,grounded) && !grounded && Eject(player,time,false);
    }
  }
  const auto foot=world_.Spawn(exit);
  if (foot.status!=SpawnStatus::Created) return false;
  KR_ObjectID parked=KR_ObjectID::NUL();
  bool bound=false;
  const auto rollback=[&]{
    if (bound) bindings_.erase(parked.id);
    if (!parked.isNUL()) context_.removeObject(parked);
    world_.Remove(foot.body);
  };
  const auto model=LegacyModelPlacement(state.pose,seat.modelCOM);
  const auto direction=ModelDirection(model);
  try {
    parked=g_arena.newObject("Taxi","Taxi.Object");
    if (parked.isNUL()) { rollback(); return false; }
    auto* taxi=dynamic_cast<Taxi*>(static_cast<KR_Object*>(context_.queryInterface(parked,IUnknownIID)));
    if (!taxi || !taxi->RestorePassengerVehicle(*seat.parkedAttribute,player.m_damage,player.m_secBulletCnt) ||
        taxi->getAttributeForVehicle()!=player.m_vehicleAttrID) {
      rollback(); return false;
    }
    auto binding=seat;
    binding.family=LegacyUnitFamily::Taxi;
    binding.attribute=seat.parkedAttribute->id; binding.parkedAttribute.reset(); binding.slot=parked.getCachePos();
    bound=bindings_.emplace(parked.id,binding).second;
    if (!bound) throw std::logic_error("duplicate dismount owner");
    taxi->ct_Subject::setPosition({model.transform[0][3],model.transform[1][3]-seat.subjectToModelY,model.transform[2][3]});
    taxi->m_taxiDir=direction;
    taxi->SetDir(direction);
    if (!player.SwitchToWalking(time)) { rollback(); return false; }
  } catch (...) { rollback(); throw; }
  const auto kind=drivenBody_->motion;
  if (kind==MotionKind::Hover || kind==MotionKind::Plane) world_.Fly(car,{{},state.pose.rotation,false});
  else world_.Drive(car,0,0);
  PublishReleasedPassenger(player,foot.body,model,{});
  return true;
}

bool LegacyPhysicsSession::Eject(Vehicle& player,double time,bool destroyed) {
  const auto& seat=bindings_.at(player.getObjectID().id);
  if (!drivenBody_ || !nextUnit_) throw std::logic_error("missing occupied vehicle at ejection");
  const auto car=world_.Find(seat.unit);
  BodyState state;
  if (!world_.Read(car,state)) throw std::logic_error("lost vehicle at ejection");
  auto passenger=walkingBody_;
  passenger.unit=nextUnit_;
  const auto model=LegacyModelPlacement(state.pose,seat.modelCOM);
  const auto center=PassengerCenterAtSeat(world_,state.pose,seat,standingViewOffset_,passenger);
  const auto& attr=player.CurrentAttribute();
  const Point3 side{-attr.m_outOfsX,0,-attr.m_outOfsZ};
  SpawnRequest door;
  const bool clearDoor=(destroyed && world_.FindPassengerExit(car,passenger,center,side,door)==SpawnStatus::Created) ||
      world_.FindPassengerExit(car,passenger,center,side,door,SpawnMode::Airborne)==SpawnStatus::Created;
  if (!clearDoor && !destroyed) return false;
  // The original wreck event reads the driver's current camera and velocity.
  // It becomes the sole owner of the debris once the chassis is removed.
  auto wreck=player.DropVehicle(time,true);
  if (wreck.isNUL()) throw std::runtime_error("could not create abandoned vehicle");
  const auto foot=clearDoor ? world_.Spawn(door) : world_.ReleasePassengerAtSeat(car,passenger,center);
  if (foot.status!=SpawnStatus::Created) {
    if (destroyed && !clearDoor && (foot.status==SpawnStatus::Occupied || foot.status==SpawnStatus::OutOfBounds)) return false;
    context_.removeObject(wreck);
    throw std::runtime_error("could not create ejected passenger");
  }
  if (!player.SwitchToWalking(time)) throw std::logic_error("original walking attribute disappeared at ejection");
  if (clearDoor && !world_.Remove(car)) throw std::logic_error("lost abandoned chassis");
  const auto v=state.linearVelocity;
  if (!world_.ApplyImpulse(foot.body,{v.x*passenger.mass,v.y*passenger.mass,v.z*passenger.mass}))
    throw std::logic_error("lost ejected passenger velocity");
  PublishReleasedPassenger(player,foot.body,model,v);
  return true;
}

void LegacyPhysicsSession::PublishReleasedPassenger(Vehicle& player,BodyHandle foot,const StaticPlacement& model,Point3 velocity) {
  drivenBody_.reset();
  auto& seat=bindings_.at(player.getObjectID().id);
  seat={nextUnit_++,LegacyUnitFamily::Vehicle};
  seat.slot=player.getObjectID().getCachePos();
  seat.attribute=player.m_vehicleAttrID.id;
  BodyState walker;
  CharacterSupport support;
  bool swimming=false;
  if (!world_.Read(foot,walker) || !world_.ReadCharacterSupport(foot,support) || !world_.ReadSwimming(foot,swimming))
    throw std::logic_error("lost passenger at dismount");
  CFMatrix3x4 view;
  view.LoadTransposed(ModelDirection(model));
  player.SetDir(view);
  player.PublishWalkingState({walker.pose.position.x,walker.pose.position.y,walker.pose.position.z},
      {velocity.x,velocity.y,velocity.z},support.grounded,support.grounded ? CFVector3(support.normal.x,support.normal.y,support.normal.z) : CFVector3(0,1,0),swimming);
  const auto eye=player.Pos();
  seat.viewOffset={eye.x-walker.pose.position.x,eye.y-walker.pose.position.y,eye.z-walker.pose.position.z};
}

bool LegacyPhysicsSession::PlaceAtExit(Vehicle& player,Point3 viewpoint) {
  const auto id=player.getObjectID();
  const auto found=bindings_.find(id.id);
  if (found==bindings_.end() || found->second.slot!=id.getCachePos() || player.m_dead ||
      !ct_Arena::containsSubjectPosition({viewpoint.x,viewpoint.y,viewpoint.z})) return false;
  auto& seat=found->second;
  const auto handle=world_.Find(seat.unit);
  const auto d=seat.viewOffset;
  const Point3 center{viewpoint.x-d.x,viewpoint.y-d.y,viewpoint.z-d.z};
  if (world_.PlaceAtExit(handle,center,viewpoint.y)!=SpawnStatus::Created) return false;
  BodyState state;
  if (!world_.Read(handle,state)) throw std::logic_error("lost player body at script exit");
  player.Stop();
  if (drivenBody_) {
    PublishDriver(player,seat,state);
    flightTarget_=state.pose.rotation;
  } else {
    CharacterSupport contact;
    bool swimming=false;
    if (!world_.ReadCharacterSupport(handle,contact) || !world_.ReadSwimming(handle,swimming))
      throw std::logic_error("lost player support at script exit");
    const auto p=state.pose.position;
    player.PublishWalkingState({p.x,p.y,p.z},{0,0,0},contact.grounded,
        contact.grounded ? CFVector3(contact.normal.x,contact.normal.y,contact.normal.z) : CFVector3(0,1,0),swimming);
  }
  const auto eye=player.Pos();
  seat.published=true;
  seat.publishedPosition={eye.x,eye.y,eye.z};
  return true;
}

void LegacyPhysicsSession::ApplyDriverInput(Vehicle& player,double time) {
  const auto& body=*drivenBody_;
  const auto handle=world_.Find(body.unit);
  PhysicalDriverInput input;
  if (!player.ReadDriverInput(time,PhysicsWorld::TickSeconds,input)) throw std::runtime_error("driver input refused");
  if (body.motion==MotionKind::Hover || body.motion==MotionKind::Plane) {
    const auto& f=body.flight;
    const double step=f.turnRate*PhysicsWorld::TickSeconds*.5;
    const auto pitch=input.pitch*step,roll=input.roll*step;
    double yaw=-input.turn*step*2;
    if (body.motion==MotionKind::Plane) {
      BodyState state;
      if (!world_.Read(handle,state)) throw std::runtime_error("lost aircraft before input");
      const auto& v=state.linearVelocity;
      const double course=std::hypot(v.x,v.z)>1. ? std::atan2(v.x,v.z) : Heading(state.pose.rotation);
      // Pull up relative to the runway during takeoff. Once the wing carries
      // the aircraft, centring the controls selects level flight.
      const auto nose=RotateVector(state.pose.rotation,{0,0,1});
      if (!input.up && !input.pitch && !input.roll && v.x*nose.x+v.y*nose.y+v.z*nose.z>=f.minimumFlyingSpeed)
        flightTarget_=Yaw(Heading(flightTarget_));
      // Holding turn requests a bank relative to the course being flown.
      // Releasing the key rolls out on the new course.
      yaw=course-input.turn-Heading(flightTarget_);
    }
    if (f.liftingRotor) {
      // Pitch and roll keys act as cyclic; releasing them levels the rotor.
      flightTarget_=Yaw(Heading(flightTarget_)+yaw);
      input.forward=MinMax(input.forward+input.pitch,-1.,1.);
      input.side=MinMax(input.side+input.roll,-1.,1.);
    } else flightTarget_=Multiply(Yaw(yaw),Multiply(flightTarget_,
        Multiply({std::sin(pitch),0,0,std::cos(pitch)},{0,0,std::sin(roll),std::cos(roll)})));
    FlightIntent intent;
    intent.attitude=flightTarget_;
    intent.velocity={-input.side*f.strafeSpeed,input.up*f.climbSpeed,input.forward*(input.forward<0 ? f.reverseSpeed : f.speed)};
    if (!world_.Fly(handle,intent)) throw std::runtime_error("aircraft input refused");
  } else if (body.motion==MotionKind::Boat) {
    const auto speed=input.forward<0 ? body.boat.reverseSpeed : body.boat.speed;
    if (!world_.Drive(handle,input.forward*speed,-input.turn)) throw std::runtime_error("boat input refused");
  } else {
    bool swimming=false;
    if (body.swim.enabled) {
      if (!world_.ReadSwimming(handle,swimming)) throw std::runtime_error("lost amphibian driver");
      if (swimming) {
        if (!world_.Swim(handle,{-input.side*body.swim.strafeSpeed,input.up*body.swim.verticalSpeed,
            input.forward*body.swim.speed},-input.turn)) throw std::runtime_error("swimming input refused");
        return;
      }
    }
    const auto& delta=input.jumpDeltaVelocity;
    if ((delta.x!=0 || delta.y!=0 || delta.z!=0) && !world_.ApplyImpulse(handle,{delta.x*body.mass,delta.y*body.mass,delta.z*body.mass}))
      throw std::runtime_error("vehicle jump refused");
    const bool drum=body.motion==MotionKind::Drum;
    const auto speed=input.forward<0 ? (drum ? body.drum.reverseSpeed : body.chassis.reverseSpeed) :
        (drum ? body.drum.speed : body.chassis.speed);
    if (!world_.Drive(handle,input.forward*speed,-input.turn,-input.side*body.chassis.strafeSpeed.value_or(0),input.boost && !drum))
      throw std::runtime_error("chassis input refused");
  }
}
}
