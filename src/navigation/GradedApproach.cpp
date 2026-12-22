#include "GroundVehicleFollower.h"
#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double laneMargin=.25;

// Fit changes in height, not absolute tyre positions. The real suspension
// already supplies the starting attitude, ride height and loaded footprint.
// The lowest plane above all samples is carried by a supporting triangle.
// A roller over a hollow need not stay loaded. At most 12 bearings.
struct GradeChange { double rise,bank,pitch; };
// X and Z are offsets from the mass centre. Y is the change in support height.
std::optional<GradeChange> SupportPlane(const std::vector<Point3>& lanes) {
  GradeChange best{std::numeric_limits<double>::infinity(),0,0};
  for (std::size_t i=0;i<lanes.size();++i) {
    const auto& p=lanes[i];
    for (auto j=i+1;j<lanes.size();++j) for (auto k=j+1;k<lanes.size();++k) {
      const auto& q=lanes[j];
      const auto& r=lanes[k];
      const double x=q.x-p.x,y=q.y-p.y,z=q.z-p.z;
      const double u=r.x-p.x,v=r.y-p.y,w=r.z-p.z;
      const double det=x*w-z*u;
      if (std::abs(det)<1e-8) continue;
      const double bank=(y*w-v*z)/det,pitch=(x*v-u*y)/det;
      const double rise=p.y-bank*p.x-pitch*p.z;
      if (rise>=best.rise || std::any_of(lanes.begin(),lanes.end(),[&](const Point3& s) {
        return s.y>rise+bank*s.x+pitch*s.z+1e-6;
      })) continue;
      best={rise,bank,pitch};
    }
  }
  if (!std::isfinite(best.rise)) return {};
  return best;
}

// Sweep using the same road, wall, tyre and traffic filters as the live
// drive. Inflate for both rotation about the midpoint attitude and the
// difference between a tangent sweep and the actual change in height.
bool ClearSegment(const PhysicsWorld& world,BodyHandle vehicle,double slope,double radius,
    const Pose& from,const Pose& to) {
  const auto a=from.rotation,b=to.rotation;
  const double sign=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w<0 ? -1. : 1.;
  const auto square=[](double v){return v*v;};
  const double chord=std::sqrt(square(a.x-sign*b.x)+square(a.y-sign*b.y)+
      square(a.z-sign*b.z)+square(a.w-sign*b.w));
  const Pose mid{from.position,InterpolateRotation(a,b,.5)};
  const auto f=RotateVector(mid.rotation,{0,0,1});
  const double dx=to.position.x-from.position.x,dy=to.position.y-from.position.y,dz=to.position.z-from.position.z;
  const double reach=dx*f.x+dy*f.y+dz*f.z;
  const double offset=std::hypot(dx-f.x*reach,dy-f.y*reach,dz-f.z*reach);
  double room=0;
  return reach>0 && world.ChassisHullClearance(vehicle,{0,0,reach},slope,room,nullptr,nullptr,nullptr,
      &mid,laneMargin+radius*chord+offset) && room>=reach;
}
}

void GroundVehicleFollower::ArrivalLayer::Include(const PhysicsWorld& world,const VehiclePathPoint& goal,
    double x,double z,double floor) {
  if (!goal.requiredSurface && !goal.terrainOnly) return;
  if (!onLayer && !acrossJoint) lowest=highest=floor;
  lowest=std::min(lowest,floor);
  highest=std::max(highest,floor);
  double y=0;
  if (world.SampleDriveSurface(x,z,floor-.02,floor+.02,y,nullptr,goal.requiredSurface,goal.terrainOnly))
    onLayer=true;
  else acrossJoint=true;
}

// A chassis can span several adjoining slabs. As at arrival, require a
// projected bearing and the centre on the chosen layer at deck height.
bool GroundVehicleFollower::ArrivalLayer::Fits(const PhysicsWorld& world,const VehiclePathPoint& goal,
    double x,double z) const {
  if (!acrossJoint) return true;
  double y=0;
  SurfaceId center=0;
  return onLayer && world.SampleDriveSurface(x,z,lowest-.02,highest+.02,y,&center) &&
      (goal.terrainOnly ? world.IsTerrainSurface(center) : center==goal.requiredSurface);
}

bool GroundVehicleFollower::FitsArrivalPlane(const BodyState& state,const std::vector<Point3>& changes,
    double rise,double tolerance) const {
  // The arrival band belongs to the mass centre. One belt can run below
  // that band on a crossfall while both belts still support the hull.
  const auto up=RotateVector(state.pose.rotation,{0,1,0});
  if (up.y<std::cos(slopeRadians_) || !SupportsProjectedCenter(changes)) return false;
  const auto plane=SupportPlane(changes);
  if (!plane || std::abs(plane->rise-rise)>tolerance) return false;
  const double dx=plane->bank-up.x/up.y,dz=plane->pitch-up.z/up.y;
  return std::hypot(dx,dz)<=std::tan(slopeRadians_);
}

bool GroundVehicleFollower::HasGradedApproach(const BodyState& state,const BodyDefinition& body,
    const VehiclePathPoint& goal) {
  // A tilted chassis can put a stop directly ahead to one side in local
  // coordinates. Only try another approach from rest, in the yaw plane.
  const auto v=state.linearVelocity,w=state.angularVelocity;
  if (std::hypot(v.x,v.y,v.z)>.15 || std::hypot(w.x,w.y,w.z)*turnClearance_>.15) return false;
  const auto a=state.pose.position;
  const auto q=state.pose.rotation;
  const auto end=goal.CenterAt(q),f=RotateVector(q,{0,0,1}),up=RotateVector(q,{0,1,0});
  const double span=std::hypot(f.x,f.z),minUp=std::cos(slopeRadians_);
  if (span<.1 || up.y<minUp) return false;
  const double fx=f.x/span,fz=f.z/span;
  const double x=end.x-a.x,z=end.z-a.z,distance=std::hypot(x,z);
  if (distance>32. || x*fx+z*fz<=goal.radius || std::abs(x*fz-z*fx)>std::min(goal.radius,laneMargin))
    return false;

  const auto bounds=GroundVehicleBounds(body);
  if (!bounds || !world_.ReadWheels(vehicle_,wheels_)) return false;
  const double radius=std::hypot(turnClearance_,std::max(-bounds->minimum.y,bounds->maximum.y));
  std::vector<Point3> lanes,contacts;
  for (const auto& wheel:wheels_) if (wheel.bearing) {
    if (!wheel.surface) return false;
    const auto p=wheel.contactPoint;
    const double dx=p.x-a.x,dz=p.z-a.z;
    lanes.push_back({dx*fz-dz*fx,0,dx*fx+dz*fz});
    contacts.push_back(p);
  }
  if (!SupportsProjectedCenter(lanes)) return false;

  const auto heading=JPH::Quat::sRotation(JPH::Vec3::sAxisY(),float(std::atan2(fx,fz)));
  const double bank=-(up.x*fz-up.z*fx)/up.y,pitch=-(up.x*fx+up.z*fz)/up.y;
  const auto steps=unsigned(std::ceil(distance));
  const double band=(distance/steps)*std::tan(slopeRadians_)+PhysicsWorld::ContactSkin;
  Pose from=state.pose;
  ArrivalLayer layer;
  for (unsigned i=1;i<=steps;++i) {
    const double dx=x*i/steps,dz=z*i/steps;
    for (std::size_t j=0;j<lanes.size();++j) {
      const auto p=contacts[j];
      const double px=p.x+dx,pz=p.z+dz,last=p.y+lanes[j].y;
      double floor=0;
      if (!world_.SampleDriveSurface(px,pz,last-band,last+band,floor,nullptr,0,false,minUp) ||
          (waterline_ && PhysicsWorld::FloorIsSubmerged(floor,*waterline_))) return false;
      lanes[j].y=floor-p.y;
      if (i==steps) layer.Include(world_,goal,px,pz,floor);
    }
    const auto plane=SupportPlane(lanes);
    if (!plane) return false;
    const double side=bank+plane->bank,along=pitch+plane->pitch;
    const double normal=std::sqrt(1+side*side+along*along);
    if (normal*minUp>1.) return false;
    const auto r=heading*JPH::Quat::sRotation(JPH::Vec3::sAxisX(),float(-std::atan(along)))*
        JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),float(std::asin(side/normal)));
    const Pose next{{a.x+dx,a.y+plane->rise,a.z+dz},{r.GetX(),r.GetY(),r.GetZ(),r.GetW()}};
    if (!ClearSegment(world_,vehicle_,slopeRadians_,radius,from,next)) return false;
    from=next;
  }
  const auto target=goal.CenterAt(from.rotation);
  const auto y=goal.ArrivalHeight(world_.Definition()->terrain,target);
  return y && std::abs(from.position.y-*y)<=goal.verticalTolerance && layer.Fits(world_,goal,end.x,end.z) &&
      std::hypot(target.x-end.x,target.z-end.z)<=std::min(goal.radius,laneMargin);
}
}
