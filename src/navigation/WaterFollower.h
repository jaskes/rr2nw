#pragma once
#include "GroundVehicleFollower.h"

namespace rr2nw::navigation {
// Cruise to one waterborne waypoint. The caller owns route order and the clock.
VehicleFollowStatus SailTo(physics::PhysicsWorld& world,physics::BodyHandle handle,
    const VehiclePathPoint& goal,double cruiseSpeed);
}
