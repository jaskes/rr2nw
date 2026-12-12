#include "ChassisShape.h"
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
// Internal leaf tag. Body user data remains the stable gameplay UnitId.
constexpr JPH::uint64 kWheelGuardTag=0x525232574845454cULL;
double SweptExtent(double a,double b,double angle) {
  const double at=(std::min)(angle,std::atan2(b,a));
  return a*std::cos(at)+b*std::sin(at);
}
}
double ChassisProfile::PadDriveAcceleration() const {
  if (!uprightOnFeet || axles.size()<2) return acceleration;
  const double height=suspensionMaximum-restCompression-axles.front().attachment.y;
  const double lever=std::min(-axles.front().attachment.z,axles.back().attachment.z);
  if (height<=0 || lever<=0) return acceleration;
  // A fore/aft push at the soles transfers weight between heel and toe.
  // At a/g = lever/height the opposite end can no longer carry load.
  return std::min(acceleration,gravity*lever/height);
}
double ChassisProfile::MinimumTurnRadius() const {
  double radius=SteeringWheelbase()/std::tan(steeringRadians);
  // Keep the turn centre outside the tyre tread, even for a short,
  // exceptionally wide vehicle whose centre angle would reverse one side.
  for (const auto& axle:axles)
    radius=std::max(radius,std::abs(axle.attachment.x)+.5*axle.width);
  return radius;
}
double ChassisProfile::SteeringLimit() const {
  return std::atan(SteeringWheelbase()/MinimumTurnRadius());
}
double ChassisProfile::AxleSteerAngle(std::size_t index) const {
  // The inner tyre has the largest deflection. The fixed collision
  // envelope must contain it whichever side is inside the turn.
  const auto& p=axles[index].attachment;
  const double radius=MinimumTurnRadius();
  return std::atan2(p.z-axles[trailingSupportAxles].attachment.z,radius-std::abs(p.x));
}
Point3 ChassisWheelSweptExtent(const BodyDefinition& definition,std::size_t index) {
  const auto& p=definition.chassis;
  const auto& axle=p.axles.at(index);
  const double angle=definition.motion==MotionKind::Wheeled ? std::abs(p.AxleSteerAngle(index)) : 0;
  return {SweptExtent(axle.width*.5,axle.radius,angle),axle.radius,
      SweptExtent(axle.radius,axle.width*.5,angle)};
}
JPH::AABox ChassisWheelEnvelope(const BodyDefinition& definition,std::size_t index,bool positiveX) {
  const auto& axle=definition.chassis.axles.at(index);
  const auto half=ChassisWheelSweptExtent(definition,index);
  const JPH::Vec3 extent(float(half.x),float(half.y),float(half.z));
  const JPH::Vec3 attachment(float(axle.WheelX(positiveX)),
      float(axle.attachment.y),float(axle.attachment.z));
  // Zero length also covers a compressed suspension at a hard obstacle. The
  // chassis constraint owns the actual spring limit; this shape never changes.
  return {attachment-JPH::Vec3(0,float(definition.chassis.suspensionMaximum),0)-extent,attachment+extent};
}
JPH::RefConst<JPH::Shape> BuildChassisCollisionShape(const BodyDefinition& definition,const JPH::Shape* hull) {
  JPH::StaticCompoundShapeSettings settings;
  settings.AddShape(JPH::Vec3::sZero(),JPH::Quat::sIdentity(),hull);
  for (std::size_t axle=0;axle<definition.chassis.axles.size();++axle)
    for (unsigned i=0;i<definition.chassis.axles[axle].WheelCount();++i) {
      const auto bounds=ChassisWheelEnvelope(definition,axle,i!=0);
      JPH::Ref<JPH::BoxShape> guard=new JPH::BoxShape(bounds.GetExtent(),0);
      guard->SetUserData(kWheelGuardTag);
      settings.AddShape(bounds.GetCenter(),JPH::Quat::sIdentity(),guard.GetPtr());
    }
  const auto result=settings.Create();
  if (result.HasError()) throw std::runtime_error("chassis compound shape rejected");
  const auto compound=result.Get();
  return new JPH::OffsetCenterOfMassShape(compound,hull->GetCenterOfMass()-compound->GetCenterOfMass());
}
bool IsChassisWheelGuard(const JPH::Shape* shape) { return shape->GetUserData()==kWheelGuardTag; }
bool ChassisSimulationFilter::ShouldCollide(const JPH::Body& body1,const JPH::Shape* shape1,const JPH::SubShapeID&,
    const JPH::Body& body2,const JPH::Shape* shape2,const JPH::SubShapeID&) const {
  return !(IsChassisWheelGuard(shape1) && body2.GetObjectLayer()==worldLayer_) &&
      !(IsChassisWheelGuard(shape2) && body1.GetObjectLayer()==worldLayer_);
}
bool ChassisHullQueryFilter::ShouldCollide(const JPH::Shape* shape,const JPH::SubShapeID&) const {
  return !IsChassisWheelGuard(shape);
}
bool ChassisHullQueryFilter::ShouldCollide(const JPH::Shape* shape1,const JPH::SubShapeID&,
    const JPH::Shape* shape2,const JPH::SubShapeID&) const {
  return !IsChassisWheelGuard(shape1) && !IsChassisWheelGuard(shape2);
}
}
