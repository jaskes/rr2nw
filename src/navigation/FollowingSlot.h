#pragma once
#include "PhysicsWorld.h"

namespace rr2nw::navigation {
struct FollowingSlot {
  static constexpr unsigned Count=5;
  physics::Point3 marker; // Support surface for ground and water, centre altitude for flight.
  unsigned index;
};
// Starts at the previously accepted slot. An occupied or unsupported position
// is skipped. The caller's ordinary point navigator establishes reachability.
std::optional<FollowingSlot> FindFollowingSlot(const physics::PhysicsWorld& world,physics::BodyHandle follower,
    physics::BodyHandle leader,double clearance,unsigned first);
}
