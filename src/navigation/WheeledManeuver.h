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
// Finish a heading before yielding at the wheel cast budget. The route owns
// the original marker throughout the search, including across a checkpoint.
class WheeledMarkerSearch {
 public:
  static std::optional<WheeledMarkerSearch> Begin(const physics::LegacyTerrain& terrain,const physics::Pose& start,
      const VehiclePathPoint& goal,physics::Point3 next,bool keepClearApproach);
  // Always test one pose, even with a zero budget or no support layer.
  std::optional<VehiclePathPoint> Advance(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyDefinition& body,const VehiclePathPoint& goal,unsigned castBudget);
  bool Finished() const { return point_==pointCount; }
  void WriteState(physics::archive::Writer& out) const;
  static WheeledMarkerSearch ReadState(physics::archive::Reader& in);
 private:
  static constexpr unsigned pointCount=1+3*8;
  double incoming_=0,outgoing_=0;
  unsigned point_=0,heading_=0,hits_=0,best_=0,winner_=0;
  bool keepClear_=false;
};
// A stopped vehicle needs the entry point before building its detour.
std::optional<VehiclePathPoint> FitWheeledMarkerRegion(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,const physics::Pose& start,const VehiclePathPoint& goal,physics::Point3 next,
    bool keepClearApproach=false);
// Find a supported entry lane for a marker which cannot be driven into head-on.
std::optional<WheeledArrival> FindWheeledArrival(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,physics::Point3 from,const VehiclePathPoint& goal,
    std::optional<physics::Point3> next,bool terrainOnly);

// Select a steering target within the current route leg. The last point
// is the next mandatory marker (inclusive), or the end of the path.
std::optional<std::size_t> WheeledApproachTarget(const physics::ChassisProfile& chassis,
    const physics::Pose& start,const std::vector<VehiclePathPoint>& path,std::size_t first,std::size_t last);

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
