#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "RecoveredGameServicesRuntime.h"
#include "kernel/h/context.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

namespace {
using namespace rr2nw::physics;
struct Patrol {
  std::string actor;
  Point3 lastCenter{};
  unsigned lastSeen=0,lastMotion=0,lastMarker=0,markerChanges=0;
  int previous=-1,next=-1;
  bool finished=false,blocked=false,yielding=false;
  UnitId blocker=0;
  SurfaceId surface=0;
};
void ReportTickTimes(const char* name,std::vector<double>& samples) {
  const auto slowest=std::max_element(samples.begin(),samples.end());
  const auto tick=1+std::distance(samples.begin(),slowest);
  std::sort(samples.begin(),samples.end());
  const auto rank=[&](double fraction) {return samples[std::size_t(std::ceil(samples.size()*fraction))-1];};
  std::cout<<"route-audit timing phase="<<name<<" p50_ms="<<rank(.50)<<" p95_ms="<<rank(.95)
      <<" p99_ms="<<rank(.99)<<" max_ms="<<samples.back()<<" slowest_tick="<<tick<<'\n';
}
}

void AuditRetailRoutes(SimulationContext& context,unsigned ticks) {
  const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
  std::map<std::pair<UnitId,std::string>,Patrol> patrols;
  std::array<std::vector<double>,6> timings;
  constexpr unsigned interval=10;
  for (unsigned tick=1;tick<=ticks;++tick) {
    const auto start=std::chrono::steady_clock::now();
    if (!RecoveredGameServices_RunScheduledPresentation(PhysicsWorld::TickSeconds))
      throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    const auto elapsed=std::chrono::steady_clock::now()-start;
    const auto movementTimes=movement.LastTickTimes();
    timings[0].push_back(movementTimes.controlsMs);
    timings[1].push_back(movementTimes.physicsMs);
    timings[2].push_back(movementTimes.totalMs);
    timings[3].push_back(std::chrono::duration<double,std::milli>(elapsed).count());
    timings[4].push_back(movementTimes.mechanismsMs);
    // Includes player commands and combat targeting alongside route control.
    timings[5].push_back(movementTimes.controlsMs-movementTimes.mechanismsMs+movementTimes.physicsMs);
    if (tick!=1 && tick!=ticks && tick%interval) continue;
    for (const auto& r:movement.ObserveRoutes()) {
      auto& patrol=patrols[{r.unit,r.name}];
      const auto p=r.center,q=patrol.lastCenter;
      const bool continuous=patrol.lastSeen && tick-patrol.lastSeen<=interval;
      if (!continuous) {
        const auto* name=context.searchObject(r.owner);
        patrol.actor=name ? name : "";
      }
      if (!continuous || std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)>.25) {
        patrol.lastCenter=p;
        patrol.lastMotion=tick;
      }
      if (!continuous || r.previous!=patrol.previous) {
        if (continuous) ++patrol.markerChanges;
        patrol.lastMarker=tick;
      }
      patrol.previous=r.previous; patrol.next=r.next; patrol.lastSeen=tick;
      patrol.finished=r.finished; patrol.blocked=r.blocked; patrol.yielding=r.yielding;
      patrol.blocker=r.blocker; patrol.surface=r.surface;
    }
  }
  for (const auto& [key,p]:patrols) {
    const auto& [unit,route]=key;
    std::cout<<"route-audit actor="<<p.actor<<" unit="<<unit<<" route="<<route
        <<" state="<<(p.lastSeen!=ticks ? "released" : p.finished ? "finished" : p.yielding ? "yielding" : p.blocked ? "blocked" : "active")
        <<" previous="<<p.previous<<" next="<<p.next<<" marker_changes="<<p.markerChanges
        <<" since_marker_ticks="<<p.lastSeen-p.lastMarker<<" stationary_ticks="<<p.lastSeen-p.lastMotion
        <<" last_seen="<<p.lastSeen<<" blocker="<<p.blocker<<" surface="<<p.surface<<'\n';
  }
  const std::array<const char*,6> names{{"controls","physics","movement","scheduled","mechanisms","physics_and_controls"}};
  for (std::size_t i=0;i<names.size();++i) ReportTickTimes(names[i],timings[i]);
  std::cout<<"route-audit observed="<<patrols.size()<<" ticks="<<ticks<<" sample_ticks="<<interval<<std::endl;
}
