#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "RecoveredGameServicesRuntime.h"
#include "kernel/h/context.h"
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>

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
}

void AuditRetailRoutes(SimulationContext& context,unsigned ticks) {
  const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
  std::map<std::pair<UnitId,std::string>,Patrol> patrols;
  constexpr unsigned interval=10;
  for (unsigned tick=1;tick<=ticks;++tick) {
    if (!RecoveredGameServices_RunScheduledPresentation(PhysicsWorld::TickSeconds))
      throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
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
  std::cout<<"route-audit observed="<<patrols.size()<<" ticks="<<ticks<<" sample_ticks="<<interval<<std::endl;
}
