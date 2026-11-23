#include "VehicleHull.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
constexpr JPH::uint64 kDriveDrumTag=0x5252324452554dULL;
void Check(bool ok,const char* message) { if (!ok) throw std::invalid_argument(message); }
FixedFootprint SkidFootprint(const std::vector<std::vector<Point3>>& hulls) {
  constexpr double epsilon=1e-6;
  double bottom=std::numeric_limits<double>::infinity();
  for (const auto& part:hulls) for (auto p:part) bottom=std::min(bottom,p.y);
  std::vector<Point3> feet;
  for (const auto& part:hulls) for (auto p:part) if (p.y-bottom<=epsilon) feet.push_back(p);
  Check(bottom<0 && !feet.empty(),"invalid skid base");
  double rear=feet.front().z,front=rear;
  for (auto p:feet) {
    rear=std::min(rear,p.z); front=std::max(front,p.z);
  }
  Check(rear<-.02 && front>.02,"skid base does not straddle the center of mass");
  FixedFootprint result{bottom,{rear,front},{}};
  for (unsigned i=0;i<2;++i) {
    double left=0,right=0;
    for (const auto p:feet) if (std::abs(p.z-result.z[i])<=epsilon) {
      left=std::min(left,p.x); right=std::max(right,p.x);
    }
    Check(right>.02 && std::abs(left+right)<=epsilon,"skid base lacks a symmetric physical corner");
    result.halfWidth[i]=right;
  }
  return result;
}
void AddDrums(JPH::StaticCompoundShapeSettings& parts,const std::array<SupportDrum,2>& drums) {
  const double bottom=drums[0].y-drums[0].radius;
  Check(drums[0].z<0 && drums[1].z>0 && bottom<0,
      "drum hull must straddle its center of mass");
  for (unsigned i=0;i<drums.size();++i) {
    const auto& drum=drums[i];
    Check(std::isfinite(drum.y) && std::isfinite(drum.z) && std::isfinite(drum.radius) && std::isfinite(drum.halfWidth) &&
        drum.radius>=.02 && drum.halfWidth>=.02 && drum.halfWidth<=100 &&
        std::abs(drum.z)+drum.radius<=100 && std::abs(drum.y)+drum.radius<=100 &&
        std::abs(drum.y-drum.radius-bottom)<1e-6,"invalid drum size or tangent plane");
    JPH::Ref<JPH::CylinderShape> cylinder=new JPH::CylinderShape(float(drum.halfWidth),float(drum.radius),0);
    cylinder->SetUserData(kDriveDrumTag+i);
    parts.AddShape(JPH::Vec3(0,float(drum.y),float(drum.z)),
        JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),.5f*JPH::JPH_PI),cylinder.GetPtr());
  }
}
}
std::optional<unsigned> DriveDrumIndex(const JPH::Shape& shape,const JPH::SubShapeID& subShape) {
  const auto tag=shape.GetSubShapeUserData(subShape);
  if (tag==kDriveDrumTag || tag==kDriveDrumTag+1) return unsigned(tag-kDriveDrumTag);
  return std::nullopt;
}
std::shared_ptr<const VehicleHull> BuildVehicleHull(const std::vector<std::vector<Point3>>& hulls,
    std::optional<std::array<SupportDrum,2>> drums,bool skids,std::optional<std::size_t> groundBearingPart) {
  Check(!hulls.empty() && hulls.size()<=64,"invalid vehicle hull count");
  JPH::StaticCompoundShapeSettings parts;
  if (drums) AddDrums(parts,*drums);
  for (const auto& hull:hulls) {
    Check(hull.size()>=4 && hull.size()<=1024,"invalid vehicle hull point count");
    JPH::Array<JPH::Vec3> points;
    for (const auto& p:hull) {
      Check(std::abs(p.x)<=100 && std::abs(p.y)<=100 && std::abs(p.z)<=100 &&
          (!drums || p.y>(*drums)[0].y-(*drums)[0].radius),"invalid vehicle hull vertex");
      points.emplace_back(float(p.x),float(p.y),float(p.z));
    }
    JPH::ConvexHullShapeSettings settings(points,0);
    const auto hullShape=settings.Create();
    Check(!hullShape.HasError(),"invalid convex vehicle hull");
    parts.AddShape(JPH::Vec3::sZero(),JPH::Quat::sIdentity(),hullShape.Get());
  }
  const auto compound=parts.Create();
  Check(!compound.HasError(),"failed to build compound vehicle hull");
  auto result=std::make_shared<VehicleHull>();
  result->shape=new JPH::OffsetCenterOfMassShape(compound.Get(),-compound.Get()->GetCenterOfMass());
  result->drums=drums;
  if (drums) {
    const auto& d=*drums;
    result->footprint=FixedFootprint{d[0].y-d[0].radius,{d[0].z,d[1].z},{d[0].halfWidth,d[1].halfWidth}};
  } else if (skids) result->footprint=SkidFootprint(hulls);
  if (groundBearingPart) {
    const auto& part=hulls.at(*groundBearingPart);
    const auto low=std::min_element(part.begin(),part.end(),[](Point3 a,Point3 b){ return a.y<b.y; });
    for (auto point:part) if (point.y-low->y<1e-6) result->rigidSole.push_back(point);
    Check(low->y<0 && result->rigidSole.size()>=2 && result->rigidSole.size()<=4,"invalid ground-bearing edge or face");
  }
  return result;
}

SpawnStatus FitFixedFootprint(const JPH::PhysicsSystem& physics,const JPH::ObjectLayerFilter& layers,
    const JPH::BodyFilter& surfaces,const SpawnRequest& request,double skin,Pose& pose,JPH::BodyID& support) {
  const auto& foot=*request.body.vehicleHull->footprint;
  const auto& q=pose.rotation;
  const auto heading=JPH::Quat(float(q.x),float(q.y),float(q.z),float(q.w)).Normalized();
  if ((heading*JPH::Vec3::sAxisY()).GetY()<.99999f) return SpawnStatus::Invalid;
  const double minimumNormalY=std::cos(request.maximumSlopeRadians);
  const auto sample=[&](double x,double z,double low,double high,double& height,JPH::BodyID& id) {
    if (low>=high) return false;
    const JPH::RRayCast ray({x,high,z},JPH::Vec3(0,float(low-high),0));
    JPH::RayCastResult hit;
    if (!physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},layers,surfaces)) return false;
    const auto point=ray.GetPointOnRay(hit.mFraction);
    JPH::BodyLockRead lock(physics.GetBodyLockInterface(),hit.mBodyID);
    if (!lock.Succeeded() || lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,point).GetY()<
        minimumNormalY) return false;
    height=point.GetY();
    id=hit.mBodyID;
    return true;
  };
  const double bottom=foot.bottom;
  const auto corner=[&](unsigned i,unsigned side,JPH::QuatArg rotation) {
    const auto offset=rotation*JPH::Vec3(float(side ? foot.halfWidth[i] : -foot.halfWidth[i]),float(bottom),float(foot.z[i]));
    return JPH::RVec3(pose.position.x,pose.position.y,pose.position.z)+offset;
  };
  // Solve the support plane from the four physical corners. A gap under the
  // middle of the chassis is valid. Final contacts are sampled after tilting.
  double mean[2]{},crossSlope=0;
  JPH::BodyID hit;
  for (unsigned i=0;i<2;++i) {
    double height[2];
    for (unsigned side=0;side<2;++side) {
      const auto site=corner(i,side,heading);
      if (!sample(site.GetX(),site.GetZ(),request.supportMinimumY,request.supportMaximumY,height[side],hit))
        return SpawnStatus::NoSupport;
    }
    mean[i]=.5*(height[0]+height[1]);
    crossSlope+=(height[1]-height[0])/(4*foot.halfWidth[i]);
  }
  const double length=foot.z[1]-foot.z[0];
  const double pitchSlope=(mean[1]-mean[0])/length;
  const auto normal=heading*JPH::Vec3(float(-crossSlope),1,float(-pitchSlope)).Normalized();
  if (normal.GetY()<minimumNormalY) return SpawnStatus::NoSupport;
  const auto rotation=(JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),normal)*heading).Normalized();
  const auto down=rotation.Conjugated()*(-JPH::Vec3::sAxisY());
  const auto projected=down*float(bottom/down.GetY());
  const double t=(projected.GetZ()-foot.z[0])/length;
  if (t<=0 || t>=1 || std::abs(projected.GetX())>=foot.halfWidth[0]+
      t*(foot.halfWidth[1]-foot.halfWidth[0])) return SpawnStatus::NoSupport;
  pose.rotation={rotation.GetX(),rotation.GetY(),rotation.GetZ(),rotation.GetW()};
  pose.position.y=mean[0]-foot.z[0]*pitchSlope+(skin-bottom)/normal.GetY();
  // Fixed supports have no suspension travel. Require each end to touch within
  // the numerical skin, even when the caller allows a larger support gap.
  const double gap=(std::min)(request.maximumSupportGap,(skin+.0005)/normal.GetY());
  for (unsigned i=0;i<2;++i) for (unsigned side=0;side<2;++side) {
    const auto site=corner(i,side,rotation);
    double height=0;
    if (!sample(site.GetX(),site.GetZ(),(std::max)(request.supportMinimumY-skin,site.GetY()-gap),
        (std::min)(request.supportMaximumY+skin,site.GetY()+.0005),height,hit)) return SpawnStatus::NoSupport;
    if (i==0 && side==0) support=hit;
  }
  return SpawnStatus::Created;
}
}
