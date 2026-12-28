#include "GroundVehicleFollower.h"
#include "PatrolRecording.h"
#include "DeckJoint.h"
#include "GroundCharacterFollower.h"
#include "WheeledManeuver.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double lateralAcceleration=3;
constexpr double roadBrakingDeceleration=3;
constexpr double crestAcceleration=1.5;
constexpr double stopGap=.05;
constexpr double brakingGap=.35;
constexpr double laneMargin=.25;
// Leave time for the native transmission and tyres to reach the target speed.
constexpr double approachDeceleration=1.5;

// A stopped centre can still pitch or roll enough to unload a tyre.
// Check vertical speed at every spring mount, including unloaded ones.
// Require at most one contact skin of travel at the current speed
// over the damper time m/c. For our critically damped springs
// c = 2 sqrt(k*m) and k = m*g / restCompression.
bool SuspensionSettled(const ChassisProfile& chassis,const BodyState& state,
    const std::vector<WheelState>& wheels) {
  const double response=.5*std::sqrt(chassis.restCompression/chassis.gravity);
  const auto omega=state.angularVelocity;
  for (const auto& wheel:wheels) {
    const auto r=wheel.forceArm;
    const double vertical=state.linearVelocity.y+omega.z*r.x-omega.x*r.z;
    if (std::abs(vertical)*response>PhysicsWorld::ContactSkin) return false;
  }
  return true;
}

// Follow the outgoing lane through closely spaced corners. This changes
// only the steering reference. The current corner still owns arrival.
Point3 LookAhead(const std::vector<VehiclePathPoint>& path,std::size_t next,
    Point3 aim,Quaternion orientation,double remaining) {
  for (;next<path.size() && remaining>0;++next) {
    const auto& point=path[next];
    if (point.arc || point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward) break;
    const auto end=point.CenterAt(orientation);
    const double dx=end.x-aim.x,dz=end.z-aim.z,length=std::hypot(dx,dz);
    if (length>.01) {
      const double scale=std::min(1.,remaining/length);
      aim.x+=dx*scale;
      aim.z+=dz*scale;
      remaining-=length;
    }
    if (point.marker || point.use!=VehiclePathUse::Transit) break;
  }
  return aim;
}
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
// A straight line to the centre of a marker can clip a post on the deck.
// Probe the entry and exit once, before committing a long hull to the gap.
double ThroughLane(const PhysicsWorld& world,BodyHandle vehicle,double slope,double reach,
    Point3 from,const VehiclePathPoint& point,Point3 next) {
  const auto end=point.center;
  const double dx=end.x-from.x,dz=end.z-from.z;
  const double length=std::hypot(dx,dz);
  if (reach<=0 || reach>50 || length<reach || std::hypot(next.x-end.x,next.z-end.z)<reach) return 0;
  const auto facing=[](double x,double z) {
    const double half=.5*std::atan2(x,z);
    return Quaternion{0,std::sin(half),0,std::cos(half)};
  };
  const auto along=[](Pose pose,double d) {
    const auto f=RotateVector(pose.rotation,{0,0,1});
    pose.position.x+=d*f.x;
    pose.position.z+=d*f.z;
    return pose;
  };
  // Traffic has its own passing protocol. Only a static obstruction on
  // the nominal course justifies looking for a different line.
  const auto entry=along({end,facing(dx,dz)},-reach);
  double room=0;
  SurfaceId wall=0;
  if (!world.ChassisHullClearance(vehicle,{0,0,2*reach},slope,room,nullptr,&wall,nullptr,&entry) ||
      !wall || world.IsTerrainSurface(wall)) return 0;
  SpawnRequest request;
  if (!world.ReadDefinition(vehicle,request.body)) return 0;
  // Bisect the remaining radius on both sides. Retain at least 1/16
  // for tracking error even at the outermost steering reference.
  for (double fraction:{.5,-.5,.75,-.75,.875,-.875,.9375,-.9375}) {
    const double side=fraction*point.radius;
    const double x=side*dz/length,z=-side*dx/length;
    const auto at=[&](Quaternion q) {
      auto p=point.CenterAt(q);
      p.x+=x; p.z+=z;
      return Pose{p,q};
    };
    const auto in=at(facing(dx+x,dz+z));
    const auto out=at(facing(next.x-in.position.x,next.z-in.position.z));
    constexpr double clearance=.02;
    if (!world.ClearHullMotion(vehicle,along(in,-reach),in,clearance) ||
        !world.ClearHullMotion(vehicle,in,out,clearance) ||
        !world.ClearHullMotion(vehicle,out,along(out,reach),clearance)) continue;
    request.pose=in;
    request.supportMaximumY=end.y;
    if (!world.SelectGroundLayer(request,false)) continue;
    const auto fit=world.CheckLevelPlacement(request);
    if (fit.status==SpawnStatus::Created && fit.surface==point.requiredSurface &&
        std::abs(fit.pose.position.y-end.y)<=point.verticalTolerance) return fraction;
  }
  return 0;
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
// When a slow turn would stop at the edge of a deck, the front tyres
// may already be aimed back onto it. Check their separate Ackermann
// tracks over the next braking interval, keeping the hull sweep intact.
std::optional<double> TurnSupportDistance(const PhysicsWorld& world,const ChassisProfile& chassis,const BodyState& state,
    const std::vector<WheelState>& wheels,double steering,double travel) {
  const double k=std::tan(steering*chassis.SteeringLimit())/chassis.SteeringWheelbase();
  const double pivot=chassis.axles[chassis.trailingSupportAxles].attachment.z;
  const double up=std::cos(chassis.slopeRadians),grade=std::tan(chassis.slopeRadians);
  const auto water=world.Definition()->scene.waterHeight;
  std::size_t i=0;
  for (const auto& axle:chassis.axles) for (unsigned side=0;side<axle.WheelCount();++side) {
    if (i>=wheels.size()) return {};
    const auto& wheel=wheels[i++];
    if (!wheel.bearing || !wheel.surface || wheel.contactNormal.y<up) return {};
    // Derivative of the contact track per metre travelled by the fixed axle.
    const double x=(axle.attachment.z-pivot)*k,z=1-axle.WheelX(side==0)*k;
    // A contact witness can lie on either shoulder of the tread. Start
    // the prediction under the centre of the tyre, even on a flat deck.
    const auto arm=RotateVector(state.pose.rotation,{axle.WheelX(side==0),
        axle.attachment.y-wheel.suspensionLength-axle.radius,axle.attachment.z});
    const double px=state.pose.position.x+arm.x,pz=state.pose.position.z+arm.z;
    double floor=wheel.contactPoint.y;
    const double offset=std::hypot(px-wheel.contactPoint.x,pz-wheel.contactPoint.z);
    if (!AdvanceRoadSurface(world,water,false,px,pz,offset*grade+2*PhysicsWorld::ContactSkin,floor,up)) return 0.;
    const double ratio=std::hypot(x,z);
    const double step=.15/std::max(1.,ratio);
    for (double d=0;d<travel;) {
      const double next=std::min(d+step,travel);
      const double angle=.5*k*next,c=std::cos(angle),s=std::sin(angle);
      const double chord=angle==0 ? next : next*s/angle;
      const auto delta=RotateVector(state.pose.rotation,{chord*(c*x+s*z),0,chord*(c*z-s*x)});
      // A lower road within spring travel is not a continuation of this deck.
      const double band=(next-d)*ratio*grade+2*PhysicsWorld::ContactSkin;
      if (!AdvanceRoadSurface(world,water,false,px+delta.x,pz+delta.z,band,floor,up)) {
        travel=d;
        break;
      }
      d=next;
    }
  }
  return travel;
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
  const double descent=grade*std::hypot(direction.x,direction.z);
  const double extension=travel-wheel.suspensionLength;
  for (double d=0;d<limit;) {
    const double next=std::min(d+.25,limit);
    double up=0;
    if (!AdvanceRoadSurface(world,water,false,p.x+next*direction.x,p.z+next*direction.z,
        travel+(next-d)*grade,floor,std::max(0.,initialUp-1.e-5),&up)) return 0;
    // On the lip of a drop the ray can start on the steep face even
    // while the tyre bears on the road above it. A legal surface far
    // below the lip is not a reachable exit.
    if (p.y-floor>next*descent+extension) return 0;
    if (up>=minimumUp) { exitHeight=floor; return next; }
    d=next;
  }
  return 0;
}
// On a descent a short hollow can unload one wheel. Only span it if
// the other tyres carry the centre and the same strip of terrain
// returns to the rated grade within one wheelbase.
double SpanDip(const PhysicsWorld& world,std::optional<double> water,const ChassisProfile& chassis,
    const std::vector<WheelState>& wheels,std::size_t index,Point3 direction,double minimumUp,
    double begin,double end,double& exitHeight) {
  const auto& tyre=wheels[index];
  if (direction.y>=0 || !world.IsTerrainSurface(tyre.surface)) return 0;
  std::vector<Point3> support;
  for (const auto& other:wheels)
    if (&other!=&tyre && other.bearing && other.contactNormal.y>=minimumUp)
      support.push_back(other.forceArm);
  if (!SupportsProjectedCenter(std::move(support))) return 0;

  const auto p=tyre.contactPoint;
  const double limit=chassis.SteeringWheelbase();
  const double grade=std::tan(chassis.slopeRadians)*std::hypot(direction.x,direction.z);
  const double extension=chassis.suspensionMaximum-tyre.suspensionLength;
  double previous=p.y;
  bool steep=false;
  for (double d=0;d<limit;) {
    const double next=std::min(d+.25,d<end ? std::min(end,limit) : limit);
    const double x=p.x+next*direction.x,z=p.z+next*direction.z;
    const double low=std::max(p.y-next*grade,previous-(next-d)*grade)-extension;
    double height=0,up=0;
    if (!world.SampleDriveSurface(x,z,low,p.y+PhysicsWorld::ContactSkin,height,nullptr,tyre.surface,true,0,&up) ||
        up<=0 || (water && PhysicsWorld::FloorIsSubmerged(height,*water))) return 0;
    if (height-previous>(next-d)*grade+extension) return 0;
    if (up<minimumUp && next>begin) steep=true;
    if (next>=end && !steep) return 0;
    if (steep && up>=minimumUp && height>=p.y-next*grade) {
      exitHeight=height;
      return next;
    }
    previous=height;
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
  return std::clamp(std::atan(chassis.SteeringWheelbase()*curvature)/chassis.SteeringLimit(),-1.,1.);
}
double RoadSpeedAt(const PhysicsWorld& world,const BodyState& state,double target,bool terrainOnly,
    Point3 contact,double step,double band) {
  const auto definition=world.Definition();
  const auto& terrain=definition->terrain;
  const bool backing=target<0;
  const auto axis=RotateVector(state.pose.rotation,{0,0,backing ? -1. : 1.});
  const double horizontal=std::hypot(axis.x,axis.z);
  if (horizontal<.1 || (terrainOnly && terrain.samples.empty())) return target;
  const double lead=backing ? -contact.z : contact.z;
  const double speed=std::max(std::abs(target),std::hypot(state.linearVelocity.x,state.linearVelocity.z));
  const double horizon=std::min(100.,speed*speed/(2*approachDeceleration)+step);
  double floor=state.pose.position.y+RotateVector(state.pose.rotation,contact).y;
  const auto height=[&](double d,double& y) {
    const double x=state.pose.position.x+axis.x*(d+lead)/horizontal,z=state.pose.position.z+axis.z*(d+lead)/horizontal;
    if (terrainOnly) return SampleTerrainHeight(terrain,x,z,y);
    // Follow the upper road from the sampled axle through the ramp and deck.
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
double RoadSpeed(const PhysicsWorld& world,const ChassisProfile& chassis,const BodyState& state,double target,bool terrainOnly) {
  const auto& axle=target<0 ? chassis.axles.front() : chassis.axles.back();
  const double step=std::clamp(terrainOnly ? .25*world.Definition()->terrain.cellSize : .5*chassis.SteeringWheelbase(),.5,2.);
  return RoadSpeedAt(world,state,target,terrainOnly,{0,axle.attachment.y-chassis.suspensionMaximum+
      chassis.restCompression-axle.radius,axle.attachment.z},step,step*std::tan(chassis.slopeRadians)+chassis.suspensionMaximum);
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
  const double radius=chassis.MinimumTurnRadius(),cap=std::min(cruise,chassis.speed);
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
    room=std::max(room,body.chassis.MinimumTurnRadius());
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
namespace {
constexpr double passingStep=.5;
struct PassingLine {
  Pose start;
  Quaternion heading;
  double dx,dz;
  unsigned steps;
  VehiclePathUse use;
};
enum class PassingDirection { Straight, Diagonal, Either };

// The fitted height and tilt change along a lane, but not the requested
// X/Z samples. The follower brakes inside its arrival disc, so the last
// two samples must both clear the priority lane. Discard impossible
// headings before solving any suspensions.
template<class TryLine>
bool VisitPassingLines(const PhysicsWorld& world,BodyHandle handle,const GroundObstacle& traffic,
    const std::vector<Point3>& course,bool forward,PassingDirection direction,TryLine tryLine) {
  BodyDefinition body;
  BodyState state;
  GroundObstacle own;
  if (course.size()<2 || !world.ReadDefinition(handle,body) || !IsChassis(body.motion) || !world.Read(handle,state) ||
      !world.ReadObstacle(handle,own) || (!forward && !body.chassis.reverseSpeed)) return false;
  const auto axis=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(axis.x,axis.z);
  // Stay within the distance inspected ahead of the priority vehicle.
  const auto horizon=4*std::hypot(traffic.base[2].x-traffic.base[0].x,traffic.base[2].z-traffic.base[0].z);
  const auto search=[&](double offset) {
    const double angle=yaw+offset,travel=forward ? passingStep : -passingStep;
    const double dx=travel*std::sin(angle),dz=travel*std::cos(angle);
    auto at=state.pose.position;
    bool clear=ClearPassingCourse(own,state.pose.position,at,traffic,course,offset);
    for (unsigned step=1;step*passingStep<=horizon;++step) {
      at.x+=dx; at.z+=dz;
      const bool next=ClearPassingCourse(own,state.pose.position,at,traffic,course,offset);
      if (clear && next) {
        const Quaternion heading{0,std::sin(.5*angle),0,std::cos(.5*angle)};
        const auto use=offset ? VehiclePathUse::Destination : forward ? VehiclePathUse::PullForward : VehiclePathUse::Retreat;
        return tryLine(body,PassingLine{state.pose,heading,dx,dz,step,use});
      }
      clear=next;
    }
    return false;
  };
  if (direction!=PassingDirection::Diagonal && search(0)) return true;
  if (direction!=PassingDirection::Straight && !forward && body.motion==MotionKind::Tracked && !body.chassis.articulatedPads) {
    const auto p=state.pose.position,a=course.front();
    const double first=(a.x-p.x)*axis.z-(a.z-p.z)*axis.x<0 ? -1. : 1.;
    // A sharper turn can leave the nose in the lane while the tracks align.
    for (double angle:{.16,.32,.12,.08})
      for (double side:{first,-first})
        if (search(side*angle)) return true;
  }
  return false;
}
std::optional<VehiclePathPoint> PassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,bool terrainOnly,PassingDirection direction) {
  std::optional<VehiclePathPoint> berth;
  const auto check=[&](const BodyDefinition& body,const PassingLine& line) {
    const double rise=passingStep*std::tan(body.chassis.slopeRadians)+body.chassis.suspensionMaximum;
    SpawnRequest probe;
    probe.body=body;
    probe.pose.rotation=line.heading;
    auto last=line.start;
    for (unsigned step=1;step<=line.steps;++step) {
      probe.pose.position={last.position.x+line.dx,last.position.y,last.position.z+line.dz};
      probe.supportMaximumY=last.position.y;
      if (!world.SelectGroundLayer(probe,terrainOnly)) return false;
      const auto fit=world.CheckPlacement(probe);
      if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-last.position.y)>rise ||
          !world.ClearHullMotion(handle,last,fit.pose)) return false;
      if (step==line.steps) {
        const bool terrain=world.IsTerrainSurface(fit.surface);
        berth=VehiclePathPoint{fit.pose.position,.25,.6,terrain ? 0 : fit.surface,terrain,line.use};
      }
      last=fit.pose;
    }
    return true;
  };
  VisitPassingLines(world,handle,traffic,course,forward,direction,check);
  return berth;
}
}
bool HasTrackedShoulder(const PhysicsWorld& world,BodyHandle handle,const GroundObstacle& traffic,
    const std::vector<Point3>& course,bool forward,bool terrainOnly) {
  // Rank the two drivers only. A centre ray can miss a supporting bevel,
  // so a negative result must not rule out the full physical manoeuvre.
  return VisitPassingLines(world,handle,traffic,course,forward,PassingDirection::Either,
      [&](const BodyDefinition& body,const PassingLine& line) {
    if (body.motion!=MotionKind::Tracked || body.chassis.articulatedPads) return false;
    auto at=line.start.position;
    double floor=0;
    if (!world.SampleDriveSurface(at.x,at.z,world.WorldBounds().minimum.y,at.y,floor,nullptr,0,terrainOnly)) return false;
    const double grade=std::tan(body.chassis.slopeRadians);
    const double rise=passingStep*grade+body.chassis.suspensionMaximum;
    for (unsigned step=1;step<=line.steps;++step) {
      at.x+=line.dx; at.z+=line.dz;
      if (!world.SampleDriveSurface(at.x,at.z,floor-rise,floor+rise,floor,nullptr,0,terrainOnly)) return false;
    }
    for (const auto& axle:body.chassis.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const auto arm=RotateVector(line.heading,{axle.WheelX(i!=0),0,axle.attachment.z});
      const double band=std::hypot(arm.x,arm.z)*grade+body.chassis.suspensionMaximum;
      double y=0;
      if (!world.SampleDriveSurface(at.x+arm.x,at.z+arm.z,floor-band,floor+band,y,nullptr,0,terrainOnly)) return false;
    }
    return true;
  });
}
std::optional<VehiclePathPoint> FindStraightPassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,bool terrainOnly) {
  return PassingPlace(world,handle,traffic,course,forward,terrainOnly,PassingDirection::Straight);
}
std::optional<VehiclePathPoint> FindTrackedPassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool terrainOnly) {
  return PassingPlace(world,handle,traffic,course,false,terrainOnly,PassingDirection::Diagonal);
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
  if (HasStraightFinish(state,profile)) cursor_.next=path_->size()-1;
  cursor_.progressTick=world_.TickNumber();
  cursor_.bestDistance=std::numeric_limits<double>::infinity();
  cursor_.status=VehicleFollowStatus::Driving;
}
GroundVehicleFollower::GroundVehicleFollower(const PhysicsWorld& world,BodyHandle vehicle,
    std::vector<VehiclePathPoint> points,double cruiseSpeed,VehiclePathTraversal traversal,Point3 start,
    PhysicsWorld* motor,VehicleDriveDemand* demand)
    :world_(world),motor_(motor),demand_(demand),vehicle_(vehicle),path_(std::make_shared<const std::vector<VehiclePathPoint>>(std::move(points))),
     traversal_(traversal),start_(start),cruise_(cruiseSpeed) {}
namespace {
double CornerRadius(const Bounds& bounds) {
  return std::hypot(std::max(-bounds.minimum.x,bounds.maximum.x),std::max(-bounds.minimum.z,bounds.maximum.z));
}
}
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
    turnClearance_=CornerRadius(*bounds);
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
  if (motion_==MotionKind::Tracked && point.requiredSurface && !chassis_.articulatedPads) {
    const auto next=cursor_.next+1<path_->size() ? cursor_.next+1 :
        traversal_.repeatFrom.value_or(path_->size());
    if (next<path_->size() && (*path_)[next].marker) {
      const auto from=cursor_.previous ? (*path_)[*cursor_.previous].center : start_;
      cursor_.markerBias=ThroughLane(world_,vehicle_,slopeRadians_,2*turnClearance_,from,point,(*path_)[next].center);
    }
  }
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
double GroundVehicleFollower::SupportedStepDistance(const BodyState& state,Point3 tangent,double distance,
    const VehiclePathPoint* arrival) {
  bool swimming=false;
  if (amphibious_ && world_.ReadSwimming(vehicle_,swimming) && swimming) return arrival ? 0. : distance;
  double rise=0;
  if (arrival) {
    const auto end=arrival->CenterAt(state.pose.rotation);
    const auto height=arrival->ArrivalHeight(world_.Definition()->terrain,end);
    if (!height) return 0;
    rise=*height-state.pose.position.y;
  }
  if (!world_.ReadWheels(vehicle_,wheels_)) return 0;
  const auto direction=RotateVector(state.pose.rotation,tangent);
  // Check the road beneath loaded tyres, tracks or feet along the braking
  // distance. Each lane can cross between terrain and a separate bridge.
  const double grade=std::tan(slopeRadians_);
  const double minimumUp=chassis_.articulatedPads ? 0. : std::cos(slopeRadians_);
  std::array<bool,2> supported{};
  ArrivalLayer layer;
  const bool tracks=motion_==MotionKind::Tracked && !chassis_.articulatedPads && chassis_.axles.size()>2;
  if (tracks) rollerTravel_.resize(wheels_.size());
  std::vector<Point3> changes;
  bool checkPlane=false;
  if (arrival && tracks && !arrival->marker) changes.reserve(wheels_.size());
  double common=distance;
  bool spanning=false;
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
      // A tyre can unload over a bevel even with road beneath it. At
      // walking speed allow half a metre of lookahead, rechecking both
      // lanes and the effective grade on every tick. A projected contact
      // never certifies an entire approach or changes the physical load.
      else if (tyre && !other.bearing && !arrival && foot.contactNormal.y<minimumUp &&
          std::hypot(state.linearVelocity.x,state.linearVelocity.z)<1.) {
        const auto edge=RotateVector(state.pose.rotation,{-2*geometry.WheelX(i==firstWheel),0,0});
        double floor=contactY+edge.y;
        if (AdvanceRoadSurface(world_,waterline_,false,x+edge.x,z+edge.z,chassis_.suspensionMaximum,floor,minimumUp)) {
          across=Point3{edge.x,floor-contactY,edge.z};
          distance=std::min(distance,.5);
        }
      }
    }
    double floor=contactY;
    if (tracks) rollerTravel_[i]=distance;
    for (double d=0;d<distance;) {
      const double next=std::min(d+1.,distance);
      // A road may be built from separate slabs. Follow the loaded foot's
      // height band across their joints and onto adjoining terrain.
      // CheckArrivalSupport() checks the requested layer at the destination.
      const auto sample=[&](double at,double previous,double& y) {
        return AdvanceAxleSurface(world_,waterline_,amphibious_,x+at*direction.x,z+at*direction.z,
            chassis_.suspensionMaximum+(at-previous)*grade,y,minimumUp,direction,across,tyre ? &*tyre : nullptr);
      };
      double y=floor;
      if (!sample(next,d,y)) {
        if (tyre && !arrival && !spanning && !amphibious_) {
          const double exit=SpanDip(world_,waterline_,chassis_,wheels_,i,direction,minimumUp,d,next,y);
          if (exit>0) {
            spanning=true;
            d=exit; floor=y;
            continue;
          }
        }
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
    // A road directly below the intended deck can be clear to the end.
    // Only discard an existing detour when the loaded tyres actually
    // reach the marker's height band and surface on this approach.
    if (arrival) {
      if (tracks && !arrival->marker)
        changes.push_back({x-state.pose.position.x,floor-contactY,z-state.pose.position.z});
      if (std::abs((floor-contactY)-rise)>arrival->verticalTolerance) {
        if (changes.empty()) return 0;
        checkPlane=true;
      }
      layer.Include(world_,*arrival,x+distance*direction.x,z+distance*direction.z,floor);
    }
    supported[i%2]=true;
  }
  if (!supported[0] || !supported[1]) return 0;
  if (arrival && checkPlane && (common<distance || layer.acrossJoint ||
      !FitsArrivalPlane(state,changes,rise,arrival->verticalTolerance))) return 0;
  if (arrival && layer.acrossJoint) {
    const auto p=state.pose.position;
    if (common<distance || !layer.Fits(world_,*arrival,p.x+distance*direction.x,p.z+distance*direction.z)) return 0;
  }
  return tracks && common<distance ? TrackSupportDistance(wheels_,rollerTravel_,common,distance) : distance;
}
namespace {
bool FitsTrafficLane(const PhysicsWorld& world,BodyHandle vehicle,const Pose& pose,Point3 travel,
    double slope,double departure,double margin=laneMargin) {
  const auto p=pose.position;
  const auto q=pose.rotation;
  const double distance=std::hypot(travel.x,travel.z);
  double clear=0;
  UnitId peer=0;
  if (!world.ChassisHullClearance(vehicle,travel,slope,clear,&peer,nullptr,nullptr,nullptr,margin))
    return false;
  const bool oblique=clear<distance;
  if (oblique && (!peer || clear<departure)) return false;
  // The vehicle starts oblique to the lane. Beyond the first turn a
  // parked unit can intersect the initial silhouette even when the
  // aligned car fits. Check the intermediate heading as well in that
  // case. All sweeps share the sloping chord and tracking allowance.
  const double angle=std::atan2(travel.x,travel.z);
  const auto fits=[&](double yaw) {
    const double c=std::cos(yaw*.5),s=std::sin(yaw*.5);
    const Pose facing{p,{c*q.x-s*q.z,c*q.y+s*q.w,c*q.z+s*q.x,c*q.w-s*q.y}};
    const Point3 delta{std::sin(angle-yaw)*distance,0,std::cos(angle-yaw)*distance};
    double room=0;
    return world.ChassisHullClearance(vehicle,delta,slope,room,nullptr,nullptr,nullptr,&facing,margin) &&
        room>=std::hypot(delta.x,delta.z);
  };
  if ((oblique || margin<laneMargin) && !fits(.5*angle)) return false;
  return fits(angle);
}
}
void GroundVehicleFollower::ReserveTurningRoom(const Pose& pose,Point3 goal,double reach,double headway,
    double& clearance,VehicleObstruction& obstacle) const {
  const auto p=pose.position,forward=RotateVector(pose.rotation,{0,0,1});
  const double dx=goal.x-p.x,dz=goal.z-p.z,length=std::hypot(dx,dz);
  if (length<.01 || dx*forward.x+dz*forward.z<=.8*length) return;

  // A straight sweep can go under a vehicle stopped uphill. Check the
  // actual destination envelope on its own layer as it comes into range.
  UnitId other=obstacle.unit;
  if (!other && !obstacle.surface && length<=reach+2*turnClearance_)
    other=world_.ChassisTrafficAt(vehicle_,{goal,pose.rotation});
  if (!other) return;
  const auto leader=world_.Find(other);
  BodyDefinition body;
  BodyState state;
  if (!world_.ReadDefinition(leader,body) || body.motion!=MotionKind::Wheeled || !world_.Read(leader,state)) return;
  const auto axis=RotateVector(state.pose.rotation,{0,0,1});
  if (forward.x*axis.x+forward.y*axis.y+forward.z*axis.z<.8) return;
  const auto along=[&](Point3 t){return (t.x*dx+t.z*dz)/length;};
  if (along(state.pose.position)<=along(p)) return;

  // Keep a turning radius behind traffic on the same course. The ordinary
  // sweep still governs an order to park in the free space before the queue.
  GroundObstacle own,traffic;
  if (!world_.ReadObstacle(vehicle_,own) || !world_.ReadObstacle(leader,traffic)) return;
  // The nose can still point at the queue while the next leg leads
  // beside it. In that case keep ordinary braking, without the extra
  // setback that would prevent the driver from turning out.
  const auto across=[&](Point3 t){return (t.x*dz-t.z*dx)/length;};
  const auto span=[](const GroundObstacle& car,const auto& project) {
    double low=project(car.base.front()),high=low;
    for (const auto corner:car.base) {
      const auto d=project(corner);
      low=std::min(low,d); high=std::max(high,d);
    }
    return std::pair{low,high};
  };
  const auto lane=span(own,across),otherLane=span(traffic,across);
  if (lane.second+.25<otherLane.first || otherLane.second+.25<lane.first) return;
  const double gap=span(traffic,along).first-span(own,along).second;
  if (gap-headway>=clearance) return;
  // Test the continuation up to one wheelbase past the projected
  // bumper gap. A bend leaving our lane or a stop before the queue
  // still uses the ordinary hull sweep and braking distance.
  const auto& point=(*path_)[cursor_.next];
  const double preview=gap+chassis_.SteeringWheelbase()-length;
  if (preview>0 && !point.marker && point.use==VehiclePathUse::Transit) {
    const auto exit=LookAhead(*path_,cursor_.next+1,goal,pose.rotation,preview);
    const double shift=across(exit)-across(p);
    const double lateral=across(state.pose.position)-across(p);
    if (along(exit)-along(p)<=gap || std::abs(lateral-shift)>std::abs(lateral)+.25) return;
    // Beyond a bend, reserve reversing room only for a queue on
    // the outgoing course. Moving or crossing traffic still gets
    // the normal stopping distance until we enter the new lane.
    if (gap>=length && std::abs(shift)>.25) {
      const double x=exit.x-goal.x,z=exit.z-goal.z;
      if (along(state.linearVelocity)>.3 || x*axis.x+z*axis.z<.8*std::hypot(x,z)) return;
    }
  } else if (gap>=length) return;
  // Bounding boxes can overlap across the road even when the actual
  // wheel guards leave a lane beside a parked vehicle. Keep the ordinary
  // stopping distance when the whole approach fits that lane.
  if (obstacle.unit && length>headway && length<=100. && span(traffic,along).second<along(goal)) {
    const auto q=pose.rotation;
    auto travel=RotateVector({-q.x,-q.y,-q.z,q.w},{dx,goal.y-p.y,dz});
    travel.y=0;
    if (travel.z>=std::hypot(travel.x,travel.z)*std::cos(chassis_.SteeringLimit()) &&
        FitsTrafficLane(world_,vehicle_,pose,travel,slopeRadians_,std::max(2*turnClearance_,headway))) return;
  }
  clearance=std::max(0.,gap-headway);
  obstacle={other,0,false};
}
VehicleFollowStatus GroundVehicleFollower::Drive(const BodyState& state,double target,double steering,double speed,double sideTarget,
    VehicleDriveDemand* submitted) {
  // Probe at least a reaction interval plus braking distance at the current
  // speed. Keep a small hull-to-wall gap even when starting from rest.
  const double deceleration=std::min(roadBrakingDeceleration,motion_==MotionKind::Wheeled ?
      world_.WheelBrakingDeceleration(vehicle_,std::signbit(target)) : brakeAcceleration_);
  if (deceleration<=0) return Stop(VehicleFollowStatus::Stalled);
  if (motion_==MotionKind::Wheeled && deceleration<roadBrakingDeceleration) {
    // The clearance sweep measures metres along the chassis.
    const auto axis=RotateVector(state.pose.rotation,{0,0,1});
    const auto v=state.linearVelocity;
    speed=std::max(speed,std::abs(axis.x*v.x+axis.y*v.y+axis.z*v.z));
  }
  const auto& point=(*path_)[cursor_.next];
  const bool plannedStep=point.step && !cursor_.repeating;
  double reserve=(plannedStep ? stopGap : brakingGap)+PhysicsWorld::TickSeconds*speed;
  const double horizon=std::min(100.,reserve+.5+speed*speed/(2*deceleration));
  double clearance=0;
  double requested=std::hypot(target,sideTarget);
  const bool following=motion_==MotionKind::Wheeled && target>0 && sideTarget==0 && !cursor_.shunting &&
      (point.marker || point.use==VehiclePathUse::Transit) && !point.arc;
  const double headway=following ? chassis_.MinimumTurnRadius() : 0.;
  const double reach=std::min(100.,horizon+headway);
  const auto sweep=sideTarget==0 ? Point3{0,0,std::copysign(reach,target)} :
      Point3{horizon*sideTarget/requested,0,horizon*target/requested};
  VehicleObstruction obstacle;
  Point3 normal{};
  if (!world_.ChassisHullClearance(vehicle_,sweep,slopeRadians_,clearance,&obstacle.unit,&obstacle.surface,
      chassis_.articulatedPads ? &normal : nullptr))
    return Stop(VehicleFollowStatus::Invalid);
  if (following) {
    // A longer shape cast can change the contact fraction at a close
    // obstacle. Keep the same braking distance as a short cast when
    // the extended sweep has already found a hazard in stopping range.
    if (reach>horizon && clearance<horizon &&
        !world_.ChassisHullClearance(vehicle_,horizon,slopeRadians_,clearance,&obstacle.unit,&obstacle.surface))
      return Stop(VehicleFollowStatus::Invalid);
    ReserveTurningRoom(state.pose,point.CenterAt(state.pose.rotation),reach,headway,clearance,obstacle);
    if (clearance>=horizon) { clearance=horizon; obstacle={}; }
  }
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
  bool tyreLimit=false;
  if (requested && !supportChecked && IsChassis(motion_)) {
    double supported=SupportedStepDistance(state,{sideTarget/requested,0,target/requested},clearance);
    // Preserve the stopping distance in the current direction while
    // the wheels turn. Only use the curved preview at crawling speed.
    const double stopping=speed*(PhysicsWorld::TickSeconds+.5*speed/deceleration);
    const bool rolling=motion_==MotionKind::Wheeled && target>0 && supported>0 && !obstacle.unit;
    // A fitted steering arc already carries a checked axle trajectory.
    if (rolling && !point.arc && !amphibious_ && !sideTarget && speed<1. && supported>stopping &&
        supported<clearance && clearance<=1.) {
      const auto turn=TurnSupportDistance(world_,chassis_,state,wheels_,steering,clearance);
      if (turn && steering && *turn==clearance) {
        supported=clearance;
        target=std::min(target,.85);
      } else if (turn) {
        // A partial tread contact at the edge is not room to creep forward.
        supported=std::min(supported,*turn);
      }
    }
    if (supported<clearance) {
      tyreLimit=rolling;
      clearance=supported;
      obstacle={};
    }
  }
  cursor_.obstacle=requested && clearance<horizon ? obstacle : VehicleObstruction{};
  // Routing via a polygon does not change the final stopping circle.
  const bool destination=use==VehiclePathUse::Destination || use==VehiclePathUse::PlannedDestination;
  if (IsChassis(motion_) && requested>0 && (point.marker || destination) &&
      !obstacle.unit && clearance<horizon && !cursor_.shunting) {
    const auto goal=point.CenterAt(state.pose.rotation);
    const auto p=state.pose.position;
    const double closeGap=stopGap+PhysicsWorld::TickSeconds*speed;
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
  // A car at rest cannot steer past the end of its supported lane.
  // Let the planner try another approach once the suspension settles.
  // Use the final braking reserve, including any close arrival allowance.
  if (tyreLimit && clearance<=reserve && !cursor_.shunting && !point.arc &&
      point.use!=VehiclePathUse::PullForward && speed<.1 && std::abs(state.linearVelocity.y)<.1 &&
      (world_.TickNumber()-cursor_.progressTick)*PhysicsWorld::TickSeconds>.25)
    return Stop(VehicleFollowStatus::Stalled);
  // Backed against a wall, the next shunt pulls forward on opposite
  // lock. A second post beside the steering axle can trap both ends.
  // Keep the straight exit for the planner while it is still supported.
  if (motion_==MotionKind::Wheeled && cursor_.shunting && point.marker && !point.arc &&
      obstacle.behind && obstacle.surface && !world_.IsTerrainSurface(obstacle.surface) &&
      speed<.15 && clearance<=reserve) {
    const double length=chassis_.SteeringWheelbase();
    // Lateral swing from yaw alone over one wheelbase at the new lock.
    const double swing=length*std::sin(std::tan(-steering*chassis_.SteeringLimit()));
    double space=0,exit=0;
    SurfaceId beside=0;
    if (swing && world_.ChassisHullClearance(vehicle_,{swing,0,0},slopeRadians_,space,nullptr,&beside) &&
        beside && beside!=obstacle.surface && !world_.IsTerrainSurface(beside) &&
        world_.ChassisHullClearance(vehicle_,length,slopeRadians_,exit) && exit>=length &&
        SupportedStepDistance(state,{0,0,1},length)>=length)
      return Stop(VehicleFollowStatus::Stalled);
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
  if (!Submit(target,steering,sideTarget)) return Stop(VehicleFollowStatus::Invalid);
  if (submitted) *submitted={target,steering,sideTarget};
  return cursor_.status;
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
// The live tyre footprint can span two grades. A static spawn on
// either face in isolation need not be possible at the current heading.
bool GroundVehicleFollower::FitsLoadedTyres(const Pose& pose,double ride,double tolerance) const {
  const auto up=RotateVector(pose.rotation,{0,1,0});
  if (up.y<std::cos(slopeRadians_)) return false;
  std::vector<Point3> contacts;
  for (const auto& wheel:wheels_) if (wheel.bearing) {
    if (!world_.IsTerrainSurface(wheel.surface) || wheel.contactNormal.y<=0) return false;
    const auto c=wheel.contactPoint,p=pose.position;
    const Point3 arm{c.x-p.x,c.y-p.y,c.z-p.z};
    // Measure the distance along the suspension axis, not world Y.
    const double height=-(arm.x*up.x+arm.y*up.y+arm.z*up.z);
    if (std::abs(height-ride)>tolerance) return false;
    contacts.push_back(arm);
  }
  return SupportsProjectedCenter(std::move(contacts));
}

bool GroundVehicleFollower::FitsTerrainStance(const VehiclePathPoint& point,const Pose& pose) const {
  const bool wheeled=motion_==MotionKind::Wheeled;
  if (!point.terrainOnly || point.requiredSurface || !point.marker ||
      (point.use!=VehiclePathUse::Destination && !(wheeled && point.use==VehiclePathUse::PlannedDestination))) return false;
  // Preserve explicit heights and non-standard offsets.
  const double ride=point.marker->localOffsetToCenter.y;
  double floor=0;
  if (!SampleTerrainHeight(world_.Definition()->terrain,point.center.x,point.center.z,floor) ||
      std::abs(point.center.y-ride-floor)>PhysicsWorld::ContactSkin) return false;
  const double neutral=chassis_.suspensionMaximum-chassis_.restCompression;
  for (const auto& axle:chassis_.axles)
    if (std::abs(neutral+axle.radius-axle.attachment.y-ride)>PhysicsWorld::ContactSkin) return false;
  if (wheeled && FitsLoadedTyres(pose,ride,point.verticalTolerance)) return true;
  // A track spanning uneven ground need not rest on every roller.
  // The caller checks that the loaded polygon carries the mass centre.
  // All the springs have equal stiffness, so compare their mean loaded
  // deflection with the normal ride position, along the suspension axis.
  if (motion_==MotionKind::Tracked && !chassis_.articulatedPads) {
    const double minimumUp=std::cos(slopeRadians_);
    // One belt can ride a steep bank while the other is on flatter
    // ground. Check the loaded footprint as a whole, keeping
    // every reaction upward and the chassis itself within its limit.
    double displacement=0,upSum=0;
    unsigned count=0;
    const bool stable=RotateVector(pose.rotation,{0,1,0}).y>=minimumUp;
    for (const auto& wheel:wheels_) if (wheel.bearing) {
      if (!world_.IsTerrainSurface(wheel.surface) || wheel.contactNormal.y<=0) return false;
      upSum+=wheel.contactNormal.y;
      displacement+=wheel.suspensionLength-neutral;
      ++count;
    }
    if (stable && count && upSum>=count*minimumUp &&
        std::abs(displacement)<=count*point.verticalTolerance) return true;
  }

  // A long chassis can also bridge a hollow in static equilibrium.
  if (point.use!=VehiclePathUse::Destination) return false;
  const auto forward=RotateVector(pose.rotation,{0,0,1});
  const double half=.5*std::atan2(forward.x,forward.z);
  SpawnRequest probe;
  probe.pose={pose.position,{0,std::sin(half),0,std::cos(half)}};
  if (!world_.ReadDefinition(vehicle_,probe.body)) return false;
  if (!world_.SelectGroundLayer(probe,true)) return false;
  const auto fit=world_.CheckPlacement(probe);
  return fit.status==SpawnStatus::Created && world_.IsTerrainSurface(fit.surface) &&
      std::abs(fit.pose.position.y-pose.position.y)<=point.verticalTolerance;
}
GroundVehicleFollower::ArrivalSupport GroundVehicleFollower::CheckArrivalSupport(
    const VehiclePathPoint& point,const BodyState& state,double targetHeight) {
  const auto up=chassis_.uprightOnFeet ? RotateVector(state.pose.rotation,{0,1,0}) : Point3{0,1,0};
  const bool heightFits=point.FitsArrivalHeight(world_.Definition()->terrain,state.pose.position,targetHeight,up);
  if (!heightFits && (!IsChassis(motion_) || chassis_.articulatedPads || chassis_.stanceLeanRadians)) return ArrivalSupport::Missing;
  const auto allowed=[&](SurfaceId id) {
    return id && (!point.requiredSurface || id==point.requiredSurface) &&
        (!point.terrainOnly || world_.IsTerrainSurface(id));
  };
  if (motion_==MotionKind::Drum) {
    std::array<DrumSupport,2> supports;
    if (!world_.ReadDrumSupports(vehicle_,supports)) return ArrivalSupport::Missing;
    const bool stable=std::all_of(supports.begin(),supports.end(),[&](const auto& contact) {
      return allowed(contact.lowestId) && allowed(contact.highestId);
    });
    return stable ? ArrivalSupport::Ready : ArrivalSupport::Missing;
  }
  if (!world_.ReadWheels(vehicle_,wheels_)) return ArrivalSupport::Missing;
  std::vector<Point3> supports;
  std::array<bool,2> bearingSide{};
  double lowest=std::numeric_limits<double>::infinity(),highest=-lowest;
  bool onLayer=false,otherLayer=false;
  for (std::size_t i=0;i<wheels_.size();++i) {
    const auto& wheel=wheels_[i];
    if (!wheel.bearing) continue;
    if (!wheel.surface) return ArrivalSupport::Missing;
    if (allowed(wheel.surface)) onLayer=true;
    else otherLayer=true;
    lowest=std::min(lowest,wheel.contactPoint.y);
    highest=std::max(highest,wheel.contactPoint.y);
    bearingSide[i%2]=true;
    supports.push_back(wheel.forceArm);
  }
  const bool belt=motion_==MotionKind::Tracked && !chassis_.articulatedPads;
  // A walker can straddle the seam at a body-centred order as well as a model marker.
  const bool joint=heightFits && point.requiredSurface && (point.marker || chassis_.uprightOnFeet) && !point.arc &&
      (point.use==VehiclePathUse::Destination || point.use==VehiclePathUse::PlannedDestination);
  const auto feetLoaded=[&]() {
    const auto q=state.pose.rotation;
    FootStance stance;
    const double minimumUp=std::cos(slopeRadians_);
    for (const auto& foot:wheels_) if (foot.bearing && foot.contactNormal.y>=minimumUp) {
      const auto local=RotateVector({-q.x,-q.y,-q.z,q.w},foot.forceArm);
      stance.Include(local.x,local.z);
    }
    return stance.SpansBody() && 1-2*(q.x*q.x+q.z*q.z)>=minimumUp;
  };
  if (!onLayer) {
    // A short footprint can enter the disc before reaching the next slab.
    // Verify the exit at the goal. Only loaded contacts can finish the step.
    if (!joint || !otherLayer) return ArrivalSupport::Missing;
    const bool stable=chassis_.uprightOnFeet ? feetLoaded() : belt && SupportsProjectedCenter(std::move(supports));
    if (!stable) return ArrivalSupport::Missing;
    const auto p=point.marker ? point.marker->position : point.center;
    double height=0;
    if (world_.SampleDriveSurface(p.x,p.z,lowest-.02,highest+.02,height,nullptr,point.requiredSurface) ||
        SampleDeckJoint(world_,p.x,p.z,lowest-.02,highest+.02,std::cos(slopeRadians_),point.requiredSurface))
      return ArrivalSupport::Approach;
    return ArrivalSupport::Missing;
  }
  if (otherLayer) {
    // At a road joint, axles can carry weight on different native bodies.
    // Confirm the course layer under the mass centre at the loaded deck.
    double height=0;
    SurfaceId center=0;
    const auto p=state.pose.position;
    const bool underCenter=world_.SampleDriveSurface(p.x,p.z,lowest-.02,highest+.02,height,&center);
    if (!underCenter || !allowed(center)) {
      // Loaded feet or axles straddle a joint. Keep advancing inside
      // the disc, but require the centre to cross before arrival.
      if (!joint) return ArrivalSupport::Missing;
      if (chassis_.uprightOnFeet && feetLoaded()) {
        // A walker can travel along a seam with a foot on either side.
        if (SampleDeckJoint(world_,p.x,p.z,lowest-.02,highest+.02,std::cos(slopeRadians_),point.requiredSurface))
          return ArrivalSupport::Ready;
        if (underCenter || SampleDeckJoint(world_,p.x,p.z,lowest-.02,highest+.02,std::cos(slopeRadians_)))
          return ArrivalSupport::Approach;
      }
      if (underCenter && (motion_==MotionKind::Wheeled || belt) && SupportsProjectedCenter(std::move(supports)))
        return ArrivalSupport::Approach;
      return ArrivalSupport::Missing;
    }
  }
  if (chassis_.uprightOnFeet) return feetLoaded() ? ArrivalSupport::Ready : ArrivalSupport::Missing;
  if (chassis_.stanceLeanRadians) {
    // The native balance constraint can brace a walker on two feet across
    // a crest. Static placement still requires a support polygon.
    const auto q=state.pose.rotation;
    const double upY=1-2*(q.x*q.x+q.z*q.z);
    return bearingSide[0] && bearingSide[1] && upY>0 &&
        upY>=std::cos(slopeRadians_+*chassis_.stanceLeanRadians) ? ArrivalSupport::Ready : ArrivalSupport::Missing;
  }
  return SupportsProjectedCenter(std::move(supports)) &&
      (heightFits || FitsTerrainStance(point,state.pose)) ?
      ArrivalSupport::Ready : ArrivalSupport::Missing;
}
bool GroundVehicleFollower::AtDestination() {
  BodyState state;
  if (cursor_.status!=VehicleFollowStatus::Arrived || !world_.Read(vehicle_,state)) return false;
  const auto& point=path_->back();
  const auto goal=point.CenterAt(state.pose.rotation),p=state.pose.position;
  const auto y=point.ArrivalHeight(world_.Definition()->terrain,goal);
  return y && std::hypot(p.x-goal.x,p.z-goal.z)<=point.radius &&
      CheckArrivalSupport(point,state,*y)==ArrivalSupport::Ready;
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
std::optional<std::size_t> GroundVehicleFollower::WalkerSpurExit(const std::vector<Point3>& course,
    std::size_t previous,std::size_t entry,std::optional<std::size_t> repeat) const {
  if (!chassis_.articulatedPads || previous>=course.size() || entry>=course.size() || cursor_.next>=path_->size())
    return {};
  const auto advance=[&](std::size_t i) { return i+1<course.size() ? i+1 : repeat.value_or(course.size()); };
  const auto first=advance(entry);
  if (first>=course.size()) return {};
  const auto gate=course[entry],step=course[first];
  const double dx=step.x-gate.x,dz=step.z-gate.z,length=std::hypot(dx,dz);
  if (length<.01) return {};
  const auto lateral=[&](Point3 p) { return std::abs((p.x-gate.x)*dz-(p.z-gate.z)*dx)/length; };
  // Only queue on the approach outside the lane. Stopping a walker
  // already on the shared straight would trap the returning driver.
  if (lateral(course[previous])<=2*turnClearance_) return {};
  double farthest=0;
  for (auto i=first; i<course.size() && i!=entry; i=advance(i)) {
    const auto p=course[i];
    if (lateral(p)>turnClearance_) return {};
    const double along=((p.x-gate.x)*dx+(p.z-gate.z)*dz)/length;
    if (along<0) return {};
    if (farthest-along>2*turnClearance_ && along<=2*turnClearance_) {
      // A bend on an out-and-back route can look like a fork. If the
      // exit heads back towards the queue, waiting here blocks it too.
      const auto after=advance(i);
      if (after>=course.size() || after==entry ||
          std::abs(p.y-gate.y)>(*path_)[cursor_.next].verticalTolerance) return {};
      const auto approach=course[previous],departure=course[after];
      const double toward=(approach.x-gate.x)*(departure.x-p.x)+(approach.z-gate.z)*(departure.z-p.z);
      if (toward>0 || std::hypot(departure.x-p.x,departure.z-p.z)<.01) return {};
      return i;
    }
    farthest=std::max(farthest,along);
    if (repeat && i+1==course.size() && *repeat>entry) break;
  }
  return {};
}

bool GroundVehicleFollower::WaitAtSpur(Point3 entry,const GroundVehicleFollower& other,bool inside) const {
  if (cursor_.status!=VehicleFollowStatus::Driving || other.cursor_.status!=VehicleFollowStatus::Driving ||
      !chassis_.articulatedPads || !other.chassis_.articulatedPads) return false;
  BodyState state;
  if (!world_.Read(vehicle_,state)) return false;
  const auto distance=[&](Point3 p) { return std::hypot(entry.x-p.x,entry.z-p.z); };
  double gap=distance(state.pose.position);
  if (!inside) {
    BodyState ahead;
    if (!world_.Read(other.vehicle_,ahead)) return false;
    gap-=distance(ahead.pose.position);
    if (gap<0 || (gap==0 && vehicle_.unit<other.vehicle_.unit)) return false;
  }
  // Leave room to turn at the fork, or to stop from the actual arrival
  // speed. Using the cruise limit here can fill the entire approach.
  const auto v=state.linearVelocity;
  const double braking=(v.x*v.x+v.z*v.z)/(2*brakeAcceleration_);
  return gap<=turnClearance_+other.turnClearance_+std::max(turnClearance_,braking)+.35;
}

namespace {
// The fitted approach centres can differ. Both drivers must order the
// queue by the same authored marker, including on a reversing bypass.
bool NearerToMarker(Point3 marker,Point3 a,UnitId first,Point3 b,UnitId second) {
  const auto key=[&](Point3 p,UnitId id) {
    return std::pair{std::hypot(p.x-marker.x,p.z-marker.z),id};
  };
  return key(a,first)<key(b,second);
}
// Leave one wheel response interval before braking at the road rate.
double StoppingSpeed(double distance,double brakes) {
  const double a=std::min(roadBrakingDeceleration,brakes);
  const double lag=a*ChassisProfile::WheelVelocityResponseSeconds;
  return std::sqrt(lag*lag+2*a*distance)-lag;
}
}
std::optional<double> GroundVehicleFollower::TurnSpeedLimit(double distance) const {
  // A binary brake at v²/2a would release as soon as the tyres slowed.
  if (distance<=brakingGap) return 0.;
  const double limit=StoppingSpeed(distance-stopGap,brakeAcceleration_);
  if (limit>=std::min(cruise_,chassis_.speed)) return {};
  return limit;
}
std::optional<double> GroundVehicleFollower::MergeSpeedLimit(BodyHandle leader,Point3 from,
    Point3 marker,Point3 exit,bool leaving) const {
  if (motion_!=MotionKind::Wheeled || cursor_.status!=VehicleFollowStatus::Driving ||
      leader.unit==vehicle_.unit) return {};
  // The two approaches can converge from opposite sides of the road.
  // Reserve reversing room before either bumper can see the other.
  const double dx=marker.x-from.x,dz=marker.z-from.z,ex=exit.x-marker.x,ez=exit.z-marker.z;
  // For a return down the same lane a stopped follower would occupy
  // the exit. Leave such hairpins to the dedicated turnback manoeuvre.
  if (dx*ex+dz*ez<=-.5*std::hypot(dx,dz)*std::hypot(ex,ez)) return {};
  BodyState state,ahead;
  if (!world_.Read(vehicle_,state) || !world_.Read(leader,ahead)) return {};
  const auto p=state.pose.position,q=ahead.pose.position;
  if ((p.x-marker.x)*dx+(p.z-marker.z)*dz>=0) return {};
  const double gap=std::hypot(p.x-marker.x,p.z-marker.z);
  const double remaining=std::hypot(q.x-marker.x,q.z-marker.z);
  // The chassis still occupies the turn while the driver replans.
  BodyDefinition body;
  if (!world_.ReadDefinition(leader,body) || body.motion!=MotionKind::Wheeled) return {};
  const auto bounds=GroundVehicleBounds(body);
  if (!bounds) return {};
  const double room=turnClearance_+CornerRadius(*bounds)+body.chassis.MinimumTurnRadius();
  if (!leaving) {
    if (remaining>room || !NearerToMarker(marker,q,leader.unit,p,vehicle_.unit)) return {};
  } else if (remaining>room) {
    // Backing out of the junction crosses the radius in the wrong
    // direction. The driver still needs the approach to finish its turn.
    if ((q.x-marker.x)*ex+(q.z-marker.z)*ez>=0) {
      // A car can cross the exit plane while swinging back into the turn.
      const auto v=ahead.linearVelocity;
      const double closing=((marker.x-q.x)*v.x+(marker.z-q.z)*v.z)/remaining;
      if (closing<=StoppingSpeed(remaining-room,body.chassis.brakeAcceleration)) return {};
    } else {
      // A wide bypass can clear the entire approach on either side.
      const double x=p.x-marker.x,z=p.z-marker.z;
      const double t=std::clamp(((q.x-marker.x)*x+(q.z-marker.z)*z)/(gap*gap),0.,1.);
      if (std::hypot(q.x-marker.x-t*x,q.z-marker.z-t*z)>room) return {};
    }
  }
  return TurnSpeedLimit(gap-room);
}

std::optional<double> GroundVehicleFollower::TurnbackSpeedLimit(BodyHandle leader,Point3 gate,bool leaving) const {
  if (motion_!=MotionKind::Wheeled || cursor_.status!=VehicleFollowStatus::Driving ||
      leader.unit==vehicle_.unit || cursor_.repeating) return {};
  // A bypass can reach a through marker from the far side. Its last
  // segment then doubles back across the departure, even on a straight patrol.
  auto i=cursor_.next;
  while (i<path_->size() && !(*path_)[i].marker) ++i;
  if (!i || i>=path_->size() || (*path_)[i-1].use!=VehiclePathUse::Transit) return {};
  const auto next=i+1<path_->size() ? i+1 : traversal_.repeatFrom.value_or(path_->size());
  if (next>=path_->size() || !(*path_)[next].marker) return {};
  const auto& marker=(*path_)[i];
  const auto turn=marker.center,a=(*path_)[i-1].center,b=(*path_)[next].center;
  const double dx=a.x-turn.x,dz=a.z-turn.z,ex=b.x-turn.x,ez=b.z-turn.z;
  const double approach=std::hypot(dx,dz),exit=std::hypot(ex,ez);
  if (approach<=marker.radius || exit<=marker.radius || dx*ex+dz*ez<.5*approach*exit) return {};

  BodyState state,ahead;
  if (!world_.Read(vehicle_,state) || !world_.Read(leader,ahead)) return {};
  // Waiting on the outgoing side would block the very exit we need to clear.
  const auto p=state.pose.position,q=ahead.pose.position;
  const double gap=std::hypot(p.x-turn.x,p.z-turn.z);
  const double room=2*turnClearance_+chassis_.MinimumTurnRadius();
  if ((p.x-turn.x)*ex+(p.z-turn.z)*ez>=0) return {};
  if (leaving ? std::hypot(q.x-turn.x,q.z-turn.z)>room : !NearerToMarker(gate,q,leader.unit,p,vehicle_.unit))
    return {};
  return TurnSpeedLimit(gap-room);
}

std::optional<VehicleRetreatLane> GroundVehicleFollower::RetreatLane(double bodyRadius,BodyHandle priority) const {
  if (motion_!=MotionKind::Wheeled || path_->empty() || path_->size()>2) return {};
  const auto& last=path_->back();
  if (path_->size()==1) {
    // Normal hull braking handles adjustments within the initial turning
    // envelope. Only hold the queue for a reverse into new space.
    if (cursor_.status!=VehicleFollowStatus::Driving ||
        std::hypot(last.center.x-start_.x,last.center.z-start_.z)<=turnClearance_) return {};
  }
  const bool arc=last.use==VehiclePathUse::ReverseArc && last.arc;
  if (!arc && last.use!=VehiclePathUse::Retreat) return {};
  auto corner=start_;
  if (path_->size()==2) {
    const auto& first=path_->front();
    if (!arc || first.use!=VehiclePathUse::ReverseArc || !first.arc || first.arc->curvature!=0) return {};
    corner=first.center;
  }
  BodyState state;
  GroundObstacle footprint,traffic;
  if (!world_.Read(vehicle_,state) || !world_.ReadObstacle(vehicle_,footprint) || !world_.ReadObstacle(priority,traffic)) return {};
  double bulge=0;
  if (arc && last.arc->curvature!=0) {
    // The parking turn spans less than half a circle. Its chord and the
    // radius of the body centre give the sagitta even without a lead-in.
    const double axleZ=chassis_.axles[chassis_.trailingSupportAxles].attachment.z;
    const double radius=std::hypot(1/last.arc->curvature,axleZ);
    const double halfChord=.5*std::hypot(last.center.x-corner.x,last.center.z-corner.z);
    bulge=radius-std::sqrt(std::max(0.,radius*radius-halfChord*halfChord));
  }
  return VehicleRetreatLane{start_,corner,last.center,bodyRadius+bulge,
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
bool GroundVehicleFollower::HasStraightFinish(const BodyState& state,const BodyDefinition& body) {
  // Only an initial run of unpinned mesh corners can be redundant. A script
  // marker, fitted manoeuvre or loop still owns every one of its waypoints.
  if ((motion_!=MotionKind::Wheeled && motion_!=MotionKind::Tracked) || chassis_.articulatedPads ||
      traversal_.repeatFrom || cursor_.next+1>=path_->size()) return false;
  const auto& stop=path_->back();
  if (stop.use!=VehiclePathUse::PlannedDestination || stop.arc || stop.step) return false;
  for (auto i=cursor_.next;i+1<path_->size();++i) {
    const auto& p=(*path_)[i];
    if (p.use!=VehiclePathUse::Transit || p.marker || p.arc || p.step || p.requiredSurface || p.terrainOnly)
      return false;
  }
  return HasStraightLane(state,body,stop);
}
bool GroundVehicleFollower::CanApproachOffMesh(const PhysicsWorld& world,BodyHandle vehicle,
    const VehiclePathPoint& stop) {
  if (stop.terrainOnly==bool(stop.requiredSurface) || stop.step || stop.arc ||
      (stop.use!=VehiclePathUse::Destination && stop.use!=VehiclePathUse::PlannedDestination)) return false;
  if (stop.marker) {
    const auto offset=stop.marker->localOffsetToCenter;
    if (offset.x || offset.y || offset.z) return false;
  }
  BodyState state;
  BodyDefinition body;
  if (!world.Read(vehicle,state) || !world.ReadDefinition(vehicle,body) ||
      !IsChassis(body.motion) || body.chassis.articulatedPads) return false;
  VehicleDriveDemand demand;
  GroundVehicleFollower probe(world,vehicle,{stop},1.,{},state.pose.position,nullptr,&demand);
  if (!probe.Configure(body)) return false;
  const auto v=state.linearVelocity,w=state.angularVelocity;
  return RotateVector(state.pose.rotation,{0,1,0}).y>=std::cos(probe.slopeRadians_) &&
      std::hypot(v.x,v.y,v.z)<=.15 && std::hypot(w.x,w.y,w.z)*probe.turnClearance_<=.15 &&
      probe.HasStraightLane(state,body,stop);
}
bool GroundVehicleFollower::HasStraightLane(const BodyState& state,const BodyDefinition& body,
    const VehiclePathPoint& stop) {
  const auto q=state.pose.rotation;
  const auto a=state.pose.position,b=stop.CenterAt(q);
  const Quaternion local{-q.x,-q.y,-q.z,q.w};
  auto travel=RotateVector(local,{b.x-a.x,b.y-a.y,b.z-a.z});
  // The current heading must intersect the arrival disc. Only a short
  // lane is checked, once, before the first drive command.
  constexpr double margin=laneMargin;
  if (std::abs(travel.y)>margin) return HasGradedApproach(state,body,stop);
  if (travel.z<=stop.radius || travel.z>32 || std::abs(travel.x)>stop.radius) return false;
  // A new order can interrupt a moving patrol. Its momentum must still
  // point down this lane and leave room for one tick plus normal braking.
  const auto v=RotateVector(local,state.linearVelocity);
  const double speed=std::hypot(v.x,v.z);
  if (std::abs(state.angularVelocity.y)*turnClearance_>.15) return false;
  if (speed>.15) {
    const double braking=speed*speed/(2*std::min(approachDeceleration,brakeAcceleration_));
    if (v.z<=0 || std::abs(v.x*travel.z-v.z*travel.x)>margin*v.z ||
        braking+speed*PhysicsWorld::TickSeconds>travel.z-.5*stop.radius) return false;
  }
  travel.y=0;
  const double length=std::hypot(travel.x,travel.z);
  // Require both the current and aligned hulls to clear the entire lane.
  const Point3 direction{travel.x/length,0,travel.z/length};
  if (std::abs(travel.x)<=margin && FitsTrafficLane(world_,vehicle_,state.pose,travel,slopeRadians_,length))
    return SupportedStepDistance(state,direction,length,&stop)>=length;

  // A wall may prevent the hull reaching the centre even though it can
  // enter the circle. Only a stationary belt drive can trim its heading
  // in place. A traffic obstacle must keep the full approach margin.
  const auto w=state.angularVelocity;
  if (motion_!=MotionKind::Tracked || stop.marker || std::hypot(speed,v.y)>.15 ||
      std::hypot(w.x,w.y,w.z)*turnClearance_>.15 ||
      std::abs(std::atan2(travel.x,travel.z))*turnClearance_>brakingGap) return false;
  const double enter=length-stop.radius;
  if (enter<=margin || stop.radius<=2*stopGap) return false;
  double room=0;
  SurfaceId wall=0;
  UnitId peer=0;
  if (!world_.ChassisHullClearance(vehicle_,travel,slopeRadians_,room,&peer,&wall,nullptr,nullptr,margin) ||
      peer || !wall || room<enter-margin || room>=length || world_.IsTerrainSurface(wall)) return false;
  const double reach=enter+stopGap;
  const double prefix=enter-margin;
  const Point3 approach{direction.x*prefix,0,direction.z*prefix};
  const Point3 lane{direction.x*reach,0,direction.z*reach};
  return FitsTrafficLane(world_,vehicle_,state.pose,approach,slopeRadians_,prefix) &&
      FitsTrafficLane(world_,vehicle_,state.pose,lane,slopeRadians_,reach,stopGap) &&
      SupportedStepDistance(state,direction,reach,&stop)>=reach;
}
bool GroundVehicleFollower::HasClearApproach(const VehiclePathPoint& point) {
  if (motion_!=MotionKind::Wheeled || !point.marker || point.arc) return false;
  BodyState state;
  if (!world_.Read(vehicle_,state)) return false;
  const auto p=state.pose.position;
  const auto q=state.pose.rotation;
  const auto end=point.CenterAt(q);
  auto travel=RotateVector({-q.x,-q.y,-q.z,q.w},{end.x-p.x,end.y-p.y,end.z-p.z});
  travel.y=0;
  const double distance=std::hypot(travel.x,travel.z);
  // Only discard a bypass for a forward leg within steering lock. Check
  // every tyre as well as the hull, leaving the same tracking margin as
  // the arc planner. The driver still steers and brakes on every tick.
  if (distance<=point.radius || travel.z<distance*std::cos(chassis_.SteeringLimit())) return false;
  if (!FitsTrafficLane(world_,vehicle_,state.pose,travel,slopeRadians_,
      std::max(2*turnClearance_,chassis_.MinimumTurnRadius()))) return false;
  return SupportedStepDistance(state,{travel.x/distance,0,travel.z/distance},distance,&point)>=distance;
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
    if (y && CheckArrivalSupport(point,state,*y)==ArrivalSupport::Ready) {
      if (std::hypot(state.linearVelocity.x,state.linearVelocity.z)>.05) return Hold();
      cursor_.previous=cursor_.next++;
      return Stop(VehicleFollowStatus::Arrived);
    }
  }
  return Update();
}
VehicleFollowStatus GroundVehicleFollower::Update(std::optional<WalkerAim> weaponAim,std::optional<double> turnLimit,
    RecordedLeg* recorded) {
  using Decision=RecordedLeg::Decision;
  if (recorded) { recorded->decision=Decision::NoMatch; recorded->phase=0; }
  if (turnLimit && (motion_!=MotionKind::Wheeled || !std::isfinite(*turnLimit) || *turnLimit<0))
    return Stop(VehicleFollowStatus::Invalid);
  if (weaponAim && (!chassis_.articulatedPads || !std::isfinite(weaponAim->steering) || std::abs(weaponAim->steering)>1))
    return Stop(VehicleFollowStatus::Invalid);
  if (weaponAim && weaponAim->holdPosition) return Hold(weaponAim->steering);
  if (turnLimit==0.) return Hold();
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
  const auto drive=[&](double target,double steering,double lateral=0.) {
    if (turnLimit) target=std::clamp(target,-*turnLimit,*turnLimit);
    return Drive(state,target,steering,speed,lateral);
  };
  bool passedTurn=false;
  if (!last && motion_!=MotionKind::Drum && point.use==VehiclePathUse::Transit && distance<=halfWidth_) {
    // A funnel corner guides the centerline. Once the body straddles the
    // corner and its center enters the outgoing segment, follow that segment.
    const auto next=(*path_)[cursor_.next+1].center;
    passedTurn=(p.x-goal.x)*(next.x-goal.x)+(p.z-goal.z)*(next.z-goal.z)>0;
  }
  const bool changeGear=!last && point.arc && (*path_)[cursor_.next+1].arc &&
      point.use!=(*path_)[cursor_.next+1].use;
  // Entering a turn's capture disc early leaves a heading error that
  // grows on the reverse leg. Brake for the tangent at the gear change
  // while preserving the lateral tolerance of the axle target.
  double brakingRoom=distance-.5*point.radius;
  bool finishTurn=false;
  if (changeGear && point.arc->curvature!=0.) {
    const double a=point.arc->heading;
    const double along=(goal.x-p.x)*std::sin(a)+(goal.z-p.z)*std::cos(a);
    const double remaining=point.use==VehiclePathUse::ReverseArc ? -along : along;
    const double braking=.5*speed*speed/brakeAcceleration_+speed*PhysicsWorld::TickSeconds;
    finishTurn=remaining>std::max(.02,braking);
    brakingRoom=std::max(.01,remaining);
  }
  if ((distance<=point.radius && !finishTurn) || passedTurn) {
    const auto targetY=point.ArrivalHeight(world_.Definition()->terrain,goal);
    if (!targetY) return Stop(VehicleFollowStatus::Invalid);
    const auto support=CheckArrivalSupport(point,state,*targetY);
    if (support==ArrivalSupport::Ready) {
      const bool terminal=last && !traversal_.repeatFrom;
      // Belts and articulated feet can both pitch the hull into the disc
      // under braking, then rebound. Upright walkers settle separately below.
      // While still closing, brake towards the same half-radius used on
      // approach. Never restart a stopped vehicle to use up this margin.
      if (terminal && speed>.15 && !point.marker && motion_==MotionKind::Tracked && !chassis_.uprightOnFeet) {
        const auto front=RotateVector(state.pose.rotation,{0,0,1});
        const auto v=state.linearVelocity;
        const double along=(goal.x-p.x)*front.x+(goal.z-p.z)*front.z;
        const double closing=v.x*front.x+v.z*front.z;
        if (std::abs(along)>.5*point.radius && along*closing>0) {
          constexpr double approachSeconds=1.;
          const double gear=along<0 ? chassis_.reverseSpeed : cruise_;
          const double target=std::min({std::abs(along)/approachSeconds,std::abs(closing),cruise_,gear});
          if (target>0) return drive(std::copysign(target,along),0);
        }
      }
      // A temporary stop to change gear or plan a turn is not a
      // parking order. Preserve its handoff pose for the next manoeuvre.
      const bool parking=point.use==VehiclePathUse::Destination || point.use==VehiclePathUse::PlannedDestination;
      const bool settling=terminal && (motion_==MotionKind::Wheeled
          ? parking && !SuspensionSettled(chassis_,state,wheels_)
          : chassis_.uprightOnFeet && speed*ChassisProfile::PadVelocityResponseSeconds>point.radius-distance);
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
      if (motion_==MotionKind::Tracked) cursor_.markerBias=0;
      cursor_.bestDistance=std::numeric_limits<double>::infinity();
      cursor_.progressTick=now;
      return cursor_.status;
    }
    if (support==ArrivalSupport::Approach) {
      // Inside the disc a turn could swing the chassis out of it. Advance
      // straight only up to the closest point, with the usual road checks.
      const auto forward=RotateVector(state.pose.rotation,{0,0,1});
      double along=(goal.x-p.x)*forward.x+(goal.z-p.z)*forward.z;
      if (motion_==MotionKind::Tracked) {
        // A pitched chassis can place its marker exactly at the joint
        // with the mass centre still on the approach surface. Use the
        // remaining space in the disc towards the loaded exit stations.
        double bias=0;
        for (const auto& wheel:wheels_) if (wheel.bearing && wheel.surface==point.requiredSurface)
          bias+=wheel.forceArm.x*forward.x+wheel.forceArm.z*forward.z;
        const double lateral=(goal.x-p.x)*forward.z-(goal.z-p.z)*forward.x;
        const double room=std::sqrt(std::max(0.,point.radius*point.radius-lateral*lateral));
        if (bias!=0) along+=std::copysign(.5*room,bias);
      }
      if (std::abs(along)>PhysicsWorld::ContactSkin) {
        const double limit=std::sqrt(2*std::min(approachDeceleration,brakeAcceleration_)*std::abs(along));
        constexpr double approachSeconds=1.;
        const double gear=along<0 ? chassis_.reverseSpeed : chassis_.speed;
        const double target=std::min({std::abs(along)/approachSeconds,limit,cruise_,gear});
        return drive(std::copysign(target,along),0);
      }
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
  // The detour into the first repeated marker is outside the loop.
  // On later laps the walker approaches it directly from the last marker.
  const bool loopEntry=cursor_.repeating && cursor_.next==traversal_.repeatFrom &&
      point.use==VehiclePathUse::PlannedDestination;
  if (cursor_.checkDeparture && chassis_.articulatedPads && point.marker && !plannedStep &&
      (point.use==VehiclePathUse::Destination || loopEntry) &&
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
    return drive(gain*(x*fx+z*fz)/horizontal,steering,gain*(x*fz-z*fx)/horizontal);
  }
  // The motor controls speed along the road. Using horizontal distance
  // leaves a little margin for brake response on a descent.
  const auto availableBraking=[&](bool reverse) {
    return motion_==MotionKind::Wheeled ? world_.WheelBrakingDeceleration(vehicle_,reverse) : approachDeceleration;
  };
  if (point.use==VehiclePathUse::Retreat || point.use==VehiclePathUse::PullForward) {
    const double deceleration=std::min(approachDeceleration,availableBraking(point.use==VehiclePathUse::Retreat));
    const double limit=std::min(2.,std::sqrt(2*deceleration*(distance-.5*point.radius)));
    return drive(point.use==VehiclePathUse::Retreat ? -limit : limit,0);
  }
  if (turnRate_) {
    if (weaponAim) {
      const double gain=std::min(1.,cruise_/distance);
      return drive(gain*ahead,weaponAim->steering,gain*side);
    }
    const double angle=std::atan2(side,ahead);
    const double limit=std::sqrt(2*std::min(approachDeceleration,brakeAcceleration_)*(distance-.5*point.radius));
    bool swimming=false;
    const bool onTracks=motion_==MotionKind::Tracked && !chassis_.articulatedPads &&
        (!amphibious_ || (world_.ReadSwimming(vehicle_,swimming) && !swimming));
    const bool backing=onTracks && !point.marker && (cursor_.reverseForClearance ||
        (!cursor_.shunting && ShorterInReverse(chassis_,cruise_,distance,angle)));
    double headingError=backing ? std::atan2(-side,-ahead) : angle;
    // A long diagonal retreat is checked as a straight lane. Aiming only
    // at its end cuts across the lane and leaves the nose facing traffic.
    // Follow the line half a wheelbase ahead in reverse, then the berth.
    if (backing && !cursor_.previous && !point.marker && point.use==VehiclePathUse::Destination) {
      const double dx=goal.x-start_.x,dz=goal.z-start_.z,length=std::hypot(dx,dz);
      const double lead=.5*chassis_.SteeringWheelbase();
      if (length>lead) {
        const double tx=dx/length,tz=dz/length;
        const double beyond=gx*tx+gz*tz-lead;
        if (beyond>0) {
          const double x=gx-beyond*tx,z=gz-beyond*tz;
          headingError=std::atan2(z*fx-x*fz,-x*fx-z*fz);
        }
      }
    }
    // Only the bearing changes. The original marker and its loaded
    // support still own arrival, including on the lap after a restore.
    if (onTracks && point.marker && cursor_.markerBias!=0) {
      const auto from=cursor_.previous ? (*path_)[*cursor_.previous].center : start_;
      const double dx=point.center.x-from.x,dz=point.center.z-from.z;
      const double length=std::hypot(dx,dz);
      if (!length) return Stop(VehicleFollowStatus::Invalid);
      const double scale=point.radius*cursor_.markerBias/length;
      const double x=gx+scale*dz,z=gz-scale*dx;
      headingError=std::atan2(x*fz-z*fx,x*fx+z*fz);
    }
    // The line of travel can still enter the marker disc even when
    // the bearing of its centre has already swung outside the rolling
    // cone. Do not start a pivot in the last part of such an approach.
    const bool intersects=onTracks && point.marker && point.terrainOnly &&
        ahead>0 && std::abs(side)<point.radius;
    bool pivot=!intersects && std::abs(headingError)>.45;
    if (motion_==MotionKind::Tracked && !chassis_.articulatedPads && cursor_.shunting) {
      if (cursor_.bestShuntError>0) return drive(PivotDepartureSpeed(state),0);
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
        return drive(gain*ahead,0,gain*side);
      }
    }
    // With both belts rolling, their speed difference is twice the
    // yaw rate times the sprocket offset. On wide chassis this limits
    // the available steering response well below the pivot rate.
    double rate=turnRate_;
    if (onTracks && !pivot && !cursor_.shunting) {
      const double travel=backing ? std::min(cruise_,chassis_.reverseSpeed) : cruise_;
      const double rolling=ChassisProfile::TrackSpeedSplit*travel/chassis_.axles.back().attachment.x;
      if (rolling>0) rate=std::min(rate,rolling);
    }
    const double steer=std::clamp(2*headingError/rate,-1.,1.);
    // A walker can take steps throughout a U-turn. While braking it
    // may still be getting farther from the next marker. Count a new
    // best heading just as for a stationary pivot.
    if (pivot && std::abs(headingError)+.04<cursor_.bestPivotError) {
      cursor_.bestPivotError=std::abs(headingError);
      cursor_.progressTick=now;
    }
    // Follow a bend through its last leg without waiting for the torso
    // to turn. A lone destination leaves the approach free unless the
    // chassis has a dedicated strafe speed.
    const bool transitLeg=point.use==VehiclePathUse::Transit ||
        (cursor_.previous && (*path_)[*cursor_.previous].use==VehiclePathUse::Transit);
    if (chassis_.uprightOnFeet && (chassis_.strafeSpeed || transitLeg)) {
      const bool far=distance>turnClearance_+point.radius;
      double turn=far ? steer : 0.;
      double step=std::min({cruise_,limit,distance});
      // On a reversal, full stride and yaw compete for the same foot
      // traction. Brake the outgoing motion, then increase closing speed
      // by one pad response interval. Reserve half the deceleration for
      // translation when limiting the speed of the outside of the hull.
      if (!transitLeg && far && (pivot || std::abs(state.angularVelocity.y)*turnClearance_>.15)) {
        const double closing=(gx*state.linearVelocity.x+gz*state.linearVelocity.z)/distance;
        if (closing<-.15) return drive(0.,0.);
        step=std::min(step,std::max(0.,closing)+brakeAcceleration_*ChassisProfile::PadVelocityResponseSeconds);
        const double maxTurn=std::sqrt(brakeAcceleration_*std::abs(angle)/turnClearance_)/rate;
        turn=std::clamp(steer,-maxTurn,maxTurn);
      }
      const double gain=step/distance;
      return drive(gain*ahead,turn,gain*side);
    }
    const double cruise=backing ? -std::min({cruise_,chassis_.reverseSpeed,limit}) : std::min(cruise_,limit);
    double target=pivot ? 0. : cruise*std::cos(headingError);
    if (motion_==MotionKind::Drum && target>0) {
      std::array<DrumSupport,2> contacts;
      std::array<SupportDrum,2> drums;
      if (!world_.ReadDrumSupports(vehicle_,contacts,&drums)) return Stop(VehicleFollowStatus::Invalid);
      const double bend=std::max(contacts[0].normalChangePerMetre,contacts[1].normalChangePerMetre);
      if (bend>0) target=std::min(target,std::sqrt(crestAcceleration/bend));
      // The rear can still be climbing after the front has cleared a crest.
      // Follow the actual road under each drum even when the destination
      // itself requires bare terrain. Keep the contact limit above as well.
      for (const auto& d:drums) {
        const double step=std::clamp(d.radius,.5,2.);
        target=RoadSpeedAt(world_,state,target,false,{0,d.y-d.radius,d.z},step,step*std::tan(slopeRadians_));
      }
    }
    if (onTracks && target!=0)
      target=RoadSpeed(world_,chassis_,state,target,point.terrainOnly);
    return drive(target,backing && !pivot ? -steer : steer);
  }
  if (point.arc) {
    const bool reverse=point.use==VehiclePathUse::ReverseArc;
    const double deceleration=std::min(approachDeceleration,availableBraking(reverse));
    const double limit=std::min({cruise_,2.,std::sqrt(2*deceleration*brakingRoom)});
    const double curvature=CurvatureOnArc(*point.arc,state.pose,chassis_,reverse);
    const auto steer=SteeringForCurvature(chassis_,curvature);
    const bool stop=last ? !traversal_.repeatFrom :
        (*path_)[cursor_.next+1].use==(reverse ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc);
    // A downhill coast can carry the chassis out of the disc before it
    // comes to rest. Brake while there is still room for the gear change.
    const double rise=RotateVector(q,{0,0,reverse ? -1. : 1.}).y;
    if (stop && rise<0 && speed*speed>2*deceleration*brakingRoom)
      return Submit(0,steer) ? cursor_.status : Stop(VehicleFollowStatus::Invalid);
    return drive(reverse ? -limit : limit,steer);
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
  const double radius=chassis_.MinimumTurnRadius();
  const double required=std::min(std::abs(pursuit),std::abs(targetCurvature));
  const bool overLock=required*radius>1.05;
  const bool closeTurn=distance<2.5*radius;
  const bool corner=point.use==VehiclePathUse::Transit && !point.marker && !last;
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
      // A long cross street can start slightly behind the car. Avoid
      // reversing down the whole street if the faster forward gear
      // has a supported turn. Keep short manoeuvres and planned legs
      // under their existing gear rules.
      const bool crossStreet=point.use==VehiclePathUse::Destination && !closeTurn &&
          ahead>=-wheelbase && std::min(cruise_,chassis_.speed)>chassis_.reverseSpeed;
      const bool reverseBlocked=room(-1)<reach || (corner && overLock);
      if ((reverseBlocked || crossStreet) && room(1)>=reach &&
          (reverseBlocked || FitsLevelForwardTurn(world_,vehicle_,state.pose,std::atan2(side,ahead),point.terrainOnly)))
        cursor_.reverse=false;
    }
    cursor_.chooseGear=false;
  }
  const bool destination=last && !traversal_.repeatFrom && point.use==VehiclePathUse::Destination;
  const auto speedLimit=[&](double curvature,double available) {
    // Limit lateral acceleration in bends, and leave enough room to stop at the
    // final point. Native tyre/suspension contacts remain the sole source of motion.
    double limit=(std::min)(cruise_,std::sqrt(lateralAcceleration/(std::max)(.01,std::abs(curvature))));
    const double cornerSpeed=cursor_.repeating ? repeatSpeedSquared_[cursor_.next-*traversal_.repeatFrom] :
        cornerSpeedSquared_[cursor_.next];
    // On a descent the tyres already spend part of their grip holding speed.
    // Reserve one speed response interval T before the terminal stop:
    // v*T + v²/(2*a) <= room. Transit points retain their exit speed.
    const double deceleration=std::min(approachDeceleration,available);
    const double lag=motion_==MotionKind::Wheeled && destination && !cornerSpeed && available<brakeAcceleration_ ?
        deceleration*ChassisProfile::WheelVelocityResponseSeconds : 0.;
    limit=std::min(limit,std::sqrt(cornerSpeed+lag*lag+2*deceleration*std::max(0.,distance-.5*point.radius))-lag);
    limit=(std::min)(limit,cursor_.reverse ? chassis_.reverseSpeed : chassis_.speed);
    return limit;
  };
  // Replay only a forward cruise on the same directed road. The cursor,
  // physical acceptance, braking, suspension and sweeps remain live.
  if (recorded && recorded->lap && !turnLimit && !weaponAim && !cursor_.shunting && !cursor_.reverse &&
      motion_==MotionKind::Wheeled && !overLock && ahead>wheelbase && point.marker &&
      point.use==VehiclePathUse::Destination && !point.step && distance>point.radius+wheelbase) {
    if (const auto demand=recorded->lap->Find(world_,vehicle_,state,recorded->previous,recorded->next,wheels_)) {
      recorded->phase=demand->phase;
      recorded->decision=Decision::Fallback;
      const auto available=availableBraking(false);
      const auto k=std::abs(std::tan(demand->steering*chassis_.SteeringLimit())/wheelbase);
      if (available>=roadBrakingDeceleration && demand->speed<=speedLimit(k,available) &&
          world_.ClearRecordedRoad(vehicle_,std::max(speed,demand->speed),roadBrakingDeceleration)) {
        const double target=RoadSpeed(world_,chassis_,state,demand->speed,point.terrainOnly);
        if (target==demand->speed) {
          VehicleDriveDemand submitted;
          recorded->decision=Decision::Limited;
          const auto result=Drive(state,target,demand->steering,speed,0.,&submitted);
          if (result==VehicleFollowStatus::Driving && submitted.speed==target &&
              submitted.steering==demand->steering && !submitted.lateralSpeed)
            recorded->decision=Decision::Applied;
          return result;
        }
      }
    }
  }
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
  if (corner && !cursor_.reverse && !cursor_.shunting && ahead>0 && distance<wheelbase) {
    // Looking a long wheelbase beyond the corner can steer the whole body
    // past it. Keep the preview inside the same reach used by passedTurn.
    const auto dest=LookAhead(*path_,cursor_.next+1,goal,q,std::min(wheelbase-distance,halfWidth_));
    const double x=dest.x-p.x,z=dest.z-p.z;
    const double u=(x*fz-z*fx)/horizontal,v=(x*fx+z*fz)/horizontal;
    const double denominator=x*x+z*z+2*(armSide*u+armAhead*v);
    if (v>0 && denominator>.01) laneCurvature=2*u/denominator;
  }
  if ((corner || (destination && !point.marker)) && cursor_.reverse && !cursor_.shunting && ahead<0 && distance<=wheelbase) {
    // A straight reverse already crosses the disc if the lateral error
    // fits. Near the fixed axle the body centre can swing the other way.
    // Use the axle solution when it needs less lock and fits the steering.
    if (std::abs(side)<=point.radius) laneCurvature=0.;
    else if (std::abs(targetCurvature)*radius<=1. && std::abs(targetCurvature)<std::abs(pursuit))
      laneCurvature=targetCurvature;
  }
  // A feedback approach can change curvature as the car advances. Shunt
  // only when it saturates the steering and the fixed-axle arc cannot fit.
  const double alignment=(cursor_.reverse ? -ahead : ahead)/(std::max)(.01,distance);
  // In reverse the centreline through a close corner can miss the
  // turn even when the steering angle at the fixed axle looks small.
  const bool aligned=alignment>.65 && (std::abs(side)<point.radius*.6 ||
      (!(corner && cursor_.reverse) && required*radius<.75));
  if (laneCurvature || (cursor_.shunting && aligned && (corner || distance>=1.25*wheelbase))) cursor_.shunting=false;
  if (!laneCurvature && !cursor_.shunting && chassis_.reverseSpeed>0 && closeTurn &&
      (alignment<-.1 || (overLock && std::abs(side)>point.radius*.8))) {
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
    return drive(forward ? limit : -limit,aligned ? 0 : steering);
  }
  if (distance<2*radius) aim=goal;
  const double dx=aim.x-p.x,dz=aim.z-p.z;
  const double lateral=(dx*fz-dz*fx)/horizontal;
  const double curvature=laneCurvature.value_or(distance<2*radius ? pursuit : 2*lateral/(std::max)(.25,dx*dx+dz*dz));
  const double steer=SteeringForCurvature(chassis_,curvature);
  const double limit=speedLimit(curvature,availableBraking(cursor_.reverse));
  double target=cursor_.reverse ? -limit : limit;
  target=RoadSpeed(world_,chassis_,state,target,point.terrainOnly);
  return drive(target,steer);
}
}
