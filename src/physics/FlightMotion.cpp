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
}
bool IsFlight(MotionKind kind) { return kind==MotionKind::Hover || kind==MotionKind::Plane; }
bool ValidFlight(const BodyDefinition& definition) {
  const auto& p=definition.flight;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  return within(p.speed,0.1,200) && within(p.reverseSpeed,0,200) && within(p.strafeSpeed,0,200) &&
      within(p.climbSpeed,0.1,200) && within(p.acceleration,0.1,1000) && within(p.response,0.1,20) &&
      within(p.turnRate,0.1,10) && within(p.angularAcceleration,0.1,50) && within(p.gravity,0.1,100) &&
      within(p.minimumFlyingSpeed,0.1,p.speed);
}
bool SameFlight(const FlightProfile& a,const FlightProfile& b) {
  return a.speed==b.speed && a.reverseSpeed==b.reverseSpeed && a.strafeSpeed==b.strafeSpeed &&
      a.climbSpeed==b.climbSpeed && a.acceleration==b.acceleration && a.response==b.response &&
      a.turnRate==b.turnRate && a.angularAcceleration==b.angularAcceleration &&
      a.gravity==b.gravity && a.minimumFlyingSpeed==b.minimumFlyingSpeed;
}
void StepFlight(JPH::PhysicsSystem& world,JPH::BodyID id,const BodyDefinition& definition,const FlightIntent& intent) {
  if (!intent.powered) return;
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("flight body unavailable");
  auto& body=lock.GetBody();
  const auto& p=definition.flight;
  const auto rotation=body.GetRotation();
  const auto velocity=body.GetLinearVelocity();
  const auto forward=rotation*JPH::Vec3::sAxisZ();
  const float lift=definition.motion==MotionKind::Plane ?
      std::clamp(velocity.Dot(forward)/float(p.minimumFlyingSpeed),0.0f,1.0f) : 1.0f;
  const auto desired=rotation*JPH::Vec3(float(intent.velocity.x),float(intent.velocity.y),float(intent.velocity.z));
  auto acceleration=(desired-velocity)*float(p.response);
  // A plane cannot cancel its fall with the hover velocity servo at zero
  // airspeed. Its lift and vertical control become available with forward speed.
  // Below flying speed an upward velocity request must not synthesize enough
  // extra thrust to defeat the missing lift. Downward control remains available.
  if (definition.motion==MotionKind::Plane && lift<0.999f)
    acceleration.SetY((std::min)(0.0f,acceleration.GetY())*lift);
  acceleration=Limit(acceleration,p.acceleration);
  const auto gravity=world.GetGravity()*body.GetMotionProperties()->GetGravityFactor();
  body.AddForce(float(definition.mass)*(acceleration-gravity*lift));

  const auto q=intent.attitude;
  auto error=(JPH::Quat(float(q.x),float(q.y),float(q.z),float(q.w)).Normalized()*rotation.Conjugated()).Normalized();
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
  if (definition.motion==MotionKind::Plane) desiredAngular*=lift;
  const auto angularAcceleration=Limit((desiredAngular-body.GetAngularVelocity())*float(p.response),p.angularAcceleration);
  body.AddTorque(body.GetInverseInertia().Inversed3x3().Multiply3x3(angularAcceleration));
}
}
