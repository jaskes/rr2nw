#include "WheeledManeuver.h"
#include "GroundCharacterFollower.h"
#include "PatrolTurn.h"
#include "NavigationArchive.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double axleTolerance=.25;
double Heading(Quaternion q) {
  const auto f=RotateVector(q,{0,0,1});
  return std::atan2(f.x,f.z);
}
std::optional<double> LevelRoadFloor(const PhysicsWorld& world,BodyHandle vehicle,const Pose& from) {
  if (RotateVector(from.rotation,{0,1,0}).y<.9999) return {};
  std::vector<WheelState> wheels;
  if (!world.ReadWheels(vehicle,wheels) || wheels.empty()) return {};
  const double floor=wheels.front().contactPoint.y;
  for (const auto& w:wheels) if (!w.bearing || std::abs(w.contactPoint.y-floor)>.02) return {};
  return floor;
}
struct WheelPose { Pose body; SurfaceId surface; };
struct ArcPrefix { WheelPose end; double distance; };
class WheelArc {
 public:
  WheelArc(const PhysicsWorld& world,BodyHandle handle,const BodyDefinition& body,bool terrainOnly,bool fitLane=false)
      :world_(world),handle_(handle),terrainOnly_(terrainOnly),fitLane_(fitLane),
       axleZ_(body.chassis.axles[body.chassis.trailingSupportAxles].attachment.z),
       radius_(body.chassis.MinimumTurnRadius()) {
    request_.body=body;
    request_.maximumSlopeRadians=body.chassis.slopeRadians;
  }
  double Radius() const { return radius_; }
  void EstimateGrade() { previewGrade_=true; }
  unsigned WheelCasts() const { return wheelCasts_; }
  Point3 LastProbe() const { return request_.pose.position; }
  std::optional<WheelPose> AtMarker(const VehiclePathPoint& goal,double yaw,double side=0,bool levelOnly=false) {
    const Quaternion q{0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
    auto center=goal.CenterAt(q);
    center.x+=side*std::cos(yaw);
    center.z-=side*std::sin(yaw);
    request_.pose={center,q};
    request_.supportMaximumY=center.y;
    const auto fit=Fit(levelOnly);
    const auto y=goal.ArrivalHeight(world_.Definition()->terrain,center);
    if (fit.status!=SpawnStatus::Created || !y || std::abs(fit.pose.position.y-*y)>goal.verticalTolerance ||
        (goal.requiredSurface && fit.surface!=goal.requiredSurface) ||
        (goal.terrainOnly && !world_.IsTerrainSurface(fit.surface))) return {};
    return WheelPose{fit.pose,fit.surface};
  }
  // Try a single full-lock departure at the measured ride height.
  // A change of grade ends the preview instead of starting a suspension
  // solve. Leave longer turns to the ordinary driver and planner.
  bool FitsLevelTurn(Pose from,double turn,double floor) {
    const double length=radius_*std::abs(turn);
    if (length>32.) return false;
    UseLevelRoadEstimate(floor,from.position.y);
    checkLevelTurn_=true;
    return bool(Advance(from,std::copysign(1/radius_,turn),length));
  }
  void UseLevelRoadEstimate(std::optional<double> floor,double initialY) {
    flatFloor_=floor;
    if (floor) rideHeight_=initialY-*floor;
  }
  // Integrate the fixed axle's horizontal arc. Exact fit samples include the end and are at most 0.5 m apart.
  std::optional<WheelPose> Advance(Pose from,double curvature,double distance,ArcPrefix* prefix=nullptr,
      double setback=0) {
    constexpr double room=.35;
    double initialRoom=0;
    const Point3 bumper{0,0,std::copysign(room,distance)};
    if (!world_.ChassisHullClearance(handle_,bumper,request_.maximumSlopeRadians,initialRoom,
        nullptr,nullptr,nullptr,&from) || initialRoom<room) return {};
    const double yaw=Heading(from.rotation);
    // Integrate in the yaw plane at both ends. Projecting a pitched axle
    // only at the start adds a displacement on every subdivision, even
    // on a straight grade. Fit() then solves pitch, roll and support.
    const Point3 fixed{axleZ_*std::sin(yaw),0,axleZ_*std::cos(yaw)};
    const auto start=from.position;
    const auto sample=[&](const Pose& prior,double done,double next)->std::optional<WheelPose> {
      const double travel=std::copysign(next,distance);
      const double heading=yaw+travel*curvature,s=std::sin(heading),c=std::cos(heading);
      // The chord expression stays accurate for an almost straight arc.
      const double halfTurn=.5*travel*curvature;
      const double chord=halfTurn==0 ? travel : travel*std::sin(halfTurn)/halfTurn;
      request_.pose={{start.x+fixed.x+chord*std::sin(yaw+halfTurn)-axleZ_*s,prior.position.y,
          start.z+fixed.z+chord*std::cos(yaw+halfTurn)-axleZ_*c},{0,std::sin(.5*heading),0,std::cos(.5*heading)}};
      request_.supportMaximumY=prior.position.y;
      const auto fit=Fit();
      const auto& chassis=request_.body.chassis;
      if (fit.status!=SpawnStatus::Created ||
          std::abs(fit.pose.position.y-prior.position.y)>(next-done)*std::tan(chassis.slopeRadians)+chassis.suspensionMaximum ||
          ((!flatFloor_ || checkLevelTurn_) && !world_.ClearHullMotion(handle_,prior,fit.pose))) return {};
      // The follower can accept a waypoint off centre by its tracking tolerance.
      // Reserve that space beside the tyres as well as the driver's stopping gap.
      double clear=0;
      if (!world_.ChassisHullClearance(handle_,bumper,chassis.slopeRadians,
          clear,nullptr,nullptr,nullptr,&fit.pose,axleTolerance) || clear<room) return {};
      return WheelPose{fit.pose,fit.surface};
    };
    const double length=std::abs(distance),step=flatFloor_ ? 1. : .5;
    // The shorter approach shares every complete interval with the full
    // arc. Keep the last such pose and fit only its fractional end on failure.
    const double shorter=length-setback;
    ArcPrefix common{{from,0},0};
    for (double done=0;done<length;) {
      const double next=std::min(length,done+step);
      const auto end=sample(from,done,next);
      if (!end) {
        if (shorter<=0 || shorter>=next) return {};
        if (shorter==common.distance) return common.end;
        return sample(common.end.body,common.distance,shorter);
      }
      if (prefix) *prefix={*end,next};
      if (next==length) return end;
      if (next<=shorter && next+step>shorter) common={*end,next};
      done=next; from=end->body;
    }
    return {};
  }
  SteeringArc Guide(const WheelPose& pose,double curvature) const {
    const auto p=pose.body.position,arm=RotateVector(pose.body.rotation,{0,0,axleZ_});
    return {{p.x+arm.x,p.y+arm.y,p.z+arm.z},Heading(pose.body.rotation),curvature};
  }
  VehiclePathPoint AxlePoint(const WheelPose& pose,bool forward,double curvature) const {
    const auto center=pose.body.position;
    const bool terrain=world_.IsTerrainSurface(pose.surface);
    VehiclePathPoint step{center,axleTolerance,.6,terrain ? 0 : pose.surface,terrain,
        forward ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc};
    step.arc=Guide(pose,curvature);
    step.marker=VehicleRouteMarker{step.arc->axleEnd,{0,0,-axleZ_}};
    return step;
  }
  // Both positions of the marker must lie on the same circle about the
  // turn centre. The signed angle between the two radii selects the gear.
  std::optional<VehiclePathPoint> Connect(Pose from,const VehiclePathPoint& goal) {
    const auto q=from.rotation;
    const double yaw=Heading(q),s=std::sin(yaw),c=std::cos(yaw);
    const auto endpoint=goal.CenterAt(q),p=from.position;
    const double dx=endpoint.x-p.x,dz=endpoint.z-p.z;
    const double side=c*dx-s*dz,along=s*dx+c*dz;
    const auto offset=goal.marker ? goal.marker->localOffsetToCenter : Point3{};
    const auto arm=RotateVector(q,{-offset.x,-offset.y,-offset.z});
    const double x=c*arm.x-s*arm.z,z=s*arm.x+c*arm.z-axleZ_;
    const double denominator=side*side+along*along+2*(x*side+z*along);
    // The centre of the arrival disc can demand more lock than the tyres
    // have. The closest point on a feasible circle may still lie inside it.
    const double limit=.65/radius_;
    const double tolerance=goal.marker || goal.use==VehiclePathUse::Transit ? goal.radius : .5*goal.radius;
    // A straight reverse across the fixed axle can put the two points
    // at equal radii. Avoid turning centimetres of drift into full lock.
    const bool straight=std::abs(side)<=std::min(.01,tolerance) && std::abs(along)>tolerance;
    if (!straight && std::abs(denominator)<1.e-8) return {};
    const double curvature=straight ? 0. : std::clamp(2*side/denominator,-limit,limit);
    double travel=along;
    if (std::abs(curvature)>1.e-6) {
      const double a=x-1/curvature;
      if (std::abs(std::hypot(a+side,z+along)-std::hypot(a,z))>tolerance) return {};
      travel=std::atan2(side*z-along*a,a*(a+side)+z*(z+along))/curvature;
    } else if (std::abs(side)>tolerance) return {};
    if (std::abs(travel)>3*radius_ || (travel<0 && !request_.body.chassis.reverseSpeed)) return {};
    // A bumper may clear a wall just inside the script's arrival disc.
    const auto end=Advance(from,curvature,travel,nullptr,goal.marker ? .8*goal.radius : 0.);
    if (!end || (goal.requiredSurface && end->surface!=goal.requiredSurface) ||
        (goal.terrainOnly && !world_.IsTerrainSurface(end->surface))) return {};
    const auto target=goal.CenterAt(end->body.rotation);
    const auto landed=end->body.position;
    const auto y=goal.ArrivalHeight(world_.Definition()->terrain,target);
    if (!y || !goal.FitsArrivalHeight(world_.Definition()->terrain,landed,*y) ||
        std::hypot(target.x-landed.x,target.z-landed.z)>tolerance) return {};
    auto result=goal;
    result.use=travel>0 ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc;
    result.arc=Guide(*end,curvature);
    if (!result.marker) result.marker=VehicleRouteMarker{goal.center,{}};
    return result;
  }
 private:
  PlacementResult Fit(bool levelOnly=false) {
    // On level ground the search can transport the observed ride height.
    // A search validates the selected path with a separate suspension fit.
    // A gear preview only influences the driver's first choice of direction.
    if (flatFloor_) {
      auto pose=request_.pose;
      SurfaceId surface=0;
      double y=0;
      if (world_.SampleDriveSurface(pose.position.x,pose.position.z,*flatFloor_-.025,
          request_.supportMaximumY,y,&surface,0,terrainOnly_) && std::abs(y-*flatFloor_)<=.02 &&
          TyreCentresSupported(pose,y-.025,y+.025,y)) {
        pose.position.y=y+rideHeight_;
        return {SpawnStatus::Created,pose,surface};
      }
      if (checkLevelTurn_) return {};
    }
    if (!world_.SelectGroundLayer(request_,terrainOnly_)) return {};
    if (previewGrade_) {
      const auto estimate=world_.EstimateWheeledPose(request_);
      if (!estimate) return {};
      return {SpawnStatus::Created,*estimate,0};
    }
    // A through marker needs an approach lane as well as a resting pose.
    // Discard overhanging wheel paths before solving spring equilibrium.
    if (levelOnly && fitLane_ && !TyreCentresSupported(request_.pose,request_.supportMinimumY,
        request_.supportMaximumY)) return {};
    const auto fit=levelOnly ? world_.CheckLevelPlacement(request_) : world_.CheckPlacement(request_);
    wheelCasts_+=fit.wheelCasts;
    if (fitLane_ && fit.status==SpawnStatus::Created && !HasTyreLane(fit.pose)) return {};
    return fit;
  }
  bool HasTyreLane(const Pose& pose) const {
    const auto& body=request_.body;
    const auto& c=body.chassis;
    const auto water=world_.Definition()->scene.waterHeight;
    const double normal=std::cos(c.slopeRadians);
    for (const auto& axle:c.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      // Check the full tread plus the lateral tracking tolerance. The drive
      // also needs its braking reserve beyond the front of each fitted tyre.
      const double half=.5*axle.width+.25;
      for (double side:{-half,half}) for (double advance:{0.,.35}) {
        const auto arm=RotateVector(pose.rotation,{axle.WheelX(i!=0)+side,
            axle.attachment.y-c.suspensionMaximum+c.restCompression-axle.radius,axle.attachment.z+advance});
        const auto p=pose.position;
        double floor=0;
        const double band=c.suspensionMaximum+(half+advance)*std::tan(c.slopeRadians);
        if (!world_.SampleDriveSurface(p.x+arm.x,p.z+arm.z,p.y+arm.y-band,p.y+arm.y+band,
            floor,nullptr,0,terrainOnly_,normal) || (!body.swim.enabled && !c.canDriveSubmerged && water &&
                PhysicsWorld::FloorIsSubmerged(floor,*water))) return false;
      }
    }
    return true;
  }
  bool TyreCentresSupported(const Pose& pose,double low,double high,std::optional<double> floor={}) const {
    // The centre can still be over flat ground when a front wheel projects
    // beyond a quay. Only use the level estimate while it fits every axle.
    for (const auto& axle:request_.body.chassis.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const auto arm=RotateVector(pose.rotation,{axle.WheelX(i!=0),0,axle.attachment.z});
      double y=0;
      if (!world_.SampleDriveSurface(pose.position.x+arm.x,pose.position.z+arm.z,low,high,
          y,nullptr,0,terrainOnly_) || (floor && std::abs(y-*floor)>.02)) return false;
    }
    return true;
  }
  const PhysicsWorld& world_;
  BodyHandle handle_;
  bool terrainOnly_,fitLane_,checkLevelTurn_=false;
  double axleZ_,radius_;
  SpawnRequest request_;
  bool previewGrade_=false;
  unsigned wheelCasts_=0;
  std::optional<double> flatFloor_;
  double rideHeight_=0;
};
}

std::optional<std::vector<VehiclePathPoint>> PatrolTurnCheck::Advance(
    const PhysicsWorld& world,BodyHandle handle,const VehiclePathPoint& gate) {
  const std::vector<VehiclePathPoint> reject;
  BodyState state;
  if (!world.Read(handle,state)) return reject;
  const auto p=state.pose.position;
  const auto distance=[](Point3 a,Point3 b){return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);};
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (fitted.empty() && (speed>.18 || distance(p,plan.entry.position)>.6)) return std::nullopt;
  BodyDefinition body;
  if (!world.ReadDefinition(handle,body) || body.motion!=MotionKind::Wheeled || !gate.terrainOnly ||
      !gate.marker || gate.requiredSurface || std::abs(state.angularVelocity.y)>.12 ||
      std::abs(state.linearVelocity.y)>.15) return reject;
  const auto& chassis=body.chassis;
  WheelArc arc(world,handle,body,true);
  if (fitted.empty()) {
    const auto entry=arc.Guide({plan.entry,0},0);
    const auto axle=arc.Guide({state.pose,0},0);
    const double error=std::remainder(axle.heading-entry.heading,6.283185307179586);
    if (distance(axle.axleEnd,entry.axleEnd)>.5 || std::abs(error)>.09 ||
        std::abs(p.y-plan.entry.position.y)>.2) return reject;
    start=probe=state.pose;
  } else if (distance(p,start.position)>.04 ||
      std::abs(std::remainder(Heading(state.pose.rotation)-Heading(start.rotation),6.283185307179586))>.01) return reject;
  if (fitted.size()<plan.legs.size()) {
    const auto& leg=plan.legs[fitted.size()];
    double length=leg.distance;
    if (fitted.empty() && leg.curvature) {
      length-=std::remainder(Heading(start.rotation)-Heading(plan.entry.rotation),6.283185307179586)/leg.curvature;
      if (length>=-axleTolerance || std::abs(length-leg.distance)>.25*chassis.SteeringWheelbase()) return reject;
    }
    const auto end=arc.Advance(probe,leg.curvature,length);
    if (!end || !world.IsTerrainSurface(end->surface)) return reject;
    fitted.push_back(arc.AxlePoint(*end,length>0,leg.curvature));
    probe=end->body;
    return std::nullopt;
  }
  // Rebuild the fitted region from the authored gate. The authored marker
  // follows this helper in the path and still owns the mission event.
  auto goal=gate;
  goal.center.x+=plan.dx; goal.center.z+=plan.dz;
  const auto height=gate.ArrivalHeight(world.Definition()->terrain,goal.center);
  if (!height) return reject;
  goal.center.y=*height;
  goal.marker->position.x+=plan.dx; goal.marker->position.z+=plan.dz;
  goal.radius-=std::hypot(plan.dx,plan.dz);
  const auto end=arc.Connect(probe,goal);
  if (!end || speed>.1) return reject;
  std::vector<WheelState> wheels;
  if (!world.ReadWheels(handle,wheels) || wheels.empty()) return reject;
  for (const auto& wheel:wheels) if (!wheel.bearing || !world.IsTerrainSurface(wheel.surface)) return reject;
  double clear=0;
  if (!world.ChassisHullClearance(handle,-.5,chassis.slopeRadians,clear) || clear<.5) return reject;
  fitted.push_back(*end);
  // A moving vehicle or mechanism could have entered an earlier segment
  // during validation. In a shared lane let the normal traffic logic decide.
  const auto bounds=GroundVehicleBounds(body);
  if (!bounds) return reject;
  const auto radius=[](Point3 v){return std::hypot(v.x,v.y,v.z);};
  const double margin=std::max(radius(bounds->minimum),radius(bounds->maximum))+.5;
  auto previous=p;
  for (const auto& target:fitted) {
    const auto q=target.center;
    const double pad=margin+std::hypot(q.x-previous.x,q.z-previous.z)*.5;
    const Bounds area{{std::min(previous.x,q.x)-pad,std::min(previous.y,q.y)-pad,std::min(previous.z,q.z)-pad},
        {std::max(previous.x,q.x)+pad,std::max(previous.y,q.y)+pad,std::max(previous.z,q.z)+pad}};
    if (!world.PassageObstacleBounds(area,handle.unit).empty()) return reject;
    previous=q;
  }
  return std::move(fitted);
}

bool FitsLevelForwardTurn(const PhysicsWorld& world,BodyHandle vehicle,const Pose& from,double turn,bool terrainOnly) {
  const auto floor=LevelRoadFloor(world,vehicle,from);
  BodyDefinition body;
  if (!floor || !std::isfinite(turn) || !world.ReadDefinition(vehicle,body) || body.motion!=MotionKind::Wheeled)
    return false;
  const auto water=world.Definition()->scene.waterHeight;
  if (water && !body.chassis.canDriveSubmerged && PhysicsWorld::FloorIsSubmerged(*floor,*water)) return false;
  return WheelArc(world,vehicle,body,terrainOnly).FitsLevelTurn(from,turn,*floor);
}

std::optional<WheeledMarkerSearch> WheeledMarkerSearch::Begin(const LegacyTerrain& terrain,const Pose& start,
    const VehiclePathPoint& goal,Point3 next,bool keepClearApproach) {
  if (!goal.marker) return {};
  const auto from=start.position,here=goal.CenterAt(start.rotation);
  if (std::hypot(here.x-from.x,here.z-from.z)<=goal.radius) {
    const auto y=goal.ArrivalHeight(terrain,here);
    if (y && goal.FitsArrivalHeight(terrain,from,*y)) return {};
  }
  WheeledMarkerSearch search;
  const auto marker=goal.marker->position;
  search.incoming_=std::atan2(marker.x-from.x,marker.z-from.z);
  search.outgoing_=std::atan2(next.x-marker.x,next.z-marker.z);
  search.keepClear_=keepClearApproach;
  return search;
}

std::optional<VehiclePathPoint> WheeledMarkerSearch::Advance(const PhysicsWorld& world,BodyHandle vehicle,
    const BodyDefinition& body,const VehiclePathPoint& goal,unsigned castBudget,unsigned* spent) {
  if (spent) *spent=0;
  if (body.motion!=MotionKind::Wheeled || !goal.marker) {
    point_=pointCount;
    return {};
  }
  constexpr double pi=3.141592653589793;
  const auto at=[&](unsigned index)->std::optional<VehiclePathPoint> {
    if (!index) return goal;
    // Visit eight offsets per ring, nearest first. The steering disc stays
    // inside the original disc for every orientation of the vehicle.
    constexpr double fractions[]={.5,.75,.875};
    const double angle=incoming_+(index-1)%8*pi/4;
    const double length=fractions[(index-1)/8]*goal.radius;
    const double dx=length*std::cos(angle),dz=-length*std::sin(angle);
    auto candidate=goal;
    candidate.center.x+=dx; candidate.center.z+=dz;
    const auto y=goal.ArrivalHeight(world.Definition()->terrain,candidate.center);
    if (!y) return {};
    candidate.center.y=*y;
    candidate.marker->position.x+=dx; candidate.marker->position.z+=dz;
    candidate.radius-=length;
    return candidate;
  };
  // The corridor may need the winning offset again after a deferred arc.
  if (Finished()) return winner_ ? at(winner_) : std::nullopt;
  // A fitted stop on a deck still needs a tyre lane to leave the marker.
  WheelArc arc(world,vehicle,body,goal.terrainOnly,goal.requiredSurface!=0);
  do {
    const auto candidate=at(point_);
    if (candidate) {
      const double yaw=heading_==0 ? incoming_ : heading_==2 ? outgoing_ :
          incoming_+.5*std::remainder(outgoing_-incoming_,2*pi);
      if (arc.AtMarker(*candidate,yaw,0,true)) {
        if (keepClear_ && !point_ && !heading_) { point_=pointCount; break; }
        ++hits_;
      }
      // Ties keep the earlier, closer point. Stop when even a perfect
      // remainder cannot improve on it.
      if (++heading_<3 && hits_+3-heading_>best_) continue;
      if (hits_>best_) { best_=hits_; winner_=point_; }
    }
    hits_=heading_=0;
    if (best_==3) point_=pointCount;
    else ++point_;
  } while (!Finished() && arc.WheelCasts()<castBudget);
  if (spent) *spent=arc.WheelCasts();
  return Finished() && winner_ ? at(winner_) : std::nullopt;
}

void WheeledMarkerSearch::WriteState(archive::Writer& out) const {
  out(incoming_,outgoing_,point_,heading_,hits_,best_,winner_,keepClear_);
}
WheeledMarkerSearch WheeledMarkerSearch::ReadState(archive::Reader& in,bool detour) {
  WheeledMarkerSearch s;
  in(s.incoming_,s.outgoing_,s.point_,s.heading_,s.hits_,s.best_,s.winner_,s.keepClear_);
  constexpr double pi=3.141592653589793;
  archive::Expect(std::abs(s.incoming_)<=pi && std::abs(s.outgoing_)<=pi &&
      (s.point_ ? s.winner_<s.point_ : !s.best_ && !s.winner_) && (!s.winner_ || s.best_));
  if (detour) archive::Expect(!s.keepClear_);
  if (s.Finished()) archive::Expect(detour && !s.heading_ && !s.hits_ && s.best_<=3);
  else archive::Expect(s.point_<pointCount && s.heading_<3 && s.hits_<=s.heading_ && s.best_<3 &&
      s.hits_+3-s.heading_>s.best_);
  return s;
}

std::optional<VehiclePathPoint> FitWheeledMarkerRegion(const PhysicsWorld& world,BodyHandle vehicle,
    const BodyDefinition& body,const Pose& start,const VehiclePathPoint& goal,Point3 next,bool keepClearApproach) {
  if (body.motion!=MotionKind::Wheeled) return {};
  auto search=WheeledMarkerSearch::Begin(world.Definition()->terrain,start,goal,next,keepClearApproach);
  if (!search) return {};
  return search->Advance(world,vehicle,body,goal,(std::numeric_limits<unsigned>::max)());
}

bool WheeledDetourSearch::FitRegion(const PhysicsWorld& world,BodyHandle vehicle,const BodyDefinition& body,
    const Pose& start,const VehiclePathPoint& goal,Point3 next,unsigned& remaining,std::optional<VehiclePathPoint>& result) {
  result.reset();
  if (!marker_ && !approach_ && !parking_) marker_=WheeledMarkerSearch::Begin(world.Definition()->terrain,start,goal,next,false);
  if (!marker_) return true;
  unsigned spent=0;
  result=marker_->Advance(world,vehicle,body,goal,remaining,&spent);
  remaining-=(std::min)(spent,remaining);
  return marker_->Finished();
}

namespace {
constexpr int arrivalAngles[]={0,1,-1,2,-2,4,-4,8,-8,16,-16,32}; // multiples of pi/32
constexpr unsigned approachCount=1+3*std::size(arrivalAngles);
}

bool WheeledDetourSearch::FitArrival(const PhysicsWorld& world,BodyHandle vehicle,const BodyDefinition& body,
    Point3 from,const VehiclePathPoint& goal,std::optional<Point3> next,bool terrainOnly,
    unsigned castBudget,std::optional<WheeledArrival>& result) {
  result.reset();
  if (body.motion!=MotionKind::Wheeled || !goal.marker) return true;
  WheelArc arc(world,vehicle,body,terrainOnly,true);
  const auto target=goal.marker->position;
  const double incoming=std::atan2(target.x-from.x,target.z-from.z);
  const double wheelbase=body.chassis.SteeringWheelbase();
  const double outgoing=next ? std::atan2(next->x-target.x,next->z-target.z) : incoming;
  // Trace a forward turn backwards from a fitted arrival. The lead-in gives
  // the driver room to align the fixed axle before it reaches the bend.
  constexpr double pi=3.141592653589793;
  const auto tryTurn=[&](double offset,double side)->std::optional<WheeledArrival> {
    const double yaw=outgoing+offset;
    const double signedRadius=std::copysign(arc.Radius()/.6,std::remainder(yaw-incoming,2*pi));
    const auto end=arc.AtMarker(goal,yaw,side);
    if (!end) return {};
    // Finish straight to keep the outside front tyre inland while turning.
    const double run=2*wheelbase;
    // The entry tangent and the exit straight point along the two
    // headings of an arc of at most pi. Project the displacement onto
    // their bisector. Even without the entry straight the projection is
    // run*cos(turn/2) + 2*R*sin(turn/2) >= min(run, 2*R).
    // Advance walks back along the fitted heading. Allow the full axle
    // offset and any heading difference before doing the suspension casts.
    const auto p=end->body.position;
    const double fixed=std::abs(body.chassis.axles[body.chassis.trailingSupportAxles].attachment.z);
    const double drift=2*run*std::abs(std::sin(.5*(Heading(end->body.rotation)-yaw)));
    if (std::hypot(p.x-from.x,p.z-from.z)+fixed+drift+PhysicsWorld::ContactSkin <
        std::min(run,2*std::abs(signedRadius))) return {};
    const auto tangent=arc.Advance(end->body,0,-run);
    if (!tangent) return {};
    // The incoming straight is tangent to the fixed axle's turn circle.
    // Aiming at the marker instead can put the chassis across the entry lane.
    const auto axle=arc.Guide(*tangent,0).axleEnd;
    const double dx=axle.x+signedRadius*std::cos(yaw)-from.x;
    const double dz=axle.z-signedRadius*std::sin(yaw)-from.z;
    const double span=std::hypot(dx,dz);
    if (span<=std::abs(signedRadius)) return {};
    const double heading=std::atan2(dx,dz)-std::asin(signedRadius/span);
    const double curvature=1/signedRadius,length=signedRadius*std::remainder(yaw-heading,2*pi);
    if (length<=.1 || length>pi*std::abs(signedRadius)) return {};
    const auto start=arc.Advance(tangent->body,curvature,-length);
    if (!start) return {};
    const double along=(start->body.position.x-from.x)*std::sin(heading)+(start->body.position.z-from.z)*std::cos(heading);
    if (along<=wheelbase) return {};
    ArcPrefix prefix{};
    double lead=std::min(2*wheelbase,.6*along);
    auto entry=arc.Advance(start->body,0,-lead,&prefix);
    if (!entry) {
      if (prefix.distance<.5*wheelbase) return {};
      entry=prefix.end;
      lead=prefix.distance;
    }
    const auto aligned=arc.Advance(entry->body,0,lead);
    const auto bent=aligned ? arc.Advance(aligned->body,curvature,length) : std::nullopt;
    const auto finish=bent ? arc.Advance(bent->body,0,run) : std::nullopt;
    if (!finish) return {};
    const auto aim=goal.CenterAt(finish->body.rotation),at=finish->body.position;
    if (std::hypot(at.x-aim.x,at.z-aim.z)>goal.radius) return {};
    const bool terrain=world.IsTerrainSurface(entry->surface);
    VehiclePathPoint join{entry->body.position,.35,.8,terrain ? 0 : entry->surface,terrain,VehiclePathUse::Transit};
    auto arrival=goal;
    arrival.use=VehiclePathUse::ForwardArc;
    arrival.arc=arc.Guide(*finish,0);
    return WheeledArrival{join,arc.AxlePoint(*aligned,true,0),arc.AxlePoint(*bent,true,curvature),arrival};
  };
  const double sides[]={0.,.7*goal.radius,-.7*goal.radius};
  while (approach_<approachCount) {
    // A completed region may have spent the entire allowance. Without
    // that work, always let a fresh search try at least one approach.
    if (arc.WheelCasts()>=castBudget && (marker_ || arc.WheelCasts())) return false;
    const auto i=approach_++;
    if (!i) {
      if (arc.AtMarker(goal,incoming)) return true;
    } else {
      result=tryTurn(arrivalAngles[(i-1)/3]*(pi/32),sides[(i-1)%3]);
      if (result) return true;
    }
  }
  return true;
}

void WheeledDetourSearch::WriteState(archive::Writer& out) const {
  out(approach_,parking_);
  out.Count(revisit_.size());
  for (const auto& retry:revisit_) out(retry.trial,retry.probe);
  out(bool(marker_));
  if (marker_) marker_->WriteState(out);
}
WheeledDetourSearch WheeledDetourSearch::ReadState(archive::Reader& in,bool legacy) {
  WheeledDetourSearch search;
  bool marker=false;
  in(search.approach_);
  if (!legacy) {
    in(search.parking_);
    archive::Expect(search.parking_<=parkingTrials);
    const auto pending=in.Count(search.parking_);
    for (unsigned i=0;i<pending;++i) {
      ParkingRetry retry;
      in(retry.trial,retry.probe);
      archive::Expect(retry.trial<search.parking_ && (!i || retry.trial>search.revisit_.back().trial));
      search.revisit_.push_back(retry);
    }
  }
  in(marker);
  if (marker) search.marker_=WheeledMarkerSearch::ReadState(in,true);
  // The live corridor is resolved again after a yield. A changed endpoint
  // can leave both independent trial cursors in progress.
  archive::Expect(search.approach_<approachCount && (marker || search.approach_ || search.parking_) &&
      (!marker || (!search.approach_ && !search.parking_) || search.marker_->Finished()));
  return search;
}

std::optional<WheeledArrival> FindWheeledArrival(const PhysicsWorld& world,BodyHandle vehicle,
    const BodyDefinition& body,Point3 from,const VehiclePathPoint& goal,std::optional<Point3> next,bool terrainOnly) {
  std::optional<WheeledArrival> result;
  WheeledDetourSearch search;
  search.FitArrival(world,vehicle,body,from,goal,next,terrainOnly,(std::numeric_limits<unsigned>::max)(),result);
  return result;
}

std::vector<VehiclePathPoint> FindWheeledParkingLane(const GroundNavMesh& mesh,GroundEndpoint departure,
    const GroundQueryLimits& limits,const PhysicsWorld& world,BodyHandle vehicle,const BodyDefinition& body,
    const VehiclePathPoint& goal,double heading,double rideHeight,bool terrainOnly) {
  WheeledDetourSearch search;
  std::vector<VehiclePathPoint> result;
  unsigned budget=(std::numeric_limits<unsigned>::max)();
  search.FitParking(mesh,departure,limits,world,vehicle,body,goal,heading,rideHeight,terrainOnly,budget,result);
  return result;
}

bool WheeledDetourSearch::FitParking(const GroundNavMesh& mesh,GroundEndpoint departure,
    const GroundQueryLimits& limits,const PhysicsWorld& world,BodyHandle vehicle,const BodyDefinition& body,
    const VehiclePathPoint& goal,double heading,double rideHeight,bool terrainOnly,
    unsigned& remaining,std::vector<VehiclePathPoint>& result) {
  result.clear();
  if (ParkingExhausted() || body.motion!=MotionKind::Wheeled || !body.chassis.reverseSpeed || !goal.marker) return true;
  if (!remaining) return false;
  BodyState state;
  if (!world.Read(vehicle,state)) return true;
  // A parked chassis can fit closer to an overhang than a vehicle turning
  // through any heading. Use the mesh up to a lane the real chassis can enter.
  const auto corridor=[&](const VehiclePathPoint& point,GroundEndpoint& end) -> std::vector<Point3> {
    SpawnRequest request;
    request.body=body;
    request.pose.position=point.center;
    request.requiredSurface=point.requiredSurface;
    request.supportMinimumY=point.center.y-rideHeight-3.5;
    request.supportMaximumY=point.center.y-rideHeight+3.5;
    if (point.terrainOnly && !world.SelectGroundLayer(request,true)) return {};
    end=ResolveGroundEndpoint(mesh,world,request,2.,GroundEndpointUse::SurfaceTransit);
    if (end.reason!=GroundReason::None) return {};
    auto search=BeginGroundPath(mesh,departure,end,limits);
    const GroundPathResult* path;
    do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
    return mesh.PathClearOfMovedSurfaces(*path,world) ? path->corners : std::vector<Point3>{};
  };
  WheelArc arc(world,vehicle,body,terrainOnly,true);
  const double wheelbase=body.chassis.SteeringWheelbase(),length=2*wheelbase;
  std::vector<VehiclePathPoint> route;
  const auto addCorners=[&](const std::vector<Point3>& corners,std::size_t end) {
    for (std::size_t k=1;k<end;++k) {
      const auto p=corners[k];
      route.push_back({{p.x,p.y+rideHeight,p.z},.35,.8,0,false,VehiclePathUse::Transit});
    }
  };
  const double dx=goal.center.x-departure.point.x,dz=goal.center.z-departure.point.z,distance=std::hypot(dx,dz);
  if (distance>3*length) {
    // From another street, route to the near side of the destination first.
    // A shortest path from far away can reach the parking lane broadside.
    auto stage=goal;
    stage.center.x-=length*dx/distance; stage.center.z-=length*dz/distance;
    if (const auto y=goal.ArrivalHeight(world.Definition()->terrain,stage.center)) {
      stage.center.y=*y;
      GroundEndpoint end;
      const auto path=corridor(stage,end);
      if (!path.empty()) { addCorners(path,path.size()); departure=end; }
    }
  }
  constexpr double pi=3.141592653589793;
  const bool sliced=remaining!=(std::numeric_limits<unsigned>::max)();
  // The navmesh only tracks carved obstacles. A passing unit can also
  // close a tyre test, bumper cast or sweep without changing the mesh.
  // Use the failed pose, including the preceding half-metre sweep, full
  // rotating envelope and bumper reserve. This can only ask for a retry.
  const auto bounds=sliced ? GroundVehicleBounds(body) : std::nullopt;
  const auto nearTraffic=[&](Point3 p) {
    if (!bounds) return true;
    const auto extent=[](double a,double b){return std::max(std::abs(a),std::abs(b));};
    const auto lo=bounds->minimum,hi=bounds->maximum;
    const double r=std::hypot(extent(lo.x,hi.x),extent(lo.y,hi.y),extent(lo.z,hi.z))+.5+.35+axleTolerance;
    const double h=r+goal.verticalTolerance+body.chassis.suspensionMaximum+.5*std::tan(body.chassis.slopeRadians);
    const Bounds area{{p.x-r,p.y-h,p.z-r},{p.x+r,p.y+h,p.z+r}};
    return !world.PassageObstacleBounds(area,vehicle.unit).empty();
  };
  const auto finish=[&](bool complete) {
    remaining-=std::min(remaining,arc.WheelCasts());
    return complete;
  };
  const double sides[]={0.,.7*goal.radius,-.7*goal.radius};
  const bool retrying=parking_==parkingTrials;
  unsigned tested=0;
  while (!ParkingExhausted()) {
    if (sliced && (tested>=12 || arc.WheelCasts()>=remaining)) return finish(false);
    // Retry potentially occupied entries in their original order as soon
    // as the lane clears, or once at the end. Never requeue a retry.
    const bool released=!revisit_.empty() && !nearTraffic(revisit_.front().probe);
    const bool retry=released || parking_==parkingTrials;
    if (retry && !released && !retrying) return finish(false);
    const unsigned trial=retry ? revisit_.front().trial : parking_++;
    if (retry) revisit_.erase(revisit_.begin());
    const auto failed=[&] {
      if (sliced && !retry && nearTraffic(arc.LastProbe()))
        revisit_.push_back({static_cast<std::uint8_t>(trial),arc.LastProbe()});
    };
    ++tested;
    const unsigned i=trial/3;
    const double side=sides[trial%3];
    const double yaw=heading+(i%2 ? 1. : -1.)*((i+1)/2)*pi/16;
    const auto parked=arc.AtMarker(goal,yaw,side);
    if (!parked) { failed(); continue; }
    const auto aligned=arc.Advance(parked->body,0,length);
    if (!aligned) { failed(); continue; }
    const bool terrain=world.IsTerrainSurface(aligned->surface);
    VehiclePathPoint join{aligned->body.position,.35,.8,terrain ? 0 : aligned->surface,terrain,VehiclePathUse::Transit};
    GroundEndpoint unused;
    const auto path=corridor(join,unused);
    if (path.empty()) continue;
    double incoming=Heading(state.pose.rotation);
    for (auto it=path.rbegin();it!=path.rend();++it) {
      const double x=join.center.x-it->x,z=join.center.z-it->z;
      if (std::hypot(x,z)>=wheelbase) { incoming=std::atan2(x,z); break; }
    }
    // Two wheelbases of forward travel straighten a shallow error before
    // the gear change. A perpendicular funnel exit needs a different lane.
    if (std::abs(std::remainder(incoming-yaw,2*pi))>=.35) continue;
    const auto turn=arc.Advance(aligned->body,0,length);
    if (!turn) { failed(); continue; }
    const auto end=arc.Advance(turn->body,0,-2*length);
    if (!end) { failed(); continue; }
    if ((goal.requiredSurface && end->surface!=goal.requiredSurface) ||
        (goal.terrainOnly && !world.IsTerrainSurface(end->surface))) continue;
    const auto target=goal.CenterAt(end->body.rotation),p=end->body.position;
    const auto y=goal.ArrivalHeight(world.Definition()->terrain,target);
    if (!y || !goal.FitsArrivalHeight(world.Definition()->terrain,p,*y) ||
        std::hypot(target.x-p.x,target.z-p.z)>goal.radius) continue;
    auto backIn=goal;
    backIn.use=VehiclePathUse::ReverseArc;
    backIn.arc=arc.Guide(*end,0);
    addCorners(path,path.size()-1);
    route.insert(route.end(),{join,arc.AxlePoint(*turn,true,0),backIn});
    result=std::move(route);
    return finish(true);
  }
  return finish(true);
}

namespace {
std::optional<ArcPrefix> ArcToPassingPlace(WheelArc& arc,const Pose& start,const Pose& origin,const GroundObstacle& own,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,double curvature,double limit) {
  auto pose=start;
  const double yaw=Heading(origin.rotation);
  for (double distance=.5;distance<=limit;distance+=.5) {
    const auto step=arc.Advance(pose,curvature,forward ? .5 : -.5);
    if (!step) break;
    pose=step->body;
    if (ClearPassingCourse(own,origin.position,pose.position,traffic,course,Heading(pose.rotation)-yaw,axleTolerance))
      return ArcPrefix{*step,distance};
  }
  return {};
}
}
std::optional<VehiclePathPoint> FindWheeledPassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,bool terrainOnly) {
  BodyState state;
  GroundObstacle footprint;
  BodyDefinition body;
  if (course.size()<2 || !world.Read(handle,state) || !world.ReadObstacle(handle,footprint) ||
      !world.ReadDefinition(handle,body) || body.motion!=MotionKind::Wheeled || (!forward && !body.chassis.reverseSpeed)) return {};
  WheelArc arc(world,handle,body,terrainOnly);
  const double limit=std::min(30.,2.7*arc.Radius());
  const double bends[]{0.,.75/arc.Radius(),-.75/arc.Radius()};
  std::array<std::optional<ArcPrefix>,3> places;
  const bool parallel=world.QueryLanes()>1;
  if (parallel) world.ReadBatch(3,[&](unsigned i) {
    auto candidate=arc;
    places[i]=ArcToPassingPlace(candidate,state.pose,state.pose,footprint,traffic,course,forward,bends[i],limit);
  });
  std::optional<VehiclePathPoint> result;
  double shortest=limit;
  for (unsigned i=0;i<places.size();++i) {
    if (!parallel)
      places[i]=ArcToPassingPlace(arc,state.pose,state.pose,footprint,traffic,course,forward,bends[i],shortest);
    const auto& berth=places[i];
    if (!berth || berth->distance>shortest) continue;
    result=arc.AxlePoint(berth->end,forward,bends[i]);
    shortest=berth->distance-.5;
  }
  return result;
}

std::vector<VehiclePathPoint> FindWheeledPassingRetreat(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool terrainOnly) {
  BodyDefinition body;
  BodyState state;
  GroundObstacle own;
  if (course.size()<2 || !world.ReadDefinition(handle,body) || body.motion!=MotionKind::Wheeled ||
      body.chassis.reverseSpeed<=0 || !world.Read(handle,state) || !world.ReadObstacle(handle,own)) return {};
  WheelArc arc(world,handle,body,terrainOnly);
  const double stride=(std::max)(.5,body.chassis.SteeringWheelbase());
  const double horizon=PassingSightDistance(traffic);
  std::vector<WheelPose> stations;
  auto pose=state.pose;
  for (double distance=stride;distance<=horizon;distance+=stride) {
    const auto step=arc.Advance(pose,0,-stride);
    if (!step) break;
    stations.push_back(*step);
    pose=step->body;
  }
  // Prefer the exit from the bottleneck. If a turn there is obstructed,
  // check nearer stations on the same already verified reverse lane.
  for (auto station=stations.rbegin();station!=stations.rend();++station)
    for (double k:{.75/arc.Radius(),-.75/arc.Radius()})
      if (const auto berth=ArcToPassingPlace(arc,station->body,state.pose,own,traffic,course,false,k,
          (std::min)(30.,2.7*arc.Radius())))
        return {arc.AxlePoint(*station,false,0),arc.AxlePoint(berth->end,false,k)};
  return {};
}

namespace {
constexpr unsigned transitExpansions=64,arrivalExpansions=256;
constexpr unsigned actionsPerPose=7;
}

std::optional<WheeledTurnaround> WheeledTurnaround::Begin(const ChassisProfile& chassis,
    const Pose& start,Point3 previous,Point3 corner,Point3 next) {
  if (chassis.reverseSpeed<=0 || chassis.axles.size()<=chassis.trailingSupportAxles+1) return {};
  const double radius=chassis.MinimumTurnRadius();
  // The *actual* incoming leg matters at a loop entrance. A vehicle facing
  // the wrong way after a detour is not evidence that the road doubles back.
  const double dx=previous.x-corner.x,dz=previous.z-corner.z,length=std::hypot(dx,dz);
  const double x=next.x-corner.x,z=next.z-corner.z;
  if (length<=2*radius || dx*x+dz*z<=2*radius*length) return {};
  const double yaw=Heading(start.rotation),s=std::sin(yaw),c=std::cos(yaw);
  const double gx=next.x-start.position.x,gz=next.z-start.position.z;
  const double axle=chassis.axles[chassis.trailingSupportAxles].attachment.z;
  // The approach can bend. Measure lateral departure from the live axle's
  // line at two radii behind it, independent of the full return distance.
  const double behind=axle-gx*s-gz*c;
  if (behind<=2*radius || 2*std::abs(gx*c-gz*s)>=behind) return {};
  return WheeledTurnaround{};
}

bool WheeledTurnaround::Advance(const PhysicsWorld& world,BodyHandle vehicle,
    const BodyDefinition& body,Point3 next,double localSide,bool terrainOnly) {
  const auto abandon=[&] { path_.clear(); return true; };
  BodyState live;
  if (++slices_>maxSlices || body.motion!=MotionKind::Wheeled || !world.Read(vehicle,live)) return abandon();
  if (!origin_) {
    if (std::hypot(live.linearVelocity.x,live.linearVelocity.z)>.15) return false;
    origin_=pose_=live.pose;
  }
  const auto p=origin_->position,q=live.pose.position;
  const double yaw=Heading(origin_->rotation);
  const double axle=body.chassis.axles[body.chassis.trailingSupportAxles].attachment.z;
  // Reject a plan if a moving platform or traffic displaced the fixed axle
  // by more than the driver's axle waypoint tolerance during the search.
  const double drift=std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)+
      2*std::abs(axle*std::sin(.5*(Heading(live.pose.rotation)-yaw)));
  if (drift>axleTolerance) return abandon();
  const double x=next.x-p.x-axle*std::sin(yaw),z=next.z-p.z-axle*std::cos(yaw);
  const double span=std::hypot(x,z);
  if (std::abs(localSide)>=span) return abandon();
  constexpr double pi=3.141592653589793;
  const double angle=std::remainder(std::atan2(x,z)+std::asin(localSide/span)-yaw,2*pi);
  if (std::abs(angle)<=pi/2) return abandon();
  // Return the fixed axle to its starting point on level ground. The
  // opposite middle chord cancels the two symmetric outside arcs.
  const double middle=2*std::asin(.5*std::sin(.5*std::abs(angle)));
  const double turn=path_.size()==1 ? middle : .5*(std::abs(angle)-middle);
  const bool reverse=reverseFirst_!=(path_.size()==1);
  WheelArc arc(world,vehicle,body,terrainOnly);
  // Leave room to tighten the arc by the tracking tolerance on a slope.
  // Only use full lock if neither gear sequence has that much space.
  const double radius=arc.Radius()+(fullLock_ ? 0. : axleTolerance);
  const double curvature=std::copysign(1/radius,angle)*(reverse ? -1 : 1);
  const double remaining=turn*radius-travelled_;
  if (remaining<=0) return abandon();
  // At most eight half-metre suspension fits per slice, also on a failed arc.
  const double distance=std::min(4.,remaining);
  const auto step=arc.Advance(pose_,curvature,reverse ? -distance : distance);
  if (!step) {
    if (reverseFirst_ && fullLock_) return abandon();
    if (reverseFirst_) fullLock_=true;
    reverseFirst_=!reverseFirst_;
    pose_=*origin_; travelled_=0;
    path_.clear();
    return false;
  }
  pose_=step->body;
  if (distance<remaining) { travelled_+=distance; return false; }
  path_.push_back(arc.AxlePoint(*step,!reverse,curvature));
  travelled_=0;
  return path_.size()==3;
}

void WheeledTurnaround::WriteState(archive::Writer& out) const {
  out(slices_,fullLock_,bool(origin_));
  if (!origin_) return;
  out(origin_->position,origin_->rotation,pose_.position,pose_.rotation,travelled_,reverseFirst_);
  WritePath(out,path_);
}
WheeledTurnaround WheeledTurnaround::ReadState(archive::Reader& in,bool legacyFullLock) {
  WheeledTurnaround t;
  in(t.slices_);
  archive::Expect(t.slices_<=maxSlices);
  // TRN1 always used minimum radius, including unfinished arc prefixes.
  t.fullLock_=legacyFullLock || in.Scalar<bool>();
  if (in.Scalar<bool>()) {
    auto& start=t.origin_.emplace();
    in(start.position,start.rotation,t.pose_.position,t.pose_.rotation,t.travelled_,t.reverseFirst_);
    t.path_=ReadPath(in);
    archive::Expect(t.slices_>0 && t.travelled_>=0 && t.travelled_<=4*t.slices_ &&
        t.path_.size()<3 && t.path_.size()<=t.slices_);
    bool reverse=t.reverseFirst_;
    for (const auto& point:t.path_) {
      archive::Expect(point.arc && point.marker && !point.step &&
          point.use==(reverse ? VehiclePathUse::ReverseArc : VehiclePathUse::ForwardArc));
      reverse=!reverse;
    }
  }
  return t;
}

std::optional<std::size_t> WheeledApproachTarget(const ChassisProfile& chassis,const Pose& start,
    const std::vector<VehiclePathPoint>& path,std::size_t first,std::size_t last) {
  const double radius=chassis.MinimumTurnRadius();
  auto previous=start.position;
  double walked=0;
  std::optional<std::size_t> via;
  for (auto i=first;i<path.size() && i<=last;++i) {
    const auto& point=path[i];
    if (point.arc || point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward) break;
    const auto p=point.center;
    const double dx=p.x-previous.x,dz=p.z-previous.z;
    walked+=std::hypot(dx,dz);
    if (walked>3*radius) break;
    via=i;
    if (point.use!=VehiclePathUse::Transit || point.marker) break;
    if (i==first) {
      // Only a corner behind the fixed axle calls for a reverse entry.
      // A nearby vertex beside the chassis can lie behind its centre
      // while the turn into the outgoing lane still needs a longer arc.
      const double yaw=Heading(start.rotation);
      const double along=dx*std::sin(yaw)+dz*std::cos(yaw);
      if (along<chassis.axles[chassis.trailingSupportAxles].attachment.z) break;
    }
    previous=p;
  }
  return via;
}

bool WheeledCorridor::NeedsSteering(const BodyDefinition& body,const BodyState& start) const {
  if (body.motion!=MotionKind::Wheeled || first>=last || last>=path.size() || last-first>32) return false;
  const auto& goal=path[last];
  if (goal.use!=VehiclePathUse::PlannedDestination || goal.step || goal.arc) return false;
  const auto& chassis=body.chassis;
  const auto v=start.linearVelocity;
  if (std::hypot(v.x,v.z)>.15 || std::abs(start.angularVelocity.y)*chassis.SteeringWheelbase()>.15) return false;
  const auto origin=start.pose.position;
  const auto target=goal.CenterAt(start.pose.rotation);
  const double chord=std::hypot(target.x-origin.x,target.z-origin.z);
  // A local bypass must rejoin the intended layer. Leave long journeys and
  // gentle bends to the ordinary follower, which can take a clear straight lane.
  const double radius=chassis.MinimumTurnRadius();
  if (chord>6*radius || chord<=goal.radius) return false;
  auto previous=origin;
  double length=0;
  for (auto i=first;i<last;++i) {
    const auto& point=path[i];
    if (point.use!=VehiclePathUse::Transit || point.marker || point.arc || point.step ||
        point.terrainOnly || point.requiredSurface) return false;
    length+=std::hypot(point.center.x-previous.x,point.center.z-previous.z);
    previous=point.center;
  }
  length+=std::hypot(target.x-previous.x,target.z-previous.z);
  return length>chord+radius && length<=20*radius;
}

double WheeledCorridor::Estimate(Point3 origin,const Pose& pose,double radius) const {
  // A straight-line heuristic favours the dead end against a wall. Instead
  // measure remaining travel from the closest projection on the funnel.
  // Either gear can align with its tangent. The estimate ranks candidates
  // only, a full suspension and hull test still decides acceptance.
  const auto p=pose.position;
  const double yaw=Heading(pose.rotation),s=std::sin(yaw),c=std::cos(yaw);
  double tail=0,closest=std::numeric_limits<double>::infinity(),estimate=0;
  for (auto end=last+1;end>first;--end) {
    const auto i=end-1;
    const auto a=i>first ? path[i-1].center : origin,b=path[i].center;
    const double x=b.x-a.x,z=b.z-a.z,len=std::hypot(x,z);
    if (len<1.e-5) continue;
    const double u=std::clamp(((p.x-a.x)*x+(p.z-a.z)*z)/(len*len),0.,1.);
    const double lateral=std::hypot(a.x+u*x-p.x,a.z+u*z-p.z);
    if (lateral<closest) {
      closest=lateral;
      const double alignment=std::min(1.,std::abs(x*s+z*c)/len);
      estimate=tail+(1-u)*len+.2*lateral+radius*(1-alignment);
    }
    tail+=len;
  }
  // Weighted search favours progress within the existing expansion budget.
  return 2*estimate;
}

WheeledApproachSearch::WheeledApproachSearch(const PhysicsWorld& world,BodyHandle vehicle,const BodyState& state,std::size_t target)
    :target_(target) {
  nodes_.push_back({state.pose,0,0,0,0,0,0,true,false});
  flatFloor_=LevelRoadFloor(world,vehicle,state.pose);
  // A missing level estimate can also mean an unloaded tyre after braking.
  // Only use grade previews on a measured change of wheel support height.
  std::vector<WheelState> wheels;
  if (!flatFloor_ && world.ReadWheels(vehicle,wheels)) {
    double low=std::numeric_limits<double>::infinity(),high=-low;
    for (const auto& wheel:wheels) if (wheel.bearing) {
      low=std::min(low,wheel.contactPoint.y);
      high=std::max(high,wheel.contactPoint.y);
    }
    grade_=high-low>.02;
  }
}

std::optional<std::vector<VehiclePathPoint>> WheeledApproachSearch::Advance(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const VehiclePathPoint& goal,bool terrainOnly,unsigned operations,
    const WheeledCorridor* corridor) {
  const std::vector<VehiclePathPoint> exhausted;
  if (body.motion!=MotionKind::Wheeled) return exhausted;
  WheelArc exact(world,handle,body,terrainOnly);
  auto proposal=exact;
  // Copy the start before appending to the node vector.
  const auto origin=nodes_.front().pose;
  const auto target=goal.CenterAt(origin.rotation);
  // Only a settled level start can use the longer corridor bypass.
  if (corridor && !flatFloor_) return exhausted;
  if (corridor && (corridor->last!=target_ || corridor->first>=target_ || target_>=corridor->path.size() ||
      &corridor->path[target_]!=&goal)) return exhausted;
  if (std::hypot(target.x-origin.position.x,target.z-origin.position.z)>(corridor ? 6 : 3)*exact.Radius()) return exhausted;
  proposal.UseLevelRoadEstimate(flatFloor_,origin.position.y);
  const double stride=std::clamp(.8*body.chassis.SteeringWheelbase(),1.5,4.);
  const auto key=[&](const Node& n)->Key {
    const auto p=n.pose.position;
    constexpr int headings=64;
    const auto yaw=int(std::lround(Heading(n.pose.rotation)*headings/6.283185307179586));
    return {int(std::lround((p.x-origin.position.x)/(.25*stride))),int(std::lround((p.z-origin.position.z)/(.25*stride))),
        int(std::lround((p.y-origin.position.y)/.5)),(yaw+headings)%headings,n.surface,n.forward};
  };
  const auto candidate=[&](unsigned parent,const ArcPrefix& prefix,double k,bool forward) {
    const auto& node=nodes_[parent];
    const auto& pose=prefix.end.body;
    const double cost=node.cost+prefix.distance+(parent && node.forward!=forward ? stride : 0.);
    const auto to=goal.CenterAt(pose.rotation),p=pose.position;
    const double dx=to.x-p.x,dz=to.z-p.z;
    double estimate=std::hypot(dx,dz);
    if (corridor) estimate=corridor->Estimate(origin.position,pose,exact.Radius());
    else if (!flatFloor_) {
      const double yaw=Heading(pose.rotation),s=std::sin(yaw),c=std::cos(yaw);
      estimate+=exact.Radius()*std::atan2(std::abs(dx*c-dz*s),std::abs(dx*s+dz*c));
    }
    return Node{pose,prefix.end.surface,cost,cost+estimate,k,prefix.distance,parent,forward,false};
  };
  const auto improves=[&](const Node& n) {
    auto [record,added]=cheapest_.try_emplace(key(n),n.cost);
    if (!added && record->second<=n.cost) return false;
    record->second=n.cost;
    return true;
  };
  if (cheapest_.empty()) for (const auto& n:nodes_) {
    if (n.tentative) continue;
    auto [best,added]=cheapest_.emplace(key(n),n.cost);
    if (!added) best->second=std::min(best->second,n.cost);
  }
  // A grade preview ranks six directions with rays. Charge it once,
  // independently of the exact edge/connector budget. Never start another
  // full fit after a costly suspension solve in the same slice.
  unsigned previewGroups=operations/3+(operations%3!=0);
  const auto castLimit=1200ull*previewGroups;
  const auto readyToPreview=[&] { return grade_ && action_ && action_<actionsPerPose; };
  while (operations || (readyToPreview() && previewGroups)) {
    if (readyToPreview()) {
      if (!previewGroups) break;
      --previewGroups;
    } else {
      if (grade_ && proposal.WheelCasts()>=castLimit) break;
      --operations;
    }
    if (action_==actionsPerPose) {
      // Funnel corners guide a bypass. Reserve the longer multi-point turns
      // for a mission marker whose actual arrival disc the vehicle must enter.
      if (expanded_>=(goal.marker || corridor ? arrivalExpansions : transitExpansions)) return exhausted;
      double best=std::numeric_limits<double>::infinity();
      unsigned first=0;
      for (unsigned i=0;i<nodes_.size();++i) {
        auto& n=nodes_[i];
        if (!n.closed && n.rank<best) {
          if (!n.tentative && n.cost>cheapest_.at(key(n))) n.closed=true;
          else { best=n.rank; first=i; }
        }
      }
      if (!std::isfinite(best)) return exhausted;
      // A preview may order an edge, but cannot displace any fitted pose.
      // Resolve only the best edge. Keep its actual reachable prefix, then
      // compare again using the corrected cost before expanding it.
      auto& selected=nodes_[first];
      if (selected.tentative) {
        ArcPrefix prefix{};
        proposal.Advance(nodes_[selected.parent].pose,selected.curvature,
            selected.forward ? stride : -stride,&prefix);
        if (prefix.distance<.5) selected.closed=true;
        else {
          selected=candidate(selected.parent,prefix,selected.curvature,selected.forward);
          if (!improves(selected)) selected.closed=true;
        }
        continue;
      }
      current_=first;
      nodes_[first].closed=true;
      action_=0;
      ++expanded_;
    }
    const auto node=nodes_[current_];
    const auto action=action_++;
    if (!action) {
      if (!proposal.Connect(node.pose,goal)) continue;
      std::vector<unsigned> chain;
      for (auto i=current_;i;i=nodes_[i].parent) chain.push_back(i);
      std::vector<VehiclePathPoint> path;
      BodyState live;
      if (!world.Read(handle,live)) return exhausted;
      auto pose=live.pose;
      bool clear=true;
      // Recheck every selected arc against the current traffic from the actual stopped pose.
      while (!chain.empty() && clear) {
        const auto& step=nodes_[chain.back()];
        double travel=0;
        do { travel+=nodes_[chain.back()].distance; chain.pop_back(); }
        while (!chain.empty() && nodes_[chain.back()].forward==step.forward && nodes_[chain.back()].curvature==step.curvature);
        const auto end=exact.Advance(pose,step.curvature,step.forward ? travel : -travel);
        clear=bool(end);
        if (end) { pose=end->body; path.push_back(exact.AxlePoint(*end,step.forward,step.curvature)); }
      }
      if (clear) if (auto end=exact.Connect(pose,goal)) {
        path.push_back(*end);
        return path;
      }
      continue;
    }
    // Siblings use one frozen pose and collision scene. Commit in action
    // order so ties, the expansion budget and checkpoints stay identical.
    const auto count=grade_ ? actionsPerPose-action : std::min(1+operations,actionsPerPose-action);
    if (!grade_) operations-=count-1;
    action_+=count-1;
    const double lock=corridor ? .7 : flatFloor_ ? .55 : 1.;
    const double bends[3]{0,lock,-lock};
    const auto curvature=[&](unsigned a) { return bends[(a-1)%3]/exact.Radius(); };
    std::array<ArcPrefix,actionsPerPose-1> results{};
    world.ReadBatch(count,[&](unsigned i) {
      const unsigned a=action+i;
      if (a>3 && !body.chassis.reverseSpeed) return;
      auto arc=proposal;
      if (grade_) arc.EstimateGrade();
      arc.Advance(node.pose,curvature(a),a<=3 ? stride : -stride,&results[i]);
    });
    for (unsigned i=0;i<count;++i) {
      const auto& prefix=results[i];
      const bool forward=action+i<=3;
      if (!forward && !body.chassis.reverseSpeed) continue;
      const double k=curvature(action+i);
      if (prefix.distance<.5) {
        // A failed plane fit or sweep can hide a good first step at a
        // change of grade. Keep it for exact refinement after easier turns.
        if (grade_) nodes_.push_back({node.pose,node.surface,node.cost+stride,
            node.rank+stride+2*exact.Radius(),k,stride,current_,forward,false,true});
        continue;
      }
      auto next=candidate(current_,prefix,k,forward);
      next.tentative=grade_;
      if (next.tentative || improves(next)) nodes_.push_back(next);
    }
  }
  return {};
}

void WheeledApproachSearch::WriteState(archive::Writer& out) const {
  out.Count(target_); out(expanded_,current_,action_,grade_,bool(flatFloor_));
  if (flatFloor_) out(*flatFloor_);
  out.Count(nodes_.size());
  for (const auto& n:nodes_)
    out(n.pose.position,n.pose.rotation,n.surface,n.cost,n.rank,n.curvature,n.distance,n.parent,n.forward,n.closed,n.tentative);
}
WheeledApproachSearch WheeledApproachSearch::ReadState(archive::Reader& in,std::size_t pathSize) {
  WheeledApproachSearch search;
  search.target_=in.Count(pathSize);
  archive::Expect(search.target_>0 && search.target_<pathSize);
  in(search.expanded_,search.current_,search.action_,search.grade_);
  archive::Expect(search.expanded_<=arrivalExpansions && search.action_<=actionsPerPose);
  if (in.Scalar<bool>()) search.flatFloor_=in.Scalar<double>();
  archive::Expect(!search.grade_ || !search.flatFloor_);
  const auto count=in.Count(1+6*search.expanded_);
  archive::Expect(count && search.current_<count);
  for (unsigned i=0;i<count;++i) {
    auto& n=search.nodes_.emplace_back();
    in(n.pose.position,n.pose.rotation,n.surface,n.cost,n.rank,n.curvature,n.distance,n.parent,n.forward,n.closed,n.tentative);
    archive::Expect(n.rank>=n.cost && n.cost>=0 && n.distance>=0 && n.distance<=4 &&
        (!n.tentative || (search.grade_ && i && i!=search.current_)) &&
        (i ? n.parent<i && !search.nodes_[n.parent].tentative && n.distance>0 : !n.parent && !n.distance && !n.cost));
  }
  return search;
}

}
