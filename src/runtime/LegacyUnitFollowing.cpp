#include "LegacyPeopleMovement.h"
#include "FollowingSlot.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::physics {
bool LegacyPeopleMovement::FollowUnit(const KR_ObjectID& id,std::uint64_t sequence,const KR_ObjectID& leader,double clearance) {
  const auto* binding=session_.Binding(id.id);
  const auto* other=session_.Binding(leader.id);
  if (!binding || binding->slot!=id.getCachePos() || !other || other->slot!=leader.getCachePos() ||
      binding->unit==other->unit || !sequence || !std::isfinite(clearance) || clearance<=0) return false;
  const auto current=routes_.find(binding->unit);
  if (current!=routes_.end() && current->second.pointOrder>=sequence) {
    const auto& follow=current->second.follow;
    return current->second.pointOrder==sequence && follow && follow->leader==other->unit && SameOrderNumber(follow->clearance,clearance);
  }
  BodyState state;
  auto& world=session_.World();
  if (!world.Read(world.Find(binding->unit),state) || !world.Find(other->unit).unit) return false;
  const double radius=std::clamp(clearance*.2,.15,.75);
  return InstallPointOrder(id,*binding,sequence,state.pose.position,radius,PointDuty::MoveTo,
      Route::Follow{other->unit,clearance})==PointMotion::Moving;
}

void LegacyPeopleMovement::UpdateFollowing(Route& route,BodyHandle handle) {
  auto& follow=*route.follow;
  auto& world=session_.World();
  const auto leaderHandle=world.Find(follow.leader);
  if (!leaderHandle.unit) { follow.waiting=true; return; }
  if (world.TickNumber()<follow.nextProbe || route.passing) return;
  follow.nextProbe=world.TickNumber()+20;
  // Give each accepted leg its navigation budget, including incremental bakes.
  if (!follow.waiting && !route.blocked && !route.prepared) return;
  BodyState self;
  if (!world.Read(handle,self)) throw std::logic_error("follow order lost its body");
  const bool failed=route.blocked && route.waitingObstacles.empty() && route.blockedBy.empty();
  const auto first=follow.slot+(failed ? 1u : 0u);
  const auto slot=navigation::FindFollowingSlot(world,handle,leaderHandle,follow.clearance,first);
  if (slot) {
    const auto old=route.source.nodes.back(),goal=slot->marker;
    const double drift=std::hypot(goal.x-old.x,goal.y-old.y,goal.z-old.z);
    const double distance=std::hypot(self.pose.position.x-old.x,self.pose.position.z-old.z);
    const double tolerance=route.arrivalRadius;
    // Keep a useful leg until the driver approaches its end or the leader
    // moves far enough from the accepted goal to warrant a fresh path.
    if (!follow.waiting && !failed && slot->index==follow.slot) {
      if (route.finished && drift<=tolerance && route.AtPoint(world,handle,self.pose.position)) return;
      if (!route.finished && (drift<=tolerance ||
          (distance>2*tolerance && drift<std::max(3.,.5*distance)))) return;
    }
    auto next=follow;
    next.waiting=false; next.slot=slot->index;
    const auto owner=route.Owner();
    if (InstallPointOrder(owner,*session_.Binding(owner.id),route.pointOrder,goal,tolerance,PointDuty::MoveTo,next)==PointMotion::Moving)
      return;
    follow.slot=(slot->index+1)%navigation::FollowingSlot::Count;
  }
  follow.waiting=true;
}
}
