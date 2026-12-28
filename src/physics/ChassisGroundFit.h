#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <optional>

namespace JPH { class PhysicsSystem; class Shape; class BodyFilter; class ObjectLayerFilter; }

namespace rr2nw::physics {
// Internal, read-only placement query. The support filter applies to the seed
// and actual wheel bearings inside the height band. ignoredUnit is excluded only from
// occupancy, never admitted as wheel support. waterHeight is supplied only when
// the owner's terrain/water policy enables buoyancy at this location.
struct ChassisGroundResult {
  SpawnStatus status=SpawnStatus::NoSupport;
  Pose pose;
  JPH::BodyID support;
};
std::optional<Pose> EstimateWheelPlane(const JPH::PhysicsSystem& physics,const SpawnRequest& request,
    const JPH::Shape& hull,const JPH::BodyFilter& supportFilter);
ChassisGroundResult FitChassisGround(const JPH::PhysicsSystem& physics,
    const SpawnRequest& request,const JPH::Shape& hull,const Bounds& bounds,
    const JPH::BodyFilter& supportFilter,const JPH::ObjectLayerFilter& occupancy,unsigned& wheelCasts,
    JPH::BodyID ignoredUnit={},
    std::optional<double> waterHeight=std::nullopt);
}
