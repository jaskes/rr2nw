#include "DrumMotion.h"
#include "VehicleHull.h"
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <algorithm>
#include <cmath>
#include <tuple>

namespace rr2nw::physics {
namespace {
auto Parameters(const DrumProfile& p) {
  return std::tie(p.speed,p.reverseSpeed,p.acceleration,p.brakeAcceleration,p.turnRate,
      p.angularAcceleration,p.angularBrake,p.slopeRadians,p.traction);
}
float Approach(float current,float target,float acceleration,float brake,float dt) {
  const bool braking=current*target<0 || std::abs(target)<std::abs(current);
  const float change=(braking ? brake : acceleration)*dt;
  return current+std::clamp(target-current,-change,change);
}
}
bool ValidDrum(const BodyDefinition& body) {
  const auto& p=body.drum;
  const auto within=[](double x,double low,double high){return std::isfinite(x) && x>=low && x<=high;};
  return body.vehicleHull && body.vehicleHull->drums && within(p.speed,.1,30) && within(p.reverseSpeed,0,30) &&
      within(p.acceleration,.1,50) && within(p.brakeAcceleration,.1,50) && within(p.turnRate,.01,4) &&
      within(p.angularAcceleration,.01,20) && within(p.angularBrake,.01,20) &&
      within(p.slopeRadians,0,1.4) && within(p.traction,.01,4);
}
bool SameDrum(const DrumProfile& a,const DrumProfile& b) { return Parameters(a)==Parameters(b); }
std::optional<unsigned> ApplyDrumTraction(const DrumProfile& profile,double speed,double steer,float dt,float skin,
    const JPH::Body& drum,const JPH::Body& support,bool drumFirst,const JPH::ContactManifold& contact,
    JPH::ContactSettings& settings) {
  const auto sub=drumFirst ? contact.mSubShapeID1 : contact.mSubShapeID2;
  const auto index=DriveDrumIndex(*drum.GetShape(),sub);
  const auto normal=drumFirst ? -contact.mWorldSpaceNormal : contact.mWorldSpaceNormal;
  const auto minUp=std::cos(profile.slopeRadians);
  if (!index) {
    // The belly is a passive skid over a crest. Keep its normal impulse,
    // but don't brake the powered drums through a second friction constraint.
    // Parked vehicles, sides and steep faces keep their material friction.
    if ((speed!=0 || steer!=0) && normal.GetY()>=minUp &&
        normal.Dot(drum.GetRotation()*JPH::Vec3::sAxisY())>=minUp)
      settings.mCombinedFriction=0;
    return {};
  }
  // The cylinder is a rolling envelope. An unsupported rim against a riser
  // transmits a normal impulse, with no static tread brake on that face.
  settings.mCombinedFriction=0;
  if (normal.GetY()<minUp) return {};
  const auto& on1=contact.mRelativeContactPointsOn1;
  const auto& on2=contact.mRelativeContactPointsOn2;
  bool touching=false;
  for (JPH::uint i=0;i<on1.size();++i)
    if ((on1[i]-on2[i]).Dot(contact.mWorldSpaceNormal)>=-skin) { touching=true; break; }
  if (!touching) return {};

  const auto q=drum.GetRotation();
  const auto forward=q*JPH::Vec3::sAxisZ(),right=q*JPH::Vec3::sAxisX(),up=q*JPH::Vec3::sAxisY();
  const auto v=drum.GetLinearVelocity()-support.GetPointVelocity(drum.GetCenterOfMassPosition());
  const auto w=drum.GetAngularVelocity()-support.GetAngularVelocity();
  const float target=Approach(v.Dot(forward),float(speed),float(profile.acceleration),float(profile.brakeAcceleration),dt);
  const float yaw=Approach(w.Dot(up),float(steer*profile.turnRate),float(profile.angularAcceleration),float(profile.angularBrake),dt);
  JPH::Vec3 surfaceVelocity=JPH::Vec3::sZero();
  if (target!=0 || yaw!=0) {
    // One rigid velocity field at both drums preserves free pitch and roll
    // when the front and rear are on different slopes. Jolt solves friction
    // at the contact points, bounded by the available normal load.
    const auto& points=drumFirst ? on1 : on2;
    auto center=JPH::Vec3::sZero();
    for (const auto& point:points) center+=point;
    const auto arm=JPH::Vec3(contact.mBaseOffset-drum.GetCenterOfMassPosition())+center/float(points.size());
    const auto desiredV=v+forward*(target-v.Dot(forward))-right*v.Dot(right);
    const auto desiredW=w+up*(yaw-w.Dot(up));
    surfaceVelocity=desiredV+desiredW.Cross(arm);
  }
  settings.mCombinedFriction=float(profile.traction);
  settings.mRelativeLinearSurfaceVelocity=drumFirst ? surfaceVelocity : -surfaceVelocity;
  return index;
}
}
