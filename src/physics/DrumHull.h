#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

namespace JPH { class PhysicsSystem; class BodyFilter; class BodyID; class ObjectLayerFilter; }
namespace rr2nw::physics {
struct DrumHull {
  JPH::RefConst<JPH::Shape> shape;
  std::array<SupportDrum,2> drums;
};
std::shared_ptr<const DrumHull> BuildDrumHull(const std::vector<std::vector<Point3>>& hulls,
    std::array<SupportDrum,2> drums);
SpawnStatus FitDrumHull(const JPH::PhysicsSystem& physics,const JPH::ObjectLayerFilter& layers,
    const JPH::BodyFilter& surfaces,const SpawnRequest& request,double skin,Pose& pose,JPH::BodyID& support);
}
