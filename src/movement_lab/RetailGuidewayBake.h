#pragma once
#include "PhysicsWorld.h"
#include <functional>

namespace rr2nw::navigation {
// Each candidate must pass the caller's physical drive before the search stops.
using GuidewayDriveTest=std::function<bool(const std::vector<physics::Pose>&)>;
bool PlanGuidewayRecording(const physics::PhysicsWorld& world,const physics::BodyHandle& unit,
    physics::Pose start,physics::Point3 modelMarker,physics::Point3 localCenter,const GuidewayDriveTest& drive,
    const std::vector<physics::Pose>& withdrawal={},const std::vector<physics::Pose>& knownPassage={});
}
