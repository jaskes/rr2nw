#pragma once
#include "GroundVehicleFollower.h"
#include "GroundNavigation.h"
#include <map>
#include <tuple>

namespace rr2nw::navigation {
std::optional<VehiclePathPoint> FindWheeledPassingPlace(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course,bool forward,bool terrainOnly);
// Leave a confined lane in reverse, then turn into a wheel-supported shoulder.
std::vector<VehiclePathPoint> FindWheeledPassingRetreat(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::GroundObstacle& traffic,const std::vector<physics::Point3>& course,bool terrainOnly);

struct WheeledArrival {
  VehiclePathPoint entry,turnStart,turnEnd,arrival;
};
// Connect a driveable corridor to a wheel-supported marker outside the eroded mesh.
std::vector<VehiclePathPoint> FindWheeledParkingLane(const GroundNavMesh& mesh,GroundEndpoint departure,
    const GroundQueryLimits& limits,const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,const VehiclePathPoint& goal,double heading,double rideHeight,bool terrainOnly);
// A steering region inside the authored disc, if an offset fits more route headings.
std::optional<VehiclePathPoint> FitWheeledMarkerRegion(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,const physics::Pose& start,const VehiclePathPoint& goal,physics::Point3 next,
    bool keepClearApproach=false);
// Find a supported entry lane for a marker which cannot be driven into head-on.
std::optional<WheeledArrival> FindWheeledArrival(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,physics::Point3 from,const VehiclePathPoint& goal,
    std::optional<physics::Point3> next,bool terrainOnly);

class WheeledApproachSearch {
 public:
  WheeledApproachSearch(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyState& state,std::size_t target);
  std::size_t Target() const { return target_; }
  // One operation tries a connector or a forward/reverse steering primitive.
  // No result means pending. An empty path means the local search exhausted its budget.
  std::optional<std::vector<VehiclePathPoint>> Advance(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyDefinition& body,const VehiclePathPoint& goal,bool terrainOnly,unsigned operations);
  void WriteState(physics::archive::Writer& out) const;
  static WheeledApproachSearch ReadState(physics::archive::Reader& in,std::size_t pathSize);
 private:
  WheeledApproachSearch()=default;
  struct Node {
    physics::Pose pose;
    physics::SurfaceId surface;
    double cost,rank,curvature,distance;
    unsigned parent;
    bool forward,closed;
  };
  using Key=std::tuple<int,int,int,int,physics::SurfaceId,bool>;
  std::vector<Node> nodes_;
  std::map<Key,double> cheapest_;
  std::optional<double> flatFloor_;
  std::size_t target_=0;
  unsigned expanded_=0,current_=0,action_=7;
};
}
