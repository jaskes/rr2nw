#include "PatrolTurn.h"
#include "WheeledManeuver.h"
#include "PhysicsFingerprint.h"
#include "LegacyLevelMovement.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>

namespace rr2nw::lab {
using namespace physics;
using namespace navigation;
namespace {
double Heading(Quaternion rotation) {
  const auto v=RotateVector(rotation,{0,0,1});
  return std::atan2(v.x,v.z);
}
// A single physical vehicle in an isolated copy of the map. Only a drive
// reaching the gate *after* the climb may produce a reusable proposal.
std::optional<PatrolTurn> Cook(const PatrolTurnSource& source) {
  const auto& lane=source.gates;
  const auto& body=source.body;
  const auto a=lane[0].marker->position,b=lane[1].marker->position,d=lane[4].marker->position;
  const double yaw=std::atan2(b.x-a.x,b.z-a.z);
  PhysicsWorld empty(source.level);
  SpawnRequest request;
  request.body=body;
  request.maximumSlopeRadians=body.chassis.slopeRadians;
  request.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  request.pose.position=lane[0].CenterAt(request.pose.rotation);
  if (!empty.SelectGroundLayer(request,true)) return {};
  const auto parked=empty.Spawn(request);
  if (parked.status!=SpawnStatus::Created) return {};
  const auto handle=parked.body;
  std::vector<VehiclePathPoint> path(lane.begin(),lane.end());
  const auto drive=[&](std::size_t i) {
    return std::make_unique<GroundVehicleFollower>(empty,handle,path,source.cruise,VehiclePathTraversal{i,{}});
  };
  auto driver=drive(1);
  bool approach=false;
  unsigned still=0;
  std::optional<PatrolTurn> plan;
  for (unsigned tick=0;tick<1600;++tick) {
    BodyState state;
    if (!empty.Read(handle,state) || RotateVector(state.pose.rotation,{0,1,0}).y<std::cos(body.chassis.slopeRadians)) return {};
    const auto before=driver->Next();
    if (!approach && before==3) {
      approach=true;
      if (const auto hint=FitWheeledMarkerRegion(empty,handle,body,state.pose,lane[3],d,true)) {
        path.insert(path.begin()+3,*hint);
        driver=drive(3);
      }
    }
    if (approach && !plan && before==3 && std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.1) ++still;
    else still=0;
    if (still==6) {
      const auto region=FitWheeledMarkerRegion(empty,handle,body,state.pose,lane[3],d);
      const auto& mark=region ? *region : lane[3];
      WheeledApproachSearch search(empty,handle,state,3);
      std::optional<std::vector<VehiclePathPoint>> result;
      do { result=search.Advance(empty,handle,body,mark,true,3); } while (!result);
      if (result->size()<2 || result->size()>PatrolTurn::maxLegs+1 ||
          result->front().use!=VehiclePathUse::ReverseArc) return {};
      auto& turn=plan.emplace();
      turn.entry=state.pose;
      turn.dx=mark.center.x-lane[3].center.x;
      turn.dz=mark.center.z-lane[3].center.z;
      auto heading=Heading(turn.entry.rotation);
      const auto axle=body.chassis.axles.at(body.chassis.trailingSupportAxles).attachment.z;
      const auto arm=RotateVector(turn.entry.rotation,{0,0,axle});
      auto x=turn.entry.position.x+arm.x,z=turn.entry.position.z+arm.z;
      for (std::size_t index=0;index+1<result->size();++index) {
        const auto& step=(*result)[index];
        const auto& arc=*step.arc;
        const auto k=arc.curvature;
        const auto distance=k ? std::remainder(arc.heading-heading,6.283185307179586)/k :
            std::copysign(std::hypot(arc.axleEnd.x-x,arc.axleEnd.z-z),step.use==VehiclePathUse::ForwardArc?1.:-1.);
        turn.legs.push_back({k,distance});
        x=arc.axleEnd.x; z=arc.axleEnd.z; heading=arc.heading;
      }
      path.resize(3);
      path.insert(path.end(),result->begin(),result->end());
      path.push_back(lane[3]);
      path.push_back(lane[4]);
      driver=drive(3);
    }
    const auto status=driver->Update();
    if (status==VehicleFollowStatus::Arrived) return plan;
    if (status!=VehicleFollowStatus::Driving) break;
    empty.Tick();
  }
  return {};
}
}
void CookPatrolTurns(const LegacyLevelMovement& movement,const std::filesystem::path& destination) {
  if (!std::filesystem::create_directory(destination)) throw std::runtime_error("expected a new output directory");
  std::set<std::uint64_t> seen;
  const auto sources=movement.PatrolBends();
  const auto geometry=sources.empty() ? 0 : GroundGeometryFingerprint(*sources.front().level);
  unsigned count=0;
  for (const auto& entry:sources) {
    const auto key=PatrolTurnKey(geometry,entry.body,entry.cruise,entry.gates);
    if (!seen.insert(key).second) continue;
    const auto turn=Cook(entry);
    if (!turn) continue;
    const auto file=destination/PatrolTurnFile(key);
    const auto bytes=turn->Encode(key);
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    out.close();
    if (!out || !PatrolTurn::Load(file,key,entry.body.chassis,entry.gates[3].radius))
      throw std::runtime_error("patrol bend failed readback");
    std::cout<<"wrote "<<file.filename()<<" legs "<<turn->legs.size()<<'\n';
    ++count;
  }
  std::cout<<"Patrol windows "<<sources.size()<<" unique "<<seen.size()<<" verified "<<count<<'\n';
}
}
