#include "WheeledPathFollower.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double lateralAcceleration=3;
// Leave time for the native transmission and tyres to reach the target speed.
constexpr double approachDeceleration=1.5;
std::vector<double> CornerSpeeds(const std::vector<WheelPathPoint>& path,Point3 start,
    const ChassisProfile& chassis,double cruise) {
  const double wheelbase=chassis.axles.back().attachment.z-chassis.axles.front().attachment.z;
  const double minRadius=wheelbase/std::tan(chassis.steeringRadians);
  const double cap=std::min(cruise,chassis.speed);
  std::vector<double> result(path.size(),0); // The last point requires rest.
  for (std::size_t j=path.size()-1;j>0;--j) {
    const auto& point=path[j-1];
    const auto previous=j>=2 ? path[j-2].center : start;
    const auto p=point.center,next=path[j].center;
    const double ax=p.x-previous.x,az=p.z-previous.z,bx=next.x-p.x,bz=next.z-p.z;
    const double a=std::hypot(ax,az),b=std::hypot(bx,bz);
    if (a<.001 || b<.001) continue;
    const double cosine=std::clamp((ax*bx+az*bz)/(a*b),-1.,1.);
    const double c=std::sqrt((1+cosine)/2),s=std::sqrt((1-cosine)/2);
    // A tangent arc misses the vertex by R*(sec(turn/2)-1) and consumes
    // R*tan(turn/2) on either segment. If it cannot fit, approach for a shunt.
    const double radius=std::min(point.radius*c/std::max(1e-9,1-c),.5*std::min(a,b)*c/std::max(1e-9,s));
    const double brakingRoom=std::max(0.,b-point.radius-path[j].radius);
    if (radius>=minRadius) result[j-1]=std::min({cap*cap,lateralAcceleration*radius,
        result[j]+2*approachDeceleration*brakingRoom});
  }
  return result;
}
}
WheeledPathFollower::WheeledPathFollower(PhysicsWorld& world,BodyHandle vehicle,
    std::vector<WheelPathPoint> points,double cruiseSpeed)
    :world_(world),vehicle_(vehicle),path_(std::make_shared<const std::vector<WheelPathPoint>>(std::move(points))),cruise_(cruiseSpeed) {
  BodyState state;
  BodyDefinition profile;
  if (!world_.ReadDefinition(vehicle_,profile) || profile.motion!=MotionKind::Wheeled ||
      !world_.Read(vehicle_,state)) return;
  if (path_->empty() || !std::isfinite(cruise_) || cruise_<=0 ||
      std::any_of(path_->begin(),path_->end(),[](const WheelPathPoint& point) {
        const auto p=point.center;
        return !std::isfinite(point.radius) || point.radius<=0 || !std::isfinite(point.verticalTolerance) ||
            point.verticalTolerance<0 || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z);
      })) { world_.Drive(vehicle_,0,0); return; }
  chassis_=profile.chassis;
  start_=state.pose.position;
  cornerSpeedSquared_=CornerSpeeds(*path_,start_,chassis_,cruise_);
  cursor_.progressTick=world_.TickNumber();
  cursor_.bestDistance=std::numeric_limits<double>::infinity();
  cursor_.status=WheelFollowStatus::Driving;
}
WheeledPathFollower::~WheeledPathFollower() {
  if (cursor_.status==WheelFollowStatus::Driving) world_.Drive(vehicle_,0,0);
}
WheelFollowStatus WheeledPathFollower::Stop(WheelFollowStatus status) {
  world_.Drive(vehicle_,0,0);
  return cursor_.status=status;
}
WheelFollowStatus WheeledPathFollower::Drive(double target,double steering,double speed) {
  // Probe at least a reaction interval plus braking distance at the current
  // speed. Keep a small hull-to-wall gap even when starting from rest.
  const double deceleration=std::min(3.,chassis_.brakeAcceleration);
  const double reserve=.35+PhysicsWorld::TickSeconds*speed;
  const double horizon=std::min(100.,reserve+.5+speed*speed/(2*deceleration));
  double clearance=0;
  if (!world_.ChassisHullClearance(vehicle_,std::copysign(horizon,target),.6108652381980153,clearance))
    return Stop(WheelFollowStatus::Invalid);
  if (clearance<horizon) {
    const double permitted=std::sqrt(2*deceleration*std::max(0.,clearance-reserve));
    target=std::copysign(std::min(std::abs(target),permitted),target);
  }
  return world_.Drive(vehicle_,target,steering) ? cursor_.status : Stop(WheelFollowStatus::Invalid);
}
WheeledPathFollower::Checkpoint WheeledPathFollower::Capture() const {
  Checkpoint saved;
  saved.path_=path_; saved.cursor_=cursor_; saved.tick_=world_.TickNumber();
  return saved;
}
bool WheeledPathFollower::Restore(const Checkpoint& saved) {
  if (saved.path_!=path_ || saved.tick_!=world_.TickNumber()) return false;
  const auto body=world_.Find(vehicle_.unit);
  if (!body.unit) return false;
  vehicle_=body;
  cursor_=saved.cursor_;
  return true;
}
WheelFollowStatus WheeledPathFollower::Update() {
  if (cursor_.status!=WheelFollowStatus::Driving) return cursor_.status;
  BodyState state;
  if (!world_.Read(vehicle_,state)) return Stop(WheelFollowStatus::Invalid);
  const auto p=state.pose.position;
  const auto& point=(*path_)[cursor_.next];
  const auto goal=point.center;
  const double distance=std::hypot(goal.x-p.x,goal.z-p.z);
  const auto now=world_.TickNumber();
  if (cursor_.updated==now) return cursor_.status;
  cursor_.updated=now;
  if (distance+std::min(.05,cruise_)<cursor_.bestDistance) { cursor_.bestDistance=distance; cursor_.progressTick=now; }
  if (now-cursor_.progressTick>=160) return Stop(WheelFollowStatus::Stalled);
  const bool last=cursor_.next+1==path_->size();
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (distance<=point.radius) {
    if (!world_.ReadWheels(vehicle_,wheels_)) return Stop(WheelFollowStatus::Invalid);
    bool grounded=true;
    for (std::size_t i=0;i<wheels_.size();i+=2) {
      const auto& left=wheels_[i]; const auto& right=wheels_[i+1];
      if ((!left.surface && !right.surface) || (point.requiredSurface &&
          ((left.contact && left.surface!=point.requiredSurface) ||
           (right.contact && right.surface!=point.requiredSurface)))) grounded=false;
    }
    if (grounded && std::abs(goal.y-p.y)<=point.verticalTolerance) {
      if (last && speed>.15) {
        world_.Drive(vehicle_,0,0);
        return cursor_.status;
      }
      ++cursor_.next;
      if (last) return Stop(WheelFollowStatus::Arrived);
      cursor_.chooseGear=true; cursor_.shunting=false;
      cursor_.bestDistance=std::numeric_limits<double>::infinity();
      cursor_.progressTick=now;
      return cursor_.status;
    }
    // Steering is undefined at the horizontal goal. Let a falling vehicle
    // settle; a persistent layer mismatch returns Stalled to the planner.
    world_.Drive(vehicle_,0,0);
    return cursor_.status;
  }
  const auto segmentStart=cursor_.next ? (*path_)[cursor_.next-1].center : start_;
  const double sx=goal.x-segmentStart.x,sz=goal.z-segmentStart.z;
  const double length=std::hypot(sx,sz);
  const double wheelbase=chassis_.axles.back().attachment.z-chassis_.axles.front().attachment.z;
  Point3 aim=goal;
  if (length>.001) {
    const double along=((p.x-segmentStart.x)*sx+(p.z-segmentStart.z)*sz)/length;
    const double t=std::clamp((along+wheelbase+.35*speed)/length,0.,1.);
    aim.x=segmentStart.x+t*sx; aim.z=segmentStart.z+t*sz;
  }
  const auto q=state.pose.rotation;
  const double fx=2*(q.x*q.z+q.w*q.y),fz=1-2*(q.x*q.x+q.y*q.y);
  const double horizontal=std::hypot(fx,fz);
  if (horizontal<.1) return Stop(WheelFollowStatus::Stalled);
  const double gx=goal.x-p.x,gz=goal.z-p.z;
  const double side=(gx*fz-gz*fx)/horizontal,ahead=(gx*fx+gz*fz)/horizontal;
  if (cursor_.chooseGear) { cursor_.reverse=ahead<0 && chassis_.reverseSpeed>0; cursor_.chooseGear=false; }
  const double radius=wheelbase/std::tan(chassis_.steeringRadians);
  const double required=2*std::abs(side)/(std::max)(.25,distance*distance);
  const double alignment=(cursor_.reverse ? -ahead : ahead)/(std::max)(.01,distance);
  const bool aligned=alignment>.65 && (required*radius<.75 || std::abs(side)<point.radius*.6);
  if (cursor_.shunting && aligned && distance>=1.25*wheelbase) cursor_.shunting=false;
  if (!cursor_.shunting && chassis_.reverseSpeed>0 && distance<2.5*radius &&
      (alignment<-.1 || (required*radius>1.05 && std::abs(side)>point.radius*.8))) {
    cursor_.shunting=true;
    cursor_.shuntSteer=side>=0 ? -1. : 1.;
  }
  if (cursor_.shunting) {
    const double limit=(std::min)({2.5,cruise_,cursor_.reverse ? chassis_.speed : chassis_.reverseSpeed});
    return Drive(cursor_.reverse ? limit : -limit,aligned ? 0 : cursor_.shuntSteer,speed);
  }
  if (distance<2*radius) aim=goal;
  const double dx=aim.x-p.x,dz=aim.z-p.z;
  const double lateral=(dx*fz-dz*fx)/horizontal;
  const double curvature=2*lateral/(std::max)(.25,dx*dx+dz*dz);
  const double steer=std::clamp(std::atan(wheelbase*curvature)/chassis_.steeringRadians,-1.,1.);
  // Limit lateral acceleration in bends, and leave enough room to stop at the
  // final point. Native tyre/suspension contacts remain the sole source of motion.
  double limit=(std::min)(cruise_,std::sqrt(lateralAcceleration/(std::max)(.01,std::abs(curvature))));
  limit=std::min(limit,std::sqrt(cornerSpeedSquared_[cursor_.next]+2*approachDeceleration*
      std::max(0.,distance-.5*point.radius)));
  limit=(std::min)(limit,cursor_.reverse ? chassis_.reverseSpeed : chassis_.speed);
  return Drive(cursor_.reverse ? -limit : limit,steer,speed);
}
}
