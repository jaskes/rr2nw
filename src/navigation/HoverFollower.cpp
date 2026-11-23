#include "HoverFollower.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
Point3 Offset(Point3 p,Point3 v) { return {p.x+v.x,p.y+v.y,p.z+v.z}; }
double Yaw(Quaternion q) { return std::atan2(2*(q.w*q.y+q.x*q.z),1-2*(q.x*q.x+q.y*q.y)); }
constexpr double pi=3.14159265358979323846;
}

unsigned HoverFollower::Plan(const PhysicsWorld& world,BodyHandle unit,Point3 p,Point3 goal,
    std::optional<double> stableHeading,bool fixedGuideway) {
  headings_={};
  if (world.ClearHoverLeg(unit,p,goal)) { path_[0]=goal; return 1; }
  BodyDefinition body;
  if (!world.ReadDefinition(unit,body)) return 0;
  const auto canTranslate=[&](Point3 a,Point3 b,double heading) {
    const double dx=b.x-a.x,dz=b.z-a.z,s=std::sin(heading),c=std::cos(heading);
    const double tolerance=1.e-6*std::max(1.,std::hypot(dx,dz));
    if ((!body.flight.reverseSpeed && s*dx+c*dz < -tolerance) ||
        (!body.flight.strafeSpeed && std::abs(c*dx-s*dz)>tolerance)) return false;
    return world.ClearHoverLeg(unit,a,b,heading);
  };
  if (stableHeading && canTranslate(p,goal,*stableHeading)) {
    headings_[0]=stableHeading;
    path_[0]=goal;
    return 1;
  }
  if (fixedGuideway) {
    if (!stableHeading) return 0;
    // Between two narrow portals a long wagon may have to leave one at
    // the old heading and align in the open before entering the next.
    const Point3 delta{goal.x-p.x,goal.y-p.y,goal.z-p.z};
    const double course=std::atan2(delta.x,delta.z);
    for (double fraction:{0.,.5,.25,.75}) {
      const Point3 pivot{p.x+fraction*delta.x,p.y+fraction*delta.y,p.z+fraction*delta.z};
      if (!world.ClearHoverLeg(unit,pivot,pivot) || (fraction && !canTranslate(p,pivot,*stableHeading))) continue;
      std::optional<double> chosen;
      double leastTurn=pi+1;
      for (double degrees:{0.,5.,-5.,10.,-10.,15.,-15.}) for (double facing:{0.,pi}) {
        const double heading=course+degrees*pi/180+facing;
        const double turn=std::abs(std::remainder(heading-*stableHeading,2*pi));
        if (turn<leastTurn && canTranslate(pivot,goal,heading)) { chosen=heading; leastTurn=turn; }
      }
      if (chosen) {
        const unsigned last=fraction ? 1 : 0;
        path_[0]=pivot; headings_[0]=stableHeading;
        path_[last]=goal; headings_[last]=chosen;
        return last+1;
      }
    }
    return 0;
  }
  GroundObstacle footprint;
  if (!world.ReadObstacle(unit,footprint) || !world.ClearHoverLeg(unit,goal,goal)) return 0;
  const auto box=footprint.Envelope();
  const double step=std::max({2.,box.maximum.y-box.minimum.y,
      .5*std::hypot(box.maximum.x-box.minimum.x,box.maximum.z-box.minimum.z)});
  const double dx=goal.x-p.x,dz=goal.z-p.z,span=std::hypot(dx,dz);
  const Point3 side=span>.001 ? Point3{dz/span,0,-dx/span} : Point3{1,0,0};
  // Try the shortest clearance first. Each candidate includes both turns
  // and the return to the authored altitude. Failed paths issue no thrust.
  for (double width:{step,2*step,4*step,8*step}) {
    for (Point3 direction:{Point3{0,1,0},side,Point3{-side.x,0,-side.z},Point3{0,-1,0}}) {
      const Point3 offset{width*direction.x,width*direction.y,width*direction.z};
      const auto start=Offset(p,offset),end=Offset(goal,offset);
      if (world.ClearHoverLeg(unit,p,start) && world.ClearHoverLeg(unit,start,end) && world.ClearHoverLeg(unit,end,goal)) {
        path_={start,end,goal}; return 3;
      }
    }
  }
  return 0;
}

HoverStatus HoverFollower::Update(PhysicsWorld& world,BodyHandle unit,Point3 goal,double speed,bool fixedGuideway) {
  BodyState state;
  if (!world.Read(unit,state) || !std::isfinite(speed) || speed<=0 ||
      !std::isfinite(goal.x) || !std::isfinite(goal.y) || !std::isfinite(goal.z)) return HoverStatus::Invalid;
  if (!goal_ || goal_->x!=goal.x || goal_->y!=goal.y || goal_->z!=goal.z || guideway_!=fixedGuideway) {
    count_=0;
    retryTick_=0;
    goal_=goal;
    guideway_=fixedGuideway;
  }
  const auto p=state.pose.position;
  const double currentYaw=Yaw(state.pose.rotation);
  const auto hold=[&](HoverStatus status) {
    return world.SteerHover(unit,{},currentYaw) ? status : HoverStatus::Invalid;
  };
  if (world.TickNumber()<retryTick_) return hold(HoverStatus::Waiting);
  if (count_ && !world.ClearHoverLeg(unit,p,path_[next_],headings_[next_])) count_=0;
  // A body that is banking or spinning needs room to settle before
  // taking a passage that rules out a turn.
  const auto q=state.pose.rotation;
  const auto w=state.angularVelocity;
  const bool steady=std::hypot(q.x,q.z)<.001 && std::hypot(w.x,w.y,w.z)<.01;
  if (!count_) {
    next_=0;
    count_=Plan(world,unit,p,goal,steady ? std::optional<double>(currentYaw) : std::nullopt,fixedGuideway);
    if (!count_) {
      retryTick_=world.TickNumber()+40;
      return hold(HoverStatus::Waiting);
    }
  }
  if (const auto heading=headings_[next_]) {
    if (!steady || std::abs(std::remainder(*heading-currentYaw,2*pi))>.002) {
      if (world.ClearHoverLeg(unit,p,p))
        return world.SteerHover(unit,{},*heading) ? HoverStatus::Moving : HoverStatus::Invalid;
      count_=0;
      return hold(HoverStatus::Waiting);
    }
  }
  const auto target=path_[next_];
  const Point3 delta{target.x-p.x,target.y-p.y,target.z-p.z};
  const double distance=std::hypot(delta.x,delta.y,delta.z);
  const auto v=state.linearVelocity;
  if (distance<.55 && std::hypot(v.x,v.y,v.z)<.8) {
    if (++next_==count_) { count_=0; return hold(HoverStatus::Arrived); }
    return hold(HoverStatus::Moving);
  }
  const double gain=std::min(speed/std::max(.001,distance),1.2);
  const double heading=std::hypot(delta.x,delta.z)>.55 ? std::atan2(delta.x,delta.z) : currentYaw;
  return world.SteerHover(unit,{gain*delta.x,gain*delta.y,gain*delta.z},headings_[next_].value_or(heading)) ? HoverStatus::Moving : HoverStatus::Invalid;
}
}
