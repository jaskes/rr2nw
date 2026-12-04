#pragma once
#include "PhysicsWorld.h"
#include <algorithm>

namespace rr2nw::navigation {
inline double SurfaceSwimHeight(const physics::SwimProfile& profile,double water) {
  return water-profile.referenceHeight-profile.hysteresis;
}
inline double SurfaceSwimSpeed(const physics::SwimProfile& profile,double water,double height) {
  const double error=SurfaceSwimHeight(profile,water)-height;
  return std::clamp(error*profile.response,-profile.verticalSpeed,profile.verticalSpeed);
}
}
