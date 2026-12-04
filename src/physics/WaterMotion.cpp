#include "WaterMotion.h"
#include "VehicleHull.h"
#include "PhysicsTransform.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Geometry/Plane.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
JPH::Vec3 Limit(JPH::Vec3 value,double maximum) {
  return value.LengthSq()>maximum*maximum ? value.Normalized()*float(maximum) : value;
}
bool ApplySurfaceWater(JPH::Body& body,double height,float buoyancy,const BoatProfile& profile,JPH::Vec3Arg gravity,float dt) {
  float volume=0,wet=0;
  JPH::Vec3 center;
  body.GetSubmergedVolume(JPH::RVec3(0,height,0),JPH::Vec3::sAxisY(),volume,wet,center);
  if (wet<=0) return false;
  // Jolt estimates drag from the projected bounding box. For flow along the
  // hull, use its mean immersed section: displaced volume divided by length
  // (or beam). Retain the box's waterplane area for vertical flow.
  const auto size=body.GetShape()->GetLocalBounds().GetSize();
  const auto flow=body.GetRotation().InverseRotate(body.GetLinearVelocity()+body.GetAngularVelocity().Cross(center)).Abs();
  const float waterplane=size.GetX()*size.GetZ();
  const float horizontal=flow.GetX()*size.GetZ()+flow.GetZ()*size.GetX();
  const float vertical=flow.GetY()*waterplane;
  const float full=vertical+horizontal*size.GetY();
  const float depth=std::clamp(wet/waterplane,0.f,size.GetY());
  const float scale=full>0 ? (vertical+horizontal*depth)/full : 1.f;
  return body.ApplyBuoyancyImpulse(volume,wet,center,buoyancy,float(profile.linearDrag)*scale,
      float(profile.angularDrag),JPH::Vec3::sZero(),gravity,dt);
}
}
bool ValidSwim(const BodyDefinition& definition) {
  const auto& p=definition.swim;
  if (!p.enabled) return true;
  const auto kind=definition.motion;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  const double halfHeight=definition.dimensions.y+(definition.shape==ShapeKind::Capsule ? definition.dimensions.x : 0);
  double bottom=-halfHeight,top=halfHeight;
  if (definition.vehicleHull) {
    const auto bounds=definition.vehicleHull->shape->GetLocalBounds();
    bottom=bounds.mMin.GetY(); top=bounds.mMax.GetY();
  }
  return (kind==MotionKind::Character || kind==MotionKind::Wheeled || kind==MotionKind::Tracked) &&
      within(p.speed,0.1,100) && within(p.strafeSpeed,0,100) && within(p.verticalSpeed,0.1,100) &&
      within(p.acceleration,0.1,1000) && within(p.response,0.1,20) && within(p.turnRate,0.1,10) &&
      within(p.angularAcceleration,0.1,50) && within(p.referenceHeight,bottom,top) &&
      within(p.hysteresis,0.001,.5*(top-bottom));
}
bool SameSwim(const SwimProfile& a,const SwimProfile& b) {
  return a.enabled==b.enabled && (!a.enabled || (a.speed==b.speed && a.strafeSpeed==b.strafeSpeed &&
      a.verticalSpeed==b.verticalSpeed && a.acceleration==b.acceleration && a.response==b.response &&
      a.turnRate==b.turnRate && a.angularAcceleration==b.angularAcceleration &&
      a.referenceHeight==b.referenceHeight && a.hysteresis==b.hysteresis));
}
namespace {
struct Submerged { double fraction; HullDisplacement displacement; };
Submerged MeasureWater(const JPH::Shape& shape,const Pose& pose,double waterHeight) {
  // Keep the fluid plane near the body's origin, as Body::GetSubmergedVolume
  // does, rather than reducing world positions to single precision.
  const JPH::Quat rotation(float(pose.rotation.x),float(pose.rotation.y),float(pose.rotation.z),float(pose.rotation.w));
  const auto surface=JPH::Plane::sFromPointAndNormal(JPH::Vec3(0,float(waterHeight-pose.position.y),0),JPH::Vec3::sAxisY());
  float total=0,submerged=0;
  JPH::Vec3 center=JPH::Vec3::sZero();
  shape.GetSubmergedVolume(RotationMatrix(rotation),JPH::Vec3::sOne(),surface,total,submerged,center
      JPH_IF_DEBUG_RENDERER(, JPH::RVec3(pose.position.x,pose.position.y,pose.position.z)));
  if (!std::isfinite(total) || total<=0 || !std::isfinite(submerged))
    throw std::runtime_error("invalid amphibian submerged volume");
  return {std::clamp(double(submerged)/total,0.0,1.0),{submerged,{center.GetX(),center.GetY(),center.GetZ()}}};
}
}
HullDisplacement DisplacementAtDraft(const VehicleHull& hull,double draft) {
  const auto bounds=hull.shape->GetLocalBounds();
  if (!std::isfinite(draft) || draft<=0 || draft>bounds.GetSize().GetY())
    throw std::invalid_argument("draft outside hull");
  return MeasureWater(*hull.shape,{},bounds.mMin.GetY()+draft).displacement;
}
double HullImmersion(const JPH::Shape& shape,const Pose& pose,double waterHeight) {
  return MeasureWater(shape,pose,waterHeight).fraction;
}
void StepAmphibianBuoyancy(JPH::PhysicsSystem& world,JPH::BodyID id,
    const BodyDefinition& definition,const JPH::Shape& hull,double waterHeight) {
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("amphibian body unavailable");
  auto& body=lock.GetBody();
  const auto position=body.GetPosition();
  const auto rotation=body.GetRotation();
  const Pose pose{{position.GetX(),position.GetY(),position.GetZ()},
      {rotation.GetX(),rotation.GetY(),rotation.GetZ(),rotation.GetW()}};
  const double fraction=HullImmersion(hull,pose,waterHeight);
  const auto gravity=world.GetGravity()*body.GetMotionProperties()->GetGravityFactor();
  body.AddForce(-gravity*float(definition.mass*fraction));
}
bool ValidBoat(const BodyDefinition& definition) {
  const auto& p=definition.boat;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  if (definition.shape!=ShapeKind::Box && !definition.vehicleHull) return false;
  const double height=definition.vehicleHull ? definition.vehicleHull->shape->GetLocalBounds().GetSize().GetY() : 2*definition.dimensions.y;
  return within(p.draft,0.01,height-0.01) &&
      within(p.minimumDepth,p.draft,200) && within(p.speed,0,100) && within(p.reverseSpeed,0,100) &&
      within(p.acceleration,0.1,100) && within(p.response,0.1,20) && within(p.turnRate,0.1,4) &&
      within(p.angularAcceleration,0.1,20) && within(p.linearDrag,0,5) && within(p.angularDrag,0,5);
}
bool SameBoat(const BoatProfile& a,const BoatProfile& b) {
  return a.draft==b.draft && a.minimumDepth==b.minimumDepth && a.speed==b.speed && a.reverseSpeed==b.reverseSpeed &&
      a.acceleration==b.acceleration && a.response==b.response && a.turnRate==b.turnRate &&
      a.angularAcceleration==b.angularAcceleration && a.linearDrag==b.linearDrag && a.angularDrag==b.angularDrag &&
      a.submersible==b.submersible;
}
void StepBoat(JPH::PhysicsSystem& world,JPH::BodyID id,const BodyDefinition& definition,
    const BoatIntent& intent,double waterHeight,float buoyancy,float dt) {
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("boat body unavailable");
  auto& body=lock.GetBody();
  const auto& p=definition.boat;
  if (p.submersible) {
    const auto position=body.GetPosition();
    const auto rotation=body.GetRotation();
    const Pose pose{{position.GetX(),position.GetY(),position.GetZ()},
        {rotation.GetX(),rotation.GetY(),rotation.GetZ(),rotation.GetW()}};
    const double fraction=HullImmersion(*body.GetShape(),pose,waterHeight);
    if (fraction<=0) return;
    // Ballast balances net lift and the fore/aft moment. Apply the balanced
    // force at the mass centre, then trim pitch and roll with a bounded torque.
    const auto gravity=world.GetGravity()*body.GetMotionProperties()->GetGravityFactor();
    body.AddForce(-gravity*float(definition.mass*std::min(1.,fraction*buoyancy)));
    const double target=waterHeight-body.GetShape()->GetLocalBounds().mMin.GetY()-p.draft-intent.immersion;
    const double rise=std::clamp(target-position.GetY(),-1.25,1.25);
    const double acceleration=std::clamp((rise-body.GetLinearVelocity().GetY())*p.response,-2.,2.);
    body.AddForce(JPH::Vec3::sAxisY()*float(definition.mass*acceleration));
    const auto up=rotation*JPH::Vec3::sAxisY();
    auto tiltRate=body.GetAngularVelocity(); tiltRate.SetY(0);
    const auto correction=Limit((up.Cross(JPH::Vec3::sAxisY())*float(p.response)-tiltRate)*float(p.response),
        p.angularAcceleration);
    body.AddTorque(body.GetInverseInertia().Inversed3x3().Multiply3x3(correction));
  } else if (!ApplySurfaceWater(body,waterHeight,buoyancy,p,world.GetGravity(),dt)) return;
  auto forward=body.GetRotation()*JPH::Vec3::sAxisZ();
  forward.SetY(0); forward=forward.NormalizedOr(JPH::Vec3::sAxisZ());
  auto velocity=body.GetLinearVelocity(); velocity.SetY(0);
  auto acceleration=(forward*float(intent.speed)-velocity)*float(p.response);
  if (acceleration.LengthSq()>p.acceleration*p.acceleration) acceleration=acceleration.Normalized()*float(p.acceleration);
  body.AddForce(float(definition.mass)*acceleration);
  const float yaw=body.GetAngularVelocity().GetY();
  const float yawAcceleration=std::clamp((float(intent.steering*p.turnRate)-yaw)*float(p.response),
      -float(p.angularAcceleration),float(p.angularAcceleration));
  body.AddTorque(body.GetInverseInertia().Inversed3x3().Multiply3x3(JPH::Vec3(0,yawAcceleration,0)));
}
void StepSwimmer(JPH::PhysicsSystem& world,JPH::BodyID id,const BodyDefinition& definition,const SwimIntent& intent) {
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("swimmer body unavailable");
  auto& body=lock.GetBody();
  const auto& p=definition.swim;
  const auto rotation=body.GetRotation();
  const auto desired=rotation*JPH::Vec3(float(intent.velocity.x),float(intent.velocity.y),float(intent.velocity.z));
  const auto acceleration=Limit((desired-body.GetLinearVelocity())*float(p.response),p.acceleration);
  body.AddForce(float(definition.mass)*acceleration);
  // Neutral underwater propulsion follows the legacy swimming capability.
  // Restore upright attitude through bounded torque, including upside-down entry.
  const auto correction=JPH::Quat::sFromTo(rotation*JPH::Vec3::sAxisY(),JPH::Vec3::sAxisY());
  const auto axis=correction.GetXYZ();
  const float sine=axis.Length();
  auto desiredAngular=sine>1e-6f ? axis*(2*std::atan2(sine,correction.GetW())*float(p.response)/sine) : JPH::Vec3::sZero();
  desiredAngular.SetY(float(intent.steering*p.turnRate));
  desiredAngular=Limit(desiredAngular,p.turnRate);
  const auto angularAcceleration=Limit((desiredAngular-body.GetAngularVelocity())*float(p.response),p.angularAcceleration);
  body.AddTorque(body.GetInverseInertia().Inversed3x3().Multiply3x3(angularAcceleration));
}
}
