#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

namespace JPH { class PhysicsSystem; class BodyFilter; class BodyID; class ObjectLayerFilter; }
namespace rr2nw::physics {
struct FixedFootprint {
  double bottom;
  std::array<double,2> z,halfWidth;
};
struct VehicleHull {
  static constexpr std::uint64_t FootPlateTag=0x525232464f4f54ULL;
  std::uint64_t geometryFingerprint=0;
  bool hasFootPlates=false;
  JPH::RefConst<JPH::Shape> shape;
  std::optional<std::array<SupportDrum,2>> drums;
  std::optional<FixedFootprint> footprint;
  std::vector<Point3> landingVertices;
  std::vector<Point3> rigidSole;
};
std::optional<unsigned> DriveDrumIndex(const JPH::Shape& shape,const JPH::SubShapeID& subShape);
// Y is the vertical gap to close at each world-space offset from the mass centre.
std::optional<JPH::Vec3> LandingTrim(const std::vector<Point3>& clearances);
constexpr float kDrumHullRadius=float(PhysicsWorld::ContactSkin);
float DrumRimRadius(const SupportDrum& drum);
enum class LandingGear { None, PairedSkids, RigidSole };
std::shared_ptr<const VehicleHull> BuildVehicleHull(const std::vector<std::vector<Point3>>& hulls,
    std::optional<std::array<SupportDrum,2>> drums,LandingGear landing=LandingGear::None,
    std::optional<std::size_t> groundBearingPart={},std::initializer_list<std::size_t> footParts={});
SpawnStatus FitFixedFootprint(const JPH::PhysicsSystem& physics,const JPH::ObjectLayerFilter& layers,
    const JPH::BodyFilter& surfaces,const SpawnRequest& request,double skin,Pose& pose,JPH::BodyID& support);
}
