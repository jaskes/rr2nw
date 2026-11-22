#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace rr2nw::physics {
struct ChassisNeighbour;
inline SurfaceId RegisteredSurface(const std::vector<JPH::BodyID>& surfaces,JPH::BodyID body) {
  const auto index=body.GetIndex();
  return index<surfaces.size() && surfaces[index]==body ? index+1 : 0;
}
// Internal controller; PhysicsWorld alone owns its body and lifecycle.
class ChassisMotion {
 public:
  ChassisMotion(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,
      const JPH::Shape* hull);
  ~ChassisMotion();
  ChassisMotion(const ChassisMotion&)=delete;
  ChassisMotion& operator=(const ChassisMotion&)=delete;
  void PrepareStep(bool groundDrive,const std::vector<ChassisNeighbour>& neighbours);
  void ReadWheels(std::vector<WheelState>& output,bool beforeFirstTick,
      const std::vector<JPH::BodyID>& surfaces={}) const;
  // Query a shape at its world COM transform against the actual wheel volumes.
  // Before the first step, resolve suspension just as the initial wheel read
  // does; native wheel lengths still contain the unloaded constructor values.
  bool OverlapsWheels(const JPH::Shape& shape,const JPH::RMat44& transform,bool beforeFirstTick) const;
  bool CastHitsWheels(const JPH::Shape& shape,const JPH::RMat44& transform,
                     JPH::Vec3Arg direction,bool beforeFirstTick) const;
  double speed=0,steering=0;
  const JPH::VehicleConstraint& Constraint() const { return *vehicle; }
  const JPH::Shape* Hull() const { return hull_; }
 private:
  JPH::RefConst<JPH::Shape> hull_;
  double ClearSpeed(double requested,const std::vector<ChassisNeighbour>& neighbours) const;
  bool PivotClear(const std::vector<ChassisNeighbour>& neighbours) const;
  bool SteeringClear(const std::vector<ChassisNeighbour>& neighbours) const;
  bool QueryWheels(const JPH::Shape& shape,const JPH::RMat44& transform,
                   JPH::Vec3Arg direction,bool beforeFirstTick) const;
  struct SupportFilter final : JPH::ObjectLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==0; }
  } support;
  JPH::PhysicsSystem& physics;
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  BodyDefinition profile;
};
struct ChassisNeighbour { const ChassisMotion* motion; bool beforeFirstStep; };
bool IsChassis(MotionKind kind);
bool ValidChassis(const BodyDefinition& definition);
bool SameChassis(const ChassisProfile& a,const ChassisProfile& b);
// Native suspension/traction forces use the fixed neutral wheel center. This
// avoids an arbitrary contact point along a cylinder's flat supporting line.
JPH::Vec3 ChassisForcePoint(const ChassisProfile& profile,JPH::Vec3Arg attachment);
// Conservative local bounds for the hull and complete suspension/steering
// travel. Used for neighbour stopping/pivot clearance, never as wheel contact.
JPH::AABox ChassisEnvelope(const BodyDefinition& definition);
}
