#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "LegacyUnitProfilesInternal.h"
#include "PhysicsArchiveIO.h"
#include "PhysicsFingerprint.h"
#include "kernel/h/context.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace rr2nw::lab {
using namespace physics;
namespace {
void Check(bool ok,const char* message) {
  if (!ok) throw std::runtime_error(message);
}

LegacyUnitKey PatrolKey(const std::string& selector) {
  const auto at=selector.rfind('@');
  LegacyUnitKey key{LegacyUnitFamily::People,selector.substr(0,at),0};
  if (at!=std::string::npos) {
    const auto end=selector.data()+selector.size();
    const auto index=std::from_chars(selector.data()+at+1,end,key.occurrence);
    Check(index.ec==std::errc{} && index.ptr==end,"invalid patrol occurrence");
  }
  Check(!key.name.empty(),"empty patrol selector");
  return key;
}

LegacyRouteObservation WaitForPatrol(SimulationContext& context,LegacyLevelMovement& movement,
    const LegacyUnitKey& key,unsigned limit) {
  for (unsigned tick=0;tick<=limit;++tick) {
    if (tick) AdvanceRetailTicks(1);
    for (const auto& route:movement.ObserveRoutes()) {
      if (route.routine!=UnitRoutine::Patrol || legacy_profiles::Name(context,route.owner)!=key.name) continue;
      if (legacy_profiles::MatchesOwner(context,key,route.owner)) return route;
    }
  }
  throw std::runtime_error("no repeating patrol activated in the observation window");
}

// Isolate the driver in this disposable lab process after its real activation.
// Keep the level, staged mechanisms, vehicle state, navigation and route cursor.
// No script events or player input run in the isolated world.
void Isolate(SimulationContext& context,LegacyLevelMovement& movement,const LegacyRouteObservation& selected) {
  for (const auto& other:BuildLegacyUnitProfiles(context)) {
    if (other.liveOwner==selected.owner.id) continue;
    const KR_ObjectID id(other.liveOwner,other.liveSlot);
    if (movement.Owns(id)) movement.Remove(id);
  }
  const auto& world=movement.PhysicsSession().World();
  Check(world.UnitCount()==1 && world.Find(selected.unit).unit==selected.unit,
      "solo patrol did not isolate exactly one physical actor");
}

void Sample(archive::Writer& out,const PhysicsWorld& world,BodyHandle handle,
    const LegacyRouteObservation& route,MotionKind motion,std::vector<WheelState>& wheels) {
  GroundObstacle hull;
  BodyState state;
  Check(world.Read(handle,state) && world.ReadObstacle(handle,hull),"lost patrol body");
  out(state.pose.position,state.pose.rotation,state.linearVelocity,state.angularVelocity,route.previous,route.next);
  for (const auto& p:hull.base) out(p);
  out(hull.top);
  if (IsChassis(motion)) {
    Check(world.ReadWheels(handle,wheels),"missing suspension during recording");
    out.Count(wheels.size());
    for (const auto& w:wheels) {
      out(w.rotation,w.angularVelocity,w.steering,w.suspensionLength,w.contact,w.surface,w.bearing);
      if (w.contact) out(w.forceArm,w.contactPoint,w.contactNormal);
    }
  } else if (motion==MotionKind::Character) {
    CharacterSupport support;
    Check(world.ReadCharacterSupport(handle,support),"missing character support during recording");
    out(support.grounded,support.surface,support.point,support.normal,support.velocity);
  }
}
}

void RecordSoloPatrol(SimulationContext& context,const std::string& selector,
    const std::filesystem::path& path,unsigned limit,bool cookWalk) {
  Check(!std::filesystem::exists(path),"patrol output already exists");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto key=PatrolKey(selector);
  auto route=WaitForPatrol(context,movement,key,limit);
  const auto course=ReadLegacyPeopleRoute(context,key);
  Check(course.repeatFrom && *course.repeatFrom+1<course.nodes.size(),"patrol is not a repeating course");
  Isolate(context,movement,route);
  const auto& world=movement.PhysicsSession().World();
  const auto handle=world.Find(route.unit);
  BodyDefinition body;
  Check(world.ReadDefinition(handle,body),"missing patrol profile");
  if (cookWalk) {
    Check(body.motion==MotionKind::Character && !body.swim.enabled,"expected a ground walking patrol");
    movement.WalkingCoverage().BeginCook();
  }
  archive::Writer out;
  const auto* binding=movement.PhysicsSession().Binding(route.owner.id);
  Check(binding && binding->unit==route.unit && world.TickNumber(),"invalid patrol activation");
  out(std::uint32_t{0x33525450},GroundGeometryFingerprint(*world.Definition()),
      ScheduledPatrolKey(course,body,*binding,route.cruise),
      std::uint32_t(PhysicsWorld::TicksPerSecond),std::uint32_t(body.motion),world.TickNumber());
  out.Blob(key.name); out(key.occurrence); out.Blob(course.name);
  out.Count(course.nodes.size()); out.Count(*course.repeatFrom);
  for (const auto& p:course.nodes) out(p);
  std::vector<WheelState> wheels;
  std::cout<<"solo start actor="<<selector<<" route="<<course.name<<" activation="<<world.TickNumber()
      <<" previous="<<route.previous<<" next="<<route.next<<" repeat="<<*course.repeatFrom<<std::endl;
  if (!cookWalk) Sample(out,world,handle,route,body.motion,wheels);
  unsigned loops=0,last=0;
  for (unsigned tick=1;tick<=limit;++tick) {
    SoloDriverSample step{handle,{}};
    movement.TickSoloPatrol(step);
    if (!cookWalk) {
      const auto& mid=step.state;
      out(mid.pose.position,mid.pose.rotation,mid.linearVelocity,mid.angularVelocity,step.speed,step.steering);
    }
    const auto current=movement.ObserveRoutes();
    Check(current.size()==1 && current.front().unit==route.unit && !current.front().finished,
        "isolated patrol relinquished its route");
    const auto prior=route;
    route=current.front();
    if (route.blocked || route.yielding) {
      std::cout<<"solo blocked tick="<<tick<<" next="<<route.next<<" surface="<<route.surface<<std::endl;
      throw std::runtime_error("isolated patrol blocked");
    }
    if (!cookWalk) Sample(out,world,handle,route,body.motion,wheels);
    if (route.previous==prior.previous) continue;
    Check(route.previous==prior.next,"patrol skipped a marker");
    std::cout<<"solo reached tick="<<tick<<" node="<<route.previous<<" next="<<route.next<<'\n';
    if (prior.previous+1!=int(course.nodes.size()) || route.previous!=int(*course.repeatFrom)) continue;
    std::cout<<"solo lap="<<++loops<<" duration="<<tick-last<<" tick="<<tick<<std::endl;
    last=tick;
    if (loops==3) break;
  }
  Check(loops==3,"patrol did not complete its first circuit and two repeats");
  const auto data=cookWalk ? movement.WalkingCoverage().Encode() : out.Seal();
  std::ofstream file(path,std::ios::binary);
  file.write(reinterpret_cast<const char*>(data.data()),data.size());
  file.close();
  Check(bool(file),"could not write isolated patrol");
  if (cookWalk)
    std::cout<<"walking coverage actor="<<selector<<" legs="<<movement.WalkingCoverage().Size()<<" bytes="<<data.size()<<'\n';
  else
    std::cout<<"solo captured actor="<<selector<<" frames="<<last+1<<" bytes="<<data.size()<<'\n';
}
}
