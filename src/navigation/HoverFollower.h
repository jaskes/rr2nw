#pragma once
#include "GuidewayPassage.h"
#include "PhysicsWorld.h"
#include <cstdint>
#include <optional>

namespace rr2nw::navigation {
enum class HoverStatus { Moving, Waiting, Arrived, Invalid };

// Drive a fully actuated hover body along one collision-checked pose segment.
HoverStatus FollowHoverPose(physics::PhysicsWorld& world,physics::BodyHandle unit,const physics::Pose& goal,double speed);

// Follows one spatial goal. Only the mission owner advances the original route.
class HoverFollower {
public:
  // Guideway goals refer to the model origin. The body-space offset locates
  // its centre of mass as the vehicle rotates. Other goals refer to the COM.
  HoverStatus Update(physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 goal,double speed,
      bool fixedGuideway=false,physics::Point3 localMarkerToCenter={0,0,0});
private:
  unsigned Plan(const physics::PhysicsWorld& world,physics::BodyHandle unit,const physics::BodyState& state,
      physics::Point3 goal,std::optional<double> stableHeading,bool fixedGuideway);
  unsigned PlanGuideway(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 start,physics::Point3 goal,
      const physics::BodyState& state,const physics::FlightProfile& flight);
  enum class Steering { FaceTravel, AlignFirst, TurnInTransit };
  struct Leg {
    physics::Point3 end{};
    Steering steering=Steering::FaceTravel;
    physics::Quaternion rotation;
  };
  static Leg Aligned(physics::Point3 end,double heading);
  std::vector<Leg> path_;
  std::optional<physics::Pose> entrance_;
  std::optional<GuidewayPassage> passage_;
  physics::FlightProfile flight_{};
  physics::Point3 markerOffset_{0,0,0};
  unsigned guidewayCandidate_=0;
  std::optional<physics::Point3> goal_;
  bool guideway_=false;
  unsigned count_=0,next_=0;
  std::uint64_t retryTick_=0;
};
}
