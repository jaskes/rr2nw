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
  unsigned Plan(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 start,physics::Point3 goal,
      std::optional<double> stableHeading,bool fixedGuideway);
  unsigned PlanGuideway(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 start,physics::Point3 goal,
      double heading,const physics::FlightProfile& flight);
  unsigned guidewayCandidate_=0;
  std::array<physics::Point3,3> path_{};
  std::array<std::optional<double>,3> headings_{};
  std::optional<physics::Point3> goal_;
  bool guideway_=false;
  unsigned count_=0,next_=0;
  std::uint64_t retryTick_=0;
};
}
