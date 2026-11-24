#pragma once
#include "PhysicsWorld.h"
#include <filesystem>
#include <functional>
#include <vector>

namespace rr2nw::navigation {
struct GuidewayRecording {
  static constexpr double GoalTolerance=.54; // Reserve 1 cm of the .55 m route tolerance for tracking.
  physics::Pose approach;
  std::vector<physics::Pose> stops;
  void Observe(physics::Pose actual);
  bool Simplify(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose end);
};
// A Level package can supply a verified route by its canonical filename.
// Local recordings live alongside the cooked ground tiles for this scene.
using GuidewayFileSource=std::function<std::filesystem::path(const std::filesystem::path&)>;
bool ReadGuidewayRecording(const std::filesystem::path& directory,physics::Point3 marker,physics::Pose start,
    GuidewayRecording& recording,const GuidewayFileSource& packaged={});
bool WriteGuidewayRecording(const std::filesystem::path& directory,physics::Point3 marker,const GuidewayRecording& recording);
}
