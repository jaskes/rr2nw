#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace rr2nw::physics {
// Internal controller; PhysicsWorld alone owns its body and lifecycle.
class ChassisMotion {
 public:
  ChassisMotion(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition);
  ~ChassisMotion();
  ChassisMotion(const ChassisMotion&)=delete;
  ChassisMotion& operator=(const ChassisMotion&)=delete;
  void PrepareStep(bool groundDrive=true);
  void ReadWheels(std::vector<WheelState>& output,bool beforeFirstTick) const;
  // Query a shape at its world COM transform against the actual wheel volumes.
  // Before the first step, resolve suspension just as the initial wheel read
  // does; native wheel lengths still contain the unloaded constructor values.
  bool OverlapsWheels(const JPH::Shape& shape,const JPH::RMat44& transform,bool beforeFirstTick) const;
  double speed=0,steering=0;
  const JPH::VehicleConstraint& Constraint() const { return *vehicle; }
 private:
  double ClearSpeed(double requested) const;
  bool PivotClear() const;
  struct SupportFilter final : JPH::ObjectLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==0; }
  } support;
  JPH::PhysicsSystem& physics;
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  BodyDefinition profile;
};
bool IsChassis(MotionKind kind);
bool ValidChassis(const BodyDefinition& definition);
bool SameChassis(const ChassisProfile& a,const ChassisProfile& b);
// Native suspension/traction forces use the fixed neutral wheel center. This
// avoids an arbitrary contact point along a cylinder's flat supporting line.
JPH::Vec3 ChassisForcePoint(const ChassisProfile& profile,JPH::Vec3Arg attachment);
}
