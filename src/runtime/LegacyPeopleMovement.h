#pragma once
#include "LegacyPhysicsSession.h"
#include "GroundVehicleFollower.h"
#include "HoverFollower.h"
#include "WaterFollower.h"
#include "GroundNavigation.h"
#include "GroundTileArchive.h"
#include <list>

class People;
namespace rr2nw::physics {
class LegacyPeopleMovement {
public:
  LegacyPeopleMovement(std::shared_ptr<const WorldDefinition> level,LegacyPhysicsSession& session);
  void Start(People& actor);
  void Stop(std::int32_t owner);
  void Update();
  unsigned Detours(std::int32_t owner) const;
private:
  struct Route {
    People* actor=nullptr;
    LegacyPeopleRoute source;
    std::vector<navigation::VehiclePathPoint> path;
    std::vector<std::optional<std::size_t>> nodes;
    std::optional<std::size_t> repeat;
    std::unique_ptr<navigation::GroundVehicleFollower> vehicle;
    navigation::HoverFollower hover;
    navigation::WaterFollower ship;
    BodyHandle blocker;
    navigation::VehicleObstruction bumper;
    std::optional<GroundObstacle> waitingFor;
    Bounds waitingRegion{};
    std::vector<Bounds> waitingMechanisms;
    MotionKind motion=MotionKind::Rigid;
    double speed=0;
    std::size_t target=1;
    unsigned detourAttempts=0,detours=0;
    bool prepared=false,finished=false,blocked=false,trace=false;
    std::uint64_t retryTick=0,progressTick=0;
    double bestDistance=0;
  };
  void Prepare(Route& route,const LegacyBodyBinding& binding,BodyHandle handle);
  void Retry(Route& route,BodyHandle handle);
  void WaitForPassage(Route& route,BodyHandle handle);
  const navigation::GroundNavMesh& RouteMesh(const BodyDefinition& body,navigation::GroundTileRect area,
      const navigation::GroundBakeSettings& settings);
  std::shared_ptr<const WorldDefinition> level_;
  navigation::GroundTileArchive archive_;
  LegacyPhysicsSession& session_;
  std::map<std::int32_t,Route> routes_;
  std::list<navigation::GroundNavMesh> meshes_;
};
}
