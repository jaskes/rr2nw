#include "ChassisGroundFit.h"
#include "ChassisMotion.h"
#include "VehicleHull.h"
#include "WaterMotion.h"
#include "PhysicsTransform.h"
#include "ContactDepth.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace rr2nw::physics {
namespace {
constexpr unsigned kMaximumWheels=12;
struct StaticOnly final:JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==0; }
};
JPH::RVec3 R(Point3 p) { return {p.x,p.y,p.z}; }
Point3 P(JPH::RVec3Arg p) { return {p.GetX(),p.GetY(),p.GetZ()}; }
JPH::Quat Q(Quaternion q) { return {float(q.x),float(q.y),float(q.z),float(q.w)}; }
Quaternion Q(JPH::QuatArg q) { return {q.GetX(),q.GetY(),q.GetZ(),q.GetW()}; }

// Small fixed systems only: support-plane seed and the three pose derivatives.
bool Solve(double a[3][3],double b[3],double result[3]) {
  for (unsigned column=0; column<3; ++column) {
    unsigned pivot=column;
    for (unsigned row=column+1; row<3; ++row)
      if (std::abs(a[row][column])>std::abs(a[pivot][column])) pivot=row;
    if (!std::isfinite(a[pivot][column]) || std::abs(a[pivot][column])<1e-10) return false;
    for (unsigned c=column; c<3; ++c) std::swap(a[column][c],a[pivot][c]);
    std::swap(b[column],b[pivot]);
    const double divisor=a[column][column];
    for (unsigned c=column; c<3; ++c) a[column][c]/=divisor;
    b[column]/=divisor;
    for (unsigned row=0; row<3; ++row) if (row!=column) {
      const double scale=a[row][column];
      for (unsigned c=column; c<3; ++c) a[row][c]-=scale*a[column][c];
      b[row]-=scale*b[column];
    }
  }
  for (unsigned i=0; i<3; ++i) {
    result[i]=b[i];
    if (!std::isfinite(result[i])) return false;
  }
  return true;
}
struct WheelContact {
  JPH::BodyID body;
  JPH::RVec3 point=JPH::RVec3::sZero();
  JPH::RVec3 forcePoint=JPH::RVec3::sZero();
  JPH::Vec3 normal=JPH::Vec3::sAxisY();
  double length=0,load=0;
};
// At a convex paving edge the cylinder can touch the bevel and the top at
// the same suspension travel. The closest cast still owns the force and
// length. Check whether the same tyre also touches a drivable face there.
bool TouchesBevelAndTop(const JPH::Body& road,const JPH::CylinderShape& tyre,JPH::QuatArg rotation,
    JPH::RVec3Arg center,JPH::RVec3Arg contact,const SpawnRequest& request,double minimumUp,double firstUp) {
  JPH::CollideShapeSettings settings;
  settings.mMaxSeparationDistance=float(PhysicsWorld::ContactSkin);
  settings.mActiveEdgeMode=JPH::EActiveEdgeMode::CollideWithAll;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
  road.GetTransformedShape().CollideShape(&tyre,JPH::Vec3::sReplicate(1),
      RigidTransform(rotation,center),settings,contact,hits);
  const bool firstIsTop=firstUp>=minimumUp;
  for (const auto& hit:hits.mHits) {
    const auto at=contact+hit.mContactPointOn2;
    if (std::abs(hit.mContactPointOn2.GetY())>PhysicsWorld::ContactSkin || at.GetY()>center.GetY() ||
        at.GetY()<request.supportMinimumY || at.GetY()>request.supportMaximumY) continue;
    const double up=road.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,at).GetY();
    if (up>0 && (up>=minimumUp)!=firstIsTop) return true;
  }
  return false;
}
struct Evaluation {
  Pose pose;
  std::array<WheelContact,kMaximumWheels> wheels;
  std::array<double,3> residual{};
  JPH::Vec3 sideForce=JPH::Vec3::sZero();
  double sideYaw=0;
  double immersion=0;
  bool tractionAvailable=true;
  std::array<Point3,3> hardArms{};
  std::array<double,3> hardLoads{};
  double Error() const {
    return residual[0]*residual[0]+residual[1]*residual[1]+residual[2]*residual[2];
  }
};
struct Fit {
  const JPH::PhysicsSystem& physics;
  const SpawnRequest& request;
  const JPH::Shape& hull;
  const JPH::BodyFilter& filter;
  unsigned& wheelCasts;
  std::optional<double> water;
  JPH::Quat heading;
  std::array<JPH::Vec3,kMaximumWheels> attachments;
  std::array<const ChassisAxle*,kMaximumWheels> axles{};
  unsigned count=0;
  double halfTrack=0,halfBase=0;
  std::optional<float> tippingAngle;
  struct HardContact { Point3 local{}; int wheel=-1; };
  std::array<HardContact,3> hardContacts{};
  unsigned hardCount=0;
  bool extrapolateSprings=false;
  struct SpringSample {
    std::array<double,3> parameters;
    bool enforceAttitude,extrapolated;
    Evaluation springs;
  };
  mutable std::vector<SpringSample> seedSamples;

  Fit(const JPH::PhysicsSystem& world,const SpawnRequest& input,const JPH::Shape& shape,
      const JPH::BodyFilter& required,unsigned& casts,std::optional<double> height)
      :physics(world),request(input),hull(shape),filter(required),wheelCasts(casts),water(height),heading(Q(input.pose.rotation).Normalized()) {
    for (const auto& axle:input.body.chassis.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const auto point=axle.attachment;
      axles[count]=&axle;
      attachments[count++]={float(axle.WheelX(i!=0)),float(point.y),float(point.z)};
      halfTrack=(std::max)(halfTrack,std::abs(point.x));
      halfBase=(std::max)(halfBase,std::abs(point.z));
    }
    // A tighter placement request (including level-only) also bounds the body.
    if (input.body.motion==MotionKind::Wheeled && input.maximumSlopeRadians>0 &&
        input.maximumSlopeRadians>=input.body.chassis.slopeRadians)
      tippingAngle=ChassisTippingAngle(input.body.chassis);
  }
  JPH::BodyID CenterSurface() const {
    if (!request.centerSupportY) return {};
    const auto p=request.pose.position;
    const double floor=*request.centerSupportY;
    constexpr double skin=PhysicsWorld::ContactSkin;
    const JPH::RRayCast ray({p.x,floor+skin,p.z},JPH::Vec3(0,float(-2*skin),0));
    JPH::RayCastResult center;
    if (!physics.GetNarrowPhaseQuery().CastRay(ray,center,{},StaticOnly{},filter)) return {};
    return center.mBodyID;
  }
  bool Seed(double parameters[3],JPH::BodyID seedSurface={},std::optional<double>* levelSeed=nullptr,
      std::optional<double> ceiling={}) const {
    bool offLayer=false,onLayer=false;
    double lowest=request.supportMaximumY,highest=request.supportMinimumY;
    double matrix[3][3]={},rhs[3]={};
    unsigned contacts=0,otherSurfaces=0;
    double geometryOffset=0;
    for (unsigned i=0; i<count; ++i) {
      const auto site=R(request.pose.position)+heading*attachments[i];
      // The outer tyre can be far uphill while an inner one is still on
      // the deck. Limit each seed ray by its own distance from the chosen
      // layer, so an overhead beam cannot pull the fitted plane off the road.
      double top=ceiling.value_or(request.supportMaximumY);
      if (request.centerSupportY) {
        const double span=std::hypot(attachments[i].GetX(),attachments[i].GetZ());
        const auto& suspension=request.body.chassis;
        top=std::min(top,*request.centerSupportY+span*std::tan(request.maximumSlopeRadians)
            +suspension.suspensionMaximum-suspension.suspensionMinimum);
      }
      const JPH::RRayCast ray({site.GetX(),top,site.GetZ()},
          JPH::Vec3(0,float(request.supportMinimumY-top),0));
      JPH::RayCastResult hit;
      if (!physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) continue;
      if (!seedSurface.IsInvalid() && hit.mBodyID!=seedSurface) { ++otherSurfaces; continue; }
      const double row[3]={1,attachments[i].GetX(),attachments[i].GetZ()};
      const auto& axle=*axles[i];
      const double offset=axle.radius-axle.attachment.y;
      const double road=ray.GetPointOnRay(hit.mFraction).GetY();
      lowest=std::min(lowest,road);
      highest=std::max(highest,road);
      if (levelSeed && request.centerSupportY) {
        const auto& p=request.body.chassis;
        const double travel=p.suspensionMaximum-p.suspensionMinimum;
        const double gap=std::abs(road-*request.centerSupportY);
        offLayer|=gap>travel;
        onLayer|=gap<=travel;
      }
      const double height=road+offset;
      geometryOffset+=offset;
      for (unsigned r=0; r<3; ++r) {
        rhs[r]+=row[r]*height;
        for (unsigned c=0; c<3; ++c) matrix[r][c]+=row[r]*row[c];
      }
      ++contacts;
    }
    // A full deck can intercept every wheel ray. Confirm a second surface
    // above the chosen centre (a hollow has none), then sample once below
    // that deck. Refit the plane so a ramp under a bridge keeps its grade.
    const auto& p=request.body.chassis;
    if (contacts && request.centerSupportY && lowest>*request.centerSupportY+p.suspensionMaximum-p.suspensionMinimum) {
      constexpr double skin=PhysicsWorld::ContactSkin;
      const auto center=request.pose.position;
      const JPH::RRayCast ray({center.x,*request.centerSupportY+skin,center.z},
          JPH::Vec3(0,float(highest-*request.centerSupportY),0));
      JPH::RayCastResult hit;
      if (physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) {
        const double limit=std::min(lowest,double(ray.GetPointOnRay(hit.mFraction).GetY()))-skin;
        return !ceiling && limit>*request.centerSupportY && Seed(parameters,seedSurface,levelSeed,limit);
      }
    }
    double plane[3];
    if ((!seedSurface.IsInvalid() && !otherSurfaces) || contacts<3 || !Solve(matrix,rhs,plane)) return false;
    // Centre rays can straddle a ridge steeper than the plane supported by
    // the finite tyres. Start the search inside the admissible attitude cone.
    const double gradient=std::hypot(plane[1],plane[2]);
    const double limit=std::tan(request.maximumSlopeRadians);
    if (gradient>limit) {
      const double scale=limit*(1.-1e-6)/gradient;
      plane[1]*=scale; plane[2]*=scale;
    }
    const double normalLength=std::sqrt(1+plane[1]*plane[1]+plane[2]*plane[2]);
    parameters[1]=std::asin(plane[1]/normalLength); // roll
    parameters[2]=std::atan2(-plane[2],1.0);        // pitch
    // An outer wheel can see a roof above the road or a floor below
    // a joint between slabs. Use the centre level only as another initial
    // guess. Both solves still need actual suspension contacts.
    if (levelSeed && offLayer && onLayer)
      *levelSeed=*request.centerSupportY+geometryOffset/contacts+p.suspensionMaximum-p.restCompression;
    const double upY=1/normalLength;
    parameters[0]=plane[0]+(p.suspensionMaximum-p.restCompression*upY+
        (geometryOffset/contacts)*(1-upY))/upY;
    return true;
  }
  // Load balance uses small differences between wheel lengths. The default
  // 0.1 mm GJK tolerance can hide those differences even on a flat mesh.
  static constexpr float fitTolerance=1.0e-6f;
  bool QueryWheel(const Pose& pose,unsigned index,double distance,WheelContact& contact,
      float tolerance=fitTolerance) const {
    const auto& p=request.body.chassis;
    const auto rotation=Q(pose.rotation);
    const auto origin=R(pose.position);
    contact={};
    contact.length=p.suspensionMaximum;
    contact.forcePoint=origin+rotation*ChassisForcePoint(p,attachments[index]);
    const auto start=origin+rotation*attachments[index];
    const auto& axle=*axles[index];
    const JPH::CylinderShape probe(float(axle.width*0.5),float(axle.radius),0);
    const auto wheelRotation=rotation*JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),JPH::JPH_PI*0.5f);
    const JPH::RShapeCast cast(&probe,JPH::Vec3::sReplicate(1),
        RigidTransform(wheelRotation,start),
        -(rotation*JPH::Vec3::sAxisY())*float(distance));
    JPH::ShapeCastSettings settings;
    settings.mCollisionTolerance=tolerance;
    settings.mUseShrunkenShapeAndConvexRadius=true;
    settings.mReturnDeepestPoint=true;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
    // Choose the same nearest static hit as the native runtime tester BEFORE
    // applying spawn policy. Filtering an earlier ledge out of the cast would
    // admit a pose whose actual initial suspension rests on another surface.
    ++wheelCasts;
    physics.GetNarrowPhaseQuery().CastShape(cast,settings,start,hit,{},StaticOnly{});
    if (!hit.HadHit()) return true;
    const auto& found=hit.mHit;
    contact.point=start+found.mContactPointOn2;
    if (!filter.ShouldCollide(found.mBodyID2) ||
        contact.point.GetY()<request.supportMinimumY-0.0001 ||
        contact.point.GetY()>request.supportMaximumY+0.0001 ||
        found.mPenetrationAxis.LengthSq()<1e-12f) return false;
    contact.normal=-found.mPenetrationAxis.Normalized();
    const auto direction=-(rotation*JPH::Vec3::sAxisY());
    if (found.mFraction>0 && NeedsContactFaceCheck(contact.normal,direction)) {
      JPH::BodyLockRead lock(physics.GetBodyLockInterface(),found.mBodyID2);
      if (!lock.Succeeded()) return false;
      contact.normal=ChassisContactNormal(lock.GetBody(),found.mSubShapeID2,contact.point,direction,
          float(distance)*found.mFraction,contact.normal);
    }
    const double minimumUp=std::cos(request.maximumSlopeRadians);
    const bool steep=contact.normal.GetY()<minimumUp;
    if (request.body.motion==MotionKind::Wheeled && found.mFraction>0 && contact.normal.GetY()>0) {
      JPH::BodyLockRead lock(physics.GetBodyLockInterface(),found.mBodyID2);
      if (!lock.Succeeded()) return false;
      const auto& road=lock.GetBody();
      const auto center=start+found.mFraction*JPH::RVec3(cast.mDirection);
      const auto n=road.GetWorldSpaceSurfaceNormal(found.mSubShapeID2,contact.point);
      const bool below=contact.point.GetY()<=center.GetY();
      if (steep && (!below || n.GetY()<=0)) return false;
      const auto height=below && NeedsTyreFaceTest(contact.normal,n,direction,minimumUp) ?
          TyreFaceHeight(road,found.mSubShapeID2,n,center,rotation*JPH::Vec3::sAxisX(),
              float(axle.radius),float(axle.width*.5)) : std::nullopt;
      if (height && *height>=request.supportMinimumY-.0001 && *height<=request.supportMaximumY+.0001)
        contact.normal=n;
      else if (steep && !TouchesBevelAndTop(road,probe,wheelRotation,center,contact.point,request,minimumUp,n.GetY())) return false;
    } else if (steep) {
      // A track roller over a lip can meet the vertical side before full
      // extension. Keep the hit and its travel, never promote it to road.
      if (request.body.motion!=MotionKind::Tracked || request.body.chassis.articulatedPads ||
          found.mFraction<=0 || !SideContact(contact.normal) ||
          contact.normal.Dot(direction)>=0) return false;
    }
    if (request.body.motion==MotionKind::Wheeled && !HasUpwardNormal(contact.normal)) return false;
    contact.body=found.mBodyID2;
    contact.length=float(distance)*found.mFraction;
    return true;
  }
  void ApplyTiltReaction(JPH::Vec3Arg up,Evaluation& state) const {
    auto normal=JPH::Vec3::sZero();
    for (unsigned i=0;i<count;++i) {
      const auto& wheel=state.wheels[i];
      if (wheel.load>0) normal+=wheel.normal*float(wheel.load*wheel.normal.GetY());
    }
    if (normal.GetY()<=0) return;
    const JPH::Vec3 horizontal(up.GetX(),0,up.GetZ());
    const auto lean=horizontal.NormalizedOr(JPH::Vec3::sZero());
    const double angle=std::atan2(horizontal.Length(),up.GetY());
    const double limit=SupportedTiltLimit(*tippingAngle,normal,lean);
    // Express moments as lever arms. A negative radial component tips
    // the body farther outward. At equilibrium either both moments vanish
    // inside the cone or the stop resists only that component at its rim.
    const double radial=state.residual[1]*halfTrack*lean.GetX()+state.residual[2]*halfBase*lean.GetZ();
    // Scale the angular gap like the spring moments. A small rotation
    // changes spring travel by arm * angle, then force acts at that arm.
    // Using just the arm clips the free derivative even near level on
    // stiff springs. Use the shorter span as a common scale for both axes.
    const double arm=std::min(halfTrack,halfBase);
    const double tiltStiffness=arm*arm/request.body.chassis.restCompression;
    const double reaction=std::max(0.,(angle-limit)*tiltStiffness-radial);
    state.residual[1]+=reaction*lean.GetX()/halfTrack;
    state.residual[2]+=reaction*lean.GetZ()/halfBase;
  }
  bool EvaluateSprings(const double parameters[3],Evaluation& result,bool enforceAttitude) const {
    const auto& p=request.body.chassis;
    const auto rotation=(heading*JPH::Quat::sRotation(JPH::Vec3::sAxisX(),float(parameters[2]))*
        JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),float(parameters[1]))).Normalized();
    const auto up=rotation*JPH::Vec3::sAxisY();
    // Hard contacts solve their own moment balance. Keep their attitude
    // bound and the independent grade test at every tyre in QueryWheel.
    const bool tiltStop=tippingAngle && !hardCount;
    const double minimumNormalY=std::cos(tiltStop ? MaximumChassisTilt : request.maximumSlopeRadians);
    if (!std::isfinite(parameters[0]) || !std::isfinite(parameters[1]) ||
        !std::isfinite(parameters[2]) || up.GetY()<=0 ||
        (enforceAttitude && up.GetY()<minimumNormalY)) return false;
    result={};
    result.pose={{request.pose.position.x,parameters[0],request.pose.position.z},Q(rotation)};
    const auto origin=R(result.pose.position);
    const double weight=request.body.mass*request.body.chassis.gravity;
    const double stiffness=weight/(count*p.restCompression);
    for (unsigned i=0; i<count; ++i) {
      auto& contact=result.wheels[i];
      if (!QueryWheel(result.pose,i,p.suspensionMaximum,contact)) return false;
      if (contact.body.IsInvalid()) continue;
      // Native spring stiffness is divided by cos(suspension, normal). A
      // stationary tire's friction completes that normal reaction to a vertical
      // load. This is a static placement model, not another runtime solver.
      double compression=std::max(0.,p.suspensionMaximum-contact.length);
      if (!extrapolateSprings) compression=std::min(compression,p.suspensionMaximum-p.suspensionMinimum);
      const double projection=(std::max)(0.1,double(up.Dot(contact.normal)));
      const auto arm=contact.forcePoint-origin;
      if (!HasUpwardNormal(contact.normal)) {
        // A braked track can resist downward slip along the wall. Limit
        // friction to the weaker track direction. Only the rollers on
        // the road can support the centre or counter the sideways push.
        const double pressure=stiffness*compression/(weight*projection);
        const auto push=float(pressure)*JPH::Vec3(contact.normal.GetX(),0,contact.normal.GetZ());
        result.sideForce+=push;
        result.sideYaw+=JPH::Vec3(arm).Cross(push).GetY();
        // Each belt has half the brake torque, shared among its contacts.
        // Counting every station gives a conservative per-roller budget.
        const double drag=std::min(std::sqrt(p.trackLateralFriction*DrySurfaceFriction)*pressure,
            p.brakeAcceleration/(count*p.gravity));
        result.residual[0]+=drag;
        result.residual[1]+=(drag*arm.GetX()-push.GetX()*arm.GetY())/halfTrack;
        result.residual[2]+=(drag*arm.GetZ()-push.GetZ()*arm.GetY())/halfBase;
        continue;
      }
      contact.load=stiffness*compression/(projection*contact.normal.GetY());
      result.residual[0]+=contact.load/weight;
      result.residual[1]+=contact.load*arm.GetX()/(weight*halfTrack);
      result.residual[2]+=contact.load*arm.GetZ()/(weight*halfBase);
    }
    if (water && request.body.swim.enabled) result.immersion=HullImmersion(hull,result.pose,*water);
    result.residual[0]-=1-result.immersion;
    if (tiltStop && up.GetY()<1.f) ApplyTiltReaction(up,result);
    return true;
  }
  bool Evaluate(const double parameters[3],Evaluation& result,bool enforceAttitude=true,bool initialSample=false) const {
    // Hard-contact trials start Newton at the same one or two poses. At each
    // of these exact poses the wheel casts are identical for every choice of
    // contact. Only the force balance changes. Scope the samples to this fit.
    if (initialSample && hardCount) {
      const std::array<double,3> at{parameters[0],parameters[1],parameters[2]};
      const auto found=std::find_if(seedSamples.begin(),seedSamples.end(),[&](const SpringSample& entry){
        return entry.parameters==at && entry.enforceAttitude==enforceAttitude && entry.extrapolated==extrapolateSprings;
      });
      if (found!=seedSamples.end()) result=found->springs;
      else {
        if (!EvaluateSprings(parameters,result,enforceAttitude)) return false;
        // Two seeds, their six one-sided derivatives, and two spring modes.
        constexpr std::size_t maximumSeedSamples=2*(1+2*3)*2;
        if (seedSamples.size()<maximumSeedSamples) seedSamples.push_back({at,enforceAttitude,extrapolateSprings,result});
      }
    } else if (!EvaluateSprings(parameters,result,enforceAttitude)) return false;
    const bool side=result.sideForce.LengthSq()>0 || result.sideYaw!=0;
    return ((!hardCount && !side) || BalanceContacts(result,side)) && std::isfinite(result.Error());
  }

  int MostCompressedWheel(const Evaluation& state) const {
    int bottomed=-1;
    double shortest=request.body.chassis.suspensionMinimum-.0001;
    for (unsigned i=0;i<count;++i) {
      const auto& wheel=state.wheels[i];
      if (wheel.body.IsInvalid() || wheel.length>=shortest) continue;
      if (std::any_of(hardContacts.begin(),hardContacts.begin()+hardCount,[&](const auto& c){return c.wheel==int(i);})) continue;
      bottomed=int(i);
      shortest=wheel.length;
    }
    return bottomed;
  }

  // A hull contact closes its gap to the road. A suspension stop closes
  // the gap to minimum travel along the wheel cast. Both add a normal
  // reaction to the spring loads. Three independent contacts fix the
  // pose, with their reactions set by vertical force, pitch and roll.
  bool BalanceContacts(Evaluation& state,bool side) const {
    std::array<double,3> gap{},x{},z{};
    std::array<JPH::Vec3,kMaximumWheels> arms;
    std::array<std::array<JPH::Vec3,kMaximumWheels>,3> counter;
    auto center=JPH::Vec3::sZero();
    double wheelLoad=0;
    for (unsigned i=0;i<count;++i) {
      const auto& wheel=state.wheels[i];
      arms[i]=JPH::Vec3(wheel.forcePoint-R(state.pose.position));
      center+=float(wheel.load)*arms[i];
      wheelLoad+=wheel.load;
    }
    if (wheelLoad<=0) return false;
    center/=float(wheelLoad);
    double polar=0;
    for (unsigned i=0;i<count;++i) {
      const auto d=arms[i]-center;
      polar+=(d.GetX()*d.GetX()+d.GetZ()*d.GetZ())*state.wheels[i].load/wheelLoad;
    }
    if (polar<1e-8) return false;
    // Distribute the opposite force by spring load, then cancel the
    // remaining yaw with a couple about the centre of pressure.
    const auto distribute=[&](JPH::Vec3Arg horizontal,double yaw,auto& reactions,double& mx,double& mz) {
      for (unsigned j=0;j<count;++j) {
        reactions[j]=-horizontal-float(yaw/polar)*JPH::Vec3::sAxisY().Cross(arms[j]-center);
        const double height=arms[j].GetY()*state.wheels[j].load/wheelLoad;
        mx-=height*reactions[j].GetX();
        mz-=height*reactions[j].GetZ();
      }
    };
    std::array<JPH::Vec3,kMaximumWheels> sideCounter;
    if (side) {
      double mx=0,mz=0;
      distribute(state.sideForce,state.sideYaw-center.Cross(state.sideForce).GetY(),sideCounter,mx,mz);
      state.residual[1]+=mx/halfTrack;
      state.residual[2]+=mz/halfBase;
    }
    for (unsigned i=0;i<hardCount;++i) {
      const auto& contact=hardContacts[i];
      JPH::Vec3 arm,normal;
      double hullFriction=0;
      if (contact.wheel>=0) {
        const auto& wheel=state.wheels[contact.wheel];
        if (wheel.body.IsInvalid()) return false;
        arm=arms[contact.wheel];
        normal=wheel.normal;
        gap[i]=wheel.length-request.body.chassis.suspensionMinimum;
      } else {
        arm=Q(state.pose.rotation)*JPH::Vec3(float(contact.local.x),float(contact.local.y),float(contact.local.z));
        const auto site=R(state.pose.position)+arm;
        const JPH::RRayCast ray({site.GetX(),request.supportMaximumY,site.GetZ()},
            JPH::Vec3(0,float(request.supportMinimumY-request.supportMaximumY),0));
        JPH::RayCastResult hit;
        if (!physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) return false;
        const auto point=ray.GetPointOnRay(hit.mFraction);
        JPH::BodyLockRead lock(physics.GetBodyLockInterface(),hit.mBodyID);
        if (!lock.Succeeded()) return false;
        normal=lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,point);
        hullFriction=std::sqrt(request.body.friction*lock.GetBody().GetFriction());
        gap[i]=site.GetY()-point.GetY();
      }
      state.hardArms[i]={arm.GetX(),arm.GetY(),arm.GetZ()};
      if (!HasUpwardNormal(normal)) return false;
      // Use the reaction closest to vertical inside the hull/road friction cone.
      // The tyres must counter its remaining horizontal force and yaw moment.
      JPH::Vec3 horizontal(normal.GetX()/normal.GetY(),0,normal.GetZ()/normal.GetY());
      const double slope=horizontal.Length();
      if (slope<=hullFriction) horizontal=JPH::Vec3::sZero();
      else horizontal*=float((slope-hullFriction)/(slope*(1+slope*hullFriction)));
      x[i]=arm.GetX()-arm.GetY()*horizontal.GetX();
      z[i]=arm.GetZ()-arm.GetY()*horizontal.GetZ();
      distribute(horizontal,(arm-center).Cross(horizontal).GetY(),counter[i],x[i],z[i]);
      x[i]/=halfTrack; z[i]/=halfBase;
    }
    const auto residual=state.residual;
    const double load=-residual[0];
    const double mx=residual[1]+load*x[0],mz=residual[2]+load*z[0];
    if (hardCount) state.hardLoads[0]=load;
    if (hardCount==1) state.residual={gap[0],mx,mz};
    else if (hardCount==2) {
      const double dx=x[1]-x[0],dz=z[1]-z[0],length=std::hypot(dx,dz);
      if (length<1e-6) return false;
      state.hardLoads[1]=-(mx*dx+mz*dz)/(length*length);
      state.hardLoads[0]-=state.hardLoads[1];
      state.residual={gap[0],gap[1],(mx*dz-mz*dx)/length};
    } else if (hardCount==3) {
      const double a=x[1]-x[0],b=x[2]-x[0],c=z[1]-z[0],d=z[2]-z[0];
      const double determinant=a*d-b*c;
      if (std::abs(determinant)<1e-6) return false;
      state.hardLoads[1]=(b*mz-d*mx)/determinant;
      state.hardLoads[2]=(c*mx-a*mz)/determinant;
      state.hardLoads[0]-=state.hardLoads[1]+state.hardLoads[2];
      state.residual=gap;
    }
    const float minimumNormalY=float(std::cos(request.maximumSlopeRadians));
    for (unsigned j=0;j<count;++j) if (state.wheels[j].load>0) {
      auto reaction=JPH::Vec3::sAxisY();
      if (side) reaction+=float(request.body.mass*request.body.chassis.gravity/wheelLoad)*sideCounter[j];
      for (unsigned i=0;i<hardCount;++i)
        reaction+=float(state.hardLoads[i]*request.body.mass*request.body.chassis.gravity/wheelLoad)*counter[i][j];
      if (reaction.Normalized().Dot(state.wheels[j].normal)<minimumNormalY) state.tractionAvailable=false;
      if (side) {
        // Allow for every station using its share of the locked belt's
        // brake force. The dry friction bound also holds across the belt.
        const auto& p=request.body.chassis;
        const auto& wheel=state.wheels[j];
        const float normal=reaction.Dot(wheel.normal);
        const auto tangent=(reaction-normal*wheel.normal).Length();
        if (tangent>normal*std::sqrt(p.trackLateralFriction*DrySurfaceFriction) ||
            tangent*wheel.load>request.body.mass*p.brakeAcceleration/count) state.tractionAvailable=false;
      }
    }
    return true;
  }
};

bool Stable(const Evaluation& state,unsigned count,double weight) {
  // A submerged neutral hull does not require a load-bearing support polygon.
  if (!state.tractionAvailable) return false;
  if (state.immersion>=1-1e-6) return true;
  std::vector<Point3> points;
  for (std::size_t i=0;i<state.hardLoads.size();++i) {
    if (state.hardLoads[i]<-1e-6) return false;
    if (state.hardLoads[i]>1e-6) points.push_back(state.hardArms[i]);
  }
  for (unsigned i=0; i<count; ++i) if (state.wheels[i].load>weight*1e-6) {
    // The controller deliberately applies forces at each neutral wheel center,
    // so stability uses those force sites, not a non-unique cylinder contact.
    const auto p=state.wheels[i].forcePoint-R(state.pose.position);
    points.push_back({p.GetX(),p.GetY(),p.GetZ()});
  }
  return SupportsProjectedCenter(std::move(points));
}
bool InEquilibrium(const Fit& fit,const Evaluation& state) {
  return state.Error()<=1.e-8 && Stable(state,fit.count,fit.request.body.mass*fit.request.body.chassis.gravity);
}
// At intermediate samples of a side step the feet often carry exactly
// the same loads. Recast all of them on the new ground before accepting
// the previous height and tilt. Only the current request sets the yaw.
bool MatchesWalkerStance(const Fit& fit,const double seed[3],Evaluation& state) {
  const auto& request=fit.request;
  const auto& chassis=request.body.chassis;
  // Skip the extra trial when the support rays already show a grade.
  if (std::abs(seed[1])>.0001 || std::abs(seed[2])>.0001) return false;
  double trial[3]={request.pose.position.y,0,0};
  if (chassis.uprightOnFeet) {
    if (std::abs(trial[0]-seed[0])>=.0001) return false;
  } else {
    // In the heading frame EvaluateSprings applies Rx(pitch) * Rz(roll).
    const auto up=RotateVector(Q(fit.heading.Conjugated()),*request.previousWalkerUp);
    if (!(up.y>0)) return false;
    trial[1]=std::atan2(-up.x,std::hypot(up.y,up.z));
    trial[2]=std::atan2(up.z,up.y);
  }
  if (!fit.Evaluate(trial,state)) return false;
  for (unsigned i=0;i<fit.count;++i) {
    const auto& foot=state.wheels[i];
    if (foot.load<=0 || std::abs(foot.point.GetY()-*request.centerSupportY)>=.0001 ||
        foot.normal.GetY()<=.99999f) return false;
  }
  // Only a levelled torso supplies pitch and roll reactions. A passive
  // chassis must also balance both moments about its centre of mass.
  if (!chassis.uprightOnFeet) return InEquilibrium(fit,state);
  return std::abs(state.residual[0])<=1.e-5 && Stable(state,fit.count,request.body.mass*chassis.gravity);
}
bool Balance(const Fit& fit,const double seed[3],double lift,Evaluation& state,double accepted[3]) {
  double parameters[3]={seed[0]+lift,seed[1],seed[2]};
  if (!fit.Evaluate(parameters,state,true,true)) return false;
  for (unsigned iteration=0; iteration<12 && state.Error()>1e-8; ++iteration) {
    double derivative[3][3],rhs[3],step[3];
    for (unsigned variable=0; variable<3; ++variable) {
      double perturbed[3]={parameters[0],parameters[1],parameters[2]};
      double delta=variable==0 ? 0.002 : 0.001;
      perturbed[variable]+=delta;
      Evaluation sample;
      // A derivative may be measured outside the admissible attitude set. It
      // is never an accepted pose: every line-search trial still enforces the
      // slope bound. Contact/layer/surface-normal filters remain unchanged.
      if (!fit.Evaluate(perturbed,sample,false,iteration==0)) {
        // At a mesh edge one perturbation can encounter a back face. Take
        // the derivative from the valid side of the same equilibrium pose.
        delta=-delta;
        perturbed[variable]=parameters[variable]+delta;
        if (!fit.Evaluate(perturbed,sample,false,iteration==0)) return false;
      }
      for (unsigned row=0; row<3; ++row)
        derivative[row][variable]=(sample.residual[row]-state.residual[row])/delta;
    }
    for (unsigned row=0; row<3; ++row) rhs[row]=-state.residual[row];
    if (!Solve(derivative,rhs,step)) return false;
    // Trust bounds limit trial steps, never alter a committed position or a
    // wheel's final travel. Every trial queries the actual scene again.
    double scale=1;
    if (std::abs(step[0])>0.25) scale=(std::min)(scale,0.25/std::abs(step[0]));
    for (unsigned i=1; i<3; ++i) if (std::abs(step[i])>0.1) scale=(std::min)(scale,0.1/std::abs(step[i]));
    bool improved=false;
    for (unsigned trial=0; trial<7; ++trial,scale*=0.5) {
      double candidate[3];
      for (unsigned i=0; i<3; ++i) candidate[i]=parameters[i]+step[i]*scale;
      Evaluation next;
      if (fit.Evaluate(candidate,next) && next.Error()<state.Error()) {
        std::copy(candidate,candidate+3,parameters); state=next; improved=true; break;
      }
    }
    if (!improved) return false;
  }
  if (!InEquilibrium(fit,state)) return false;
  std::copy(parameters,parameters+3,accepted);
  return true;
}
// The grounded torso constraint supplies pitch and roll reactions. Solve the
// remaining vertical equilibrium, then require an actual support polygon and
// the same wheel and hull checks used for a passive suspension.
bool BalanceOnFeet(const Fit& fit,const double seed[3],double incline,Evaluation& state) {
  const double height=seed[0];
  const auto& chassis=fit.request.body.chassis;
  const double reach=std::hypot(fit.halfTrack,fit.halfBase)*std::tan(fit.request.maximumSlopeRadians)+chassis.suspensionMaximum;
  double upper=height+reach;
  for (unsigned i=1;i<=32;++i) {
    double lower=height+reach*(1-i/16.);
    double pose[3]={lower,seed[1]*incline,seed[2]*incline};
    if (!fit.Evaluate(pose,state)) return false;
    if (state.residual[0]<0) { upper=lower; continue; }
    for (unsigned j=0;j<32 && std::abs(state.residual[0])>1.e-5;++j) {
      pose[0]=.5*(lower+upper);
      if (!fit.Evaluate(pose,state)) return false;
      if (state.residual[0]>0) lower=pose[0]; else upper=pose[0];
    }
    return std::abs(state.residual[0])<1.e-4 && Stable(state,fit.count,fit.request.body.mass*chassis.gravity);
  }
  return false;
}
SpawnStatus Clear(const JPH::PhysicsSystem& physics,const JPH::Shape& shape,const Pose& pose,
                  const Bounds& bounds,JPH::BodyID ignore,const JPH::ObjectLayerFilter& occupancy) {
  const auto transform=RigidTransform(Q(pose.rotation),R(pose.position));
  const auto box=shape.GetWorldSpaceBounds(transform,JPH::Vec3::sReplicate(1));
  const auto low=P(JPH::RVec3(box.mMin)),high=P(JPH::RVec3(box.mMax));
  if (low.x<bounds.minimum.x || low.y<bounds.minimum.y || low.z<bounds.minimum.z ||
      high.x>bounds.maximum.x || high.y>bounds.maximum.y || high.z>bounds.maximum.z) return SpawnStatus::OutOfBounds;
  JPH::CollideShapeSettings settings;
  settings.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
  const bool cylinder=shape.GetSubType()==JPH::EShapeSubType::Cylinder;
  if (cylinder) settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
  physics.GetNarrowPhaseQuery().CollideShape(&shape,JPH::Vec3::sReplicate(1),transform,
      settings,R(pose.position),hits,{},occupancy,JPH::IgnoreSingleBodyFilter(ignore));
  for (const auto& hit:hits.mHits) {
    const float depth=cylinder ? ContactNormalPenetration(hit,physics.GetPhysicsSettings(),R(pose.position))
                               : hit.mPenetrationDepth;
    if (depth>0.0005f) return SpawnStatus::Occupied;
  }
  return SpawnStatus::Created;
}

using ContactTriangle=std::array<Point3,3>;

// A long overhang can touch a crest between the authored corners of its
// underside. Only an upward face in the chassis' selected static road layer
// can supply the extra reaction. All unit and wall contacts remain obstacles.
float AddGroundWitnesses(const Fit& fit,const Evaluation& state,std::vector<Point3>& sites,std::size_t limit,
    std::optional<ContactTriangle>* patch=nullptr) {
  const auto origin=R(state.pose.position);
  const auto rotation=Q(state.pose.rotation);
  JPH::CollideShapeSettings settings;
  settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
  fit.physics.GetNarrowPhaseQuery().CollideShape(&fit.hull,JPH::Vec3::sOne(),RigidTransform(rotation,origin),
      settings,origin,hits,{},StaticOnly{},fit.filter);
  const double minimumY=std::cos(fit.request.maximumSlopeRadians);
  JPH::ContactPoints edge;
  float deepest=.0005f;
  JPH::Vec3 witness=JPH::Vec3::sZero();
  float witnessDepth=.0005f;
  float patchDepth=.0005f;
  for (const auto& hit:hits.mHits) {
    if (fit.request.body.vehicleHull->hasFootPlates &&
        fit.hull.GetSubShapeUserData(hit.mSubShapeID1)!=VehicleHull::FootPlateTag) continue;
    const auto normal=hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
    if (hit.mPenetrationDepth<=.0005f || -normal.GetY()<minimumY) continue;
    const auto road=origin+hit.mContactPointOn2;
    if (road.GetY()<fit.request.supportMinimumY || road.GetY()>fit.request.supportMaximumY) continue;
    JPH::BodyLockRead lock(fit.physics.GetBodyLockInterface(),hit.mBodyID2);
    if (!lock.Succeeded()) continue;
    const auto roadNormal=lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,road);
    if (roadNormal.GetY()<minimumY) continue;
    // An underside touching an ordinary single road plane is a collision
    // unless the profile declares a rigid sole. Look for breakover support
    // only where the tyres and the rigid contact are on different planes.
    if (std::none_of(state.wheels.begin(),state.wheels.begin()+fit.count,[&](const WheelContact& wheel){
      return wheel.load>0 && std::abs(JPH::Vec3(wheel.point-road).Dot(roadNormal))>.001f;
    })) continue;
    if (hit.mPenetrationDepth>witnessDepth) {
      witness=rotation.Conjugated()*hit.mContactPointOn1;
      witnessDepth=hit.mPenetrationDepth;
    }
    JPH::ContactPoints one,two;
    const auto& physics=fit.physics.GetPhysicsSettings();
    JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1,hit.mContactPointOn2,hit.mPenetrationAxis,
        physics.mSpeculativeContactDistance+physics.mManifoldTolerance,hit.mShape1Face,hit.mShape2Face,
        one,two JPH_IF_DEBUG_RENDERER(, origin));
    if (patch && one.size()>=3 && hit.mPenetrationDepth>patchDepth) {
      const auto a=one.front();
      const auto length=[&](JPH::Vec3Arg p){return (p-a).LengthSq();};
      const auto b=*std::max_element(one.begin(),one.end(),[&](auto p,auto q){return length(p)<length(q);});
      const auto area=[&](JPH::Vec3Arg p){return (b-a).Cross(p-a).LengthSq();};
      const auto c=*std::max_element(one.begin(),one.end(),[&](auto p,auto q){return area(p)<area(q);});
      if (area(c)>1e-8f) {
        const auto center=(a+b+c)/3;
        // Sample inside this single clipped face. A ray on its outer edge
        // can alternate between the ledge and the lower road during a tilt.
        const auto inside=[&](JPH::Vec3Arg p){return P(JPH::RVec3(rotation.Conjugated()*(p+.05f*(center-p))));};
        const ContactTriangle measured{inside(a),inside(b),inside(c)};
        if (std::all_of(measured.begin(),measured.end(),[](Point3 p){return p.y<0;})) {
          *patch=measured;
          patchDepth=hit.mPenetrationDepth;
        }
      }
    }
    for (JPH::ContactPoints::size_type i=0;i<one.size();++i) {
      const auto p=rotation.Conjugated()*one[i];
      const float depth=(one[i]-two[i]).Dot(normal);
      if (depth<=.0005f || p.GetY()>=0 || std::any_of(sites.begin(),sites.end(),[&](Point3 v){
            return std::hypot(p.GetX()-v.x,p.GetY()-v.y,p.GetZ()-v.z)<.001;
          })) continue;
      if (depth>deepest+.0005f) edge.clear();
      if (depth>=deepest-.0005f && edge.size()<edge.capacity()) edge.push_back(p);
      deepest=std::max(deepest,depth);
    }
  }
  const auto add=[&](JPH::Vec3Arg p) {
    if (sites.size()<limit && p.GetY()<0 && std::none_of(sites.begin(),sites.end(),[&](Point3 v) {
      return std::hypot(p.GetX()-v.x,p.GetY()-v.y,p.GetZ()-v.z)<.001;
    })) sites.push_back({p.GetX(),p.GetY(),p.GetZ()});
  };
  const auto furthest=[&](JPH::Vec3Arg p) {
    return *std::max_element(edge.begin(),edge.end(),[&](JPH::Vec3Arg a,JPH::Vec3Arg b){
      return (a-p).LengthSq()<(b-p).LengthSq();
    });
  };
  // A clipped edge can consist entirely of known endpoints while the closest
  // point on its interior has moved after tilting the body.
  if (witnessDepth>.0005f) add(witness);
  if (edge.empty()) return witnessDepth;
  const auto a=furthest(edge.front()),b=furthest(a);
  add(a);
  add(b);
  return witnessDepth;
}

ChassisGroundResult ValidatePose(const Fit& fit,const Evaluation& state,const Bounds& bounds,JPH::BodyID ignoredUnit,const JPH::ObjectLayerFilter& occupancy) {
  ChassisGroundResult result;
  const auto& request=fit.request;
  const auto& physics=fit.physics;
  const auto& hull=fit.hull;
  std::optional<JPH::BodyID> center;
  const auto& p=request.body.chassis;
  for (unsigned i=0; i<fit.count; ++i) {
    const auto& wheel=state.wheels[i];
    WheelContact runtime;
    // The first vehicle step uses the library's regular cast tolerance.
    // Check the actual support band, surface and travel again at that precision.
    if (!fit.QueryWheel(state.pose,i,p.suspensionMaximum,runtime,JPH::cDefaultCollisionTolerance) ||
        runtime.body.IsInvalid()!=wheel.body.IsInvalid() ||
        std::abs(runtime.length-wheel.length)>request.maximumSupportGap) return result;
    if (!wheel.body.IsInvalid()) {
      if (std::min(wheel.length,runtime.length)<p.suspensionMinimum-0.0001 ||
          std::max(wheel.length,runtime.length)>p.suspensionMaximum+0.0001) return result;
      if (HasUpwardNormal(wheel.normal)!=HasUpwardNormal(runtime.normal)) return result;
      if (!HasUpwardNormal(runtime.normal)) {
        if (runtime.body!=wheel.body || runtime.normal.Dot(wheel.normal)<.99999f) return result;
        continue;
      }
      if (result.support.IsInvalid()) result.support=runtime.body;
      else if (runtime.body!=result.support && wheel.load>0 && request.centerSupportY) {
        // On a joint, prefer the road beneath the body centre only if a
        // loaded tyre also reaches it. Never promote a deck by ray alone.
        if (!center) center=fit.CenterSurface();
        if (runtime.body==*center) result.support=runtime.body;
      }
    }
  }
  if (result.support.IsInvalid()) {
    // A fully submerged neutral hull needs no spring load. Its free wheel may
    // stop just short of the ground at the cast endpoint. Prove nearby ground
    // within the request's explicit gap without inventing a runtime contact,
    // preload, changed suspension length or pose correction.
    if (state.immersion<1-1e-6) return result;
    for (unsigned i=0; i<fit.count; ++i) {
      WheelContact witness;
      if (fit.QueryWheel(state.pose,i,p.suspensionMaximum+request.maximumSupportGap,witness) &&
          !witness.body.IsInvalid() && HasUpwardNormal(witness.normal)) { result.support=witness.body; break; }
    }
    if (result.support.IsInvalid()) return result;
  }
  result.status=Clear(physics,hull,state.pose,bounds,ignoredUnit,occupancy);
  if (result.status!=SpawnStatus::Created) return result;
  const auto rotation=Q(state.pose.rotation);
  for (unsigned i=0; i<fit.count; ++i) {
    const auto& axle=*fit.axles[i];
    const JPH::CylinderShape tire(float(axle.width*0.5),float(axle.radius),0);
    Pose wheel;
    wheel.position=P(R(state.pose.position)+rotation*(fit.attachments[i]-
        JPH::Vec3(0,float(state.wheels[i].length),0)));
    wheel.rotation=Q(rotation*JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),JPH::JPH_PI*0.5f));
    result.status=Clear(physics,tire,wheel,bounds,ignoredUnit,occupancy);
    if (result.status!=SpawnStatus::Created) return result;
  }
  result.pose=state.pose;
  return result;
}
}

std::optional<Pose> EstimateWheelPlane(const JPH::PhysicsSystem& physics,const SpawnRequest& request,
    const JPH::Shape& hull,const JPH::BodyFilter& supportFilter) {
  // Share the solver's ray plane, including its handling of deck edges.
  // No spring equilibrium, tyre casts or right to occupy this pose.
  unsigned casts=0;
  Fit fit(physics,request,hull,supportFilter,casts,{});
  double seed[3];
  if (!fit.Seed(seed) || !std::isfinite(seed[0]) || !std::isfinite(seed[1]) || !std::isfinite(seed[2])) return {};
  const auto rotation=(fit.heading*JPH::Quat::sRotation(JPH::Vec3::sAxisX(),float(seed[2]))*
      JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),float(seed[1]))).Normalized();
  if ((rotation*JPH::Vec3::sAxisY()).GetY()<std::cos(request.maximumSlopeRadians)) return {};
  return Pose{{request.pose.position.x,seed[0],request.pose.position.z},Q(rotation)};
}

ChassisGroundResult FitChassisGround(const JPH::PhysicsSystem& physics,
    const SpawnRequest& request,const JPH::Shape& hull,const Bounds& bounds,
    const JPH::BodyFilter& supportFilter,const JPH::ObjectLayerFilter& occupancy,unsigned& wheelCasts,
    JPH::BodyID ignoredUnit,std::optional<double> waterHeight) {
  ChassisGroundResult result;
  if (!IsChassis(request.body.motion) || !ValidChassis(request.body) ||
      (Q(request.pose.rotation).Normalized()*JPH::Vec3::sAxisY()).GetY()<0.99999f) {
    result.status=SpawnStatus::Invalid; return result;
  }
  Fit fit(physics,request,hull,supportFilter,wheelCasts,waterHeight);
  double seed[3];
  std::optional<double> levelSeed;
  if (!fit.Seed(seed,{},&levelSeed)) return result;
  if (request.previousWalkerUp && request.body.chassis.articulatedPads && request.centerSupportY && !waterHeight) {
    Evaluation previous;
    if (MatchesWalkerStance(fit,seed,previous)) {
      const auto stance=ValidatePose(fit,previous,bounds,ignoredUnit,occupancy);
      if (stance.status==SpawnStatus::Created) return stance;
    }
  }
  const auto standingStance=[&]() {
    Evaluation state;
    for (int step=0;step<=16;++step) {
      if (BalanceOnFeet(fit,seed,step/16.,state)) {
        auto stance=ValidatePose(fit,state,bounds,ignoredUnit,occupancy);
        if (stance.status!=SpawnStatus::NoSupport) return stance;
      }
    }
    return ChassisGroundResult{};
  };
  if (request.body.chassis.uprightOnFeet) return standingStance();
  std::array<double,3> wheelSeed{seed[0],seed[1],seed[2]};
  const auto solve=[&](std::optional<Evaluation>* blocked=nullptr) {
    Evaluation state;
    double fitted[3];
    const double preload=request.body.chassis.restCompression;
    if (!Balance(fit,wheelSeed.data(),0,state,fitted) && !Balance(fit,seed,preload,state,fitted)) {
      // Raising the initial pose by the full preload can unload every
      // spring, leaving no usable pitch or roll derivative. Start with
      // partial compression if the springs alone are fitting the chassis.
      if (fit.hardCount || !Balance(fit,seed,.5*preload,state,fitted)) return ChassisGroundResult{};
    }
    if (fit.hardCount==0) std::copy(fitted,fitted+3,wheelSeed.begin());
    const auto placement=ValidatePose(fit,state,bounds,ignoredUnit,occupancy);
    if (fit.extrapolateSprings && placement.status==SpawnStatus::Created) {
      fit.extrapolateSprings=false;
      const bool supported=fit.Evaluate(fitted,state) && InEquilibrium(fit,state);
      fit.extrapolateSprings=true;
      if (!supported) return ChassisGroundResult{};
    }
    if (blocked && placement.status!=SpawnStatus::Created) *blocked=state;
    return placement;
  };
  std::optional<Evaluation> initial;
  result=solve(&initial);
  // A resting mount can redistribute its vertical spring force between
  // the heels and toes when their passive loads fail to balance on a bank.
  if (result.status==SpawnStatus::NoSupport && HasPairedLegSprings(request.body.chassis)) {
    const auto stance=standingStance();
    if (stance.status==SpawnStatus::Created) return stance;
  }
  if (result.status==SpawnStatus::NoSupport && request.centerSupportY) {
    // Only the initial guess changes. Use the full suspension casts, load
    // balance, support polygon and occupancy checks for each candidate.
    const auto tryDeck=[&](const double guess[3]) {
      Evaluation state;
      double fitted[3];
      if (!Balance(fit,guess,0,state,fitted)) return false;
      const auto candidate=ValidatePose(fit,state,bounds,ignoredUnit,occupancy);
      if (candidate.status!=SpawnStatus::Created) return false;
      result=candidate;
      return true;
    };
    if (!request.requiredSurface) {
      // Exclude lower floors under wheels hanging over a deck edge.
      const auto center=fit.CenterSurface();
      double deck[3];
      if (!center.IsInvalid() && fit.Seed(deck,center) && tryDeck(deck)) return result;
    }
    if (levelSeed) {
      const double level[3]={*levelSeed,0,0};
      if (tryDeck(level)) return result;
    }
  }
  const auto solveStops=[&](ChassisGroundResult candidate,std::optional<Evaluation>& blocked) {
    while (candidate.status==SpawnStatus::NoSupport && blocked && fit.hardCount<fit.hardContacts.size()) {
      const int bottomed=fit.MostCompressedWheel(*blocked);
      if (bottomed<0) break;
      fit.hardContacts[fit.hardCount++]={{},bottomed};
      blocked.reset();
      candidate=solve(&blocked);
    }
    return candidate;
  };
  if (result.status==SpawnStatus::NoSupport && !request.body.chassis.articulatedPads &&
      (!initial || fit.MostCompressedWheel(*initial)>=0)) {
    // A heavily loaded axle can balance the body on its compression stops
    // without any hull contact. Extrapolate the spring for the trial pose to
    // identify which stop to activate. ValidatePose checks native wheel travel.
    const auto originalSeed=wheelSeed;
    fit.extrapolateSprings=true;
    std::optional<Evaluation> trial;
    const auto elastic=solve(&trial);
    const auto supported=solveStops(elastic,trial);
    fit.extrapolateSprings=false;
    fit.hardCount=0;
    if (supported.status==SpawnStatus::Created) return supported;
    wheelSeed=originalSeed;
    if (!initial && supported.status==SpawnStatus::Occupied && trial) initial=trial;
  }
  if (result.status==SpawnStatus::Created || !request.body.vehicleHull) return result;
  // A rigid implement can take load at one corner or along an edge. Try
  // those active contacts only if the springs alone do not give a clear
  // equilibrium. Every candidate still undergoes the full hull/wheel check.
  const auto& corners=request.body.vehicleHull->rigidSole;
  for (unsigned i=0;i<corners.size();++i) {
    fit.hardContacts[0]={corners[i]};
    for (unsigned j=i;j<corners.size();++j) {
      fit.hardCount=i==j ? 1u : 2u;
      fit.hardContacts[1]={corners[j]};
      const auto candidate=solve();
      if (candidate.status==SpawnStatus::Created) return candidate;
    }
  }
  if (!initial || (result.status!=SpawnStatus::Occupied && result.status!=SpawnStatus::NoSupport) ||
      (request.body.chassis.articulatedPads && !request.body.vehicleHull->hasFootPlates)) return result;
  std::vector<Point3> sites(corners.begin(),corners.end());
  const auto limit=sites.size()+9;
  std::optional<ContactTriangle> patch;
  AddGroundWitnesses(fit,*initial,sites,limit,&patch);
  const auto tryBearing=[&](std::size_t i,std::size_t j,std::optional<Evaluation>& blocked) {
    fit.hardContacts[0]={sites[i]};
    fit.hardContacts[1]={sites[j]};
    fit.hardCount=i==j ? 1u : 2u;
    const auto candidate=solve(&blocked);
    return solveStops(candidate,blocked);
  };
  // A chassis has two attitude degrees of freedom in addition to height.
  // The spring reactions can be balanced with one extra point or an edge.
  // Requery after tilting as the contact can move along the underside.
  std::size_t first=corners.size();
  while (first<sites.size()) {
    const auto end=sites.size();
    float bestDepth=std::numeric_limits<float>::infinity();
    std::vector<Point3> nextSites;
    for (std::size_t i=first;i<end;++i) {
      for (std::size_t offset=0;offset<=i;++offset) {
        std::optional<Evaluation> blocked;
        const auto candidate=tryBearing(i,i-offset,blocked);
        if (candidate.status==SpawnStatus::Created) return candidate;
        if (candidate.status!=SpawnStatus::Occupied || !blocked || end>=limit) continue;
        auto trialSites=sites;
        const float depth=AddGroundWitnesses(fit,*blocked,trialSites,limit);
        if (trialSites.size()>end && depth<bestDepth) {
          bestDepth=depth;
          nextSites=std::move(trialSites);
        }
      }
    }
    if (nextSites.empty()) break;
    // Start the next refinement at the posture closest to clearing the road.
    // A tilted trial can put the contact on the opposite side of the blade.
    first=end;
    sites=std::move(nextSites);
  }
  // A broad chassis can rest on a patch of road. One point or an edge leaves
  // an attitude free and may put another corner below the road. Test the
  // triangles formed by the (at most nine) measured contacts of that patch.
  const auto seat=[&](const ContactTriangle& points) {
    for (unsigned i=0;i<points.size();++i) fit.hardContacts[i]={points[i]};
    fit.hardCount=3;
    return solve();
  };
  if (patch) {
    const auto placement=seat(*patch);
    if (placement.status==SpawnStatus::Created) return placement;
  }
  for (std::size_t i=corners.size();i<sites.size();++i) {
    for (std::size_t j=i+1;j<sites.size();++j) {
      for (std::size_t k=j+1;k<sites.size();++k) {
        const auto placement=seat({sites[i],sites[j],sites[k]});
        if (placement.status==SpawnStatus::Created) return placement;
      }
    }
  }
  return result;
}
}
