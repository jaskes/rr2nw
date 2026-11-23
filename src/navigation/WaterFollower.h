#pragma once
#include "GroundVehicleFollower.h"

namespace rr2nw::navigation {
class WaterFollower {
 public:
  VehicleFollowStatus Update(physics::PhysicsWorld& world,physics::BodyHandle handle,
      const VehiclePathPoint& goal,double cruiseSpeed);
 private:
  std::optional<physics::Point3> goal_;
  std::vector<VehiclePathPoint> waypoints_;
  std::size_t next_=0;
  double depth_=0;
};
}
