#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <stdexcept>
#include <algorithm>
#include <vector>

namespace rr2nw::admission {
constexpr float kStep = 0.0125f;
constexpr JPH::ObjectLayer kStatic = 0, kDynamic = 1;
constexpr JPH::ObjectLayer kCharacterProxy = 2;

inline void Require(bool condition, const char* reason) {
  if (!condition) throw std::runtime_error(reason);
}

class Registration {
 public:
  Registration() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory;
    JPH::RegisterTypes();
  }
  ~Registration() {
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
  }
  Registration(const Registration&) = delete;
  Registration& operator=(const Registration&) = delete;
};

class BroadLayers final : public JPH::BroadPhaseLayerInterface {
 public:
  JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
    return JPH::BroadPhaseLayer(layer == kStatic ? 0 : 1);
  }
};

class PairFilter final : public JPH::ObjectLayerPairFilter {
 public:
  bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
    if (a == kCharacterProxy && b == kCharacterProxy) return false;
    return a != kStatic || b != kStatic;
  }
};

class BroadFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
 public:
  bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
    return a != kStatic || b == JPH::BroadPhaseLayer(1);
  }
};

// Shared admission fixture. Not the production physics owner.
class World {
 public:
  explicit World(unsigned maximumBodies = 2048) : allocator(16 * 1024 * 1024), jobs(JPH::cMaxPhysicsJobs) {
    physics.Init(maximumBodies, 0, 8192, 8192, layers, broadFilter, pairFilter);
    owned.reserve(maximumBodies);
  }
  ~World() {
    auto& bodies = physics.GetBodyInterface();
    for (const auto id : owned) {
      bodies.RemoveBody(id);
      bodies.DestroyBody(id);
    }
  }
  JPH::BodyID Add(const JPH::Shape* shape, JPH::RVec3 position,
                  JPH::EMotionType motion = JPH::EMotionType::Static,
                  JPH::EMotionQuality quality = JPH::EMotionQuality::Discrete,
                  float mass = 0.0f, JPH::Quat rotation = JPH::Quat::sIdentity()) {
    JPH::BodyCreationSettings settings(shape, position, rotation,
        motion, motion == JPH::EMotionType::Static ? kStatic : kDynamic);
    settings.mMotionQuality = quality;
    settings.mAllowSleeping = false;
    if (mass > 0) {
      settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
      settings.mMassPropertiesOverride.mMass = mass;
    }
    const auto id = physics.GetBodyInterface().CreateAndAddBody(
        settings, JPH::EActivation::Activate);
    Require(!id.IsInvalid(), "body allocation failed");
    owned.push_back(id);
    return id;
  }
  void Remove(JPH::BodyID id) {
    const auto found = std::find(owned.begin(), owned.end(), id);
    Require(found != owned.end(), "removing unowned admission body");
    physics.GetBodyInterface().RemoveBody(id);
    physics.GetBodyInterface().DestroyBody(id);
    owned.erase(found);
  }
  void Step(unsigned count = 1, float dt = kStep) {
    for (unsigned i = 0; i < count; ++i)
      Require(physics.Update(dt, 1, &allocator, &jobs) ==
                  JPH::EPhysicsUpdateError::None,
              "physics capacity/update error");
  }
  BroadLayers layers;
  PairFilter pairFilter;
  BroadFilter broadFilter;
  JPH::TempAllocatorImpl allocator;
  JPH::JobSystemSingleThreaded jobs;
  JPH::PhysicsSystem physics;
  std::vector<JPH::BodyID> owned;
};

} // namespace rr2nw::admission
