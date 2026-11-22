#pragma once
#include "LegacyPhysicsSession.h"
#include "GroundVehicleFollower.h"

class People;
namespace rr2nw::physics {
class LegacyPeopleMovement {
public:
  LegacyPeopleMovement(std::shared_ptr<const WorldDefinition> level,LegacyPhysicsSession& session)
      :level_(std::move(level)),session_(session) {}
  void Start(People& actor);
  void Stop(std::int32_t owner);
  void Update();
private:
  struct Route {
    People* actor=nullptr;
    LegacyPeopleRoute source;
    std::vector<navigation::VehiclePathPoint> path;
    std::vector<std::optional<std::size_t>> nodes;
    std::optional<std::size_t> repeat;
    std::unique_ptr<navigation::GroundVehicleFollower> vehicle;
    MotionKind motion=MotionKind::Rigid;
    double speed=0;
    std::size_t target=1;
    bool prepared=false,finished=false,blocked=false;
    std::uint64_t retryTick=0;
  };
  void Prepare(Route& route,const LegacyBodyBinding& binding,BodyHandle handle);
  std::shared_ptr<const WorldDefinition> level_;
  LegacyPhysicsSession& session_;
  std::map<std::int32_t,Route> routes_;
};
}
