#include "GroundVehicleFollower.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double lateralAcceleration=3;
// Leave time for the native transmission and tyres to reach the target speed.
constexpr double approachDeceleration=1.5;
double CornerLimit(const VehiclePathPoint& point,Point3 previous,Point3 next,double minRadius,double cap) {
  const auto p=point.center;
  const double ax=p.x-previous.x,az=p.z-previous.z,bx=next.x-p.x,bz=next.z-p.z;
  const double a=std::hypot(ax,az),b=std::hypot(bx,bz);
  if (a<.001 || b<.001) return 0;
  const double cosine=std::clamp((ax*bx+az*bz)/(a*b),-1.,1.);
  const double c=std::sqrt((1+cosine)/2),s=std::sqrt((1-cosine)/2);
  // A tangent arc misses the vertex by R*(sec(turn/2)-1) and consumes
  // R*tan(turn/2) on either segment. If it cannot fit, approach for a shunt.
  const double radius=std::min(point.radius*c/std::max(1e-9,1-c),.5*std::min(a,b)*c/std::max(1e-9,s));
  return radius<minRadius ? 0. : std::min(cap*cap,lateralAcceleration*radius);
}
double ApproachLimit(const VehiclePathPoint& point,const VehiclePathPoint& next,double nextSpeedSquared) {
  const double distance=std::hypot(point.center.x-next.center.x,point.center.z-next.center.z);
  return nextSpeedSquared+2*approachDeceleration*std::max(0.,distance-point.radius-next.radius);
}
// A periodic route has no terminal stop. Its slowest corner seeds one backwards
// pass around the loop. The first traversal can enter at a different angle.
void PlanSpeeds(const std::vector<VehiclePathPoint>& path,Point3 start,VehiclePathTraversal traversal,
    const ChassisProfile& chassis,double cruise,std::vector<double>& first,std::vector<double>& repeat) {
  const double wheelbase=chassis.axles.back().attachment.z-chassis.axles.front().attachment.z;
  const double radius=wheelbase/std::tan(chassis.steeringRadians),cap=std::min(cruise,chassis.speed);
  const auto last=path.size()-1;
  first.resize(path.size());
  if (traversal.repeatFrom) {
    const auto begin=*traversal.repeatFrom;
    repeat.resize(path.size()-begin);
    for (auto i=begin;i<=last;++i)
      repeat[i-begin]=CornerLimit(path[i],path[i==begin ? last : i-1].center,
          path[i==last ? begin : i+1].center,radius,cap);
    auto next=begin+std::size_t(std::min_element(repeat.begin(),repeat.end())-repeat.begin());
    for (std::size_t n=1;n<repeat.size();++n) {
      const auto i=next==begin ? last : next-1;
      repeat[i-begin]=std::min(repeat[i-begin],ApproachLimit(path[i],path[next],repeat[next-begin]));
      next=i;
    }
  }
  for (auto j=path.size();j>traversal.firstTarget;--j) {
    const auto i=j-1;
    if (i==last && !traversal.repeatFrom) continue; // Finite path ends at rest.
    const auto next=i<last ? i+1 : *traversal.repeatFrom;
    const auto previous=i==traversal.firstTarget ? start : path[i-1].center;
    first[i]=std::min(CornerLimit(path[i],previous,path[next].center,radius,cap),
        ApproachLimit(path[i],path[next],i==last ? repeat.front() : first[next]));
  }
}
}
GroundVehicleFollower::GroundVehicleFollower(PhysicsWorld& world,BodyHandle vehicle,
    std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal)
    :world_(world),vehicle_(vehicle),path_(std::make_shared<const std::vector<VehiclePathPoint>>(std::move(points))),
     traversal_(traversal),cruise_(cruiseSpeed) {
  BodyState state;
  BodyDefinition profile;
  if (!world_.ReadDefinition(vehicle_,profile) || !world_.Read(vehicle_,state)) return;
  motion_=profile.motion;
  if (motion_!=MotionKind::Wheeled && motion_!=MotionKind::Tracked && motion_!=MotionKind::Drum) return;
  if (traversal.firstTarget>=path_->size() ||
      (traversal.repeatFrom && *traversal.repeatFrom>=path_->size()-1) || !std::isfinite(cruise_) || cruise_<=0 ||
      std::any_of(path_->begin(),path_->end(),[](const VehiclePathPoint& point) {
        const auto p=point.center;
        return !std::isfinite(point.radius) || point.radius<=0 || !std::isfinite(point.verticalTolerance) ||
            point.verticalTolerance<0 || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z);
      })) { world_.Drive(vehicle_,0,0); return; }
  chassis_=profile.chassis;
  slopeRadians_=motion_==MotionKind::Drum ? profile.drum.slopeRadians : chassis_.slopeRadians;
  start_=state.pose.position;
  brakeAcceleration_=chassis_.brakeAcceleration;
  if (motion_==MotionKind::Wheeled)
    PlanSpeeds(*path_,start_,traversal,chassis_,cruise_,cornerSpeedSquared_,repeatSpeedSquared_);
  else if (motion_==MotionKind::Drum) {
    turnRate_=profile.drum.turnRate;
    brakeAcceleration_=profile.drum.brakeAcceleration;
    cruise_=std::min(cruise_,profile.drum.speed);
  } else {
    turnRate_=chassis_.pivotTurnRate;
    cruise_=std::min(cruise_,chassis_.speed);
  }
  cursor_.next=traversal.firstTarget;
  cursor_.progressTick=world_.TickNumber();
  cursor_.bestDistance=std::numeric_limits<double>::infinity();
  cursor_.status=VehicleFollowStatus::Driving;
}
GroundVehicleFollower::~GroundVehicleFollower() {
  if (cursor_.status==VehicleFollowStatus::Driving) world_.Drive(vehicle_,0,0);
}
VehicleFollowStatus GroundVehicleFollower::Stop(VehicleFollowStatus status) {
  world_.Drive(vehicle_,0,0);
  return cursor_.status=status;
}
VehicleFollowStatus GroundVehicleFollower::Drive(double target,double steering,double speed) {
  // Probe at least a reaction interval plus braking distance at the current
  // speed. Keep a small hull-to-wall gap even when starting from rest.
  const double deceleration=std::min(3.,brakeAcceleration_);
  const double reserve=.35+PhysicsWorld::TickSeconds*speed;
  const double horizon=std::min(100.,reserve+.5+speed*speed/(2*deceleration));
  double clearance=0;
  if (!world_.ChassisHullClearance(vehicle_,std::copysign(horizon,target),slopeRadians_,clearance))
    return Stop(VehicleFollowStatus::Invalid);
  if (clearance<horizon) {
    const double permitted=std::sqrt(2*deceleration*std::max(0.,clearance-reserve));
    target=std::copysign(std::min(std::abs(target),permitted),target);
  }
  return world_.Drive(vehicle_,target,steering) ? cursor_.status : Stop(VehicleFollowStatus::Invalid);
}
GroundVehicleFollower::Checkpoint GroundVehicleFollower::Capture() const {
  Checkpoint saved;
  saved.path_=path_; saved.cursor_=cursor_; saved.tick_=world_.TickNumber();
  return saved;
}
bool GroundVehicleFollower::Restore(const Checkpoint& saved) {
  if (saved.path_!=path_ || saved.tick_!=world_.TickNumber()) return false;
  const auto body=world_.Find(vehicle_.unit);
  if (!body.unit) return false;
  vehicle_=body;
  cursor_=saved.cursor_;
  return true;
}
bool GroundVehicleFollower::Supported(const VehiclePathPoint& point) {
  const auto allowed=[&](SurfaceId id) {
    return id && (!point.requiredSurface || id==point.requiredSurface) &&
        (!point.terrainOnly || world_.IsTerrainSurface(id));
  };
  if (motion_==MotionKind::Drum) {
    std::array<DrumSupport,2> supports;
    if (!world_.ReadDrumSupports(vehicle_,supports)) return false;
    return std::all_of(supports.begin(),supports.end(),[&](const auto& contact) {
      return allowed(contact.lowestId) && allowed(contact.highestId);
    });
  }
  if (!world_.ReadWheels(vehicle_,wheels_)) return false;
  for (std::size_t i=0;i<wheels_.size();i+=2) {
    const auto& left=wheels_[i]; const auto& right=wheels_[i+1];
    if ((!left.surface && !right.surface) || (left.contact && !allowed(left.surface)) ||
        (right.contact && !allowed(right.surface))) return false;
  }
  return true;
}
VehicleFollowStatus GroundVehicleFollower::Update() {
  if (cursor_.status!=VehicleFollowStatus::Driving) return cursor_.status;
  BodyState state;
  if (!world_.Read(vehicle_,state)) return Stop(VehicleFollowStatus::Invalid);
  const auto p=state.pose.position;
  const auto& point=(*path_)[cursor_.next];
  const auto goal=point.center;
  const double distance=std::hypot(goal.x-p.x,goal.z-p.z);
  const auto now=world_.TickNumber();
  if (cursor_.updated==now) return cursor_.status;
  cursor_.updated=now;
  if (distance+std::min(.05,cruise_)<cursor_.bestDistance) { cursor_.bestDistance=distance; cursor_.progressTick=now; }
  // A differential drive may have to turn completely around before it
  // gains any distance. Its authored angular speed bounds that manoeuvre.
  const double progressSeconds=turnRate_ ? std::max(4.,1.+3.141592653589793/turnRate_) : 4.;
  if ((now-cursor_.progressTick)*PhysicsWorld::TickSeconds>=progressSeconds) return Stop(VehicleFollowStatus::Stalled);
  const bool last=cursor_.next+1==path_->size();
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (distance<=point.radius) {
    if (Supported(point) && std::abs(goal.y-p.y)<=point.verticalTolerance) {
      if (last && !traversal_.repeatFrom && speed>.15) {
        world_.Drive(vehicle_,0,0);
        return cursor_.status;
      }
      cursor_.previous=cursor_.next++;
      if (last) {
        if (!traversal_.repeatFrom) return Stop(VehicleFollowStatus::Arrived);
        cursor_.next=*traversal_.repeatFrom;
        cursor_.repeating=true;
      }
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
  const auto q=state.pose.rotation;
  const double fx=2*(q.x*q.z+q.w*q.y),fz=1-2*(q.x*q.x+q.y*q.y);
  const double horizontal=std::hypot(fx,fz);
  if (horizontal<.1) return Stop(VehicleFollowStatus::Stalled);
  const double gx=goal.x-p.x,gz=goal.z-p.z;
  const double side=(gx*fz-gz*fx)/horizontal,ahead=(gx*fx+gz*fz)/horizontal;
  if (turnRate_) {
    const double angle=std::atan2(side,ahead);
    const double steer=std::clamp(2*angle/turnRate_,-1.,1.);
    const double limit=std::sqrt(2*std::min(approachDeceleration,brakeAcceleration_)*(distance-.5*point.radius));
    double target=std::abs(angle)>.45 ? 0. : std::min(cruise_,limit)*std::cos(angle);
    if (motion_==MotionKind::Drum && target>0) {
      std::array<DrumSupport,2> contacts;
      if (!world_.ReadDrumSupports(vehicle_,contacts)) return Stop(VehicleFollowStatus::Invalid);
      const double bend=std::max(contacts[0].normalChangePerMetre,contacts[1].normalChangePerMetre);
      if (bend>0) target=std::min(target,std::sqrt(1.5/bend));
    }
    return Drive(target,steer,speed);
  }
  const auto segmentStart=cursor_.previous ? (*path_)[*cursor_.previous].center : start_;
  const double sx=goal.x-segmentStart.x,sz=goal.z-segmentStart.z;
  const double length=std::hypot(sx,sz);
  const double wheelbase=chassis_.axles.back().attachment.z-chassis_.axles.front().attachment.z;
  Point3 aim=goal;
  if (length>.001) {
    const double along=((p.x-segmentStart.x)*sx+(p.z-segmentStart.z)*sz)/length;
    const double t=std::clamp((along+wheelbase+.35*speed)/length,0.,1.);
    aim.x=segmentStart.x+t*sx; aim.z=segmentStart.z+t*sz;
  }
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
  const double cornerSpeed=cursor_.repeating ? repeatSpeedSquared_[cursor_.next-*traversal_.repeatFrom] :
      cornerSpeedSquared_[cursor_.next];
  limit=std::min(limit,std::sqrt(cornerSpeed+2*approachDeceleration*
      std::max(0.,distance-.5*point.radius)));
  limit=(std::min)(limit,cursor_.reverse ? chassis_.reverseSpeed : chassis_.speed);
  return Drive(cursor_.reverse ? -limit : limit,steer,speed);
}
}
