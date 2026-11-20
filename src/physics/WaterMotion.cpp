#include "WaterMotion.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
bool ValidBoat(const BodyDefinition& definition) {
  const auto& p=definition.boat;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  return definition.shape==ShapeKind::Box && within(p.draft,0.05,2*definition.dimensions.y-0.01) &&
      within(p.minimumDepth,p.draft,200) && within(p.speed,0.1,100) && within(p.reverseSpeed,0,100) &&
      within(p.acceleration,0.1,100) && within(p.response,0.1,20) && within(p.turnRate,0.1,4) &&
      within(p.angularAcceleration,0.1,20) && within(p.linearDrag,0,5) && within(p.angularDrag,0,5);
}
bool SameBoat(const BoatProfile& a,const BoatProfile& b) {
  return a.draft==b.draft && a.minimumDepth==b.minimumDepth && a.speed==b.speed && a.reverseSpeed==b.reverseSpeed &&
      a.acceleration==b.acceleration && a.response==b.response && a.turnRate==b.turnRate &&
      a.angularAcceleration==b.angularAcceleration && a.linearDrag==b.linearDrag && a.angularDrag==b.angularDrag;
}
void StepBoat(JPH::PhysicsSystem& world,JPH::BodyID id,const BodyDefinition& definition,
    const BoatIntent& intent,double waterHeight,float dt) {
  JPH::BodyLockWrite lock(world.GetBodyLockInterface(),id);
  if (!lock.Succeeded()) throw std::runtime_error("boat body unavailable");
  auto& body=lock.GetBody();
  const auto& p=definition.boat;
  const float buoyancy=float(2*definition.dimensions.y/p.draft);
  if (!body.ApplyBuoyancyImpulse(JPH::RVec3(0,waterHeight,0),JPH::Vec3::sAxisY(),buoyancy,
      float(p.linearDrag),float(p.angularDrag),JPH::Vec3::sZero(),world.GetGravity(),dt)) return;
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
}
