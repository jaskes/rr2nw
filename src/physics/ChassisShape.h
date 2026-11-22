#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Geometry/AABox.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>
#include <Jolt/Physics/Collision/SimShapeFilter.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>

namespace rr2nw::physics {
// Constant conservative tyre space for Unit contacts: all suspension travel
// and permitted steering. It is deliberately not the current animated tyre.
Point3 ChassisWheelSweptExtent(const BodyDefinition& definition,std::size_t axle);
JPH::AABox ChassisWheelEnvelope(const BodyDefinition& definition,std::size_t axle,bool positiveX);

// One immutable native body shape: hull plus tagged wheel guards. The origin
// and COM stay those of the hull. The owner must also retain hull mass/inertia
// and use the original hull, not these non-buoyant guards, for immersion.
JPH::RefConst<JPH::Shape> BuildChassisCollisionShape(const BodyDefinition& definition,const JPH::Shape* hull);
bool IsChassisWheelGuard(const JPH::Shape* shape);

// Simulation and explicit queries have separate Jolt filter hooks. World
// terrain/mechanisms interact with the hull and native suspension; Units and
// CharacterVirtual queries see the complete fixed collision shape.
class ChassisSimulationFilter final : public JPH::SimShapeFilter {
 public:
  explicit ChassisSimulationFilter(JPH::ObjectLayer worldLayer):worldLayer_(worldLayer) {}
  bool ShouldCollide(const JPH::Body& body1,const JPH::Shape* shape1,const JPH::SubShapeID&,
      const JPH::Body& body2,const JPH::Shape* shape2,const JPH::SubShapeID&) const override;
 private:
  JPH::ObjectLayer worldLayer_;
};
class ChassisHullQueryFilter final : public JPH::ShapeFilter {
 public:
  bool ShouldCollide(const JPH::Shape* shape,const JPH::SubShapeID&) const override;
  bool ShouldCollide(const JPH::Shape* shape1,const JPH::SubShapeID&,
      const JPH::Shape* shape2,const JPH::SubShapeID&) const override;
};
}
