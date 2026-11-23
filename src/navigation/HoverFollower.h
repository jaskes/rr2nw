#pragma once
#include "PhysicsWorld.h"
#include <array>
#include <cstdint>
#include <optional>

namespace rr2nw::navigation {
enum class HoverStatus { Moving, Waiting, Arrived, Invalid };

// Follows one spatial goal. Only the mission owner advances the original route.
class HoverFollower {
public:
  HoverStatus Update(physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 goal,double speed,
      bool fixedGuideway=false);
private:
  std::array<physics::Point3,3> path_{};
  std::optional<physics::Point3> goal_;
  unsigned count_=0,next_=0;
  std::uint64_t retryTick_=0;
};
}
