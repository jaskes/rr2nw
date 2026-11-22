#pragma once
#include "PhysicsWorld.h"

namespace rr2nw::navigation {
struct WheelPathPoint {
  physics::Point3 center;
  double radius,verticalTolerance;
  physics::SurfaceId requiredSurface=0;
};
enum class WheelFollowStatus { Driving, Arrived, Stalled, Invalid };
// Tracks an ordered list of independently accepted world-space body centers.
// The caller owns path planning and ticks the physics world. A stalled path
// brakes the vehicle so the planner can supply a different approach.
class WheeledPathFollower {
  struct Cursor {
    std::size_t next=0;
    std::uint64_t progressTick=0;
    std::optional<std::uint64_t> updated;
    double bestDistance=0,shuntSteer=0;
    bool reverse=false,chooseGear=true,shunting=false;
    WheelFollowStatus status=WheelFollowStatus::Invalid;
  };
 public:
  class Checkpoint {
    friend class WheeledPathFollower;
    Cursor cursor_;
    std::shared_ptr<const std::vector<WheelPathPoint>> path_;
    std::uint64_t tick_=0;
  };
  WheeledPathFollower(physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      std::vector<WheelPathPoint> points,double cruiseSpeed);
  ~WheeledPathFollower();
  WheeledPathFollower(const WheeledPathFollower&)=delete;
  WheelFollowStatus Update();
  std::size_t Next() const { return cursor_.next; }
  bool Shunting() const { return cursor_.shunting; }
  Checkpoint Capture() const;
  // Restore the paired world snapshot first. Rebind this course to its UnitId.
  bool Restore(const Checkpoint& checkpoint);
 private:
  physics::PhysicsWorld& world_;
  physics::BodyHandle vehicle_;
  std::shared_ptr<const std::vector<WheelPathPoint>> path_;
  std::vector<double> cornerSpeedSquared_;
  std::vector<physics::WheelState> wheels_;
  physics::ChassisProfile chassis_;
  physics::Point3 start_{};
  double cruise_=0;
  Cursor cursor_;
  WheelFollowStatus Stop(WheelFollowStatus status);
  WheelFollowStatus Drive(double target,double steering,double speed);
};
}
