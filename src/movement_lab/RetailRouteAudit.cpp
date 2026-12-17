#include "RetailVehicleAdmission.h"
#include "MovementTickTiming.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "RetailMissionPlaythrough.h"
#include "kernel/h/context.h"
#include "obase/people/People.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
using namespace rr2nw::physics;
struct Patrol {
  std::string actor;
  KR_ObjectID owner=KR_ObjectID::NUL();
  Point3 lastCenter{};
  Point3 start{},end{};
  double minimumUp=1;
  unsigned lastSeen=0,lastMotion=0,lastMarker=0,markerChanges=0;
  unsigned longestCompletedTicks=0;
  int previous=-1,next=-1;
  bool finished=false,blocked=false,yielding=false;
  UnitId blocker=0;
  SurfaceId surface=0;
};
bool SampleDestinationFits(const PhysicsWorld& world,const BodyDefinition& body,const CFVector3& goal,double radius) {
  const bool walker=body.motion==MotionKind::Character;
  if (!walker && !IsChassis(body.motion)) throw std::runtime_error("placement check requires a ground unit");
  SpawnRequest probe;
  probe.body=body;
  probe.supportMinimumY=goal.y-.125; probe.supportMaximumY=goal.y+.125;
  probe.maximumSlopeRadians=walker ? body.character.slopeRadians : body.chassis.slopeRadians;
  constexpr double pi=3.14159265358979323846;
  // Check the centre and two rings against level collision, without traffic.
  for (unsigned n=0;n<(radius>0 ? 17u : 1u);++n) {
    const double angle=(double(n)-1)*pi/4;
    const double r=n==0 ? 0 : n<=8 ? .5*radius : radius;
    probe.pose.position={goal.x+r*std::cos(angle),goal.y,goal.z+r*std::sin(angle)};
    // An upright character capsule has the same footprint at every yaw.
    for (unsigned i=0;i<(walker ? 1u : 32u);++i) {
      const double halfYaw=i*pi/32;
      probe.pose.rotation={0,std::sin(halfYaw),0,std::cos(halfYaw)};
      if (world.PlacementClearOfLevel(probe)) return true;
    }
  }
  return false;
}
}

void AuditRetailRoutes(SimulationContext& context,unsigned ticks) {
  const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
  std::map<std::pair<UnitId,std::string>,Patrol> patrols;
  rr2nw::MovementTickTiming timings;
  constexpr unsigned interval=10;
  unsigned previousSample=0;
  for (unsigned tick=1;tick<=ticks;++tick) {
    try { timings.Measure(movement,[]{AdvanceRetailTicks(1);}); }
    catch (const std::exception& failure) {
      throw std::runtime_error("route audit failed at tick "+std::to_string(tick)+": "+failure.what());
    }
    if (tick!=1 && tick!=ticks && tick%interval) continue;
    for (const auto& r:movement.ObserveRoutes()) {
      auto& patrol=patrols[{r.unit,r.name}];
      const auto p=r.center,q=patrol.lastCenter;
      if (!patrol.lastSeen) patrol.start=p;
      patrol.end=p;
      patrol.minimumUp=(std::min)(patrol.minimumUp,RotateVector(r.rotation,{0,1,0}).y);
      const bool continuous=patrol.lastSeen && tick-patrol.lastSeen<=interval;
      if (!continuous) {
        const auto* name=context.searchObject(r.owner);
        patrol.actor=name ? name : "";
        patrol.owner=r.owner;
      }
      if (!continuous || std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)>.25) {
        patrol.lastCenter=p;
        patrol.lastMotion=tick;
      }
      if (!continuous || r.previous!=patrol.previous) {
        if (continuous) {
          // The last sample alone hides a long wait followed by a late
          // arrival. Never bridge a period when the actor was not observed.
          patrol.longestCompletedTicks=(std::max)(patrol.longestCompletedTicks,tick-patrol.lastMarker);
          ++patrol.markerChanges;
        }
        patrol.lastMarker=tick;
      }
      patrol.previous=r.previous; patrol.next=r.next; patrol.lastSeen=tick;
      patrol.finished=r.finished; patrol.blocked=r.blocked; patrol.yielding=r.yielding;
      patrol.blocker=r.blocker; patrol.surface=r.surface;
    }
    for (const auto& [key,p]:patrols) {
      if (!previousSample || p.lastSeen!=previousSample) continue;
      std::cout<<"route-release actor="<<p.actor<<" route="<<key.second<<" tick="<<tick
          <<" physical_body="<<movement.Owns(p.owner);
      const auto* actor=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(p.owner,IUnknownIID)));
      if (actor) std::cout<<" health="<<actor->m_damage<<" kill_state="<<actor->m_killed;
      std::cout<<'\n';
    }
    previousSample=tick;
  }
  for (const auto& [key,p]:patrols) {
    const auto& [unit,route]=key;
    std::cout<<"route-audit actor="<<p.actor<<" unit="<<unit<<" route="<<route
        <<" state="<<(p.lastSeen!=ticks ? "released" : p.finished ? "finished" : p.yielding ? "yielding" : p.blocked ? "blocked" : "active")
        <<" previous="<<p.previous<<" next="<<p.next<<" marker_changes="<<p.markerChanges
        <<" longest_completed_ticks="<<p.longestCompletedTicks
        <<" since_marker_ticks="<<p.lastSeen-p.lastMarker<<" stationary_ticks="<<p.lastSeen-p.lastMotion
        <<" last_seen="<<p.lastSeen<<" blocker="<<p.blocker<<" surface="<<p.surface
        <<" first_center="<<p.start.x<<','<<p.start.y<<','<<p.start.z
        <<" last_center="<<p.end.x<<','<<p.end.y<<','<<p.end.z<<" sampled_min_up="<<p.minimumUp<<'\n';
  }
  timings.Report(std::cout,"route-audit");
  std::cout<<"route-audit observed="<<patrols.size()<<" ticks="<<ticks<<" sample_ticks="<<interval<<std::endl;
}

void CheckRetailPointOrder(SimulationContext& context,const std::string& name,const std::string& level,
    const std::filesystem::path& record) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  AdvanceRetailTicks(40);
  KR_ObjectID id;
  if (name.rfind("route:",0)==0) {
    const auto observed=movement.ObserveRoutes();
    const auto routeName=name.substr(6);
    const auto route=std::find_if(observed.begin(),observed.end(),[&](const auto& r){return r.name==routeName;});
    if (route==observed.end()) throw std::runtime_error("no live unit on "+name);
    id=route->owner;
  } else id=rr2nw::WaitForPointOrderActor(context,name,[]{AdvanceRetailTicks(1);});
  BodyHandle handle; BodyState live; BodyDefinition body;
  if (!movement.ReadBody(id,handle,live) || !world.ReadDefinition(handle,body))
    throw std::runtime_error("point order actor is unavailable: "+name);
  const auto lookupPerson=[&] { return dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID))); };
  const auto* person=lookupPerson();
  const bool checkPatrol=person!=nullptr;
  double lastHealth=person ? person->m_damage : 0.;
  const int previous=person ? person->m_previousRouteNode : -1, next=person ? person->m_curNode : -1;
  const auto start=live.pose.position;
  std::cout<<"point-order start actor="<<name<<" unit="<<handle.unit<<" motion="<<int(body.motion)
      <<" center="<<start.x<<','<<start.y<<','<<start.z;
  if (const auto water=world.Definition()->scene.waterHeight) std::cout<<" waterline="<<*water;
  std::cout<<std::endl;
  CFVector3 goal;
  double radius=0;
  if (!(std::cin>>goal.x>>goal.y>>goal.z>>radius)) throw std::runtime_error("expected world X Y Z radius");
  std::string extra,expectation;
  std::getline(std::cin,extra);
  std::istringstream options(extra);
  options>>expectation;
  if (expectation=="follow" && !(options>>extra)) {
    CheckRetailFollowUnit(context,id,goal,radius,level,record);
    return;
  }
  if (expectation=="duties" && !(options>>extra)) {
    CheckRetailUnitDuties(context,id,goal,radius,level,record);
    return;
  }
  const bool hold=expectation=="hold";
  const bool recordMoving=expectation=="record-moving";
  if (recordMoving) {
    if (record.empty() || (options>>extra)) throw std::runtime_error("record-moving requires --record");
    expectation.clear();
  }
  if (hold) {
    if (!IsChassis(body.motion) || (options>>extra)) throw std::runtime_error("hold requires a grounded chassis order");
    expectation.clear();
  }
  if (!expectation.empty() && ((expectation!="blocked-placement" && expectation!="isolated-placement") || (options>>extra)))
    throw std::runtime_error("unknown point-order expectation");
  if (!expectation.empty()) {
    const bool fits=SampleDestinationFits(world,body,goal,expectation=="blocked-placement" ? radius : 0.);
    if (fits!=(expectation=="isolated-placement")) throw std::runtime_error("unexpected static placement at the ordered destination");
  }
  CFVector3 prior(start.x,start.y,start.z);
  if (body.motion==MotionKind::Boat) prior.y=world.Definition()->scene.waterHeight.value();
  else if (body.motion!=MotionKind::Hover && !world.SampleDriveSurface(start.x,start.z,start.y-20.,start.y+.05,prior.y))
    throw std::runtime_error("could not measure the current road level");
  const auto submit=[&]{return movement.MoveTo(id,2,goal,radius);};
  if (movement.MoveTo(id,1,prior,radius)!=PointMotion::Moving)
    throw std::runtime_error("could not establish the prior order");
  rr2nw::IssuePointRoutine(context,id,"unit_EV_MOVE_TO",2,goal,radius);
  const auto orderStart=world.TickNumber();
  AdvanceRetailTicks(1);
  // Check the older sequence first. Polling the new sequence could itself install it.
  if (movement.MoveTo(id,1,prior,radius)!=PointMotion::Rejected ||
      movement.MoveTo(id,2,goal+CFVector3(1,0,0),radius)!=PointMotion::Rejected)
    throw std::runtime_error("order submission or sequence validation failed");
  const auto accepted=submit();
  if (accepted==PointMotion::Rejected) throw std::runtime_error("script destination did not match the physical order");
  auto impossible=goal;
  impossible.y=body.motion==MotionKind::Hover ? world.WorldBounds().minimum.y : world.WorldBounds().maximum.y;
  const auto noGoal=body.motion==MotionKind::Hover ? PointMotion::Rejected : PointMotion::NoSupport;
  if (movement.MoveTo(id,3,impossible,radius)!=noGoal || submit()!=accepted)
    throw std::runtime_error("invalid destination replaced the accepted point order");
  bool awaitingMotion=recordMoving;
  const bool recordEarly=!record.empty() && !recordMoving;
  if (recordEarly) CheckRetailMovementArchive(context,level,record,BindingArchiveMode::Write,8);
  for (unsigned tick=0;tick<24000;++tick) {
    const auto elapsed=world.TickNumber()-orderStart;
    person=checkPatrol ? lookupPerson() : nullptr;
    if (!world.Read(handle,live) || (checkPatrol && !person)) {
      std::ostringstream why;
      why<<name<<" lost its physical actor at order tick "<<elapsed
         <<" last_center="<<live.pose.position.x<<','<<live.pose.position.y<<','<<live.pose.position.z;
      if (checkPatrol) why<<" last_health="<<lastHealth;
      if (person) why<<" health="<<person->m_damage<<" kill_state="<<person->m_killed;
      throw std::runtime_error(why.str());
    }
    if (person && (previous!=person->m_previousRouteNode || next!=person->m_curNode))
      throw std::runtime_error(name+" advanced its authored patrol during the point order at tick "+std::to_string(elapsed));
    if (person) lastHealth=person->m_damage;
    const auto status=movement.ReadPointOrder(id,2);
    const auto p=live.pose.position;
    const double horizontal=std::hypot(goal.x-p.x,goal.z-p.z);
    const double error=body.motion==MotionKind::Hover ? std::hypot(horizontal,goal.y-p.y) : horizontal;
    if (awaitingMotion && status==PointMotion::Moving && std::hypot(p.x-start.x,p.z-start.z)>=2.) {
      std::cout<<"recording moving point order at tick "<<world.TickNumber()<<std::endl;
      CheckRetailMovementArchive(context,level,record,BindingArchiveMode::Write,0);
      awaitingMotion=false;
      continue;
    }
    if (!expectation.empty() && status==PointMotion::NoPathInRepresentation && error>radius) {
      std::cout<<"point-order PASS actor="<<name<<" result=NoPathInRepresentation fixture="<<expectation<<" ticks="<<elapsed<<std::endl;
      return;
    }
    if (status==PointMotion::Arrived) {
      if (awaitingMotion) throw std::runtime_error("order arrived before recording movement");
      if (!expectation.empty()) throw std::runtime_error("unexpected arrival at a disconnected test destination");
      if (error>radius+1.e-5) throw std::runtime_error("arrival outside the ordered radius");
      if (body.motion==MotionKind::Character) {
        CharacterSupport foot;
        if (!world.ReadCharacterSupport(handle,foot) || !foot.grounded)
          throw std::runtime_error("walking arrival without physical support");
        // A capsule can touch the requested floor for one tick while still
        // moving across its edge. Observe the same one-second stop as Win32.
        for (unsigned parked=1;parked<=40;++parked) {
          AdvanceRetailTicks(1);
          if (movement.ReadPointOrder(id,2)!=PointMotion::Arrived)
            throw std::runtime_error(name+" lost its walking stop after "+std::to_string(parked)+" ticks");
        }
        std::cout<<"point-order hold actor="<<name<<" ticks=40"<<std::endl;
      }
      if (hold) {
        std::vector<WheelState> wheels;
        double maxMiss=error,peakSpeed=0;
        for (unsigned parked=1;parked<=160;++parked) {
          AdvanceRetailTicks(1);
          if (!world.Read(handle,live) || !world.ReadWheels(handle,wheels) ||
              std::none_of(wheels.begin(),wheels.end(),[](const auto& wheel){return wheel.bearing;}))
            throw std::runtime_error("parked chassis lost physical support");
          maxMiss=(std::max)(maxMiss,std::hypot(live.pose.position.x-goal.x,live.pose.position.z-goal.z));
          if (parked>=80) peakSpeed=(std::max)(peakSpeed,std::hypot(live.linearVelocity.x,live.linearVelocity.z));
        }
        std::cout<<"point-order hold actor="<<name<<" ticks=160 max_miss="<<maxMiss
            <<" peak_speed_2s_to_4s="<<peakSpeed<<std::endl;
        if (maxMiss>radius+1.e-5 || peakSpeed>.2) throw std::runtime_error("chassis failed to hold ordered stop");
      }
      std::cout<<"point-order PASS actor="<<name<<" ticks="<<elapsed
          <<" distance_to_goal="<<error<<" radius="<<radius<<std::endl;
      return;
    }
    if (status!=PointMotion::Moving && status!=PointMotion::Waiting)
      throw std::runtime_error("point order ended with status "+std::to_string(int(status))+" at distance "+std::to_string(error));
    AdvanceRetailTicks(1);
  }
  throw std::runtime_error("point order exceeded 24000 ticks");
}
