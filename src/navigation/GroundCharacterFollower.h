#pragma once
#include "GroundNavigation.h"
#include <optional>

namespace rr2nw::navigation {
struct GroundDestination {
  double x=0,z=0,minimumSupportY=0,maximumSupportY=0;
  physics::SurfaceId requiredSurface=0;
  // Zero requests the exact stance. A disc must identify terrain or one surface.
  double radius=0;
  bool terrainOnly=false;
};
enum class FollowStatus { Idle, Planning, Moving, Arrived, Stalled, Blocked, Partial, Rejected };

struct VehiclePathPoint;
enum class WalkingMarkerPolicy { KeepLayer, ObjectPatrol };
// Fit a steering point for the capsule. CenterAt retains the original arrival disc.
bool FitWalkingMarker(const physics::PhysicsWorld& world,const physics::BodyDefinition& body,
    physics::Point3 from,VehiclePathPoint& point,WalkingMarkerPolicy policy=WalkingMarkerPolicy::KeepLayer);
// For an object patrol, start with a marker on terrain. Select the floor
// below the authored height or fit a stance inside the same arrival disc.
bool SelectWalkingPatrolFloor(const physics::PhysicsWorld& world,const physics::BodyDefinition& body,
    physics::Point3 from,double terrainY,double markerY,VehiclePathPoint& point);
double WalkingApproachSpeed(double maximumSpeed,double acceleration,double distance);

struct WalkingDescent {
  double speed;
  Point3 landing;
  std::optional<Point3> departure;
  physics::SurfaceId support=0;
};
// An optional corridor endpoint is a floor sample. Check its stance and
// a drop from rest before committing even to the approach to that edge.
std::optional<WalkingDescent> FindWalkingDescent(const physics::PhysicsWorld& world,physics::BodyHandle walker,
    const physics::BodyDefinition& body,Point3 from,Point3 target,double pace,std::optional<GroundBoundary> edge={});

std::optional<WalkingDescent> PlanWalkingDescent(const physics::PhysicsWorld& world,physics::BodyHandle walker,
    const physics::BodyDefinition& body,Point3 from,Point3 target,double pace,const GroundNavMesh& mesh,
    const GroundPathResult& path,const GroundEndpoint& goal);

// A lower waypoint may admit a short, physically verified descent.
// No value means brake and replan. Ordinary ground probes remain strict.
std::optional<double> WalkingRouteSpeed(const physics::PhysicsWorld& world,physics::BodyHandle walker,
    const physics::BodyState& state,const physics::CharacterSupport& foot,Point3 target,double pace);

bool HasWalkingApproach(const physics::PhysicsWorld& world,physics::BodyHandle walker,const physics::BodyState& state,
    const physics::CharacterSupport& foot,Point3 target);

// A short, supported sidestep when a stationary body obstructs a walking leg.
std::optional<physics::Point3> FindWalkingBypass(const physics::PhysicsWorld& world,
    physics::BodyHandle walker,physics::BodyHandle blocker,const VehiclePathPoint& goal);

struct GroundPassingPlace {
  Point3 via,destination,trafficDirection;
  double rearClearance;
};
double PassingSightDistance(const physics::GroundObstacle& vehicle);
bool ClearPassingCourse(const physics::GroundObstacle& own,Point3 from,Point3 parked,
    const physics::GroundObstacle& priority,const std::vector<Point3>& course,double yawChange=0,
    double parkingRadius=0);
std::optional<GroundPassingPlace> FindCharacterPassingPlace(const physics::PhysicsWorld& world,
    physics::BodyHandle pedestrian,const physics::GroundObstacle& vehicle,Point3 direction,bool turning=false);

std::optional<GroundPassingPlace> FindWalkerPassingPlace(const physics::PhysicsWorld& world,
    physics::BodyHandle walker,const physics::GroundObstacle& vehicle,Point3 direction,bool turning=false,
    const std::vector<Point3>& priorityCourse={});

// One controller per controlled body. The world and supplied meshes must outlive it.
// An optional prebuilt local mesh may resolve an omitted narrow passage.
// Tick the world externally and call Update at each simulation boundary.
// Restoring the world invalidates this controller's body handle.
class GroundCharacterFollower {
 public:
  GroundCharacterFollower(physics::PhysicsWorld& world,const GroundNavMesh& mesh,physics::BodyHandle body,
      const GroundNavMesh* localMesh=nullptr);
  GroundCharacterFollower(const GroundCharacterFollower&)=delete;
  ~GroundCharacterFollower();
  bool Begin(std::uint64_t sequence,GroundDestination destination);
  bool Retry(std::uint64_t sequence);
  FollowStatus Update();
  FollowStatus Status() const { return status_; }
  GroundReason Reason() const { return reason_; }
 private:
  bool Plan();
  GroundReason SearchLocal();
  GroundReason SearchOn(const GroundNavMesh& mesh);
  void Stop(FollowStatus status,GroundReason reason=GroundReason::None);
  physics::PhysicsWorld& world_;
  const GroundNavMesh& mesh_;
  const GroundNavMesh* localMesh_;
  physics::BodyHandle body_;
  physics::BodyDefinition profile_;
  GroundDestination destination_;
  std::optional<GroundArrivalArea> arrival_;
  std::optional<GroundPathSearch> search_;
  FollowStatus status_=FollowStatus::Idle;
  GroundReason reason_=GroundReason::None;
  std::uint64_t sequence_=0,progressTick_=0;
  std::optional<std::uint64_t> lastTick_,firstStall_;
  Point3 stallPosition_{};
  std::size_t corner_=0;
  unsigned retries_=0;
  bool usingLocalMesh_=false;
  double bestDistance_=0;
};
}
