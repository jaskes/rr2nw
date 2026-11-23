#include "WaterFollower.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
VehicleFollowStatus SailTo(physics::PhysicsWorld& world,physics::BodyHandle handle,
    const VehiclePathPoint& goal,double cruiseSpeed) {
  physics::BodyState state;
  if (!world.Read(handle,state)) return VehicleFollowStatus::Invalid;
  const auto p=state.pose.position;
  const auto atHeading=goal.CenterAt(state.pose.rotation);
  const bool reached=std::hypot(atHeading.x-p.x,atHeading.z-p.z)<=goal.radius;
  const double dx=goal.center.x-p.x,dz=goal.center.z-p.z;
  const double distance=std::hypot(dx,dz);
  const auto forward=physics::RotateVector(state.pose.rotation,{0,0,1});
  double error=std::atan2(forward.z*dx-forward.x*dz,forward.x*dx+forward.z*dz);
  double speed=std::min(cruiseSpeed,distance)*std::max(0.,1-std::abs(error));
  // A marker aft of the mass centre describes a circle when the ship turns.
  // Sail to the fixed centre of the authored arrival pose; turn there if the
  // stern has yet to cross the marker. Steering at the stern itself can orbit it.
  if (goal.marker && distance<goal.radius*.5) {
    const auto marker=goal.marker->position;
    const double ax=atHeading.x-marker.x,az=atHeading.z-marker.z;
    const double bx=goal.center.x-marker.x,bz=goal.center.z-marker.z;
    error=std::atan2(az*bx-ax*bz,ax*bx+az*bz);
    speed=0;
  }
  if (reached) speed=0;
  if (!world.Drive(handle,speed,reached ? 0 : std::clamp(error*2,-1.,1.))) return VehicleFollowStatus::Invalid;
  return reached ? VehicleFollowStatus::Arrived : VehicleFollowStatus::Driving;
}
}
