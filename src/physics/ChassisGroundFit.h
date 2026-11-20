#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <optional>

namespace JPH { class PhysicsSystem; class Shape; }

namespace rr2nw::physics {
// Internal, read-only placement query. An invalid support ID permits all static
// surfaces inside the explicit height band. ignoredUnit is excluded only from
// occupancy, never admitted as wheel support. waterHeight is supplied only when
// the owner's terrain/water policy enables buoyancy at this location.
struct ChassisGroundResult {
  SpawnStatus status=SpawnStatus::NoSupport;
  Pose pose;
  JPH::BodyID support;
};
ChassisGroundResult FitChassisGround(const JPH::PhysicsSystem& physics,
    const SpawnRequest& request,const JPH::Shape& hull,const Bounds& bounds,
    JPH::BodyID requiredSupport={},JPH::BodyID ignoredUnit={},
    std::optional<double> waterHeight=std::nullopt);
}
