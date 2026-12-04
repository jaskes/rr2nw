#pragma once

#include "LegacyLevelMovement.h"
#include "LegacyPhysicsSession.h"
#include "CharacterSwimming.h"
#include "mathlib.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw {
// A surface route may enter the water with downward momentum. The scripted
// pilot uses the same vertical strafe input as a player to regain the waterline.
inline double MissionSwimInput(const LegacyLevelMovement& movement,const KR_ObjectID& player,bool* active=nullptr) {
  physics::BodyHandle handle;
  physics::BodyState state;
  const auto& world=movement.PhysicsSession().World();
  bool swimming=false;
  if (!movement.ReadBody(player,handle,state) || !world.ReadSwimming(handle,swimming))
    throw std::runtime_error("walk lost the player body");
  if (active) *active=swimming;
  if (!swimming) return 0.;
  physics::BodyDefinition body;
  if (!world.ReadDefinition(handle,body)) throw std::runtime_error("swimming player lost its profile");
  return navigation::SurfaceSwimSpeed(body.swim,*world.Definition()->scene.waterHeight,state.pose.position.y)/body.swim.verticalSpeed;
}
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
