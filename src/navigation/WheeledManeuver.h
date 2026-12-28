#pragma once
#include "GroundVehicleFollower.h"
#include "GroundNavigation.h"
#include <map>
#include <tuple>

namespace rr2nw::navigation {
// A gear preference for an almost transverse destination. The normal
// steering, braking and tyre checks still govern the actual drive.
bool FitsLevelForwardTurn(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::Pose& from,double turn,bool terrainOnly);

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
      const physics::BodyDefinition& body,const VehiclePathPoint& goal,unsigned castBudget,unsigned* spent=nullptr);
  bool Finished() const { return point_==pointCount; }
  void WriteState(physics::archive::Writer& out) const;
  static WheeledMarkerSearch ReadState(physics::archive::Reader& in,bool detour=false);
 private:
  static constexpr unsigned pointCount=1+3*8;
  double incoming_=0,outgoing_=0;
  unsigned point_=0,heading_=0,hits_=0,best_=0,winner_=0;
  bool keepClear_=false;
};
// A stationary driver can yield after a complete heading or approach. A
// completed region fits both the corridor and its turning fallback. Only
// search progress survives a tick, never a path through moving traffic.
class WheeledDetourSearch {
 public:
  // False means pending. True with an empty output keeps the original target.
  bool FitRegion(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,const physics::BodyDefinition& body,
      const physics::Pose& start,const VehiclePathPoint& goal,physics::Point3 next,
      unsigned& remaining,std::optional<VehiclePathPoint>& result);
  bool FitArrival(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,const physics::BodyDefinition& body,
      physics::Point3 from,const VehiclePathPoint& goal,std::optional<physics::Point3> next,
      bool terrainOnly,unsigned castBudget,std::optional<WheeledArrival>& result);
  // One directed marker, one ordered set of reverse entries. Retain only
  // the next trial. Each candidate uses the live departure and traffic.
  bool FitParking(const GroundNavMesh& mesh,GroundEndpoint departure,const GroundQueryLimits& limits,
      const physics::PhysicsWorld& world,physics::BodyHandle vehicle,const physics::BodyDefinition& body,
      const VehiclePathPoint& goal,double heading,double rideHeight,bool terrainOnly,
      unsigned& remaining,std::vector<VehiclePathPoint>& result);
  bool StartedParking() const { return parking_!=0; }
  bool ParkingExhausted() const { return parking_==parkingTrials && revisit_.empty(); }
  void WriteState(physics::archive::Writer& out) const;
  static WheeledDetourSearch ReadState(physics::archive::Reader& in,bool legacy=false);
 private:
  std::optional<WheeledMarkerSearch> marker_;
  static constexpr unsigned parkingTrials=32*3;
  unsigned approach_=0,parking_=0;
  struct ParkingRetry { std::uint8_t trial; physics::Point3 probe; };
  std::vector<ParkingRetry> revisit_;
};
// A stopped vehicle needs the entry point before building its detour.
std::optional<VehiclePathPoint> FitWheeledMarkerRegion(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,const physics::Pose& start,const VehiclePathPoint& goal,physics::Point3 next,
    bool keepClearApproach=false);
// Find a supported entry lane for a marker which cannot be driven into head-on.
std::optional<WheeledArrival> FindWheeledArrival(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
    const physics::BodyDefinition& body,physics::Point3 from,const VehiclePathPoint& goal,
    std::optional<physics::Point3> next,bool terrainOnly);

// Turn before a long return down the same lane. The caller holds the
// vehicle still while the steering queue checks the three arcs.
class WheeledTurnaround {
 public:
  static std::optional<WheeledTurnaround> Begin(const physics::ChassisProfile& chassis,
      const physics::Pose& start,physics::Point3 previous,physics::Point3 corner,physics::Point3 next);
  // False while pending. An empty result on completion leaves ordinary reverse available.
  bool Advance(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyDefinition& body,physics::Point3 next,double localSide,bool terrainOnly);
  const std::vector<VehiclePathPoint>& Path() const { return path_; }
  void WriteState(physics::archive::Writer& out) const;
  static WheeledTurnaround ReadState(physics::archive::Reader& in,bool legacyFullLock=false);
 private:
  static constexpr unsigned maxSlices=64;
  unsigned slices_=0;
  bool reverseFirst_=false,fullLock_=false;
  std::optional<physics::Pose> origin_;
  physics::Pose pose_{};
  double travelled_=0;
  std::vector<VehiclePathPoint> path_;
};

// Select a steering target within the current route leg. The last point
// is the next mandatory marker (inclusive), or the end of the path.
std::optional<std::size_t> WheeledApproachTarget(const physics::ChassisProfile& chassis,
    const physics::Pose& start,const std::vector<VehiclePathPoint>& path,std::size_t first,std::size_t last);

// A view of the current leg, reconstructed from the saved route each tick.
// Only soft funnel corners may be replaced. The destination still owns arrival.
struct WheeledCorridor {
  const std::vector<VehiclePathPoint>& path;
  std::size_t first,last;
  bool NeedsSteering(const physics::BodyDefinition& body,const physics::BodyState& start) const;
  double Estimate(physics::Point3 origin,const physics::Pose& pose,double radius) const;
};

class WheeledApproachSearch {
 public:
  WheeledApproachSearch(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyState& state,std::size_t target);
  std::size_t Target() const { return target_; }
  // Each operation tries one connector or one steering primitive. Grade
  // previews get a separate batch per three operations and cannot admit
  // a path point. Only fitted edges can become parents.
  // No result means pending. An empty path means the local search exhausted its budget.
  std::optional<std::vector<VehiclePathPoint>> Advance(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyDefinition& body,const VehiclePathPoint& goal,bool terrainOnly,unsigned operations,
      const WheeledCorridor* corridor=nullptr);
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
    bool tentative=false;
  };
  using Key=std::tuple<int,int,int,int,physics::SurfaceId,bool>;
  std::vector<Node> nodes_;
  std::map<Key,double> cheapest_;
  std::optional<double> flatFloor_;
  std::size_t target_=0;
  unsigned expanded_=0,current_=0,action_=7;
  bool grade_=false;
};
}
