#include "VehicleHull.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
constexpr JPH::uint64 kDriveDrumTag=0x5252324452554dULL;
void Check(bool ok,const char* message) { if (!ok) throw std::invalid_argument(message); }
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
    std::optional<std::array<SupportDrum,2>> drums) {
  Check(!hulls.empty() && hulls.size()<=32,"invalid vehicle hull count");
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
  return result;
}

SpawnStatus FitDrumHull(const JPH::PhysicsSystem& physics,const JPH::ObjectLayerFilter& layers,
    const JPH::BodyFilter& surfaces,const SpawnRequest& request,double skin,Pose& pose,JPH::BodyID& support) {
  const auto& drums=*request.body.vehicleHull->drums;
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
  const double bottom=drums[0].y-drums[0].radius;
  const auto drumEnd=[&](unsigned i,unsigned side,JPH::QuatArg rotation) {
    const auto& d=drums[i];
    const auto offset=rotation*JPH::Vec3(float(side ? d.halfWidth : -d.halfWidth),float(bottom),float(d.z));
    return JPH::RVec3(pose.position.x,pose.position.y,pose.position.z)+offset;
  };
  // Solve the support plane from the actual four drum ends. A gap under the
  // middle of the chassis is valid. Final contacts are sampled after tilting.
  double mean[2]{},crossSlope=0;
  JPH::BodyID hit;
  for (unsigned i=0;i<2;++i) {
    double height[2];
    for (unsigned side=0;side<2;++side) {
      const auto site=drumEnd(i,side,heading);
      if (!sample(site.GetX(),site.GetZ(),request.supportMinimumY,request.supportMaximumY,height[side],hit))
        return SpawnStatus::NoSupport;
    }
    mean[i]=.5*(height[0]+height[1]);
    crossSlope+=(height[1]-height[0])/(4*drums[i].halfWidth);
  }
  const double length=drums[1].z-drums[0].z;
  const double pitchSlope=(mean[1]-mean[0])/length;
  const auto normal=heading*JPH::Vec3(float(-crossSlope),1,float(-pitchSlope)).Normalized();
  if (normal.GetY()<minimumNormalY) return SpawnStatus::NoSupport;
  const auto rotation=(JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),normal)*heading).Normalized();
  const auto down=rotation.Conjugated()*(-JPH::Vec3::sAxisY());
  const auto projected=down*float(bottom/down.GetY());
  const double t=(projected.GetZ()-drums[0].z)/length;
  if (t<=0 || t>=1 || std::abs(projected.GetX())>=drums[0].halfWidth+
      t*(drums[1].halfWidth-drums[0].halfWidth)) return SpawnStatus::NoSupport;
  pose.rotation={rotation.GetX(),rotation.GetY(),rotation.GetZ(),rotation.GetW()};
  pose.position.y=mean[0]-drums[0].z*pitchSlope+(skin-bottom)/normal.GetY();
  // A rigid drum has no suspension travel. Require each end to touch within
  // the numerical skin, even when the caller allows a larger support gap.
  const double gap=(std::min)(request.maximumSupportGap,(skin+.0005)/normal.GetY());
  for (unsigned i=0;i<2;++i) for (unsigned side=0;side<2;++side) {
    const auto site=drumEnd(i,side,rotation);
    double height=0;
    if (!sample(site.GetX(),site.GetZ(),(std::max)(request.supportMinimumY-skin,site.GetY()-gap),
        (std::min)(request.supportMaximumY+skin,site.GetY()+.0005),height,hit)) return SpawnStatus::NoSupport;
    if (i==0 && side==0) support=hit;
  }
  return SpawnStatus::Created;
}
}
