#pragma once
#include "GuidewayPassage.h"
#include "GuidewayRecording.h"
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
  void SetPassageDirectory(std::filesystem::path directory,bool bake=false,GuidewayFileSource packaged={});
  unsigned LoadedPassages() const { return loadedPassages_; }
  bool Waiting(std::uint64_t tick) const { return goal_ && !count_ && retryTick_>tick; }
  unsigned BakedPassages() const { return bakedPassages_; }
  // Guideway goals refer to the model origin. The body-space offset locates
  // its centre of mass as the vehicle rotates. Other goals refer to the COM.
  HoverStatus Update(physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 goal,double speed,
      bool fixedGuideway=false,physics::Point3 localMarkerToCenter={0,0,0},double arrivalRadius=.55);
  void WriteState(physics::archive::Writer& out) const;
  static HoverFollower ReadState(physics::archive::Reader& in,const physics::FlightProfile& flight,
      std::filesystem::path directory,GuidewayFileSource packaged={});
private:
  static constexpr unsigned headings=180,ringSamples=8,passSize=headings*(1+2*ringSamples);
  unsigned Plan(const physics::PhysicsWorld& world,physics::BodyHandle unit,const physics::BodyState& state,
      physics::Point3 goal,std::optional<double> stableHeading,bool fixedGuideway,double arrivalRadius);
  unsigned PlanGuideway(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Point3 start,physics::Point3 goal,
      const physics::BodyState& state,const physics::FlightProfile& flight,double arrivalRadius);
  enum class Steering { FaceTravel, AlignFirst, TurnInTransit };
  struct Leg {
    physics::Point3 end{};
    Steering steering=Steering::FaceTravel;
    physics::Quaternion rotation;
  };
  static Leg Aligned(physics::Point3 end,double heading);
  std::vector<Leg> path_;
  std::optional<physics::Pose> entrance_;
  std::optional<physics::Pose> passageDestination_;
  std::optional<GuidewayPassage> passage_;
  std::filesystem::path passageDirectory_;
  GuidewayFileSource packaged_;
  std::optional<GuidewayRecording> recording_;
  std::vector<physics::Pose> plannedStops_;
  bool bake_=false,triedRecording_=false,recordUseful_=false;
  unsigned loadedPassages_=0,bakedPassages_=0;
  physics::FlightProfile flight_{};
  physics::Point3 markerOffset_{0,0,0};
  unsigned guidewayCandidate_=0;
  std::optional<physics::Point3> goal_;
  bool guideway_=false;
  unsigned count_=0,next_=0;
  std::uint64_t retryTick_=0;
};
}
