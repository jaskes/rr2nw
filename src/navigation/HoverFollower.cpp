#include "HoverFollower.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace rr2nw::navigation {
using namespace physics;
namespace {
Point3 Offset(Point3 p,Point3 v) { return {p.x+v.x,p.y+v.y,p.z+v.z}; }
double Yaw(Quaternion q) { return std::atan2(2*(q.w*q.y+q.x*q.z),1-2*(q.x*q.x+q.y*q.y)); }
double Separation(Quaternion a,Quaternion b) {
  const double sign=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w<0 ? -1 : 1;
  const double chord=std::hypot(std::hypot(a.x-sign*b.x,a.y-sign*b.y),std::hypot(a.z-sign*b.z,a.w-sign*b.w));
  return 4*std::asin(std::min(1.,.5*chord));
}
Point3 CenterForAttitude(Point3 neutralCenter,Point3 markerOffset,Quaternion rotation) {
  const auto rotated=RotateVector(rotation,markerOffset);
  return Offset(neutralCenter,{rotated.x-markerOffset.x,rotated.y-markerOffset.y,rotated.z-markerOffset.z});
}
constexpr double pi=3.14159265358979323846;

// Offline only. Two close, angled apertures can each constrain one end of
// the manoeuvre. Withdraw along the current axis, cross the space between
// the frames, then enter on the destination axis. Validate all three sweeps.
std::optional<std::array<Pose,3>> FindGuidewayTransfer(const PhysicsWorld& world,BodyHandle unit,
    Pose start,Point3 goal,Point3 markerOffset,double length) {
  const auto advance=[](Pose pose,Point3 axis,double run,double lift) {
    pose.position=Offset(pose.position,{run*axis.x,run*axis.y+lift,run*axis.z});
    return pose;
  };
  const auto forward=RotateVector(start.rotation,{0,0,1});
  std::vector<Pose> exits;
  for (double distance:{.45,.6,.35,.75,.25,1.}) for (int side:{1,-1}) {
    const Pose exit=advance(start,forward,side*distance*length,0);
    if (world.ClearHoverMotion(unit,start,exit,.003)) exits.push_back(exit);
  }
  if (exits.empty()) return {};
  for (int yaw=0;yaw<360;yaw+=5) for (int pitch:{0,5,-5,10,-10,15,-15,25,-25}) {
    const auto rotation=GuidewayAttitude(yaw*pi/180,pitch*pi/180);
    const Pose end{CenterForAttitude(goal,markerOffset,rotation),rotation};
    if (!world.ClearHoverMotion(unit,end,end,.025)) continue;
    const auto axis=RotateVector(rotation,{0,0,1});
    for (double distance:{.55,-.55,.375,-.375,.225,-.225}) for (double lift:{0.,.075,-.075,.15,-.15}) {
      const Pose entry=advance(end,axis,distance*length,lift*length);
      if (!world.ClearHoverMotion(unit,entry,end,.01)) continue;
      for (const auto& exit:exits)
        if (world.ClearHoverMotion(unit,exit,entry,.01)) return std::array<Pose,3>{exit,entry,end};
    }
  }
  return {};
}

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

HoverStatus DrivePose(PhysicsWorld& world,BodyHandle unit,const BodyState& state,const FlightProfile& flight,
    const Pose& target,double speed,double positionTolerance=.008) {
  const auto p=state.pose.position;
  const Point3 delta{target.position.x-p.x,target.position.y-p.y,target.position.z-p.z};
  const double distance=std::hypot(delta.x,delta.y,delta.z);
  const double angle=Separation(state.pose.rotation,target.rotation);
  const auto v=state.linearVelocity,w=state.angularVelocity;
  if (distance<positionTolerance && angle<.0005 && std::hypot(v.x,v.y,v.z)<.025 && std::hypot(w.x,w.y,w.z)<.003)
    return world.SteerHover(unit,{},target.rotation) ? HoverStatus::Arrived : HoverStatus::Invalid;
  // Match the position and attitude response so the hull follows the tested arc.
  const double gain=std::min({1.2,speed/std::max(distance,.001),flight.turnRate/std::max(angle,.001),flight.response});
  const auto desired=InterpolateRotation(state.pose.rotation,target.rotation,gain/flight.response);
  return world.SteerHover(unit,{gain*delta.x,gain*delta.y,gain*delta.z},desired) ? HoverStatus::Moving : HoverStatus::Invalid;
}

}

HoverStatus FollowHoverPose(PhysicsWorld& world,BodyHandle unit,const Pose& target,double speed) {
  BodyState state;
  BodyDefinition body;
  if (!std::isfinite(speed) || speed<=0 || !world.Read(unit,state) || !world.ReadDefinition(unit,body) ||
      body.motion!=MotionKind::Hover || !body.flight.reverseSpeed || !body.flight.strafeSpeed) return HoverStatus::Invalid;
  if (!world.ClearHoverMotion(unit,state.pose,target))
    return world.SteerHover(unit,{},state.pose.rotation) ? HoverStatus::Waiting : HoverStatus::Invalid;
  return DrivePose(world,unit,state,body.flight,target,speed);
}

HoverFollower::Leg HoverFollower::Aligned(Point3 end,double heading) {
  return {end,Steering::AlignFirst,GuidewayAttitude(heading,0)};
}
void HoverFollower::SetPassageDirectory(std::filesystem::path directory,bool bake,GuidewayFileSource packaged) {
  passageDirectory_=std::move(directory);
  packaged_=std::move(packaged);
  bake_=bake;
  triedRecording_=false;
  recording_.reset(); plannedStops_.clear();
}

unsigned HoverFollower::Plan(const PhysicsWorld& world,BodyHandle unit,const BodyState& state,Point3 goal,
    std::optional<double> stableHeading,bool fixedGuideway,double arrivalRadius) {
  const auto p=state.pose.position;
  const bool upright=std::hypot(state.pose.rotation.x,state.pose.rotation.z)<.001;
  const bool centered=markerOffset_.x==0 && markerOffset_.z==0;
  path_.resize(3);
  BodyDefinition body;
  if (!world.ReadDefinition(unit,body)) return 0;
  flight_=body.flight;
  if ((!fixedGuideway || (upright && centered)) && world.ClearHoverLeg(unit,p,goal)) { path_[0]={goal}; return 1; }
  const HoverClearance clearance{world,unit,body.flight};
  if (upright && stableHeading) {
    const auto center=CenterForAttitude(goal,markerOffset_,GuidewayAttitude(*stableHeading,0));
    if (clearance.Translate(p,center,*stableHeading)) {
      path_[0]=Aligned(center,*stableHeading);
      return 1;
    }
  }
  if (fixedGuideway) {
    if (!stableHeading) return 0;
    return PlanGuideway(world,unit,p,goal,state,flight_,arrivalRadius);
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
        path_={Leg{start},Leg{end},Leg{goal}}; return 3;
      }
    }
  }
  return 0;
}

unsigned HoverFollower::PlanGuideway(const PhysicsWorld& world,BodyHandle unit,Point3 p,Point3 goal,
    const BodyState& state,const FlightProfile& flight,double arrivalRadius) {
  const double heading=Yaw(state.pose.rotation);
  const bool upright=std::hypot(state.pose.rotation.x,state.pose.rotation.z)<.001;
  GroundObstacle footprint;
  if (!world.ReadObstacle(unit,footprint)) return 0;
  const auto a=footprint.base[0],b=footprint.base[2];
  const double diagonal=std::hypot(b.x-a.x,b.z-a.z);
  if (passage_) {
    std::vector<Pose> poses;
    switch (passage_->Advance(world,unit,passageDestination_.value_or(state.pose),poses)) {
      case GuidewayPassage::Result::Searching: return 0;
      case GuidewayPassage::Result::Exhausted:
        if (passageDestination_) {
          passage_.emplace(*passageDestination_,p,diagonal); passageDestination_.reset();
        } else passage_.reset();
        return 0;
      case GuidewayPassage::Result::Connected:
        passage_.reset(); passageDestination_.reset();
        if (!world.ClearHoverMotion(unit,state.pose,poses.front())) return 0;
        path_.clear();
        for (const auto& pose:poses) path_.push_back({pose.position,Steering::TurnInTransit,pose.rotation});
        return unsigned(path_.size());
    }
  }
  // Leave a confined start along the body's own axis before changing its
  // attitude. The tail must clear the current gate as well as the next one.
  const auto axialExit=[&](double facing)->unsigned {
    if (!flight.reverseSpeed || !flight.strafeSpeed) return 0;
    const auto axis=RotateVector(state.pose.rotation,{0,0,1});
    const double along=(goal.x-p.x)*axis.x+(goal.y-p.y)*axis.y+(goal.z-p.z)*axis.z;
    const auto level=GuidewayAttitude(facing,0);
    const Pose end{CenterForAttitude(goal,markerOffset_,level),level};
    if (world.ClearHoverMotion(unit,end,end)) {
      if (world.ClearHoverMotion(unit,state.pose,end)) {
        path_[0]={end.position,Steering::TurnInTransit,level};
        return 1;
      }
      for (int direction:{1,-1}) for (double fraction:{.125,.25,.5,.75,1.}) {
        const double run=std::copysign(fraction*diagonal,along)*direction;
        const Pose exit{Offset(p,{run*axis.x,run*axis.y,run*axis.z}),state.pose.rotation};
        if (world.ClearHoverMotion(unit,state.pose,exit) && world.ClearHoverMotion(unit,exit,end,.01)) {
          path_[0]={exit.position,Steering::TurnInTransit,exit.rotation};
          path_[1]={end.position,Steering::TurnInTransit,end.rotation};
          return 2;
        }
      }
    }
    return 0;
  };
  const double courseToGoal=std::atan2(goal.x-p.x,goal.z-p.z);
  const auto expandEntrance=[&] {
    const bool outbound=std::hypot(goal.x-p.x,goal.z-p.z)>1.5*diagonal && !world.ClearHoverLeg(unit,p,p);
    if (outbound) {
      passageDestination_=entrance_;
      passage_.emplace(state.pose,entrance_->position,diagonal,true);
    } else passage_.emplace(*entrance_,p,diagonal);
    entrance_.reset();
  };
  if (!guidewayCandidate_ && (!upright || world.ClearHoverLeg(unit,goal,goal))) {
    if (const auto count=axialExit(upright ? courseToGoal : heading)) return count;
  }
  const HoverClearance clearance{world,unit,flight};
  const auto planFrom=[&](Point3 exit,unsigned first,bool freeTurn,Point3 arrival,double facing)->unsigned {
    if (clearance.Translate(exit,arrival,facing) &&
        (freeTurn || world.ClearHoverTurn(unit,exit,heading,facing))) {
      path_[first]=Aligned(arrival,facing);
      return first+1;
    }
    if (!freeTurn) return 0;
    const auto entry=clearance.Pivot(arrival,exit,facing,diagonal,true,1);
    if (!entry) return 0;
    const auto course=std::atan2(entry->x-exit.x,entry->z-exit.z);
    if (!clearance.Translate(exit,*entry,course)) return 0;
    path_[first]=Aligned(*entry,course);
    path_[first+1]=Aligned(arrival,facing);
    return first+2;
  };
  const bool freeTurn=world.ClearHoverLeg(unit,p,p);
  std::array<std::optional<Point3>,2> exits{};
  if (upright && !freeTurn) {
    exits[0]=clearance.Pivot(p,goal,heading,diagonal,false,1);
    if (flight.reverseSpeed>0) exits[1]=clearance.Pivot(p,goal,heading,diagonal,false,-1);
  }
  const double spanToGoal=std::hypot(goal.x-p.x,goal.y-p.y,goal.z-p.z);
  const auto alongRoute=[&](Quaternion rotation) {
    const auto axis=RotateVector(rotation,{0,0,1});
    return std::abs(axis.x*(goal.x-p.x)+axis.y*(goal.y-p.y)+axis.z*(goal.z-p.z));
  };
  const auto moveAndTurn=[&](Point3 arrival,Quaternion rotation)->unsigned {
    if (!flight.reverseSpeed || !flight.strafeSpeed) return 0;
    arrival=CenterForAttitude(arrival,markerOffset_,rotation);
    const Pose end{arrival,rotation};
    if (!world.ClearHoverMotion(unit,end,end)) return 0;
    // Across a long run, prefer an entrance parallel to the route. A pose
    // that fits a gate obliquely can block the approach from the other end.
    if ((!entrance_ || (spanToGoal>1.5*diagonal && alongRoute(rotation)>alongRoute(entrance_->rotation)+1.e-6)) &&
        world.ClearHoverMotion(unit,end,end,.055)) entrance_=end;
    if (world.ClearHoverMotion(unit,state.pose,end)) {
      path_[0]={arrival,Steering::TurnInTransit,rotation}; return 1;
    }
    const Pose aligned{p,rotation};
    if (world.ClearHoverMotion(unit,state.pose,aligned) && world.ClearHoverMotion(unit,aligned,end)) {
      path_[0]={p,Steering::TurnInTransit,rotation};
      path_[1]={arrival,Steering::TurnInTransit,rotation}; return 2;
    }
    const auto forward=RotateVector(rotation,{0,0,1});
    const double along=(p.x-arrival.x)*forward.x+(p.y-arrival.y)*forward.y+(p.z-arrival.z)*forward.z;
    // Approach the aperture with the complete vehicle already aligned.
    for (double span:{.65,.35,1.}) {
      const double run=std::copysign(span*diagonal,along);
      const Pose entry{Offset(arrival,{run*forward.x,run*forward.y,run*forward.z}),rotation};
      if (!world.ClearHoverMotion(unit,entry,end)) continue;
      if (world.ClearHoverMotion(unit,state.pose,entry)) {
        path_[0]={entry.position,Steering::TurnInTransit,rotation};
        path_[1]={arrival,Steering::TurnInTransit,rotation}; return 2;
      }
      for (const auto& exit:exits) if (exit && world.ClearHoverMotion(unit,{*exit,state.pose.rotation},entry)) {
        path_[0]=Aligned(*exit,heading);
        path_[1]={entry.position,Steering::TurnInTransit,rotation};
        path_[2]={arrival,Steering::TurnInTransit,rotation}; return 3;
      }
    }
    for (const auto& exit:exits) if (exit && world.ClearHoverMotion(unit,{*exit,state.pose.rotation},end)) {
      path_[0]=Aligned(*exit,heading);
      path_[1]={arrival,Steering::TurnInTransit,rotation}; return 2;
    }
    return 0;
  };
  const double dx=goal.x-p.x,dy=goal.y-p.y,dz=goal.z-p.z;
  const double grade=std::atan2(dy,std::hypot(dx,dz));
  const auto approach=[&](Point3 arrival,double facing)->unsigned {
    if (upright && guidewayCandidate_<passSize) {
      arrival=CenterForAttitude(arrival,markerOffset_,GuidewayAttitude(facing,0));
      if (!world.ClearHoverLeg(unit,arrival,arrival,facing)) return 0;
      if (const auto count=planFrom(p,0,freeTurn,arrival,facing)) return count;
      for (const auto& exit:exits) if (exit) {
        path_[0]=Aligned(*exit,heading);
        if (const auto count=planFrom(*exit,1,true,arrival,facing)) return count;
      }
      return 0;
    }
    if (const auto count=moveAndTurn(arrival,GuidewayAttitude(facing,0))) return count;
    if (std::abs(grade)>.015) {
      const double pitch=(dx*std::sin(facing)+dz*std::cos(facing)>=0 ? grade : -grade);
      for (double ratio:{1.,.5}) if (const auto count=moveAndTurn(arrival,GuidewayAttitude(facing,pitch*ratio))) return count;
    }
    return 0;
  };
  // Try the marker first, then nearby points in the hull's cross-section.
  // The outer ring is reserved for tight frames after the simple approaches.
  const unsigned simpleCandidates=upright ? 2*passSize : passSize;
  const unsigned candidates=simpleCandidates+headings*ringSamples;
  const unsigned end=std::min(candidates,guidewayCandidate_+(guidewayCandidate_<simpleCandidates ? 32 : 12));
  for (;guidewayCandidate_<end;++guidewayCandidate_) {
    if (bake_ && guidewayCandidate_==headings && spanToGoal<diagonal && !freeTurn &&
        flight.reverseSpeed>0 && flight.strafeSpeed>0) {
      if (auto transfer=FindGuidewayTransfer(world,unit,state.pose,goal,markerOffset_,diagonal)) {
        path_.clear();
        for (const auto& pose:*transfer) path_.push_back({pose.position,Steering::TurnInTransit,pose.rotation});
        return unsigned(path_.size());
      }
    }
    const bool outer=guidewayCandidate_>=simpleCandidates;
    unsigned index=outer ? guidewayCandidate_-simpleCandidates : guidewayCandidate_%passSize;
    double radius=0,angle=0;
    if (outer || index>=headings) {
      if (!outer) index-=headings;
      radius=outer ? .53 : (index<headings*ringSamples ? .25 : .45);
      radius=std::min(radius,std::max(0.,arrivalRadius-.02));
      angle=(index%ringSamples)*2*pi/ringSamples;
      index=(index/ringSamples)%headings;
    }
    // Test headings in order of increasing turn, alternating left and right.
    const int step=int((index+1)/2);
    const double facing=heading+(index%2 ? step : -step)*2*pi/headings;
    const double side=radius*std::cos(angle);
    const Point3 arrival{goal.x+side*std::cos(facing),goal.y+radius*std::sin(angle),goal.z-side*std::sin(facing)};
    if (outer) {
      // A frame may require pitch even when its neighbouring markers are
      // level. Leave 2 cm of the original marker tolerance for tracking.
      for (double tilt:{0.,5.,-5.,10.,-10.,15.,-15.,25.,-25.})
        if (const auto count=moveAndTurn(arrival,GuidewayAttitude(facing,tilt*pi/180))) return count;
    } else if (const auto count=approach(arrival,facing)) return count;
    // Expand a proved entrance before trying the more distant ring.
    if (guidewayCandidate_+1==simpleCandidates && entrance_) {
      expandEntrance(); ++guidewayCandidate_;
      return 0;
    }
  }
  if (guidewayCandidate_==candidates) {
    guidewayCandidate_=0;
    if (const auto count=axialExit(courseToGoal)) return count;
    if (entrance_) expandEntrance();
  }
  return 0;
}

HoverStatus HoverFollower::Update(PhysicsWorld& world,BodyHandle unit,Point3 goal,double speed,bool fixedGuideway,Point3 localMarkerToCenter,double arrivalRadius) {
  BodyState state;
  if (!world.Read(unit,state) || !std::isfinite(speed) || speed<=0 || !std::isfinite(arrivalRadius) || arrivalRadius<=0)
    return HoverStatus::Invalid;
  if (!fixedGuideway) localMarkerToCenter={0,0,0};
  if (fixedGuideway) goal=Offset(goal,localMarkerToCenter);
  if (!std::isfinite(goal.x) || !std::isfinite(goal.y) || !std::isfinite(goal.z)) return HoverStatus::Invalid;
  if (!goal_ || markerOffset_.x!=localMarkerToCenter.x || markerOffset_.y!=localMarkerToCenter.y ||
      markerOffset_.z!=localMarkerToCenter.z || goal_->x!=goal.x || goal_->y!=goal.y || goal_->z!=goal.z || guideway_!=fixedGuideway) {
    count_=0;
    retryTick_=0;
    guidewayCandidate_=0;
    entrance_.reset(); passage_.reset(); passageDestination_.reset();
    triedRecording_=false; recording_.reset(); plannedStops_.clear(); recordUseful_=false;
    if (bake_ && fixedGuideway) recording_=GuidewayRecording{state.pose,{}};
    goal_=goal;
    guideway_=fixedGuideway; markerOffset_=localMarkerToCenter;
  }
  const auto p=state.pose.position;
  if (recording_) recording_->Observe(state.pose);
  const auto finishRecording=[&](Pose end) {
    if (recording_ && recordUseful_) {
      // Preserve the exact stops when the original plan survived. A replan
      // needs the trace of the whole leg, including its successful prefix.
      const bool exact=!plannedStops_.empty();
      if (exact) recording_->stops=std::move(plannedStops_);
      if (exact || recording_->Simplify(world,unit,end)) {
        if (!WriteGuidewayRecording(passageDirectory_,goal,*recording_))
          throw std::runtime_error("could not publish the completed guideway manoeuvre");
        ++bakedPassages_;
      }
    }
    recording_.reset();
  };
  const double currentYaw=Yaw(state.pose.rotation);
  const auto hold=[&](HoverStatus status) {
    return (fixedGuideway ? world.SteerHover(unit,{},state.pose.rotation) : world.SteerHover(unit,{},currentYaw)) ? status : HoverStatus::Invalid;
  };
  if (world.TickNumber()<retryTick_) return hold(HoverStatus::Waiting);
  if (count_) {
    const auto& leg=path_[next_];
    bool clear=false;
    switch (leg.steering) {
      case Steering::FaceTravel: clear=world.ClearHoverLeg(unit,p,leg.end); break;
      case Steering::AlignFirst: clear=world.ClearHoverMotion(unit,{p,leg.rotation},{leg.end,leg.rotation}); break;
      case Steering::TurnInTransit: clear=world.ClearHoverMotion(unit,state.pose,{leg.end,leg.rotation}); break;
    }
    if (!clear) { count_=0; plannedStops_.clear(); }
  }
  // A body that is banking or spinning needs room to settle before
  // taking a passage that rules out a turn.
  const auto q=state.pose.rotation;
  const auto w=state.angularVelocity;
  const bool steady=std::hypot(q.x,q.z)<.001 && std::hypot(w.x,w.y,w.z)<.01;
  if (!count_) {
    next_=0;
    const bool settled=steady || (fixedGuideway && std::hypot(w.x,w.y,w.z)<.01);
    if (fixedGuideway && settled && !triedRecording_ && (packaged_ || !passageDirectory_.empty())) {
      triedRecording_=true;
      GuidewayRecording hint;
      BodyDefinition body;
      if (ReadGuidewayRecording(passageDirectory_,goal,state.pose,hint,packaged_) && world.ReadDefinition(unit,body) &&
          body.flight.reverseSpeed>0 && body.flight.strafeSpeed>0) {
        const auto last=hint.stops.back();
        const auto expected=CenterForAttitude(goal,markerOffset_,last.rotation);
        if (std::hypot(last.position.x-expected.x,last.position.y-expected.y,last.position.z-expected.z)<std::min(GuidewayRecording::GoalTolerance,arrivalRadius-.008) &&
            world.ClearHoverMotion(unit,state.pose,hint.stops.front())) {
          path_.clear();
          for (const auto& pose:hint.stops) path_.push_back({pose.position,Steering::TurnInTransit,pose.rotation});
          count_=unsigned(path_.size()); flight_=body.flight;
          ++loadedPassages_; recordUseful_=false;
        }
      }
    }
    if (!count_) {
      count_=Plan(world,unit,state,goal,settled ? std::optional<double>(currentYaw) : std::nullopt,fixedGuideway,arrivalRadius);
      if (recording_ && count_ && std::all_of(path_.begin(),path_.begin()+count_,
          [](const Leg& leg){ return leg.steering==Steering::TurnInTransit; })) {
        recordUseful_=true;
        if (recording_->stops.empty()) for (unsigned i=0;i<count_;++i)
          plannedStops_.push_back({path_[i].end,path_[i].rotation});
      }
    }
    if (!count_) {
      retryTick_=world.TickNumber()+(guidewayCandidate_ || passage_ ? 1 : 40);
      return hold(HoverStatus::Waiting);
    }
  }
  guidewayCandidate_=0;
  entrance_.reset(); passage_.reset(); passageDestination_.reset();
  const auto& leg=path_[next_];
  if (leg.steering==Steering::AlignFirst) {
    const double heading=Yaw(leg.rotation);
    if (!steady || std::abs(std::remainder(heading-currentYaw,2*pi))>.002) {
      if (world.ClearHoverLeg(unit,p,p) || (fixedGuideway && world.ClearHoverTurn(unit,p,currentYaw,heading)))
        return world.SteerHover(unit,{},leg.rotation) ? HoverStatus::Moving : HoverStatus::Invalid;
      count_=0;
      return hold(HoverStatus::Waiting);
    }
  }
  const auto target=leg.end;
  const Point3 delta{target.x-p.x,target.y-p.y,target.z-p.z};
  const double distance=std::hypot(delta.x,delta.y,delta.z);
  const auto v=state.linearVelocity;
  if (leg.steering==Steering::TurnInTransit) {
    const double tolerance=next_+1==count_ ? std::min(.008,arrivalRadius) : .008;
    const auto status=DrivePose(world,unit,state,flight_,{target,leg.rotation},speed,tolerance);
    if (status!=HoverStatus::Arrived) return status;
    if (++next_==count_) {
      count_=0;
      finishRecording({target,leg.rotation});
      return HoverStatus::Arrived;
    }
    return HoverStatus::Moving;
  }
  const bool preciseStop=fixedGuideway && (next_+1<count_ || target.x!=goal.x || target.y!=goal.y || target.z!=goal.z);
  const double tolerance=next_+1<count_ ? .55 : std::min(.55,arrivalRadius);
  if (distance<(preciseStop ? std::min(.08,tolerance) : tolerance) && std::hypot(v.x,v.y,v.z)<(preciseStop ? .15 : .8)) {
    if (++next_==count_) {
      count_=0;
      finishRecording({target,leg.steering==Steering::AlignFirst ? leg.rotation : state.pose.rotation});
      return hold(HoverStatus::Arrived);
    }
    return hold(HoverStatus::Moving);
  }
  const double gain=std::min(speed/std::max(.001,distance),1.2);
  const double heading=std::hypot(delta.x,delta.z)>.55 ? std::atan2(delta.x,delta.z) : currentYaw;
  Point3 command{gain*delta.x,gain*delta.y,gain*delta.z};
  if (flight_.liftingRotor) {
    // Start counter-tilting before the marker. The body needs time to turn
    // the rotor axis and then distance to shed horizontal momentum.
    const double lead=1/flight_.RotorAttitudeResponse()+std::hypot(v.x,v.z)/(2*flight_.RotorHorizontalAcceleration());
    command.x-=gain*v.x*lead;
    command.z-=gain*v.z*lead;
  }
  return world.SteerHover(unit,command,leg.steering==Steering::AlignFirst ? Yaw(leg.rotation) : heading) ? HoverStatus::Moving : HoverStatus::Invalid;
}
}
