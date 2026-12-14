#include "VehicleHull.h"
#include "PhysicsFingerprint.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Geometry/ConvexHullBuilder.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/ManifoldBetweenTwoFaces.h>
#include "PhysicsTransform.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
constexpr JPH::uint64 kDriveDrumTag=0x5252324452554dULL;
void Check(bool ok,const char* message) { if (!ok) throw std::invalid_argument(message); }
std::vector<Point3> SoleVertices(const std::vector<std::vector<Point3>>& hulls) {
  double bottom=std::numeric_limits<double>::infinity();
  for (const auto& part:hulls) for (const auto p:part) bottom=std::min(bottom,p.y);
  std::vector<Point3> feet;
  for (const auto& part:hulls) for (const auto p:part) if (p.y-bottom<=1e-6 &&
      std::none_of(feet.begin(),feet.end(),[&](Point3 q){return std::hypot(p.x-q.x,p.z-q.z)<1e-6;}))
    feet.push_back({p.x,bottom,p.z});
  Check(bottom<0 && SupportsProjectedCenter(feet),"landing sole cannot support centre of mass");
  return feet;
}
FixedFootprint SkidFootprint(const std::vector<Point3>& feet) {
  constexpr double epsilon=1e-6;
  const auto bottom=feet.front().y;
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
// Each point's Y is the upward correction needed to clear the ground.
// The top of their convex hull at X=Z=0 gives the smallest correction at
// the mass centre supported by a facet. Its normal gives the tilt update.
struct BearingPlane {
  JPH::Vec3 normal;
  float height;
};
std::optional<BearingPlane> FitBearingPlane(const JPH::ConvexHullBuilder::Positions& points) {
  JPH::ConvexHullBuilder hull(points);
  const char* error=nullptr;
  // Leave room for the builder to discover that every point is extreme.
  if (hull.Initialize(static_cast<int>(points.size())+1,1e-5f,error)!=JPH::ConvexHullBuilder::EResult::Success) return {};
  std::optional<BearingPlane> best;
  for (const auto* face:hull.GetFaces()) {
    const auto n=face->mNormal;
    if (n.GetY()<=1e-6f*n.Length()) continue;
    const auto height=n.Dot(face->mCentroid)/n.GetY();
    if (!best || height<best->height) best=BearingPlane{n.Normalized(),height};
  }
  return best;
}
template<class Sample,class Intersections>
SpawnStatus FitLandingSole(const std::vector<Point3>& sole,const SpawnRequest& request,JPH::QuatArg heading,
    double skin,Pose& pose,JPH::BodyID& support,const Sample& sample,const Intersections& intersections) {
  auto rotation=heading;
  const auto vertical=JPH::Vec3::sAxisY();
  JPH::ConvexHullBuilder::Positions hits;
  std::vector<Point3> contacts;
  auto sites=sole;
  hits.reserve(sole.size()); contacts.reserve(sole.size());
  // Tilting moves the sample sites. Accept only actual touching vertices
  // around the COM at the returned attitude; the owner then checks the
  // whole collision shape, including space between the sampled points.
  for (unsigned iteration=0;iteration<32;++iteration) {
    bool penetrates=false;
    hits.clear(); contacts.clear();
    const auto up=rotation*vertical;
    for (const auto p:sites) {
      const auto offset=rotation*JPH::Vec3(float(p.x),float(p.y),float(p.z));
      double y=0; JPH::BodyID id;
      if (!sample(pose.position.x+offset.GetX(),pose.position.z+offset.GetZ(),
          request.supportMinimumY,request.supportMaximumY,y,id)) continue;
      const double gap=pose.position.y+offset.GetY()-y;
      hits.emplace_back(offset.GetX(),float(-gap),offset.GetZ());
      penetrates|=gap<-.0001;
      if (gap>=-.0001 && gap<=std::min(request.maximumSupportGap,(skin+.0005)/up.GetY())) {
        if (contacts.empty()) support=id;
        contacts.push_back({offset.GetX(),0,offset.GetZ()});
      }
    }
    if (!penetrates && SupportsProjectedCenter(contacts)) {
      pose.rotation={rotation.GetX(),rotation.GetY(),rotation.GetZ(),rotation.GetW()};
      // A terrain ridge may meet the middle of a long belly or tail face.
      // Add that physical contact to the next support solve.
      if (intersections(rotation,sites)) continue;
      return SpawnStatus::Created;
    }
    const auto plane=FitBearingPlane(hits);
    if (!plane) break;
    const auto normal=JPH::Quat::sFromTo(vertical,plane->normal)*up;
    if (normal.GetY()<=0) break;
    const auto target=(JPH::Quat::sFromTo(vertical,normal)*heading).Normalized();
    // The extremal contact can switch between the ground and a ledge as a
    // long tail pitches. Damping the trial keeps both orientations in play.
    const float step=request.body.vehicleHull->footprint && iteration<2 ? 1.f : .5f;
    const auto trial=rotation.SLERP(target,step).Normalized();
    if ((trial*vertical).GetY()<std::cos(request.maximumSlopeRadians)) break;
    rotation=trial;
    pose.position.y+=step*(plane->height+skin/normal.GetY());
  }
  return SpawnStatus::NoSupport;
}
bool AddDrumTreadSites(const JPH::PhysicsSystem& physics,const JPH::ObjectLayerFilter& layers,
    const JPH::BodyFilter& surfaces,const SpawnRequest& request,JPH::QuatArg heading,double skin,
    std::vector<Point3>& sites) {
  const auto& hull=*request.body.vehicleHull;
  const double minimumNormalY=std::cos(request.maximumSlopeRadians);
  // If the rims overhang, clip each actual tread against the road faces
  // below it. Their contact intervals can carry the load between the rims.
  const JPH::RVec3 start(request.pose.position.x,request.supportMaximumY-hull.footprint->bottom+2*skin,request.pose.position.z);
  const JPH::Vec3 drop(0,float(request.supportMinimumY-request.supportMaximumY-4*skin),0);
  const JPH::RShapeCast cast(hull.shape,JPH::Vec3::sOne(),RigidTransform(heading,start),drop);
  JPH::ShapeCastSettings settings;
  settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
  JPH::AllHitCollisionCollector<JPH::CastShapeCollector> hits;
  physics.GetNarrowPhaseQuery().CastShape(cast,settings,start,hits,{},layers,surfaces);
  const auto count=sites.size();
  for (const auto& hit:hits.mHits) {
    if (!DriveDrumIndex(*hull.shape,hit.mSubShapeID1) ||
        -hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()).GetY()<minimumNormalY) continue;
    JPH::ContactPoints tread,road;
    JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1,hit.mContactPointOn2,hit.mPenetrationAxis,float(skin),
        hit.mShape1Face,hit.mShape2Face,tread,road JPH_IF_DEBUG_RENDERER(,start));
    if (tread.empty()) continue;
    auto middle=JPH::Vec3::sZero();
    for (const auto site:tread) middle+=site;
    middle/=float(tread.size());
    for (const auto site:tread) {
      // Put the supporting ray just inside the clipped interval. A ray on
      // the boundary can land on the other side of a shared mesh edge.
      const auto inward=middle-site;
      const auto p=heading.Conjugated()*(site+inward.NormalizedOr(JPH::Vec3::sZero())*
          std::min(float(skin),inward.Length())-hit.mFraction*drop);
      if (std::none_of(sites.begin(),sites.end(),[&](Point3 q){
            return std::hypot(p.GetX()-q.x,p.GetY()-q.y,p.GetZ()-q.z)<skin;
          })) sites.push_back({p.GetX(),p.GetY(),p.GetZ()});
    }
  }
  return sites.size()!=count;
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
    // The native convex margin rounds the rim inside these outer dimensions.
    JPH::Ref<JPH::CylinderShape> cylinder=new JPH::CylinderShape(float(drum.halfWidth),float(drum.radius),DrumRimRadius(drum));
    cylinder->SetUserData(kDriveDrumTag+i);
    parts.AddShape(JPH::Vec3(0,float(drum.y),float(drum.z)),
        JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),.5f*JPH::JPH_PI),cylinder.GetPtr());
  }
}
}
float DrumRimRadius(const SupportDrum& drum) {
  return std::min(JPH::cDefaultConvexRadius,.25f*float(std::min(drum.halfWidth,drum.radius)));
}
std::optional<unsigned> DriveDrumIndex(const JPH::Shape& shape,const JPH::SubShapeID& subShape) {
  const auto tag=shape.GetSubShapeUserData(subShape);
  if (tag==kDriveDrumTag || tag==kDriveDrumTag+1) return unsigned(tag-kDriveDrumTag);
  return std::nullopt;
}
std::optional<JPH::Vec3> LandingTrim(const std::vector<Point3>& clearances) {
  if (!SupportsProjectedCenter(clearances)) return {};
  JPH::ConvexHullBuilder::Positions points;
  for (const auto p:clearances) points.emplace_back(float(p.x),float(p.y),float(p.z));
  const auto plane=FitBearingPlane(points);
  if (!plane) return {};
  return plane->normal;
}
std::shared_ptr<const VehicleHull> BuildVehicleHull(const std::vector<std::vector<Point3>>& hulls,
    std::optional<std::array<SupportDrum,2>> drums,LandingGear landing,
    std::optional<std::size_t> groundBearingPart,std::initializer_list<std::size_t> footParts) {
  Check(!hulls.empty() && hulls.size()<=64,"invalid vehicle hull count");
  std::uint64_t footMask=0;
  for (auto i:footParts) {
    Check(i<hulls.size(),"invalid foot plate index");
    footMask|=std::uint64_t{1}<<i;
  }
  JPH::StaticCompoundShapeSettings parts;
  if (drums) AddDrums(parts,*drums);
  auto collisionParts=hulls;
  for (std::size_t i=0;i<collisionParts.size();++i) {
    auto& hull=collisionParts[i];
    Check(hull.size()>=3 && hull.size()<=1024,"invalid vehicle hull point count");
    JPH::Array<JPH::Vec3> points;
    for (const auto& p:hull) {
      Check(std::abs(p.x)<=100 && std::abs(p.y)<=100 && std::abs(p.z)<=100 &&
          (!drums || p.y>(*drums)[0].y-(*drums)[0].radius),"invalid vehicle hull vertex");
      points.emplace_back(float(p.x),float(p.y),float(p.z));
    }
    // Give the drum chassis sweep a finite margin at grazing incidence.
    // Keep both the radius and the maximum corner error within contact skin.
    JPH::ConvexHullShapeSettings settings(points,drums ? kDrumHullRadius : 0.f);
    if (drums) settings.mMaxErrorConvexRadius=kDrumHullRadius;
    auto hullShape=settings.Create();
    Check(!hullShape.HasError(),"invalid convex vehicle hull");
    const auto* convex=static_cast<const JPH::ConvexHullShape*>(hullShape.Get().GetPtr());
    if (convex->GetNumFaces()==2) {
      // A compound takes the smallest inner radius of its children. A
      // double-sided render polygon otherwise gives the entire vehicle a
      // zero radius, which Jolt does not support for linear casts.
      const auto offset=convex->GetPlanes().front().GetNormal()*float(PhysicsWorld::ContactSkin);
      JPH::Array<JPH::Vec3> sheet;
      for (const auto point:points) { sheet.push_back(point-offset); sheet.push_back(point+offset); }
      JPH::ConvexHullShapeSettings shell(sheet,0);
      shell.mHullTolerance=.1f*float(PhysicsWorld::ContactSkin);
      hullShape=shell.Create();
      Check(!hullShape.HasError() && hullShape.Get()->GetInnerRadius()>0,"vehicle sheet lacks collision volume");
      hull.clear();
      for (const auto p:sheet) hull.push_back({p.GetX(),p.GetY(),p.GetZ()});
    }
    if ((footMask>>i)&1) hullShape.Get()->SetUserData(VehicleHull::FootPlateTag);
    parts.AddShape(JPH::Vec3::sZero(),JPH::Quat::sIdentity(),hullShape.Get());
  }
  const auto compound=parts.Create();
  Check(!compound.HasError(),"failed to build compound vehicle hull");
  auto result=std::make_shared<VehicleHull>();
  result->hasFootPlates=footMask!=0;
  result->geometryFingerprint=HullGeometryFingerprint(collisionParts,drums,unsigned(landing),groundBearingPart,footMask);
  result->shape=new JPH::OffsetCenterOfMassShape(compound.Get(),-compound.Get()->GetCenterOfMass());
  result->drums=drums;
  if (drums) {
    const auto& d=*drums;
    result->footprint=FixedFootprint{d[0].y-d[0].radius,{d[0].z,d[1].z},
        {d[0].halfWidth-DrumRimRadius(d[0]),d[1].halfWidth-DrumRimRadius(d[1])}};
  } else if (landing==LandingGear::PairedSkids) result->footprint=SkidFootprint(SoleVertices(hulls));
  else if (landing==LandingGear::RigidSole) {
    auto& sites=result->landingVertices;
    // Start with the authored keel, claws and feet. FitLandingSole adds
    // blocking contacts from the full collision shape as it solves.
    for (const auto& part:hulls) for (auto p:part)
      if (std::none_of(sites.begin(),sites.end(),[&](Point3 q){return std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)<1e-6;}))
        sites.push_back(p);
  }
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
  const auto& q=pose.rotation;
  const auto heading=JPH::Quat(float(q.x),float(q.y),float(q.z),float(q.w)).Normalized();
  if ((heading*JPH::Vec3::sAxisY()).GetY()<.99999f) return SpawnStatus::Invalid;
  const double minimumNormalY=std::cos(request.maximumSlopeRadians);
  const auto sample=[&](double x,double z,double low,double high,double& height,JPH::BodyID& id) {
    if (request.centerSupportY && !request.body.vehicleHull->landingVertices.empty()) {
      const auto rise=std::hypot(x-pose.position.x,z-pose.position.z)*std::tan(request.maximumSlopeRadians)+.1;
      low=std::max(low,*request.centerSupportY-rise); high=std::min(high,*request.centerSupportY+rise);
    }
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
  const auto& hull=*request.body.vehicleHull;
  const auto intersections=[&](JPH::QuatArg rotation,std::vector<Point3>& sites) {
    const auto count=sites.size();
    const JPH::RVec3 origin(pose.position.x,pose.position.y,pose.position.z);
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
    JPH::CollideShapeSettings settings;
    settings.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
    physics.GetNarrowPhaseQuery().CollideShape(hull.shape,JPH::Vec3::sOne(),
        RigidTransform(rotation,origin),settings,origin,hits,{},layers,surfaces);
    for (const auto& hit:hits.mHits) if (hit.mPenetrationDepth>.0005f) {
      if (hull.drums && !DriveDrumIndex(*hull.shape,hit.mSubShapeID1)) continue;
      const auto where=origin+hit.mContactPointOn2;
      JPH::BodyLockRead lock(physics.GetBodyLockInterface(),hit.mBodyID2);
      if (!lock.Succeeded() || lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,where).GetY()<minimumNormalY ||
          where.GetY()<request.supportMinimumY || where.GetY()>request.supportMaximumY) continue;
      // A crest can support a whole strip across the belly. Keep both ends
      // of that strip when the next fit tests support around the mass centre.
      const auto addContact=[&](JPH::Vec3Arg contact) {
        const auto point=rotation.Conjugated()*contact;
        const Point3 p{point.GetX(),point.GetY(),point.GetZ()};
        if (std::none_of(sites.begin(),sites.end(),[&](Point3 q){return std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)<.0001;})) sites.push_back(p);
      };
      addContact(hit.mContactPointOn1);
      JPH::ContactPoints hullContacts,groundContacts;
      JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1,hit.mContactPointOn2,hit.mPenetrationAxis,float(skin),
          hit.mShape1Face,hit.mShape2Face,hullContacts,groundContacts JPH_IF_DEBUG_RENDERER(,origin));
      for (const auto& p:hullContacts) addContact(p);
    }
    return sites.size()!=count;
  };
  if (!hull.landingVertices.empty())
    return FitLandingSole(hull.landingVertices,request,heading,skin,pose,support,sample,intersections);
  const auto& foot=*hull.footprint;
  std::vector<Point3> corners;
  corners.reserve(4);
  for (unsigned i=0;i<2;++i) {
    corners.push_back({-foot.halfWidth[i],foot.bottom,foot.z[i]});
    corners.push_back({ foot.halfWidth[i],foot.bottom,foot.z[i]});
  }
  // An interior patch of either cylindrical tread can carry weight. A
  // collision on the cabin still vetoes the pose in the whole-body check.
  if (hull.drums) {
    const auto status=FitLandingSole(corners,request,heading,skin,pose,support,sample,intersections);
    if (status!=SpawnStatus::NoSupport) return status;
    if (!AddDrumTreadSites(physics,layers,surfaces,request,heading,skin,corners)) return status;
    pose=request.pose;
    return FitLandingSole(corners,request,heading,skin,pose,support,sample,intersections);
  }
  // Only the designated feet can carry a grounded vehicle. The caller
  // separately verifies clearance of the entire hull at the supported pose.
  return FitLandingSole(corners,request,heading,skin,pose,support,sample,
      [](JPH::QuatArg,std::vector<Point3>&){ return false; });
}
}
