#include "HoverFollower.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
Point3 Offset(Point3 p,Point3 v) { return {p.x+v.x,p.y+v.y,p.z+v.z}; }
double Yaw(Quaternion q) { return std::atan2(2*(q.w*q.y+q.x*q.z),1-2*(q.x*q.x+q.y*q.y)); }
constexpr double pi=3.14159265358979323846;

struct HoverClearance {
  const PhysicsWorld& world;
  BodyHandle unit;
  const FlightProfile& flight;

  bool Translate(Point3 a,Point3 b,double heading) const {
    const double dx=b.x-a.x,dz=b.z-a.z,s=std::sin(heading),c=std::cos(heading);
    const double tolerance=1.e-6*std::max(1.,std::hypot(dx,dz));
    if ((!flight.reverseSpeed && s*dx+c*dz < -tolerance) ||
        (!flight.strafeSpeed && std::abs(c*dx-s*dz)>tolerance)) return false;
    return world.ClearHoverLeg(unit,a,b,heading);
  }

  // Find room to turn on the axis of an aperture. A long vehicle may
  // need to back out of a gate that it has just begun to enter.
  std::optional<Point3> Pivot(Point3 door,Point3 toward,double heading,double diagonal,bool entering,int direction) const {
    if (world.ClearHoverLeg(unit,door,door)) return door;
    const double x=std::sin(heading),z=std::cos(heading);
    const double along=(toward.x-door.x)*x+(toward.z-door.z)*z;
    for (unsigned step=1;step<=24;++step) {
      const double run=std::copysign(diagonal,along)*direction*step/12;
      const Point3 point{door.x+run*x,door.y,door.z+run*z};
      if (!(entering ? Translate(point,door,heading) : Translate(door,point,heading))) break;
      if (world.ClearHoverLeg(unit,point,point)) return point;
    }
    return std::nullopt;
  }
};

}

unsigned HoverFollower::Plan(const PhysicsWorld& world,BodyHandle unit,Point3 p,Point3 goal,
    std::optional<double> stableHeading,bool fixedGuideway) {
  headings_={};
  if (world.ClearHoverLeg(unit,p,goal)) { path_[0]=goal; return 1; }
  BodyDefinition body;
  if (!world.ReadDefinition(unit,body)) return 0;
  const HoverClearance clearance{world,unit,body.flight};
  if (stableHeading && clearance.Translate(p,goal,*stableHeading)) {
    headings_[0]=stableHeading;
    path_[0]=goal;
    return 1;
  }
  if (fixedGuideway) {
    if (!stableHeading) return 0;
    return PlanGuideway(world,unit,p,goal,*stableHeading,body.flight);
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

unsigned HoverFollower::PlanGuideway(const PhysicsWorld& world,BodyHandle unit,Point3 p,Point3 goal,
    double heading,const FlightProfile& flight) {
  GroundObstacle footprint;
  if (!world.ReadObstacle(unit,footprint)) return 0;
  const auto a=footprint.base[0],b=footprint.base[2];
  const double diagonal=std::hypot(b.x-a.x,b.z-a.z);
  const HoverClearance clearance{world,unit,flight};
  const auto planFrom=[&](Point3 exit,unsigned first,bool freeTurn,Point3 arrival,double facing)->unsigned {
    if (clearance.Translate(exit,arrival,facing) &&
        (freeTurn || world.ClearHoverTurn(unit,exit,heading,facing))) {
      path_[first]=arrival; headings_[first]=facing;
      return first+1;
    }
    if (!freeTurn) return 0;
    const auto entry=clearance.Pivot(arrival,exit,facing,diagonal,true,1);
    if (!entry) return 0;
    const auto course=std::atan2(entry->x-exit.x,entry->z-exit.z);
    if (!clearance.Translate(exit,*entry,course)) return 0;
    path_[first]=*entry; headings_[first]=course;
    path_[first+1]=arrival; headings_[first+1]=facing;
    return first+2;
  };
  const bool freeTurn=world.ClearHoverLeg(unit,p,p);
  std::array<std::optional<Point3>,2> exits{};
  if (!freeTurn) {
    exits[0]=clearance.Pivot(p,goal,heading,diagonal,false,1);
    if (flight.reverseSpeed>0) exits[1]=clearance.Pivot(p,goal,heading,diagonal,false,-1);
  }
  const auto approach=[&](Point3 arrival,double facing)->unsigned {
    if (!world.ClearHoverLeg(unit,arrival,arrival,facing)) return 0;
    if (const auto count=planFrom(p,0,freeTurn,arrival,facing)) return count;
    for (const auto& exit:exits) if (exit) {
      path_[0]=*exit; headings_[0]=heading;
      if (const auto count=planFrom(*exit,1,true,arrival,facing)) return count;
    }
    return 0;
  };
  // First search the marker itself. Then search two circles in the hull's
  // cross-section, both within the mission's 0.55 m arrival tolerance.
  constexpr unsigned headings=180,ringSamples=8;
  constexpr unsigned candidates=headings*(1+2*ringSamples);
  const unsigned end=std::min(candidates,guidewayCandidate_+32);
  for (;guidewayCandidate_<end;++guidewayCandidate_) {
    unsigned index=guidewayCandidate_;
    double radius=0,angle=0;
    if (index>=headings) {
      index-=headings;
      radius=index<headings*ringSamples ? .25 : .45;
      angle=(index%ringSamples)*2*pi/ringSamples;
      index=(index/ringSamples)%headings;
    }
    // Test headings in order of increasing turn, alternating left and right.
    const int step=int((index+1)/2);
    const double facing=heading+(index%2 ? step : -step)*2*pi/headings;
    const double side=radius*std::cos(angle);
    const Point3 arrival{goal.x+side*std::cos(facing),goal.y+radius*std::sin(angle),goal.z-side*std::sin(facing)};
    if (const auto count=approach(arrival,facing)) return count;
  }
  if (guidewayCandidate_==candidates) guidewayCandidate_=0;
  return 0;
}

HoverStatus HoverFollower::Update(PhysicsWorld& world,BodyHandle unit,Point3 goal,double speed,bool fixedGuideway) {
  BodyState state;
  if (!world.Read(unit,state) || !std::isfinite(speed) || speed<=0 ||
      !std::isfinite(goal.x) || !std::isfinite(goal.y) || !std::isfinite(goal.z)) return HoverStatus::Invalid;
  if (!goal_ || goal_->x!=goal.x || goal_->y!=goal.y || goal_->z!=goal.z || guideway_!=fixedGuideway) {
    count_=0;
    retryTick_=0;
    guidewayCandidate_=0;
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
      retryTick_=world.TickNumber()+(guidewayCandidate_ ? 1 : 40);
      return hold(HoverStatus::Waiting);
    }
  }
  guidewayCandidate_=0;
  if (const auto heading=headings_[next_]) {
    if (!steady || std::abs(std::remainder(*heading-currentYaw,2*pi))>.002) {
      if (world.ClearHoverLeg(unit,p,p) || (fixedGuideway && world.ClearHoverTurn(unit,p,currentYaw,*heading)))
        return world.SteerHover(unit,{},*heading) ? HoverStatus::Moving : HoverStatus::Invalid;
      count_=0;
      return hold(HoverStatus::Waiting);
    }
  }
  const auto target=path_[next_];
  const Point3 delta{target.x-p.x,target.y-p.y,target.z-p.z};
  const double distance=std::hypot(delta.x,delta.y,delta.z);
  const auto v=state.linearVelocity;
  const bool preciseStop=fixedGuideway && (next_+1<count_ || target.x!=goal.x || target.y!=goal.y || target.z!=goal.z);
  if (distance<(preciseStop ? .08 : .55) && std::hypot(v.x,v.y,v.z)<(preciseStop ? .15 : .8)) {
    if (++next_==count_) { count_=0; return hold(HoverStatus::Arrived); }
    return hold(HoverStatus::Moving);
  }
  const double gain=std::min(speed/std::max(.001,distance),1.2);
  const double heading=std::hypot(delta.x,delta.z)>.55 ? std::atan2(delta.x,delta.z) : currentYaw;
  return world.SteerHover(unit,{gain*delta.x,gain*delta.y,gain*delta.z},headings_[next_].value_or(heading)) ? HoverStatus::Moving : HoverStatus::Invalid;
}
}
