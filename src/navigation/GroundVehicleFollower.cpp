#include "GroundVehicleFollower.h"
#include "GroundCharacterFollower.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double lateralAcceleration=3;
constexpr double roadBrakingDeceleration=3;
constexpr double crestAcceleration=1.5;
// Leave time for the native transmission and tyres to reach the target speed.
constexpr double approachDeceleration=1.5;
// Compare the time to drive the leg with the time to turn and drive forward.
bool ShorterInReverse(const ChassisProfile& chassis,double cruise,double distance,double angle) {
  const double reverse=std::min(cruise,chassis.reverseSpeed);
  const double backError=3.141592653589793-std::abs(angle);
  return reverse>0 && backError<.45 &&
      distance/reverse+backError/chassis.pivotTurnRate < distance/cruise+std::abs(angle)/chassis.pivotTurnRate;
}
bool TurnFits(const PhysicsWorld& world,BodyHandle vehicle,const Pose& from,double angle) {
  const auto q=from.rotation;
  const double c=std::cos(angle/2),s=std::sin(angle/2);
  const Quaternion turned{c*q.x+s*q.z,c*q.y+s*q.w,c*q.z-s*q.x,c*q.w-s*q.y};
  return world.ClearHullMotion(vehicle,from,{from.position,turned});
}
bool AdvanceRoadSurface(const PhysicsWorld& world,std::optional<double> water,bool amphibious,
    double x,double z,double band,double& floor,double minimumUp=0,double* surfaceUp=nullptr) {
  const double low=floor-band,high=floor+band;
  const bool hit=world.SampleDriveSurface(x,z,low,high,floor,nullptr,0,false,minimumUp,surfaceUp);
  if (amphibious && water && *water>=low && *water<=high && (!hit || floor<*water)) {
    // A shore within reach can transfer the chassis to its swim drive.
    double land=0;
    if (SampleTerrainHeight(world.Definition()->terrain,x,z,land) && land<*water) {
      floor=*water;
      if (surfaceUp) *surfaceUp=1;
      return true;
    }
  }
  return hit && (amphibious || !water || !PhysicsWorld::FloorIsSubmerged(floor,*water));
}
struct TyreLane {
  const ChassisAxle& axle;
  Point3 axis;
  // Horizontal displacement from the current contact witness to the wheel centre.
  double dx,dz;
};
// A tyre may bear on the bevel beside a deck while its opposite tyre is
// on the deck. The chassis rests across both lanes. Measure pitch along
// the requested travel and bank across the axle at the predicted position.
bool AdvanceAxleSurface(const PhysicsWorld& world,std::optional<double> water,bool amphibious,
    double x,double z,double band,double& floor,double minimumUp,Point3 direction,std::optional<Point3> across,
    const TyreLane* tyre=nullptr) {
  const double from=floor;
  if (AdvanceRoadSurface(world,water,amphibious,x,z,band,floor,minimumUp)) return true;
  const double horizontal=std::hypot(direction.x,direction.z);
  if ((!across && !tyre) || horizontal<.1 || minimumUp<=0) return false;
  // A ray through the previous contact may already be on the steep side
  // of a seam while the rolling tread still has a load-bearing contact.
  if (tyre && world.SampleTyreSupport(tyre->axle,tyre->axis,{x+tyre->dx,from,z+tyre->dz},band,minimumUp,floor) &&
      (!water || !PhysicsWorld::FloorIsSubmerged(floor,*water))) return true;
  Point3 normal{};
  if (!world.SampleDriveSurface(x,z,from-band,from+band,floor,nullptr,0,false,0,nullptr,&normal)) return false;
  if (!across || normal.y<=0 || (water && PhysicsWorld::FloorIsSubmerged(floor,*water))) return false;
  const double dx=direction.x/horizontal,dz=direction.z/horizontal;
  const double width=std::abs(across->x*dz-across->z*dx);
  if (width<.01) return false;
  double otherY=floor+across->y;
  if (!AdvanceRoadSurface(world,water,false,x+across->x,z+across->z,band,otherY,minimumUp)) return false;
  const double pitch=-(normal.x*dx+normal.z*dz)/normal.y;
  const double stagger=across->x*dx+across->z*dz;
  const double bank=(otherY-floor-pitch*stagger)/width;
  return minimumUp*minimumUp*(1+pitch*pitch+bank*bank)<=1;
}
// A turn or a shove can leave one tyre on the steep side of a road seam.
// Allow it to drive out only if the lane regains legal grade within the
// wheelbase, with continuous support and no face steeper than the starting one.
double RegainRoad(const PhysicsWorld& world,std::optional<double> water,const ChassisProfile& chassis,
    const WheelState& wheel,Point3 direction,double minimumUp,double& exitHeight) {
  const auto p=wheel.contactPoint;
  const double travel=chassis.suspensionMaximum;
  double floor=0,initialUp=0;
  if (minimumUp<=0 || !world.SampleDriveSurface(p.x,p.z,p.y-travel,p.y+travel,floor,nullptr,wheel.surface,
      false,0,&initialUp) || initialUp>=minimumUp) return 0;
  const double limit=chassis.SteeringWheelbase(),grade=std::tan(chassis.slopeRadians);
  for (double d=0;d<limit;) {
    const double next=std::min(d+.25,limit);
    double up=0;
    if (!AdvanceRoadSurface(world,water,false,p.x+next*direction.x,p.z+next*direction.z,
        travel+(next-d)*grade,floor,std::max(0.,initialUp-1.e-5),&up)) return 0;
    if (up>=minimumUp) { exitHeight=floor; return next; }
    d=next;
  }
  return 0;
}
// Each loaded road wheel has a continuous length of road ahead of it.
// As these lengths expire the support polygon can only shrink. Only test the
// distances where it changes, using the same load arms as physical arrival.
double TrackSupportDistance(const std::vector<WheelState>& wheels,const std::vector<double>& travel,
    double common,double distance) {
  std::vector<Point3> feet,polygon;
  while (distance>common) {
    double next=common;
    feet.clear();
    for (std::size_t i=0;i<wheels.size();++i) if (wheels[i].bearing) {
      if (travel[i]>=distance) feet.push_back(wheels[i].forceArm);
      else next=std::max(next,travel[i]);
    }
    if (SupportsProjectedCenter(feet,polygon)) return distance;
    distance=next;
  }
  return distance;
}
double CurvatureOnArc(const SteeringArc& arc,const Pose& pose,const ChassisProfile& chassis,bool reverse) {
  const auto axle=RotateVector(pose.rotation,{0,0,chassis.axles[chassis.trailingSupportAxles].attachment.z});
  const auto forward=RotateVector(pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  const double dx=pose.position.x+axle.x-arc.axleEnd.x,dz=pose.position.z+axle.z-arc.axleEnd.z;
  const double s=std::sin(arc.heading),c=std::cos(arc.heading);
  const double along=s*dx+c*dz,side=c*dx-s*dz,k=arc.curvature;
  // Project the fixed axle onto the fitted circle, then steer to a point a
  // short distance ahead in the selected gear. The reference stays defined
  // even as the marker passes an axle on a reversing vehicle.
  const double projected=std::abs(k)<1.e-6 ? along : std::atan2(k*along,1-k*side)/k;
  const double wheelbase=chassis.SteeringWheelbase();
  const double lookahead=std::clamp(.65*wheelbase,1.,3.);
  const double travel=projected+(reverse ? -lookahead : lookahead);
  const double half=.5*travel*k,chord=half==0 ? travel : travel*std::sin(half)/half;
  const double x=chord*std::sin(arc.heading+half)-dx,z=chord*std::cos(arc.heading+half)-dz;
  return 2*(std::cos(yaw)*x-std::sin(yaw)*z)/(std::max)(.01,x*x+z*z);
}
double SteeringForCurvature(const ChassisProfile& chassis,double curvature) {
  return std::clamp(std::atan(chassis.SteeringWheelbase()*curvature)/chassis.steeringRadians,-1.,1.);
}
double RoadSpeed(const PhysicsWorld& world,const ChassisProfile& chassis,const BodyState& state,double target,bool terrainOnly) {
  const auto definition=world.Definition();
  const auto& terrain=definition->terrain;
  const bool backing=target<0;
  const auto axis=RotateVector(state.pose.rotation,{0,0,backing ? -1. : 1.});
  const double horizontal=std::hypot(axis.x,axis.z);
  if (horizontal<.1 || (terrainOnly && terrain.samples.empty())) return target;
  const auto& axle=backing ? chassis.axles.front() : chassis.axles.back();
  const double lead=backing ? -axle.attachment.z : axle.attachment.z;
  const double step=std::clamp(terrainOnly ? .25*terrain.cellSize : .5*chassis.SteeringWheelbase(),.5,2.);
  const double speed=std::max(std::abs(target),std::hypot(state.linearVelocity.x,state.linearVelocity.z));
  const double horizon=std::min(100.,speed*speed/(2*approachDeceleration)+step);
  const auto sole=RotateVector(state.pose.rotation,{0,axle.attachment.y-chassis.suspensionMaximum+
      chassis.restCompression-axle.radius,axle.attachment.z});
  double floor=state.pose.position.y+sole.y;
  const double band=step*std::tan(chassis.slopeRadians)+chassis.suspensionMaximum;
  const auto height=[&](double d,double& y) {
    const double x=state.pose.position.x+axis.x*(d+lead)/horizontal,z=state.pose.position.z+axis.z*(d+lead)/horizontal;
    if (terrainOnly) return SampleTerrainHeight(terrain,x,z,y);
    // Follow the upper road from the leading axle through the ramp and deck.
    // Sampling the terrain beneath a bridge hides the crest from the driver.
    if (!world.SampleDriveSurface(x,z,floor-band,floor+band,floor)) return false;
    y=floor;
    return true;
  };
  double previous=0,current=0;
  if (!height(-step,previous) || !height(0,current)) return target;
  double limit=std::abs(target);
  for (double d=0;d<horizon;d+=step) {
    double next=0;
    if (!height(d+step,next)) break;
    const double bend=(2*current-previous-next)/(step*step);
    // At constant horizontal speed, v² times the second height derivative
    // gives vertical acceleration. Allow room to brake before the crest.
    if (bend>0)
      limit=std::min(limit,std::sqrt(crestAcceleration/bend+2*approachDeceleration*std::max(0.,d-step)));
    previous=current; current=next;
  }
  return std::copysign(limit,target);
}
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
  const double wheelbase=chassis.SteeringWheelbase();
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
Point3 VehiclePathPoint::CenterAt(Quaternion orientation) const {
  if (!marker) return center;
  const auto offset=RotateVector(orientation,marker->localOffsetToCenter);
  return {marker->position.x+offset.x,center.y,marker->position.z+offset.z};
}
std::optional<double> VehiclePathPoint::ArrivalHeight(const LegacyTerrain& terrain,Point3 target) const {
  // A model-origin marker can put the mass centre on the other side of a slope in reverse.
  if (!terrainOnly || !marker || (target.x==center.x && target.z==center.z)) return center.y;
  double plannedFloor=0,arrivalFloor=0;
  if (!SampleTerrainHeight(terrain,center.x,center.z,plannedFloor) ||
      !SampleTerrainHeight(terrain,target.x,target.z,arrivalFloor)) return {};
  return center.y+arrivalFloor-plannedFloor;
}
bool VehiclePathPoint::FitsArrivalHeight(const LegacyTerrain& terrain,Point3 parked,double targetHeight,Point3 stanceUp) const {
  if (std::abs(parked.y-targetHeight)<=verticalTolerance) return true;
  if (!terrainOnly || !marker) return false;
  // The authored height window remains valid across the disc. On a slope
  // the same ride height above the ground at the parked position also fits.
  double floor=0;
  if (!SampleTerrainHeight(terrain,center.x,center.z,floor)) return false;
  const double ride=center.y-floor;
  // A leaning walker's neutral sole is below the body along its own up axis.
  // Compare that sole to the terrain beneath it, including its horizontal offset.
  return SampleTerrainHeight(terrain,parked.x-ride*stanceUp.x,parked.z-ride*stanceUp.z,floor) &&
      std::abs(parked.y-ride*stanceUp.y-floor)<=verticalTolerance;
}
std::optional<VehiclePathPoint> FindVehicleRetreat(const PhysicsWorld& world,BodyHandle handle,const BodyDefinition& body,
    const BodyState& state,VehicleObstruction blocker,bool terrainOnly) {
  const auto bounds=GroundVehicleBounds(body);
  if (!bounds || (!blocker.unit && !blocker.surface)) return {};
  const bool drum=body.motion==MotionKind::Drum;
  if (!blocker.behind && (drum ? body.drum.reverseSpeed : body.chassis.reverseSpeed)<=0) return {};
  const double slope=drum ? body.drum.slopeRadians : body.chassis.slopeRadians;
  double room=std::max(-bounds->minimum.z,bounds->maximum.z);
  if (body.motion==MotionKind::Wheeled)
    room=std::max(room,body.chassis.SteeringWheelbase()/std::tan(body.chassis.steeringRadians));
  room=std::min(room,12.);
  const double sign=blocker.behind ? -1. : 1.;
  UnitId ahead=0; SurfaceId surface=0; double gap=0,back=0;
  if (!world.ChassisHullClearance(handle,sign*room,slope,gap,&ahead,&surface) ||
      ahead!=blocker.unit || surface!=blocker.surface || !world.ChassisHullClearance(handle,-sign*room,slope,back)) return {};
  const auto p=state.pose.position;
  const auto q=state.pose.rotation;
  const double yaw=std::atan2(2*(q.x*q.z+q.w*q.y),1-2*(q.x*q.x+q.y*q.y));
  const double fx=std::sin(yaw),fz=std::cos(yaw);
  double floor=p.y+bounds->minimum.y;
  SpawnRequest request;
  request.body=body; request.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  request.maximumSlopeRadians=slope;
  request.terrainOnly=terrainOnly;
  std::optional<VehiclePathPoint> result;
  // Check the footprint along the reverse lane as well as sweeping the hull.
  // A clear rear bumper alone gives no evidence of support beyond a drop.
  constexpr double step=.5;
  for (double d=step;d<=back-.35;d+=step) {
    const double x=p.x-sign*d*fx,z=p.z-sign*d*fz;
    const double band=step*std::tan(slope)+.12;
    const double low=floor-band,high=floor+band+(d==step && !drum ? body.chassis.suspensionMaximum : 0.);
    SurfaceId surfaceBelow=0;
    if (!world.SampleDriveSurface(x,z,low,high,floor,&surfaceBelow,0,terrainOnly)) break;
    request.requiredSurface=terrainOnly ? 0 : surfaceBelow;
    request.pose.position={x,p.y,z};
    request.supportMinimumY=floor-room*std::tan(slope)-.1;
    request.supportMaximumY=floor+room*std::tan(slope)+.1;
    const auto placement=world.CheckPlacement(request);
    if (placement.status!=SpawnStatus::Created) break;
    const bool terrain=world.IsTerrainSurface(placement.surface);
    if (d>=1) result=VehiclePathPoint{placement.pose.position,.35,.6,terrain ? 0 : placement.surface,terrain,
        blocker.behind ? VehiclePathUse::PullForward : VehiclePathUse::Retreat};
  }
  return result;
}
std::optional<VehiclePathPoint> FindStraightPassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,bool terrainOnly) {
  BodyDefinition body;
  BodyState state;
  GroundObstacle own;
  if (course.size()<2 || !world.ReadDefinition(handle,body) || !IsChassis(body.motion) || !world.Read(handle,state) ||
      !world.ReadObstacle(handle,own) || (!forward && !body.chassis.reverseSpeed)) return {};
  const auto axis=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(axis.x,axis.z);
  const double step=.5,travel=forward ? step : -step;
  const double dx=travel*std::sin(yaw),dz=travel*std::cos(yaw);
  const double rise=step*std::tan(body.chassis.slopeRadians)+body.chassis.suspensionMaximum;
  // Stay within the distance inspected ahead of the priority vehicle.
  const auto horizon=4*std::hypot(traffic.base[2].x-traffic.base[0].x,traffic.base[2].z-traffic.base[0].z);
  SpawnRequest probe;
  probe.body=body;
  probe.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  auto last=state.pose;
  for (double d=step;d<=horizon;d+=step) {
    probe.pose.position={last.position.x+dx,last.position.y,last.position.z+dz};
    probe.supportMaximumY=last.position.y;
    if (!world.SelectGroundLayer(probe,terrainOnly)) break;
    const auto fit=world.CheckPlacement(probe);
    if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-last.position.y)>rise ||
        !world.ClearHullMotion(handle,last,fit.pose)) break;
    // The follower brakes inside its arrival disc. Keep its near edge clear.
    if (ClearPassingCourse(own,state.pose.position,last.position,traffic,course) &&
        ClearPassingCourse(own,state.pose.position,fit.pose.position,traffic,course)) {
      const bool terrain=world.IsTerrainSurface(fit.surface);
      return VehiclePathPoint{fit.pose.position,.25,.6,terrain ? 0 : fit.surface,terrain,
          forward ? VehiclePathUse::PullForward : VehiclePathUse::Retreat};
    }
    last=fit.pose;
  }
  return {};
}
bool GroundVehicleFollower::Submit(double speed,double steering,double lateralSpeed) {
  if (motor_) return motor_->Drive(vehicle_,speed,steering,lateralSpeed);
  *demand_={speed,steering,lateralSpeed};
  return true;
}
GroundVehicleFollower::GroundVehicleFollower(PhysicsWorld& world,BodyHandle vehicle,
    std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal)
    :GroundVehicleFollower(world,vehicle,std::move(points),cruiseSpeed,traversal,{},&world,nullptr) { Start(); }
GroundVehicleFollower::GroundVehicleFollower(const PhysicsWorld& world,BodyHandle vehicle,
    std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal,VehicleDriveDemand& demand)
    :GroundVehicleFollower(world,vehicle,std::move(points),cruiseSpeed,traversal,{},nullptr,&demand) { demand={}; Start(); }
void GroundVehicleFollower::Start() {
  BodyState state;
  BodyDefinition profile;
  if (!world_.ReadDefinition(vehicle_,profile) || !world_.Read(vehicle_,state)) return;
  start_=state.pose.position;
  if (!Configure(profile)) { Submit(0,0); return; }
  cursor_.next=traversal_.firstTarget;
  cursor_.progressTick=world_.TickNumber();
  cursor_.bestDistance=std::numeric_limits<double>::infinity();
  cursor_.status=VehicleFollowStatus::Driving;
}
GroundVehicleFollower::GroundVehicleFollower(const PhysicsWorld& world,BodyHandle vehicle,
    std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal,Point3 start,
    PhysicsWorld* motor,VehicleDriveDemand* demand)
    :world_(world),motor_(motor),demand_(demand),vehicle_(vehicle),path_(std::make_shared<const std::vector<VehiclePathPoint>>(std::move(points))),
     traversal_(traversal),start_(start),cruise_(cruiseSpeed) {}
bool GroundVehicleFollower::Configure(const BodyDefinition& profile) {
  motion_=profile.motion;
  amphibious_=profile.swim.enabled;
  if (motion_!=MotionKind::Wheeled && motion_!=MotionKind::Tracked && motion_!=MotionKind::Drum) return false;
  waterline_=IsChassis(motion_) && profile.chassis.canDriveSubmerged ? std::nullopt : world_.Definition()->scene.waterHeight;
  const auto& traversal=traversal_;
  if (traversal.firstTarget>=path_->size() ||
      (traversal.repeatFrom && *traversal.repeatFrom>=path_->size()-1) || !std::isfinite(cruise_) || cruise_<=0 ||
      std::any_of(path_->begin(),path_->end(),[&](const VehiclePathPoint& point) {
        const auto finite=[](Point3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
        return !std::isfinite(point.radius) || point.radius<=0 || !std::isfinite(point.verticalTolerance) ||
            point.verticalTolerance<0 || !finite(point.center) ||
            ((point.use==VehiclePathUse::ForwardArc || point.use==VehiclePathUse::ReverseArc)!=bool(point.arc)) ||
            (point.arc && (profile.motion!=MotionKind::Wheeled || !point.marker || !finite(point.arc->axleEnd) ||
                !std::isfinite(point.arc->heading) || !std::isfinite(point.arc->curvature))) ||
            (point.step && (!profile.chassis.articulatedPads || !std::isfinite(point.step->heading) || !finite(point.step->center))) ||
            (point.marker && (!finite(point.marker->position) || !finite(point.marker->localOffsetToCenter)));
      })) return false;
  chassis_=profile.chassis;
  if (const auto bounds=GroundVehicleBounds(profile)) {
    halfWidth_=std::max(-bounds->minimum.x,bounds->maximum.x);
    turnClearance_=std::hypot(halfWidth_,std::max(-bounds->minimum.z,bounds->maximum.z));
  }
  slopeRadians_=motion_==MotionKind::Drum ? profile.drum.slopeRadians : chassis_.slopeRadians;
  brakeAcceleration_=chassis_.brakeAcceleration;
  if (chassis_.uprightOnFeet) brakeAcceleration_=std::min(brakeAcceleration_,chassis_.PadDriveAcceleration());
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
  return true;
}
GroundVehicleFollower::~GroundVehicleFollower() {
  if (cursor_.status==VehicleFollowStatus::Driving) Submit(0,0);
}
VehicleFollowStatus GroundVehicleFollower::Stop(VehicleFollowStatus status) {
  Submit(0,0);
  return cursor_.status=status;
}
bool GroundVehicleFollower::CheckDepartureRoad(const BodyState& state,const VehiclePathPoint& point) {
  // Request a detour while still on the road. The far edge of a riverbank
  // can be outside every drivable polygon even if the car brakes there.
  if (!world_.ReadWheels(vehicle_,wheels_)) return false;
  const auto loaded=std::find_if(wheels_.begin(),wheels_.end(),[](const auto& w){return w.bearing && w.surface;});
  if (loaded==wheels_.end()) return true; // Try again when the suspension has taken the load.
  cursor_.checkDeparture=false;
  const auto p=state.pose.position;
  const auto goal=point.CenterAt(state.pose.rotation);
  const auto contact=loaded->contactPoint;
  const double dx=goal.x-p.x,dz=goal.z-p.z,distance=std::hypot(dx,dz);
  if (motion_==MotionKind::Tracked && distance>point.radius) {
    const auto forward=RotateVector(state.pose.rotation,{0,0,1});
    const double side=dx*forward.z-dz*forward.x,ahead=dx*forward.x+dz*forward.z;
    const double angle=std::atan2(side,ahead);
    const bool backing=!point.marker && !chassis_.articulatedPads && ShorterInReverse(chassis_,cruise_,distance,angle);
    // A short path can fit the body in reverse even when the nose sweeps
    // through a wall on a forward turn. Keep that gear through this corner.
    if (!point.marker && chassis_.reverseSpeed>0 && !backing && std::abs(angle)>.45 &&
        !TurnFits(world_,vehicle_,state.pose,angle) &&
        TurnFits(world_,vehicle_,state.pose,std::atan2(-side,-ahead))) {
      cursor_.reverseForClearance=true;
      return true;
    }
    // A bend can have a clear centreline while the current track lanes
    // run off the shoulder. Align on the supported patch before driving.
    const double error=backing ? 3.141592653589793-std::abs(angle) : std::abs(angle);
    // Braking can lock both belts. Check the straight stopping distance at
    // the speed requested for the leg, leaving room to swing the hull there.
    const double cruise=backing ? std::min(cruise_,chassis_.reverseSpeed) : cruise_;
    const double approach=std::sqrt(2*std::min(approachDeceleration,brakeAcceleration_)*(distance-.5*point.radius));
    const double speed=std::min(approach,cruise)*std::max(0.,std::cos(error));
    const double braking=speed*speed/(2*std::min(roadBrakingDeceleration,brakeAcceleration_));
    const double reach=std::min(distance-point.radius,std::max(2*turnClearance_,std::min(braking+turnClearance_,100.)));
    if (error>std::atan2(point.radius,distance) &&
        SupportedStepDistance(state,{0,0,backing ? -1. : 1.},reach)<reach && world_.CanPivotInTraffic(vehicle_)) {
      cursor_.shunting=true;
      cursor_.bestShuntError=0;
      cursor_.reverseForClearance=backing;
    }
  }
  if (!point.marker || point.use!=VehiclePathUse::Destination) return true;
  const double grade=std::tan(slopeRadians_),up=std::cos(slopeRadians_);
  double floor=contact.y;
  const double reach=std::hypot(contact.x-p.x,contact.z-p.z)*grade+chassis_.suspensionMaximum;
  if (!world_.SampleDriveSurface(p.x,p.z,floor-reach,floor+reach,floor)) return true;
  for (double d=0;d<distance-point.radius;) {
    const double next=std::min(d+1.,distance-point.radius);
    if (!AdvanceRoadSurface(world_,waterline_,false,p.x+dx*next/distance,p.z+dz*next/distance,
        chassis_.suspensionMaximum+(next-d)*grade,floor,up)) return false;
    d=next;
  }
  if (motion_==MotionKind::Wheeled && distance>2*chassis_.SteeringWheelbase() && point.marker) {
    // The centreline can end on dry road while the front wheels point
    // over an edge. Request an entry lane before driving to the last metre.
    const double yaw=std::atan2(point.marker->position.x-p.x,point.marker->position.z-p.z);
    const Quaternion facing{0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
    const auto center=point.CenterAt(facing);
    const auto direction=RotateVector(facing,{0,0,1});
    for (const auto& axle:chassis_.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const auto arm=RotateVector(facing,{axle.WheelX(i!=0),0,axle.attachment.z});
      const double x=center.x+arm.x,z=center.z+arm.z;
      const double band=chassis_.suspensionMaximum+(point.radius+std::hypot(x-goal.x,z-goal.z))*grade;
      double y=floor;
      std::optional<Point3> across;
      if (!axle.single) across=RotateVector(facing,{-2*axle.WheelX(i!=0),0,0});
      const TyreLane tyre{axle,RotateVector(facing,{1,0,0}),0,0};
      if (!AdvanceAxleSurface(world_,waterline_,false,x,z,band,y,up,direction,across,&tyre)) return false;
    }
  }
  return true;
}
double GroundVehicleFollower::SupportedStepDistance(const BodyState& state,Point3 tangent,double distance) {
  bool swimming=false;
  if (amphibious_ && world_.ReadSwimming(vehicle_,swimming) && swimming) return distance;
  if (!world_.ReadWheels(vehicle_,wheels_)) return 0;
  const auto direction=RotateVector(state.pose.rotation,tangent);
  // Check the road beneath loaded tyres, tracks or feet along the braking
  // distance. Each lane can cross between terrain and a separate bridge.
  const double grade=std::tan(slopeRadians_);
  const double minimumUp=chassis_.articulatedPads ? 0. : std::cos(slopeRadians_);
  std::array<bool,2> supported{};
  const bool tracks=motion_==MotionKind::Tracked && !chassis_.articulatedPads && chassis_.axles.size()>2;
  if (tracks) rollerTravel_.resize(wheels_.size());
  double common=distance;
  std::size_t axle=0,firstWheel=0;
  for (std::size_t i=0;i<wheels_.size();++i) {
    if (i==firstWheel+chassis_.axles[axle].WheelCount()) { firstWheel=i; ++axle; }
    const auto& foot=wheels_[i];
    if (!foot.bearing) continue;
    if (!foot.surface) return 0;
    const auto [x,contactY,z]=foot.contactPoint;
    const auto& geometry=chassis_.axles[axle];
    std::optional<TyreLane> tyre;
    if (motion_==MotionKind::Wheeled) {
      const auto arm=RotateVector(state.pose.rotation,{geometry.WheelX(i==firstWheel),
          geometry.attachment.y-foot.suspensionLength,geometry.attachment.z});
      const auto axis=RotateVector(state.pose.rotation,{std::cos(foot.steering),0,-std::sin(foot.steering)});
      tyre.emplace(TyreLane{geometry,axis,state.pose.position.x+arm.x-x,state.pose.position.z+arm.z-z});
    }
    std::optional<Point3> across;
    if (!chassis_.axles[axle].single) {
      const auto& other=wheels_[firstWheel+(i==firstWheel ? 1 : 0)];
      if (other.bearing && other.surface)
        across=Point3{other.contactPoint.x-x,other.contactPoint.y-contactY,other.contactPoint.z-z};
    }
    double floor=contactY;
    if (tracks) rollerTravel_[i]=distance;
    for (double d=0;d<distance;) {
      const double next=std::min(d+1.,distance);
      // A road may be built from separate slabs. Follow the loaded foot's
      // height band across their joints and onto adjoining terrain.
      // Supported() checks the requested layer at the destination.
      const auto sample=[&](double at,double previous,double& y) {
        return AdvanceAxleSurface(world_,waterline_,amphibious_,x+at*direction.x,z+at*direction.z,
            chassis_.suspensionMaximum+(at-previous)*grade,y,minimumUp,direction,across,tyre ? &*tyre : nullptr);
      };
      double y=floor;
      if (!sample(next,d,y)) {
        if (d==0) {
          const double recovered=RegainRoad(world_,waterline_,chassis_,foot,direction,minimumUp,y);
          if (recovered>0) { d=recovered; floor=y; continue; }
        }
        // Keep the supported fraction of the last metre. Losing the entire
        // sample interval can stop a slow vehicle outside its arrival radius.
        double high=next;
        while (high-d>.05) {
          const double mid=(d+high)*.5;
          y=floor;
          if (sample(mid,d,y)) { d=mid; floor=y; }
          else high=mid;
        }
        common=std::min(common,d);
        if (tracks) rollerTravel_[i]=d;
        // A missing deck under one roller costs that contact. A surface
        // actually present but too steep still limits the entire chassis.
        const double band=chassis_.suspensionMaximum+(high-d)*grade;
        if (!tracks || world_.SampleDriveSurface(x+high*direction.x,z+high*direction.z,floor-band,floor+band,y))
          distance=d;
        break;
      }
      floor=y;
      d=next;
    }
    supported[i%2]=true;
  }
  if (!supported[0] || !supported[1]) return 0;
  return tracks && common<distance ? TrackSupportDistance(wheels_,rollerTravel_,common,distance) : distance;
}
VehicleFollowStatus GroundVehicleFollower::Drive(const BodyState& state,double target,double steering,double speed,double sideTarget) {
  // Probe at least a reaction interval plus braking distance at the current
  // speed. Keep a small hull-to-wall gap even when starting from rest.
  const double deceleration=std::min(roadBrakingDeceleration,brakeAcceleration_);
  const auto& point=(*path_)[cursor_.next];
  const bool plannedStep=point.step && !cursor_.repeating;
  double reserve=(plannedStep ? .05 : .35)+PhysicsWorld::TickSeconds*speed;
  const double horizon=std::min(100.,reserve+.5+speed*speed/(2*deceleration));
  double clearance=0;
  double requested=std::hypot(target,sideTarget);
  const auto sweep=sideTarget==0 ? Point3{0,0,std::copysign(horizon,target)} :
      Point3{horizon*sideTarget/requested,0,horizon*target/requested};
  VehicleObstruction obstacle;
  Point3 normal{};
  if (!world_.ChassisHullClearance(vehicle_,sweep,slopeRadians_,clearance,&obstacle.unit,&obstacle.surface,
      chassis_.articulatedPads ? &normal : nullptr))
    return Stop(VehicleFollowStatus::Invalid);
  // A walking chassis can keep its heading and step along a wall. Use only
  // the component of the requested velocity tangent to the contacted face.
  const double horizontalNormal=normal.x*normal.x+normal.z*normal.z;
  const auto use=point.use;
  bool supportChecked=false;
  if (!plannedStep && requested>0 && (obstacle.unit || obstacle.surface) && horizontalNormal>.01 && clearance<horizon &&
      use!=VehiclePathUse::Retreat && use!=VehiclePathUse::PullForward &&
      !world_.IsTerrainSurface(obstacle.surface)) {
    const double inward=(sideTarget*normal.x+target*normal.z)/horizontalNormal;
    const double side=sideTarget-inward*normal.x,forward=target-inward*normal.z;
    const double along=std::hypot(side,forward);
    if (inward<0 && along>.1*requested) {
      const Point3 tangent{side/along,0,forward/along};
      VehicleObstruction next;
      double room=0;
      if (world_.ChassisHullClearance(vehicle_,{horizon*tangent.x,0,horizon*tangent.z},slopeRadians_,
          room,&next.unit,&next.surface) && room>clearance+.05) {
        const double supported=SupportedStepDistance(state,tangent,room);
        if (supported>clearance+.05) {
          sideTarget=side; target=forward; requested=along; steering=0;
          obstacle=supported==room ? next : VehicleObstruction{};
          clearance=supported;
          supportChecked=true;
        }
      }
    }
  }
  obstacle.behind=target<0;
  if (requested && !supportChecked && IsChassis(motion_)) {
    const double supported=SupportedStepDistance(state,{sideTarget/requested,0,target/requested},clearance);
    if (supported<clearance) { clearance=supported; obstacle={}; }
  }
  cursor_.obstacle=requested && clearance<horizon ? obstacle : VehicleObstruction{};
  if (IsChassis(motion_) && requested>0 && (point.marker || point.use==VehiclePathUse::Destination) &&
      !obstacle.unit && clearance<horizon && !cursor_.shunting) {
    const auto goal=point.CenterAt(state.pose.rotation);
    const auto p=state.pose.position;
    const double closeGap=.05+PhysicsWorld::TickSeconds*speed;
    const double dx=goal.x-p.x,dz=goal.z-p.z;
    const double remaining=std::hypot(dx,dz)-point.radius;
    if (remaining>=0 && remaining<chassis_.SteeringWheelbase() && remaining+closeGap<clearance) {
      if (point.marker) {
        // The model origin can swing into its marker while the chassis turns.
        reserve=closeGap;
      } else {
        // A body-centre order needs a swept translation into its arrival disc.
        const auto axis=RotateVector(state.pose.rotation,{sideTarget/requested,0,target/requested});
        const double horizontal=axis.x*axis.x+axis.z*axis.z;
        if (horizontal>0) {
          const double travel=std::clamp((dx*axis.x+dz*axis.z)/horizontal,0.,clearance-closeGap);
          if (std::hypot(dx-travel*axis.x,dz-travel*axis.z)<=point.radius) reserve=closeGap;
        }
      }
    }
  }
  if (chassis_.articulatedPads && point.marker && !plannedStep && speed<.15 && clearance<=reserve &&
      cursor_.obstacle.surface && !world_.IsTerrainSurface(cursor_.obstacle.surface))
    return Stop(VehicleFollowStatus::Stalled);
  if (clearance<horizon) {
    const double permitted=std::sqrt(2*deceleration*std::max(0.,clearance-reserve));
    if (sideTarget==0) target=std::copysign(std::min(std::abs(target),permitted),target);
    else if (requested>permitted) {
      const double scale=permitted/requested;
      target*=scale; sideTarget*=scale;
    }
  }
  return Submit(target,steering,sideTarget) ? cursor_.status : Stop(VehicleFollowStatus::Invalid);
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
namespace {
// A long chassis can span a hollow. For a terrain-relative model origin,
// use the same axle equilibrium as spawn at the actual heading and XZ.
// Explicit heights, steering points and stacked roads keep their own Y.
bool FitsTerrainStance(const PhysicsWorld& world,BodyHandle vehicle,const VehiclePathPoint& point,const Pose& pose) {
  if (!point.terrainOnly || point.requiredSurface || point.use!=VehiclePathUse::Destination || !point.marker) return false;
  double floor=0;
  if (!SampleTerrainHeight(world.Definition()->terrain,point.center.x,point.center.z,floor) ||
      std::abs(point.center.y-point.marker->localOffsetToCenter.y-floor)>PhysicsWorld::ContactSkin) return false;
  const auto forward=RotateVector(pose.rotation,{0,0,1});
  const double half=.5*std::atan2(forward.x,forward.z);
  SpawnRequest probe;
  probe.pose={pose.position,{0,std::sin(half),0,std::cos(half)}};
  if (!world.ReadDefinition(vehicle,probe.body)) return false;
  const auto& chassis=probe.body.chassis;
  const double neutral=chassis.suspensionMaximum-chassis.restCompression;
  for (const auto& axle:chassis.axles)
    if (std::abs(neutral+axle.radius-axle.attachment.y-point.marker->localOffsetToCenter.y)>PhysicsWorld::ContactSkin)
      return false;
  if (!world.SelectGroundLayer(probe,true)) return false;
  const auto fit=world.CheckPlacement(probe);
  return fit.status==SpawnStatus::Created && world.IsTerrainSurface(fit.surface) &&
      std::abs(fit.pose.position.y-pose.position.y)<=point.verticalTolerance;
}
}
bool GroundVehicleFollower::Supported(const VehiclePathPoint& point,const BodyState& state,double targetHeight) {
  const auto up=chassis_.uprightOnFeet ? RotateVector(state.pose.rotation,{0,1,0}) : Point3{0,1,0};
  const bool heightFits=point.FitsArrivalHeight(world_.Definition()->terrain,state.pose.position,targetHeight,up);
  if (!heightFits && (!IsChassis(motion_) || chassis_.articulatedPads || chassis_.stanceLeanRadians)) return false;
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
  std::vector<Point3> supports;
  std::array<bool,2> bearingSide{};
  double lowest=std::numeric_limits<double>::infinity(),highest=-lowest;
  bool onLayer=false,otherLayer=false;
  for (std::size_t i=0;i<wheels_.size();++i) {
    const auto& wheel=wheels_[i];
    if (!wheel.bearing) continue;
    if (!wheel.surface) return false;
    if (allowed(wheel.surface)) onLayer=true;
    else otherLayer=true;
    lowest=std::min(lowest,wheel.contactPoint.y);
    highest=std::max(highest,wheel.contactPoint.y);
    bearingSide[i%2]=true;
    supports.push_back(wheel.forceArm);
  }
  if (!onLayer) return false;
  if (otherLayer) {
    // At a road joint, axles can carry weight on different native bodies.
    // Confirm the course layer under the mass centre at the loaded deck.
    double height=0;
    SurfaceId center=0;
    const auto p=state.pose.position;
    if (!world_.SampleDriveSurface(p.x,p.z,lowest-.02,highest+.02,height,&center) || !allowed(center)) return false;
  }
  if (chassis_.uprightOnFeet) {
    const auto q=state.pose.rotation;
    FootStance stance;
    const double minimumUp=std::cos(slopeRadians_);
    for (const auto& foot:wheels_) if (foot.bearing && foot.contactNormal.y>=minimumUp) {
      const auto local=RotateVector({-q.x,-q.y,-q.z,q.w},foot.forceArm);
      stance.Include(local.x,local.z);
    }
    return stance.SpansBody() && 1-2*(q.x*q.x+q.z*q.z)>=minimumUp;
  }
  if (chassis_.stanceLeanRadians) {
    // The native balance constraint can brace a walker on two feet across
    // a crest. Static placement still requires a support polygon.
    const auto q=state.pose.rotation;
    const double upY=1-2*(q.x*q.x+q.z*q.z);
    return bearingSide[0] && bearingSide[1] && upY>0 &&
        upY>=std::cos(slopeRadians_+*chassis_.stanceLeanRadians);
  }
  return SupportsProjectedCenter(std::move(supports)) &&
      (heightFits || FitsTerrainStance(world_,vehicle_,point,state.pose));
}
bool GroundVehicleFollower::AtDestination() {
  BodyState state;
  if (cursor_.status!=VehicleFollowStatus::Arrived || !world_.Read(vehicle_,state)) return false;
  const auto& point=path_->back();
  const auto goal=point.CenterAt(state.pose.rotation),p=state.pose.position;
  const auto y=point.ArrivalHeight(world_.Definition()->terrain,goal);
  return y && std::hypot(p.x-goal.x,p.z-goal.z)<=point.radius &&
      Supported(point,state,*y);
}
bool GroundVehicleFollower::BeginPivotDeparture(const BodyState& state,Point3 goal) {
  if (motion_!=MotionKind::Tracked || chassis_.articulatedPads || !cursor_.chooseGear ||
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)>.3) return false;
  const auto p=state.pose.position;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double dx=goal.x-p.x,dz=goal.z-p.z;
  const double ahead=dx*forward.x+dz*forward.z,side=dx*forward.z-dz*forward.x;
  if (std::abs(std::atan2(side,ahead))<.45-.04) return false;

  const double reach=std::min(100.,2*turnClearance_);
  // If the turn envelope is clear but the belts made no yaw progress, move
  // at least half a wheelbase to put a new portion of the track on the road.
  const double first=world_.CanPivotInTraffic(vehicle_) ? std::max(.5,.5*chassis_.SteeringWheelbase()) : .5;
  double nearest=reach+1;
  const double preferred=ahead<0 ? -1. : 1.;
  for (const double sign:{preferred,-preferred}) {
    if (sign<0 && chassis_.reverseSpeed<=0) continue;
    double clear=0;
    if (!world_.ChassisHullClearance(vehicle_,sign*reach,slopeRadians_,clear)) continue;
    const double room=SupportedStepDistance(state,{0,0,sign},clear);
    for (double d=first;d+.35<=room && d<nearest;d+=.5) {
      if (!world_.CanDriveToPivot(vehicle_,sign*d) || !world_.CanDriveToPivot(vehicle_,sign*(d-.2))) continue;
      const auto offset=RotateVector(state.pose.rotation,{0,0,sign*d});
      cursor_.shuntPosition={p.x+offset.x,p.y+offset.y,p.z+offset.z};
      cursor_.reverse=sign<0;
      nearest=d;
      break;
    }
  }
  if (nearest>reach) return false;
  cursor_.shunting=true;
  cursor_.chooseGear=false;
  cursor_.bestShuntError=nearest;
  cursor_.bestPivotError=3.141592653589793;
  cursor_.progressTick=world_.TickNumber();
  return true;
}
double GroundVehicleFollower::PivotDepartureSpeed(const BodyState& state) {
  const auto p=state.pose.position,station=cursor_.shuntPosition;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double remaining=(cursor_.reverse ? -1 : 1)*
      ((station.x-p.x)*forward.x+(station.y-p.y)*forward.y+(station.z-p.z)*forward.z);
  if (remaining<=.1) { cursor_.bestShuntError=0; return 0; }
  if (remaining+.05<cursor_.bestShuntError) {
    cursor_.bestShuntError=remaining;
    cursor_.progressTick=world_.TickNumber();
  }
  const double limit=std::min({2.,cruise_,cursor_.reverse ? chassis_.reverseSpeed : chassis_.speed,
      std::sqrt(2*approachDeceleration*remaining)});
  return cursor_.reverse ? -limit : limit;
}
VehicleFollowStatus GroundVehicleFollower::Hold(double steering) {
  cursor_.progressTick=world_.TickNumber();
  if (cursor_.shunting) cursor_.shuntTick=cursor_.progressTick;
  return Submit(0,steering) ? cursor_.status : Stop(VehicleFollowStatus::Invalid);
}
std::optional<VehicleRetreatLane> GroundVehicleFollower::RetreatLane(double bodyRadius,BodyHandle priority) const {
  if (path_->size()!=2 || (*path_)[0].use!=VehiclePathUse::ReverseArc || path_->back().use!=VehiclePathUse::ReverseArc)
    return {};
  const auto& first=(*path_)[0];
  const auto& last=path_->back();
  if (!first.arc || !last.arc || first.arc->curvature!=0 || last.arc->curvature==0) return {};
  BodyState state;
  GroundObstacle footprint,traffic;
  if (!world_.Read(vehicle_,state) || !world_.ReadObstacle(vehicle_,footprint) || !world_.ReadObstacle(priority,traffic)) return {};
  // Enclose the turn between its two ends. The fixed axle follows a circle
  // and the body centre revolves about the same instantaneous turn centre.
  const double half=.5*std::remainder(last.arc->heading-first.arc->heading,2*3.141592653589793);
  const double axleZ=chassis_.axles[chassis_.trailingSupportAxles].attachment.z;
  const double bulge=std::hypot(1/last.arc->curvature,axleZ)*(1-std::cos(half));
  return VehicleRetreatLane{start_,first.center,last.center,bodyRadius+bulge,
      footprint.base.front().y-state.pose.position.y,footprint.top-state.pose.position.y,
      std::hypot(traffic.base[1].x-traffic.base[0].x,traffic.base[1].z-traffic.base[0].z)};
}
bool GroundVehicleFollower::Approaches(const VehicleRetreatLane& lane,Point3 destination,double speed) const {
  BodyState state;
  if (cursor_.status==VehicleFollowStatus::Invalid || !world_.Read(vehicle_,state)) return false;
  const auto p=state.pose.position;
  speed=(std::max)(speed,std::hypot(state.linearVelocity.x,state.linearVelocity.z));
  const double braking=speed*speed/(2*brakeAcceleration_);
  // Leave a full chassis diameter for the priority vehicle to exit the lane.
  const double margin=lane.radius+turnClearance_+(std::max)({2*turnClearance_,lane.exitLength,braking});
  const auto enters=[&](Point3 a,Point3 b) {
    const double dx=b.x-a.x,dz=b.z-a.z,lengthSquared=dx*dx+dz*dz;
    if (lengthSquared<.01) return false;
    const double t=std::clamp(((p.x-a.x)*dx+(p.z-a.z)*dz)/lengthSquared,0.,1.);
    const double x=a.x+t*dx-p.x,z=a.z+t*dz-p.z;
    if (x*x+z*z>=margin*margin || x*(destination.x-p.x)+z*(destination.z-p.z)<=0) return false;
    GroundObstacle footprint;
    if (!world_.ReadObstacle(vehicle_,footprint)) return false;
    const double y=a.y+t*(b.y-a.y);
    return y+lane.topOffset>=footprint.base.front().y && y+lane.bottomOffset<=footprint.top;
  };
  return enters(lane.start,lane.corner) || enters(lane.corner,lane.end);
}
bool GroundVehicleFollower::OnRetreatTurn() const {
  return path_->size()==2 && cursor_.next==1 && (*path_)[0].use==VehiclePathUse::ReverseArc &&
      path_->back().use==VehiclePathUse::ReverseArc;
}
VehicleFollowStatus GroundVehicleFollower::ParkOutside(const GroundObstacle& traffic,const std::vector<Point3>& course) {
  if (cursor_.status!=VehicleFollowStatus::Driving || !OnRetreatTurn()) return Update();
  BodyState state;
  GroundObstacle own;
  if (!world_.Read(vehicle_,state) || !world_.ReadObstacle(vehicle_,own)) return Stop(VehicleFollowStatus::Invalid);
  const auto& point=path_->back();
  const auto p=state.pose.position;
  if (ClearPassingCourse(own,p,p,traffic,course)) {
    const auto y=point.ArrivalHeight(world_.Definition()->terrain,point.CenterAt(state.pose.rotation));
    if (y && Supported(point,state,*y)) {
      if (std::hypot(state.linearVelocity.x,state.linearVelocity.z)>.05) return Hold();
      cursor_.previous=cursor_.next++;
      return Stop(VehicleFollowStatus::Arrived);
    }
  }
  return Update();
}
VehicleFollowStatus GroundVehicleFollower::Update(std::optional<WalkerAim> weaponAim) {
  if (weaponAim && (!chassis_.articulatedPads || !std::isfinite(weaponAim->steering) || std::abs(weaponAim->steering)>1))
    return Stop(VehicleFollowStatus::Invalid);
  if (weaponAim && weaponAim->holdPosition) return Hold(weaponAim->steering);
  if (cursor_.status!=VehicleFollowStatus::Driving) return cursor_.status;
  BodyState state;
  if (!world_.Read(vehicle_,state)) return Stop(VehicleFollowStatus::Invalid);
  const auto p=state.pose.position;
  const auto& point=(*path_)[cursor_.next];
  const bool plannedStep=point.step && !cursor_.repeating;
  const auto goal=point.CenterAt(state.pose.rotation);
  const double distance=std::hypot(goal.x-p.x,goal.z-p.z);
  const auto now=world_.TickNumber();
  if (cursor_.updated==now) return cursor_.status;
  cursor_.updated=now;
  if (distance+std::min(.05,cruise_)<cursor_.bestDistance) {
    cursor_.bestDistance=distance; cursor_.progressTick=now;
    cursor_.bestPivotError=3.141592653589793;
  }
  // A differential drive may have to turn completely around before it
  // gains any distance. Its authored angular speed bounds that manoeuvre.
  const double progressSeconds=turnRate_ ? std::max(4.,1.+3.141592653589793/turnRate_) : 4.;
  if ((now-cursor_.progressTick)*PhysicsWorld::TickSeconds>=progressSeconds &&
      (distance<=point.radius || point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward ||
       !BeginPivotDeparture(state,goal))) return Stop(VehicleFollowStatus::Stalled);
  const bool last=cursor_.next+1==path_->size();
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  bool passedTurn=false;
  if (!last && motion_!=MotionKind::Drum && point.use==VehiclePathUse::Transit && distance<=halfWidth_) {
    // A funnel corner guides the centerline. Once the body straddles the
    // corner and its center enters the outgoing segment, follow that segment.
    const auto next=(*path_)[cursor_.next+1].center;
    passedTurn=(p.x-goal.x)*(next.x-goal.x)+(p.z-goal.z)*(next.z-goal.z)>0;
  }
  if (distance<=point.radius || passedTurn) {
    const auto targetY=point.ArrivalHeight(world_.Definition()->terrain,goal);
    if (!targetY) return Stop(VehicleFollowStatus::Invalid);
    if (Supported(point,state,*targetY)) {
      const bool changeGear=!last && ((point.use==VehiclePathUse::ForwardArc && (*path_)[cursor_.next+1].use==VehiclePathUse::ReverseArc) ||
          (point.use==VehiclePathUse::ReverseArc && (*path_)[cursor_.next+1].use==VehiclePathUse::ForwardArc));
      const bool terminal=last && !traversal_.repeatFrom;
      // Start braking on entering the disc. Keep the order until the remaining
      // velocity response fits inside it, so a settling foot can be corrected.
      const bool settling=terminal && chassis_.uprightOnFeet &&
          speed*ChassisProfile::PadVelocityResponseSeconds>point.radius-distance;
      if (settling || ((point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward ||
          plannedStep || changeGear || terminal) && speed>.15)) {
        Submit(0,0);
        return cursor_.status;
      }
      cursor_.previous=cursor_.next++;
      if (last) {
        if (!traversal_.repeatFrom) return Stop(VehicleFollowStatus::Arrived);
        cursor_.next=*traversal_.repeatFrom;
        cursor_.repeating=true;
      }
      cursor_.chooseGear=true; cursor_.shunting=false; cursor_.checkDeparture=true;
      cursor_.reverseForClearance=false;
      cursor_.bestDistance=std::numeric_limits<double>::infinity();
      cursor_.progressTick=now;
      return cursor_.status;
    }
    // Steering is undefined at the horizontal goal. Let a falling vehicle
    // settle; a persistent layer mismatch returns Stalled to the planner.
    Submit(0,0);
    return cursor_.status;
  }
  const auto q=state.pose.rotation;
  const double fx=2*(q.x*q.z+q.w*q.y),fz=1-2*(q.x*q.x+q.y*q.y);
  const double horizontal=std::hypot(fx,fz);
  if (horizontal<.1) return Stop(VehicleFollowStatus::Stalled);
  const double gx=goal.x-p.x,gz=goal.z-p.z;
  const double side=(gx*fz-gz*fx)/horizontal,ahead=(gx*fx+gz*fz)/horizontal;
  const bool trackLeg=motion_==MotionKind::Tracked && (point.use==VehiclePathUse::Transit ||
      point.use==VehiclePathUse::Destination || point.use==VehiclePathUse::PlannedDestination);
  if (cursor_.checkDeparture && IsChassis(motion_) && !chassis_.articulatedPads && !amphibious_ &&
      (trackLeg || (point.marker && point.use==VehiclePathUse::Destination)) && !CheckDepartureRoad(state,point))
    return Stop(VehicleFollowStatus::Stalled);
  if (cursor_.checkDeparture && chassis_.articulatedPads) {
    const auto departure=cursor_.previous ? (*path_)[*cursor_.previous].CenterAt(q) : start_;
    if (std::hypot(p.x-departure.x,p.z-departure.z)>turnClearance_+point.radius)
      cursor_.checkDeparture=false;
  }
  if (cursor_.checkDeparture && chassis_.articulatedPads && point.marker && point.use==VehiclePathUse::Destination && !plannedStep &&
      distance>turnClearance_+point.radius && distance<=100. && ahead>0 && std::abs(std::atan2(side,ahead))<.15) {
    // The sweep holds the current chassis attitude. A far obstacle is only
    // evidence on a leg that stays in that plane within suspension travel.
    // A grade change is evaluated by the short loaded-footprint probes.
    cursor_.checkDeparture=false;
    const auto local=RotateVector({-q.x,-q.y,-q.z,q.w},{gx,goal.y-p.y,gz});
    const double scale=1-point.radius/distance;
    const Point3 sweep{local.x*scale,0,local.z*scale};
    const double travel=std::hypot(sweep.x,sweep.z);
    const double reserve=std::min(chassis_.restCompression,chassis_.suspensionMaximum-chassis_.suspensionMinimum-chassis_.restCompression);
    if (std::abs(local.y)<=reserve && travel<=100.) {
      double clear=0;
      VehicleObstruction obstruction;
      if (!world_.ChassisHullClearance(vehicle_,sweep,slopeRadians_,clear,&obstruction.unit,&obstruction.surface))
        return Stop(VehicleFollowStatus::Invalid);
      if (obstruction.surface && !world_.IsTerrainSurface(obstruction.surface) && clear<travel-.05) {
        cursor_.obstacle=obstruction;
        return Stop(VehicleFollowStatus::Stalled);
      }
    }
  }
  if (plannedStep) {
    const double error=std::remainder(point.step->heading-std::atan2(fx,fz),2*3.141592653589793);
    Point3 stepTarget=point.step->center;
    double steering=0;
    if (std::abs(error)>.04) {
      if (std::abs(error)+.04<cursor_.bestPivotError) {
        cursor_.bestPivotError=std::abs(error); cursor_.progressTick=now;
      }
      stepTarget=cursor_.previous ? (*path_)[*cursor_.previous].center : start_;
      steering=std::clamp(2*error/turnRate_,-1.,1.);
    }
    const double x=stepTarget.x-p.x,z=stepTarget.z-p.z,span=std::hypot(x,z);
    const double gain=span>cruise_ ? cruise_/span : 1.;
    return Drive(state,gain*(x*fx+z*fz)/horizontal,steering,speed,gain*(x*fz-z*fx)/horizontal);
  }
  if (point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward) {
    const double limit=std::min(2.,std::sqrt(2*approachDeceleration*(distance-.5*point.radius)));
    return Drive(state,point.use==VehiclePathUse::Retreat ? -limit : limit,0,speed);
  }
  if (turnRate_) {
    if (weaponAim) {
      const double gain=std::min(1.,cruise_/distance);
      return Drive(state,gain*ahead,weaponAim->steering,speed,gain*side);
    }
    const double angle=std::atan2(side,ahead);
    const double limit=std::sqrt(2*std::min(approachDeceleration,brakeAcceleration_)*(distance-.5*point.radius));
    bool swimming=false;
    const bool onTracks=motion_==MotionKind::Tracked && !chassis_.articulatedPads &&
        (!amphibious_ || (world_.ReadSwimming(vehicle_,swimming) && !swimming));
    const bool backing=onTracks && !point.marker && (cursor_.reverseForClearance ||
        (!cursor_.shunting && ShorterInReverse(chassis_,cruise_,distance,angle)));
    const double headingError=backing ? std::atan2(-side,-ahead) : angle;
    bool pivot=std::abs(headingError)>.45;
    if (motion_==MotionKind::Tracked && !chassis_.articulatedPads && cursor_.shunting) {
      if (cursor_.bestShuntError>0) return Drive(state,PivotDepartureSpeed(state),0,speed);
      if (!world_.CanPivotInTraffic(vehicle_)) return Stop(VehicleFollowStatus::Stalled);
      pivot=std::abs(headingError)>std::clamp(std::atan2(point.radius,distance),.04,.45);
      cursor_.shunting=pivot;
    }
    if (chassis_.articulatedPads) {
      // Step into nearby patrol markers and route corners at the current
      // heading. An open body-centre destination uses the normal braking approach.
      bool sidestep=(point.marker || point.use==VehiclePathUse::Transit) && distance<=point.radius+turnClearance_;
      if (!sidestep && std::abs(angle)>.45) {
        // A centre waypoint can be reached sideways in a corridor too narrow
        // to turn. An authored model-origin marker can require its own approach.
        sidestep=!world_.CanPivotInTraffic(vehicle_) ||
            ((point.use==VehiclePathUse::Transit || !point.marker) &&
             !TurnFits(world_,vehicle_,state.pose,angle));
      }
      if (sidestep) {
        const double gain=std::min(1.,cruise_/distance);
        return Drive(state,gain*ahead,0,speed,gain*side);
      }
    }
    const double steer=std::clamp(2*headingError/turnRate_,-1.,1.);
    if (chassis_.uprightOnFeet && chassis_.strafeSpeed) {
      const double gain=std::min({cruise_,limit,distance})/distance;
      const double turn=distance>turnClearance_+point.radius ? steer : 0.;
      return Drive(state,gain*ahead,turn,speed,gain*side);
    }
    const double cruise=backing ? -std::min({cruise_,chassis_.reverseSpeed,limit}) : std::min(cruise_,limit);
    double target=pivot ? 0. : cruise*std::cos(headingError);
    if (!target && std::abs(headingError)+.04<cursor_.bestPivotError) {
      cursor_.bestPivotError=std::abs(headingError);
      cursor_.progressTick=now;
    }
    if (motion_==MotionKind::Drum && target>0) {
      std::array<DrumSupport,2> contacts;
      if (!world_.ReadDrumSupports(vehicle_,contacts)) return Stop(VehicleFollowStatus::Invalid);
      const double bend=std::max(contacts[0].normalChangePerMetre,contacts[1].normalChangePerMetre);
      if (bend>0) target=std::min(target,std::sqrt(crestAcceleration/bend));
    }
    if (onTracks && target!=0)
      target=RoadSpeed(world_,chassis_,state,target,point.terrainOnly);
    return Drive(state,target,backing && !pivot ? -steer : steer,speed);
  }
  if (point.arc) {
    const bool reverse=point.use==VehiclePathUse::ReverseArc;
    const double limit=std::min({cruise_,2.,std::sqrt(2*approachDeceleration*(distance-.5*point.radius))});
    const double curvature=CurvatureOnArc(*point.arc,state.pose,chassis_,reverse);
    return Drive(state,reverse ? -limit : limit,SteeringForCurvature(chassis_,curvature),speed);
  }
  const auto segmentStart=cursor_.previous ? (*path_)[*cursor_.previous].center : start_;
  const double sx=goal.x-segmentStart.x,sz=goal.z-segmentStart.z;
  const double length=std::hypot(sx,sz);
  const double wheelbase=chassis_.SteeringWheelbase();
  // Test reachability around the fixed axle. Even a waypoint specified
  // at the mass centre can be many metres ahead of this steering reference.
  const double axleZ=chassis_.axles[chassis_.trailingSupportAxles].attachment.z;
  const auto offset=point.marker ? point.marker->localOffsetToCenter : Point3{};
  const auto arm=RotateVector(q,{-offset.x,-offset.y,-offset.z-axleZ});
  const double armSide=(arm.x*fz-arm.z*fx)/horizontal,armAhead=(arm.x*fx+arm.z*fz)/horizontal;
  const double d=side*side+ahead*ahead+2*(armSide*side+armAhead*ahead);
  const double targetCurvature=2*side/std::copysign((std::max)(1e-6,std::abs(d)),d);
  const double pursuit=point.marker ? targetCurvature : 2*side/std::max(.25,distance*distance);
  Point3 aim=goal;
  if (length>.001) {
    const double along=((p.x-segmentStart.x)*sx+(p.z-segmentStart.z)*sz)/length;
    const double t=std::clamp((along+wheelbase+.35*speed)/length,0.,1.);
    aim.x=segmentStart.x+t*sx; aim.z=segmentStart.z+t*sz;
  }
  if (cursor_.chooseGear) {
    cursor_.reverse=ahead<0 && chassis_.reverseSpeed>0;
    if (cursor_.reverse) {
      // A target behind the axle does not guarantee room to back toward it.
      // At a bank, take the forward arc if the rear lane ends before a wheelbase.
      const double reach=std::min(wheelbase,distance);
      const auto room=[&](double sign) {
        double clear=0;
        if (!world_.ChassisHullClearance(vehicle_,sign*reach,slopeRadians_,clear)) return 0.;
        return SupportedStepDistance(state,{0,0,sign},clear);
      };
      if (room(-1)<reach && room(1)>=reach) cursor_.reverse=false;
    }
    cursor_.chooseGear=false;
  }
  const double radius=wheelbase/std::tan(chassis_.steeringRadians);
  // A car crossing a shallow funnel corner can keep tracking its fixed
  // axle along the incoming lane. Chasing the corner with the body centre
  // demands unbounded curvature as it passes, especially in reverse.
  std::optional<double> laneCurvature;
  if (point.use==VehiclePathUse::Transit && !last && length>.001) {
    const auto next=(*path_)[cursor_.next+1].center;
    const double tx=next.x-goal.x,tz=next.z-goal.z,outLength=std::hypot(tx,tz);
    const double gear=cursor_.reverse ? -1. : 1.;
    const double alignment=gear*(sx*fx+sz*fz)/(length*horizontal);
    const double crossTrack=std::abs((p.x-goal.x)*sz-(p.z-goal.z)*sx)/length;
    // Extending the lane by one wheelbase must stay inside the corner's
    // horizontal tolerance on the outgoing side.
    if (sx*tx+sz*tz>0 && wheelbase*std::abs(sx*tz-sz*tx)<=point.radius*length*outLength &&
        alignment>.8 && crossTrack<=halfWidth_) {
      const SteeringArc line{goal,std::atan2(gear*sx,gear*sz),0.};
      laneCurvature=CurvatureOnArc(line,state.pose,chassis_,cursor_.reverse);
    }
  }
  // A feedback approach can change curvature as the car advances. Shunt
  // only when it saturates the steering and the fixed-axle arc cannot fit.
  const double required=std::min(std::abs(pursuit),std::abs(targetCurvature));
  const double alignment=(cursor_.reverse ? -ahead : ahead)/(std::max)(.01,distance);
  const bool aligned=alignment>.65 && (required*radius<.75 || std::abs(side)<point.radius*.6);
  if (laneCurvature || (cursor_.shunting && aligned && distance>=1.25*wheelbase)) cursor_.shunting=false;
  if (!laneCurvature && !cursor_.shunting && chassis_.reverseSpeed>0 && distance<2.5*radius &&
      (alignment<-.1 || (required*radius>1.05 && std::abs(side)>point.radius*.8))) {
    cursor_.shunting=true;
    cursor_.shuntSteer=side>=0 ? -1. : 1.;
    cursor_.shuntPosition=p; cursor_.shuntTick=now;
    cursor_.alternateShunt=false;
    cursor_.bestShuntError=std::acos(std::clamp(alignment,-1.,1.));
  }
  if (cursor_.shunting) {
    const double angle=std::acos(std::clamp(alignment,-1.,1.));
    if (angle+.05<cursor_.bestShuntError) { cursor_.bestShuntError=angle; cursor_.progressTick=now; }
    if (now-cursor_.shuntTick>=40) {
      if (std::hypot(p.x-cursor_.shuntPosition.x,p.z-cursor_.shuntPosition.z)<.15) {
        // At a bumper stop the opposite gear and steering lock produce
        // the same yaw. Let both motions use the ordinary clearance probe.
        cursor_.alternateShunt=!cursor_.alternateShunt;
      }
      cursor_.shuntPosition=p; cursor_.shuntTick=now;
    }
    const bool forward=cursor_.reverse!=cursor_.alternateShunt;
    const double limit=(std::min)({2.5,cruise_,forward ? chassis_.speed : chassis_.reverseSpeed});
    const double steering=cursor_.alternateShunt ? -cursor_.shuntSteer : cursor_.shuntSteer;
    return Drive(state,forward ? limit : -limit,aligned ? 0 : steering,speed);
  }
  if (distance<2*radius) aim=goal;
  const double dx=aim.x-p.x,dz=aim.z-p.z;
  const double lateral=(dx*fz-dz*fx)/horizontal;
  const double curvature=laneCurvature.value_or(distance<2*radius ? pursuit : 2*lateral/(std::max)(.25,dx*dx+dz*dz));
  const double steer=SteeringForCurvature(chassis_,curvature);
  // Limit lateral acceleration in bends, and leave enough room to stop at the
  // final point. Native tyre/suspension contacts remain the sole source of motion.
  double limit=(std::min)(cruise_,std::sqrt(lateralAcceleration/(std::max)(.01,std::abs(curvature))));
  const double cornerSpeed=cursor_.repeating ? repeatSpeedSquared_[cursor_.next-*traversal_.repeatFrom] :
      cornerSpeedSquared_[cursor_.next];
  limit=std::min(limit,std::sqrt(cornerSpeed+2*approachDeceleration*
      std::max(0.,distance-.5*point.radius)));
  limit=(std::min)(limit,cursor_.reverse ? chassis_.reverseSpeed : chassis_.speed);
  double target=cursor_.reverse ? -limit : limit;
  target=RoadSpeed(world_,chassis_,state,target,point.terrainOnly);
  return Drive(state,target,steer,speed);
}
}
