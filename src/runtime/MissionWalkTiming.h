#pragma once

#include "LegacyLevelMovement.h"
#include "LegacyPhysicsSession.h"
#include "mathlib.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw {
// Retail walk checks advance one physics tick per input sample. Count bends
// and allow for acceleration and braking. Stall detection is independent.
inline double MissionWalkTickLimit(const LegacyLevelMovement& movement,const KR_ObjectID& player,
    CFVector3 from,const std::vector<CFVector3>& corners,const CFVector3& target,double minimumTicks) {
  physics::BodyHandle handle;
  physics::BodyState state;
  physics::BodyDefinition body;
  if (!movement.ReadBody(player,handle,state) || !movement.PhysicsSession().World().ReadDefinition(handle,body) ||
      body.motion!=physics::MotionKind::Character || !(body.character.speed>0.) || !std::isfinite(body.character.speed))
    throw std::runtime_error("walk requires a physical pedestrian");
  double length=0.;
  for (const auto& corner:corners) {
    length+=Abs(corner-from);
    from=corner;
  }
  length+=Abs(target-from);
  return (std::max)(minimumTicks,2.*length/(body.character.speed*physics::PhysicsWorld::TickSeconds));
}
}
