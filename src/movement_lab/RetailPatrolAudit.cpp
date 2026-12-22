#include "RetailMissionPlaythrough.h"
#include "MovementTickTiming.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "kernel/h/context.h"
#include "obase/people/People.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <ostream>
#include <stdexcept>

namespace rr2nw {
using namespace physics;
namespace {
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
}

void AuditRetailRoutes(SimulationContext& context,unsigned ticks,const std::function<void()>& advance,
    std::ostream& report) {
  if (!context.movement) throw std::runtime_error("patrol audit requires the physical world");
  const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
  std::map<std::pair<UnitId,std::string>,Patrol> patrols;
  MovementTickTiming timings;
  constexpr unsigned interval=10;
  unsigned previousSample=0;
  for (unsigned step=0;step<ticks;++step) {
    const unsigned tick=step+1;
    try { timings.Measure(movement,advance); }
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
      report<<"route-release actor="<<p.actor<<" route="<<key.second<<" tick="<<tick
          <<" physical_body="<<movement.Owns(p.owner);
      const auto* actor=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(p.owner,IUnknownIID)));
      if (actor) report<<" health="<<actor->m_damage<<" kill_state="<<actor->m_killed;
      report<<'\n';
    }
    previousSample=tick;
  }
  for (const auto& [key,p]:patrols) {
    const auto& [unit,route]=key;
    report<<"route-audit actor="<<p.actor<<" unit="<<unit<<" route="<<route
        <<" state="<<(p.lastSeen!=ticks ? "released" : p.finished ? "finished" : p.yielding ? "yielding" : p.blocked ? "blocked" : "active")
        <<" previous="<<p.previous<<" next="<<p.next<<" marker_changes="<<p.markerChanges
        <<" longest_completed_ticks="<<p.longestCompletedTicks
        <<" since_marker_ticks="<<p.lastSeen-p.lastMarker<<" stationary_ticks="<<p.lastSeen-p.lastMotion
        <<" last_seen="<<p.lastSeen<<" blocker="<<p.blocker<<" surface="<<p.surface
        <<" first_center="<<p.start.x<<','<<p.start.y<<','<<p.start.z
        <<" last_center="<<p.end.x<<','<<p.end.y<<','<<p.end.z<<" sampled_min_up="<<p.minimumUp<<'\n';
  }
  timings.Report(report,"route-audit");
  report<<"route-audit observed="<<patrols.size()<<" ticks="<<ticks<<" sample_ticks="<<interval<<std::endl;
}
}
