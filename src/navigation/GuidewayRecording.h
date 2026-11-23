#pragma once
#include "PhysicsWorld.h"
#include <filesystem>
#include <vector>

namespace rr2nw::navigation {
struct GuidewayRecording {
  physics::Pose approach;
  std::vector<physics::Pose> stops;
  void Observe(physics::Pose actual);
  bool Simplify(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose end);
};
// Stored alongside the cooked ground tiles for this collision scene. The
// player only reads these hints; the movement lab writes completed manoeuvres.
bool ReadGuidewayRecording(const std::filesystem::path& directory,physics::Point3 marker,physics::Pose start,
    GuidewayRecording& recording);
bool WriteGuidewayRecording(const std::filesystem::path& directory,physics::Point3 marker,const GuidewayRecording& recording);
}
