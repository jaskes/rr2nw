#pragma once
#include "PhysicsWorld.h"
#include <vector>

namespace rr2nw::physics::archive { struct Writer; struct Reader; }
namespace rr2nw::navigation {

physics::Quaternion GuidewayAttitude(double yaw,double pitch);

// Expand one aperture along the vehicle's longitudinal axis. Retain the
// frontier between ticks and check each link in its actual travel direction.
class GuidewayPassage {
public:
  GuidewayPassage(physics::Pose anchor,physics::Point3 toward,double vehicleDiagonal,bool outbound=false);
  enum class Result { Searching, Connected, Exhausted };
  Result Advance(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose start,
      std::vector<physics::Pose>& path);
  void WriteState(physics::archive::Writer& out) const;
  static GuidewayPassage ReadState(physics::archive::Reader& in);
private:
  GuidewayPassage()=default;
  static constexpr unsigned layers=12,samplesPerLayer=675;
  struct Node { physics::Pose pose; unsigned parent; double yaw,pitch; };
  bool Connect(const physics::PhysicsWorld& world,physics::BodyHandle unit,physics::Pose start,
      unsigned node,std::vector<physics::Pose>& path) const;
  std::vector<Node> nodes_;
  unsigned layer_=1,sample_=0,first_=0,last_=1;
  double spacing_,radius_;
  bool outbound_;
};
}
