#include "FlightMotion.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
JPH::Vec3 Limit(JPH::Vec3 value,double maximum) {
  const float limit=float(maximum);
  return value.LengthSq()>limit*limit ? value.Normalized()*limit : value;
}

void StepRotor(JPH::Body& body,const BodyDefinition& definition,const FlightIntent& intent,const FlightContact& ground,
    JPH::Quat& target,std::optional<std::array<double,2>>& station) {
  const auto& p=definition.flight;
  const auto rotation=body.GetRotation();
  const auto velocity=body.GetLinearVelocity();
  const auto up=rotation*JPH::Vec3::sAxisY();
  const float gravity=float(p.gravity);
  auto desired=RotorHeading(rotation)*JPH::Vec3(float(intent.velocity.x),0,float(intent.velocity.z));
  // Keep the velocity loop slower than the attitude loop. Cap cyclic at
  // about 35 degrees and leave room for collective to hold altitude.
  const float gain=.5f*float(p.RotorAttitudeResponse());
  if (intent.velocity.x || intent.velocity.z) station.reset();
  else {
    const auto center=body.GetCenterOfMassPosition();
    // Finish braking before capturing a point. Releasing cyclic at cruise
    // must not turn the aircraft back towards the place the key was released.
    if (!station && std::hypot(velocity.GetX(),velocity.GetZ())<.1f)
      station=std::array<double,2>{center.GetX(),center.GetZ()};
    if (station) {
      const JPH::Vec3 error(float((*station)[0]-center.GetX()),0,float((*station)[1]-center.GetZ()));
      desired=Limit(error*(.5f*gain),p.speed);
    }
  }
  // Transfer the weight to the gear on contact. Collective can still brake
  // a hard descent, but maintaining hover thrust on a slope unloads the
  // gear and pushes the aircraft downhill.
  const bool touching=ground.state==FlightGround::Touching && !ground.normal.IsNearZero();
  const float vertical=(touching ? 0.f : gravity)+(float(intent.velocity.y)-velocity.GetY())*float(p.response);
  const JPH::Vec3 horizontal(velocity.GetX(),0,velocity.GetZ());
  const auto cyclic=Limit((desired-horizontal)*gain,p.RotorHorizontalAcceleration());
  const auto cyclicAxis=JPH::Vec3(cyclic.GetX(),gravity,cyclic.GetZ()).Normalized();
  // On a powered vertical approach the fuselage lines its gear up with the
  // pad. Cyclic keeps the thrust over the hover point within its tilt limit.
  // A pilot giving horizontal input retains normal bank-to-accelerate flight.
  const bool landingTrim=station && ground.state==FlightGround::Airborne && !ground.normal.IsNearZero();
  const auto normal=landingTrim ? ground.normal : cyclicAxis;
  // At first contact let the remaining gear settle under its weight. A
  // torque holding the first triangle's angle can balance the whole craft
  // on a single edge of an uneven landing site.
  target=touching ? rotation : JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),normal)*RotorHeading(target);
  auto thrustAxis=up;
  if (station) {
    const float along=std::max(0.f,up.Dot(cyclicAxis));
    const auto lateral=Limit(cyclicAxis-up*along,along*p.RotorHorizontalAcceleration()/gravity);
    thrustAxis=(up*along+lateral).NormalizedOr(up);
  }
  const float thrust=std::clamp(vertical/std::max(.5f,thrustAxis.GetY()),0.f,gravity+std::min(gravity,float(p.acceleration)));
  body.AddForce(thrustAxis*(float(definition.mass)*thrust));
}

// Engine thrust acts along the fuselage. The wing turns the airflow without
// adding energy, including after the pilot releases the throttle.
float StepWing(JPH::Body& body,const BodyDefinition& definition,const FlightIntent& intent,bool grounded,JPH::Quat& target) {
  const auto& p=definition.flight;
  const auto rotation=body.GetRotation();
  const auto forward=rotation*JPH::Vec3::sAxisZ();
  const auto right=rotation*JPH::Vec3::sAxisX();
  const auto up=rotation*JPH::Vec3::sAxisY();
  const auto velocity=body.GetLinearVelocity();
  const float speed=velocity.Dot(forward);
  // The landing gear rolls along the fuselage. Use the hull's full static
  // friction when parked, then oppose sideways slip separately while taxiing.
  const bool rolling=grounded && (intent.velocity.z>0 || std::abs(speed)>1.f);
  body.SetFriction(float(definition.friction)*(rolling ? .15f : 1.f));
  const float speedRatio=std::max(0.f,speed/float(p.minimumFlyingSpeed));
  const float authority=std::min(speedRatio,1.f);
  const float thrust=intent.powered && intent.velocity.z>0 ?
      std::clamp((float(intent.velocity.z)-speed)*float(p.response),0.f,float(p.acceleration)) : 0.f;
  const auto liftDirection=velocity.Cross(right).NormalizedOr(JPH::Vec3::sZero());
  const auto airDirection=velocity.NormalizedOr(forward);
  const float gravity=float(p.gravity);
  const float availableLift=gravity*std::min(speedRatio*speedRatio,3.f);
  // A coordinated bank needs extra lift to support the same weight. Use the
  // plane perpendicular to the flight path so a climb is not read as bank.
  const auto vertical=JPH::Vec3::sAxisY()-airDirection*airDirection.GetY();
  const float verticalFraction=vertical.Length();
  const float bankCos=verticalFraction>.001f ? liftDirection.Dot(vertical)/verticalFraction : 1.f;
  const float trimLift=intent.powered && !grounded ?
      gravity*verticalFraction/std::max(1.f/3.f,bankCos) : gravity;
  // The automatic trim unloads in a climb. A pilot commanding a complete
  // attitude can also push over during an inverted manoeuvre.
  const float requestedLift=intent.wing ? gravity*float(intent.wing->loadFactor) :
      trimLift-velocity.Dot(up)*float(p.response)*authority;
  const float lift=std::clamp(requestedLift,intent.wing ? -.5f*availableLift : 0.f,availableLift);
  const float rudder=intent.wing ? gravity*authority*float(intent.wing->rudder) : 0.f;
  const auto sideDirection=liftDirection.Cross(airDirection);
  const float slipAuthority=rolling ? 1.f : std::min(1.f,velocity.Length()/float(p.minimumFlyingSpeed));
  const float slip=std::clamp(velocity.Dot(right)*float(p.response)*slipAuthority,-gravity,gravity);
  // The rudder turns the airflow. Fuselage sideslip drag dissipates energy,
  // including when a collision sends the aircraft sideways on its gear.
  const float steering=std::clamp(rudder,slip-gravity,slip+gravity);
  // A loaded wing sheds energy in turns. Dynamic pressure determines the
  // parasite drag and the angle of attack needed to generate the lift.
  const float dynamicPressure=velocity.LengthSq()/float(p.minimumFlyingSpeed*p.minimumFlyingSpeed);
  const float drag=gravity*velocity.LengthSq()/(2*float(p.speed*p.speed))+
      lift*lift/(gravity*std::max(1.f,dynamicPressure)*4);
  body.AddForce(float(definition.mass)*(forward*thrust+liftDirection*lift+sideDirection*steering-right*slip-airDirection*drag));
  if (!intent.powered || intent.wing) return authority;

  // A heading command banks into the turn. The old strafe and climb inputs
  // request bank and pitch; neither can translate a stopped aeroplane.
  const float pitch=float(intent.velocity.y/p.climbSpeed)*.35f;
  const auto elevator=JPH::Quat::sRotation(JPH::Vec3::sAxisX(),-pitch);
  if (grounded) {
    // Steer the nose on its landing gear. Bank becomes available at liftoff.
    target=target*elevator;
    return authority;
  }
  // Point the nose along the actual course. Banking curves the course
  // towards the requested heading instead of pivoting the fuselage in yaw.
  const auto direction=target*JPH::Vec3::sAxisZ();
  const auto course=velocity.GetX()*velocity.GetX()+velocity.GetZ()*velocity.GetZ()>1.f ? velocity : forward;
  const float heading=std::atan2(course.Cross(direction).GetY(),
      course.GetX()*direction.GetX()+course.GetZ()*direction.GetZ());
  const float side=p.strafeSpeed>0 ? float(intent.velocity.x/p.strafeSpeed) : 0.f;
  const float bank=std::clamp(heading+side,-1.f,1.f);
  target=JPH::Quat::sRotation(JPH::Vec3::sAxisY(),-heading)*target*
      JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),-bank)*elevator;
  return authority;
}
}
bool IsFlight(MotionKind kind) { return kind==MotionKind::Hover || kind==MotionKind::Plane; }
double FlightProfile::RotorHorizontalAcceleration() const { return std::min(acceleration,.7*gravity); }
double FlightProfile::RotorAttitudeResponse() const { return std::min({response,turnRate,std::sqrt(angularAcceleration)}); }
JPH::Quat RotorHeading(JPH::Quat rotation) {
  const auto nose=rotation*JPH::Vec3::sAxisZ();
  const auto right=rotation*JPH::Vec3::sAxisX();
  const float heading=nose.GetX()*nose.GetX()+nose.GetZ()*nose.GetZ()>1e-6f ?
      std::atan2(nose.GetX(),nose.GetZ()) : std::atan2(-right.GetZ(),right.GetX());
  return JPH::Quat::sRotation(JPH::Vec3::sAxisY(),heading);
}
bool ValidFlight(const BodyDefinition& definition) {
  const auto& p=definition.flight;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  return within(p.speed,0.1,200) && within(p.reverseSpeed,0,200) && within(p.strafeSpeed,0,200) &&
      within(p.climbSpeed,0.1,200) && within(p.acceleration,0.1,1000) && within(p.response,0.1,20) &&
      within(p.turnRate,0.1,10) && within(p.angularAcceleration,0.1,50) && within(p.gravity,0.1,100) &&
      within(p.minimumFlyingSpeed,0.1,p.speed) && (!p.liftingRotor || definition.motion==MotionKind::Hover);
}
bool SameFlight(const FlightProfile& a,const FlightProfile& b) {
  return a.speed==b.speed && a.reverseSpeed==b.reverseSpeed && a.strafeSpeed==b.strafeSpeed &&
      a.climbSpeed==b.climbSpeed && a.acceleration==b.acceleration && a.response==b.response &&
      a.turnRate==b.turnRate && a.angularAcceleration==b.angularAcceleration &&
      a.gravity==b.gravity && a.minimumFlyingSpeed==b.minimumFlyingSpeed && a.liftingRotor==b.liftingRotor;
}
void StepFlight(JPH::PhysicsSystem& world,JPH::BodyID id,const BodyDefinition& definition,const FlightIntent& intent,
    const FlightContact& ground,std::optional<std::array<double,2>>& station) {
  const bool plane=definition.motion==MotionKind::Plane;
  if (!intent.powered && !plane) { station.reset(); return; }
  // Transfer the weight to the gear. Levelling or maintaining hover thrust
  // on contact would drag a landed craft sideways on an inclined pad.
  if (definition.flight.liftingRotor && ground.state==FlightGround::Supported && intent.velocity.y<=0) {
    station.reset();
    return;
  }
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("flight body unavailable");
  auto& body=lock.GetBody();
  const auto& p=definition.flight;
  const auto rotation=body.GetRotation();
  const auto q=intent.attitude;
  auto target=JPH::Quat(float(q.x),float(q.y),float(q.z),float(q.w)).Normalized();
  float authority=1.f;
  if (plane) {
    authority=StepWing(body,definition,intent,ground.state==FlightGround::Supported,target);
    if (!intent.powered) return;
  } else if (p.liftingRotor) {
    StepRotor(body,definition,intent,ground,target,station);
  } else {
    const auto desired=rotation*JPH::Vec3(float(intent.velocity.x),float(intent.velocity.y),float(intent.velocity.z));
    const auto acceleration=Limit((desired-body.GetLinearVelocity())*float(p.response),p.acceleration);
    const auto gravity=world.GetGravity()*body.GetMotionProperties()->GetGravityFactor();
    body.AddForce(float(definition.mass)*(acceleration-gravity));
  }
  auto error=(target*rotation.Conjugated()).Normalized();
  if (error.GetW()<0) error=-error;
  const auto axis=error.GetXYZ();
  const float sine=axis.Length();
  JPH::Vec3 desiredAngular=JPH::Vec3::sZero();
  if (sine>1e-6f) {
    const float angle=2*std::atan2(sine,error.GetW());
    desiredAngular=axis*((std::min)(float(p.turnRate),angle*float(p.response))/sine);
  }
  // Plane steering authority decreases with speed; contact impulses remain
  // entirely with Jolt. No direct pose or velocity replacement is used.
  if (plane) {
    const float yaw=desiredAngular.GetY();
    desiredAngular*=authority;
    if (ground.state==FlightGround::Supported) {
      const auto bounds=body.GetShape()->GetLocalBounds();
      const float run=std::abs(body.GetLinearVelocity().Dot(rotation*JPH::Vec3::sAxisZ()));
      const float radius=std::max(.5f,bounds.GetExtent().GetZ());
      const float rate=run/radius;
      desiredAngular.SetY(std::clamp(yaw,-rate,rate));
    }
  }
  const auto angularAcceleration=Limit((desiredAngular-body.GetAngularVelocity())*float(p.response),p.angularAcceleration);
  body.AddTorque(body.GetInverseInertia().Inversed3x3().Multiply3x3(angularAcceleration));
}
}
