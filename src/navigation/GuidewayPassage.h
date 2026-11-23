#pragma once
#include "PhysicsWorld.h"
#include <vector>

namespace rr2nw::navigation {

physics::Quaternion GuidewayAttitude(double yaw,double pitch);

// Search backwards from a clear pose at the route marker. Each node retains
// a checked connection towards the marker. Only the search cursor spans ticks.
class GuidewayPassage {
public:
  GuidewayPassage(physics::Pose end,physics::Point3 start,double vehicleDiagonal);
  enum class Result { Searching, Connected, Exhausted };
  Result Advance(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose start,
      std::vector<physics::Pose>& path);
private:
  struct Node { physics::Pose pose; unsigned parent; double yaw,pitch; };
  bool Connect(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose start,
      unsigned node,std::vector<physics::Pose>& path) const;
  std::vector<Node> nodes_;
  unsigned layer_=1,sample_=0,first_=0,last_=1;
  double spacing_,radius_;
};
}
