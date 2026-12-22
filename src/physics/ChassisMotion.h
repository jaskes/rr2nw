#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <cmath>
#include <limits>

namespace rr2nw::physics {
// Shared by world surface creation and the dry-road braking estimate.
inline constexpr float DrySurfaceFriction=.8f;
// A vertical face can compress the suspension. Ignore roundoff in the
// upward component of its unit normal when identifying ground support.
inline constexpr float MinimumSupportY=1e-5f;
inline bool HasUpwardNormal(JPH::Vec3Arg normal) { return normal.GetY()>MinimumSupportY; }
inline bool SideContact(JPH::Vec3Arg normal) { return std::abs(normal.GetY())<=MinimumSupportY; }
inline bool NeedsContactFaceCheck(JPH::Vec3Arg normal,JPH::Vec3Arg direction) {
  return normal.Dot(direction)>0 || normal.GetY()*normal.GetY()<=std::numeric_limits<float>::epsilon();
}
inline constexpr float MaximumChassisTilt=JPH::DegreesToRadians(80);
// The static fit and the live tilt constraint share the same support cone.
std::optional<float> ChassisTippingAngle(const ChassisProfile& profile);
float SupportedTiltLimit(float tippingAngle,JPH::Vec3Arg normal,JPH::Vec3Arg lean);
inline SurfaceId RegisteredSurface(const std::vector<JPH::BodyID>& surfaces,JPH::BodyID body) {
  const auto index=body.GetIndex();
  return index<surfaces.size() && surfaces[index]==body ? index+1 : 0;
}
// Internal controller; PhysicsWorld alone owns its body and lifecycle.
class ChassisMotion {
 public:
  static constexpr float TrafficMargin=.05f;
  ChassisMotion(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,
      const JPH::Shape* hull);
  ~ChassisMotion();
  ChassisMotion(const ChassisMotion&)=delete;
  ChassisMotion& operator=(const ChassisMotion&)=delete;
  void PrepareStep(bool groundDrive,float seconds,std::optional<double>& straightHeading);
  void RestoreWheelSteering();
  double WheelBrakingDeceleration(bool reverse) const;
  void SetBoost(bool held);
  bool Boosted() const { return driveFactor_!=1.; }
  void ReadWheels(std::vector<WheelState>& output,bool beforeFirstTick,
      const std::vector<JPH::BodyID>& surfaces={}) const;
  // Query a shape at its world COM transform against the actual wheel volumes.
  // Before the first step, resolve suspension just as the initial wheel read
  // does; native wheel lengths still contain the unloaded constructor values.
  bool OverlapsWheels(const JPH::Shape& shape,const JPH::RMat44& transform,bool beforeFirstTick) const;
  double speed=0,steering=0,sideSpeed=0;
  const JPH::VehicleConstraint& Constraint() const { return *vehicle; }
  const JPH::Shape* Hull() const { return hull_; }
  bool PivotClear(float longitudinalOffset=0,JPH::BodyID only={}) const;
  bool TrafficLaneClear(JPH::Vec3Arg displacement) const;
  bool TravelClear(double forwardSpeed,double lateralSpeed) const;
 private:
  JPH::RefConst<JPH::Shape> hull_;
  bool padTraction_=false;
  double driveFactor_=1.;
  float ratedTorque_=0,ratedRPM_=0;
  std::optional<float> tippingAngle_;
  // Each native wheel owns its settings. A paired heel/toe chassis can
  // adjust its four spring forces after Jolt measures the contact lengths.
  std::vector<JPH::WheelSettings*> legSprings_;
  JPH::Vec3 stanceAcceleration_=JPH::Vec3::sZero();
  void DistributeLegLoad();
  void UpdateTiltLimit();
  void BrakeStanceTilt();
  void DrivePads(float target,float yawRate,float seconds,std::optional<double> heading);
  double TrackSteering(double target,std::optional<double>& straightHeading) const;
  void ApplyTrackInput(double target,double turn,float velocity,float sign,bool pivot,float seconds,float throttle,float brake);
  struct SupportFilter final : JPH::ObjectLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==0; }
  } support;
  JPH::PhysicsSystem& physics;
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  BodyDefinition profile;
};
bool ValidChassis(const BodyDefinition& definition);
bool HasPairedLegSprings(const ChassisProfile& profile);
JPH::Vec3 ChassisContactNormal(const JPH::Body& surface,const JPH::SubShapeID& face,JPH::RVec3Arg point,
    JPH::Vec3Arg direction,float distance,JPH::Vec3Arg normal);
// An inclined face sets the tangential gravity that static grip must balance.
// Keep the cast response on level ground and for equivalent normals, unless
// the cast would reject the wheel at the grade limit.
inline bool NeedsTyreFaceTest(JPH::Vec3Arg axis,JPH::Vec3Arg face,JPH::Vec3Arg direction,double minimumUp) {
  return face.GetY()>=minimumUp && face.Dot(direction)<0 &&
      (axis.GetY()<minimumUp || (face.GetY()<1 && !axis.IsClose(face)));
}
// Height of a cylinder support point strictly inside the struck triangle.
std::optional<double> TyreFaceHeight(const JPH::Body& road,const JPH::SubShapeID& face,JPH::Vec3Arg normal,
    JPH::RVec3Arg center,JPH::Vec3Arg axle,float radius,float halfWidth);
// Native suspension/traction forces use the fixed neutral wheel center. This
// avoids an arbitrary contact point along a cylinder's flat supporting line.
JPH::Vec3 ChassisForcePoint(const ChassisProfile& profile,JPH::Vec3Arg attachment);
// Conservative local bounds for the hull and complete suspension/steering
// travel. Used for neighbour stopping/pivot clearance, never as wheel contact.
JPH::AABox ChassisEnvelope(const BodyDefinition& definition);
}
