#include "PhysicsWorld.h"
#include "PhysicsSnapshot.h"
#include "VehicleHull.h"
#include "DrumMotion.h"
#include "ChassisMotion.h"
#include "ChassisShape.h"
#include "ChassisGroundFit.h"
#include "FlightMotion.h"
#include "WaterMotion.h"
#include "PhysicsTransform.h"
#include "ContactDepth.h"
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <algorithm>
#include <array>
#include <mutex>
#include <tuple>
#include <exception>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <limits>
#include <stdexcept>

namespace rr2nw::physics {
unsigned SimulationLanes();
namespace {
constexpr JPH::ObjectLayer kStatic=0,kUnit=1,kCharacterProxy=2;
constexpr float kSubstep=float(PhysicsWorld::TickSeconds/2);
constexpr double kSkin=PhysicsWorld::ContactSkin;
void Check(bool valid,const char* message) { if (!valid) throw std::runtime_error(message); }
bool RefuseSurface(SurfaceAnimationFailure* failure,SurfaceAnimationFailureReason reason,SurfaceId surface) {
  if (failure) *failure={reason,surface};
  return false;
}
bool Finite(double x) { return std::isfinite(x) && std::abs(x)<=1e7; }
bool Finite(Point3 p) { return Finite(p.x) && Finite(p.y) && Finite(p.z); }
bool PassengerCarrier(MotionKind kind) { return IsChassis(kind) || IsFlight(kind) || kind==MotionKind::Drum || kind==MotionKind::Boat; }
JPH::RVec3 R(Point3 p) { return {p.x,p.y,p.z}; }
JPH::Vec3 V(Point3 p) { return {float(p.x),float(p.y),float(p.z)}; }
Point3 P(JPH::RVec3 p) { return {p.GetX(),p.GetY(),p.GetZ()}; }
JPH::Quat Q(Quaternion q) { return {float(q.x),float(q.y),float(q.z),float(q.w)}; }
Quaternion Q(JPH::Quat q) { return {q.GetX(),q.GetY(),q.GetZ(),q.GetW()}; }
bool Valid(Quaternion q) {
  return Finite(q.x) && Finite(q.y) && Finite(q.z) && Finite(q.w) &&
      std::abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)<1e-6;
}
bool Contains(const Bounds& bounds,Point3 p) {
  return p.x>=bounds.minimum.x && p.x<=bounds.maximum.x &&
      p.y>=bounds.minimum.y && p.y<=bounds.maximum.y && p.z>=bounds.minimum.z && p.z<=bounds.maximum.z;
}
bool ValidBox(Point3 half) {
  return Finite(half) && half.x>=0 && half.y>=0 && half.z>=0 &&
      half.x<=1e5 && half.y<=1e5 && half.z<=1e5;
}
JPH::RefConst<JPH::Shape> SurfaceBox(Point3 half) {
  if (half.x==0 || half.y==0 || half.z==0) return new JPH::EmptyShape;
  return new JPH::BoxShape(V(half),0);
}
void InitializeBackend() {
  struct Lifetime {
    Lifetime() {
      Check(JPH::Factory::sInstance==nullptr,"Jolt was initialized by another owner");
#ifdef JPH_ENABLE_ASSERTS
      // Keep the debug break, but give headless test runners a diagnostic.
      JPH::AssertFailed=[](const char* expression,const char* message,const char* file,JPH::uint line) {
        std::fprintf(stderr,"%s(%u): Jolt assertion failed: %s%s%s\n",file,line,expression,
            message ? " - " : "",message ? message : "");
        std::fflush(stderr);
        return true;
      };
#endif
      JPH::RegisterDefaultAllocator();
      JPH::Factory::sInstance=new JPH::Factory;
      JPH::RegisterTypes();
    }
    ~Lifetime() { JPH::UnregisterTypes(); delete JPH::Factory::sInstance; JPH::Factory::sInstance=nullptr; }
  };
  static Lifetime lifetime;
}
struct BroadLayers final : JPH::BroadPhaseLayerInterface {
  JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(layer==kStatic ? 0 : 1); }
};
struct BroadFilter final : JPH::ObjectVsBroadPhaseLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer a,JPH::BroadPhaseLayer b) const override { return a!=kStatic || b==JPH::BroadPhaseLayer(1); }
};
struct PairFilter final : JPH::ObjectLayerPairFilter {
  bool ShouldCollide(JPH::ObjectLayer a,JPH::ObjectLayer b) const override {
    return !(a==kCharacterProxy && b==kCharacterProxy) && (a!=kStatic || b!=kStatic);
  }
};
struct StaticOnly final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==kStatic; }
};
// Sweep the full landing footprint so a roof, bridge, or sloped pad can
// support one side before the centre crosses it.
std::optional<float> FloorGap(const JPH::PhysicsSystem& system,JPH::BodyID body,float distance,JPH::Vec3* landingNormal=nullptr) {
  const auto& bodies=system.GetBodyInterface();
  const auto transform=bodies.GetCenterOfMassTransform(body);
  const JPH::RShapeCast down(bodies.GetShape(body),JPH::Vec3::sOne(),transform,JPH::Vec3(0,-distance,0));
  struct Floor final:JPH::CastShapeCollector {
    std::optional<float> fraction;
    JPH::BodyID body;
    JPH::SubShapeID surface;
    JPH::Vec3 onSurface;
    void AddHit(const JPH::ShapeCastResult& hit) override {
      const auto n=-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
      if (n.GetY()<=.6f) return;
      if (!fraction || hit.mFraction<*fraction) {
        fraction=hit.mFraction;
        body=hit.mBodyID2; surface=hit.mSubShapeID2;
        onSurface=hit.mContactPointOn2;
        if (*fraction==0) ForceEarlyOut(); else UpdateEarlyOutFraction(*fraction);
      }
    }
  } floor;
  system.GetNarrowPhaseQuery().CastShape(down,{},transform.GetTranslation(),floor,{},StaticOnly{});
  if (!floor.fraction) return {};
  const float gap=*floor.fraction*distance;
  if (landingNormal) {
    JPH::BodyLockRead lock(system.GetBodyLockInterface(),floor.body);
    if (lock.Succeeded()) {
      const auto normal=lock.GetBody().GetWorldSpaceSurfaceNormal(floor.surface,transform.GetTranslation()+floor.onSurface);
      if (normal.GetY()>.6f) *landingNormal=normal;
    }
  }
  return gap;
}
FlightContact RotorGround(const JPH::PhysicsSystem& system,JPH::BodyID body,bool measureTrim=false) {
  const auto& bodies=system.GetBodyInterface();
  const auto transform=bodies.GetCenterOfMassTransform(body);
  const auto center=transform.GetTranslation();
  JPH::CollideShapeSettings settings;
  const float contactDistance=2*float(kSkin);
  settings.mMaxSeparationDistance=measureTrim ? 2*system.GetPhysicsSettings().mSpeculativeContactDistance : contactDistance;
  settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
  system.GetNarrowPhaseQuery().CollideShape(bodies.GetShape(body),JPH::Vec3::sOne(),transform,settings,center,hits,{},StaticOnly{});
  if (!hits.HadHit()) return {};
  const auto up=transform.GetAxisY();
  const auto linear=bodies.GetLinearVelocity(body),angular=bodies.GetAngularVelocity(body);
  std::vector<Point3> supports,clearances;
  FlightContact contact;
  JPH::Vec3 sum=JPH::Vec3::sZero();
  for (const auto& hit:hits.mHits) {
    const auto normal=-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
    if (normal.GetY()<=.6f) continue;
    const bool touching=hit.mPenetrationDepth>=-contactDistance;
    if (touching) contact.state=FlightGround::Touching;
    if (up.Dot(normal)<=.6f) continue;
    JPH::ContactPoints hull,floor;
    JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1,hit.mContactPointOn2,hit.mPenetrationAxis,
        settings.mMaxSeparationDistance,hit.mShape1Face,hit.mShape2Face,hull,floor JPH_IF_DEBUG_RENDERER(, center));
    bool gear=false;
    for (JPH::uint i=0;i<hull.size();++i) {
      // A rotor or a high wing can catch on both edges of a gap while the
      // cabin hangs between them. Only the underside below the mass centre
      // can transfer the aircraft onto its landing gear.
      if (hull[i].Dot(up)>=0) continue;
      const auto gap=(hull[i]-floor[i]).Dot(normal);
      // Project the face gap onto gravity so points from adjacent slopes
      // describe the attitude at which the remaining gear would touch.
      if (measureTrim)
        clearances.push_back({hull[i].GetX(),-gap/normal.GetY(),hull[i].GetZ()});
      if (!touching || gap>contactDistance) continue;
      gear=true;
      // Points from this query are relative to the COM in world axes. Include
      // the deck's velocity so a lift carrying a stationary craft can bear it.
      const auto relative=linear+angular.Cross(hull[i])-bodies.GetPointVelocity(hit.mBodyID2,center+floor[i]);
      if (relative.LengthSq()*kSubstep*kSubstep<=contactDistance*contactDistance)
        supports.push_back({floor[i].GetX(),0,floor[i].GetZ()});
    }
    if (gear) sum+=normal;
  }
  contact.normal=sum.NormalizedOr(JPH::Vec3::sZero());
  if (SupportsProjectedCenter(std::move(supports))) contact.state=FlightGround::Supported;
  else if (measureTrim && contact.state==FlightGround::Touching && !contact.normal.IsNearZero()) {
    if (const auto tilt=LandingTrim(clearances)) {
      const auto normal=JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),*tilt)*up;
      if (normal.GetY()>.6f) { contact.normal=normal; contact.gearTrim=true; }
    }
  }
  return contact;
}
double RotorDescent(const JPH::PhysicsSystem& system,JPH::BodyID body,const FlightProfile& flight,double requested,FlightContact& ground) {
  // Look down as far as the current stopping distance, allowing for the
  // collective response. Reserve thrust for tilt and settle at 0.5 m/s.
  const double brake=.4*std::min(flight.gravity,flight.acceleration);
  const double down=std::max(0.,-double(system.GetBodyInterface().GetLinearVelocity(body).GetY()));
  const float range=float(2+down/flight.response+down*down/(2*brake));
  const auto gap=FloorGap(system,body,range,ground.state==FlightGround::Airborne ? &ground.normal : nullptr);
  if (!gap) return requested;
  const double lag=brake/flight.response;
  const double approach=std::sqrt((.5+lag)*(.5+lag)+2*brake*(*gap))-lag;
  return std::max(requested,-approach);
}
struct CharacterQuery final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer!=kCharacterProxy; }
};
struct UnitsOnly final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer!=kStatic; }
};
struct CharacterContactPolicy final : JPH::CharacterContactListener {
  // Virtual characters block each other. A neighbour's requested velocity is
  // not an infinite-mass pusher; both must move through their own controller.
  void OnCharacterContactAdded(const JPH::CharacterVirtual*,const JPH::CharacterContact&,
      JPH::CharacterContactSettings& settings) override { settings.mCanPushCharacter=false; }
  void OnCharacterContactPersisted(const JPH::CharacterVirtual*,const JPH::CharacterContact&,
      JPH::CharacterContactSettings& settings) override { settings.mCanPushCharacter=false; }
};
// The preview occupies no body and must never wake or push queried bodies.
struct WalkingPreviewContacts final : JPH::CharacterContactListener {
  void OnContactAdded(const JPH::CharacterVirtual*,const JPH::CharacterContact&,
      JPH::CharacterContactSettings& settings) override { settings.mCanReceiveImpulses=false; }
  void OnContactPersisted(const JPH::CharacterVirtual*,const JPH::CharacterContact&,
      JPH::CharacterContactSettings& settings) override { settings.mCanReceiveImpulses=false; }
};
struct WalkingPreview {
  WalkingPreviewContacts contacts;
  JPH::ObjectLayerFilter layers;
  JPH::IgnoreSingleBodyFilter self;
  JPH::CharacterVirtualSettings settings;
  JPH::CharacterVirtual character;
  static JPH::CharacterVirtualSettings Settings(const JPH::CharacterVirtual& live) {
    auto copy=live.GetCharacterVirtualSettings();
    copy.mInnerBodyShape=nullptr;
    copy.mMass=0;
    return copy;
  }
  WalkingPreview(const JPH::CharacterVirtual& live,JPH::BodyID proxy,JPH::PhysicsSystem& physics,
      JPH::TempAllocator& allocator,std::optional<Point3> stance={})
      : self(proxy),settings(Settings(live)),
        character(&settings,stance ? R(*stance) : live.GetPosition(),live.GetRotation(),&physics) {
    character.SetListener(&contacts);
    if (!stance) character.SetLinearVelocity(live.GetLinearVelocity());
    // Other walkers have solid proxies. Ignore only the one we are copying.
    character.RefreshContacts({},layers,self,{},allocator);
  }
};
// A half-radius cell has a half-diagonal of 0.354 radii. A capsule of
// radius 0.6 r at its centre lies inside every standing capsule in that
// cell at the spawn height. Only an overlap of this core closes the cell.
// Explore the remaining cells, allowing turns. Reaching the boundary
// (eight radii) leaves the spawn admissible, even if the exit is uncertain.
bool EnclosesStance(const JPH::Body& vehicle,Point3 center,double step,const JPH::Shape& core) {
  const auto solid=vehicle.GetTransformedShape();
  constexpr int half=16,width=2*half+1;
  std::array<bool,width*width> seen{};
  std::array<int,width*width> stack;
  stack[0]=half*width+half;
  seen[stack[0]]=true;
  int pending=1;
  while (pending) {
    const int cell=stack[--pending];
    for (int next:{cell+1,cell-1,cell+width,cell-width}) {
      if (seen[next]) continue;
      seen[next]=true;
      const int x=next%width-half,z=next/width-half;
      if (std::abs(x)==half || std::abs(z)==half) return false;
      const auto p=R({center.x+x*step,center.y,center.z+z*step});
      JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hit;
      solid.CollideShape(&core,JPH::Vec3::sOne(),JPH::RMat44::sTranslation(p),{},p,hit);
      if (!hit.HadHit()) stack[pending++]=next;
    }
  }
  return true;
}

struct OnlySurface final : JPH::BodyFilter {
  OnlySurface(JPH::BodyID value,const std::vector<JPH::BodyID>& all,SurfaceId terrain) : id(value),statics(all),firstTerrain(terrain) {}
  bool ShouldCollide(const JPH::BodyID& other) const override {
    return (id.IsInvalid() || id==other) && (!firstTerrain || RegisteredSurface(statics,other)>=firstTerrain);
  }
  JPH::BodyID id;
  const std::vector<JPH::BodyID>& statics;
  SurfaceId firstTerrain;
};

JPH::RefConst<JPH::Shape> Mesh(const TriangleMesh& mesh,Point3 origin={0,0,0}) {
  JPH::TriangleList triangles;
  triangles.reserve(mesh.triangles.size());
  const auto vertex=[&](std::uint32_t index) {
    const auto& p=mesh.vertices.at(index);
    Check(Finite(p),"non-finite world geometry");
    return JPH::Float3(float(p.x-origin.x),float(p.y-origin.y),float(p.z-origin.z));
  };
  for (const auto& t : mesh.triangles) triangles.emplace_back(vertex(t.a),vertex(t.b),vertex(t.c));
  const auto result=JPH::MeshShapeSettings(triangles).Create();
  Check(!result.HasError(),"world collision mesh rejected");
  return result.Get();
}
Quaternion Rotation(const StaticPlacement& placement) {
  const auto& m=placement.transform;
  // Keep the public model/COM conversion in double precision. Narrowing to
  // the backend's float quaternion belongs at native body creation only.
  // Use a well-conditioned component to avoid cancellation near a half turn.
  double q[4]{};
  const double trace=m[0][0]+m[1][1]+m[2][2];
  if (trace>0) {
    const double s=2*std::sqrt(1+trace);
    q[0]=(m[2][1]-m[1][2])/s;
    q[1]=(m[0][2]-m[2][0])/s;
    q[2]=(m[1][0]-m[0][1])/s;
    q[3]=s/4;
  } else {
    unsigned i=m[1][1]>m[0][0] ? 1 : 0;
    if (m[2][2]>m[i][i]) i=2;
    const unsigned j=(i+1)%3,k=(j+1)%3;
    const double s=2*std::sqrt(1+m[i][i]-m[j][j]-m[k][k]);
    q[i]=s/4;
    q[j]=(m[i][j]+m[j][i])/s;
    q[k]=(m[i][k]+m[k][i])/s;
    q[3]=(m[k][j]-m[j][k])/s;
  }
  const double norm=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
  return {q[0]/norm,q[1]/norm,q[2]/norm,q[3]/norm};
}
bool Valid(const BodyDefinition& body) {
  const auto d=body.dimensions;
  const auto& c=body.character;
  if ((body.shape==ShapeKind::VehicleHull)!=bool(body.vehicleHull)) return false;
  if (body.vehicleHull) {
    const auto& hull=*body.vehicleHull;
    if (body.swim.enabled && !IsChassis(body.motion)) return false;
    if (hull.drums) {
      if (body.motion!=MotionKind::Rigid && body.motion!=MotionKind::Drum) return false;
    } else if (hull.footprint || !hull.landingVertices.empty()) {
      if (body.motion!=MotionKind::Rigid && body.motion!=MotionKind::Fixed && !IsFlight(body.motion)) return false;
    } else if (!IsChassis(body.motion) && !IsFlight(body.motion) && body.motion!=MotionKind::Boat) return false;
  }
  if (body.motion!=MotionKind::Rigid && body.motion!=MotionKind::Character && !IsChassis(body.motion) && !IsFlight(body.motion) &&
      body.motion!=MotionKind::Boat && body.motion!=MotionKind::Drum && body.motion!=MotionKind::Fixed) return false;
  if (body.motion==MotionKind::Drum && !ValidDrum(body)) return false;
  if (IsChassis(body.motion) && !ValidChassis(body)) return false;
  if (IsFlight(body.motion) && !ValidFlight(body)) return false;
  if (body.motion==MotionKind::Boat && !ValidBoat(body)) return false;
  if (!ValidSwim(body)) return false;
  if (body.motion==MotionKind::Character && (body.shape!=ShapeKind::Capsule ||
      !Finite(c.speed) || c.speed<=0 || c.speed>100 || !Finite(c.acceleration) || c.acceleration<=0 || c.acceleration>1000 ||
      !Finite(c.maximumSpeedFactor) || c.maximumSpeedFactor<1 || c.maximumSpeedFactor*c.speed>100 ||
      !Finite(c.slopeRadians) || c.slopeRadians<0 || c.slopeRadians>1.4 ||
      !Finite(c.stepUp) || c.stepUp<0 || c.stepUp>d.x+d.y || !Finite(c.stepDown) || c.stepDown<0 || c.stepDown>d.x+d.y)) return false;
  const bool sphere=body.shape==ShapeKind::Capsule && d.y==0;
  return body.unit!=0 && Finite(d) && d.x>=0.02 && (sphere || d.y>=0.02) && d.z>=0.02 &&
      d.x<=100 && d.y<=100 && d.z<=100 && std::isfinite(body.mass) && body.mass>0 && body.mass<=1e7 &&
      std::isfinite(body.friction) && body.friction>=0 && body.friction<=4 &&
      (body.shape==ShapeKind::Box || body.shape==ShapeKind::VehicleHull || (body.shape==ShapeKind::Capsule && d.x==d.z));
}
bool ValidRequest(const SpawnRequest& request) {
  if (!Valid(request.body) || !Finite(request.pose.position) || !Valid(request.pose.rotation) ||
      (request.mode!=SpawnMode::Grounded && request.mode!=SpawnMode::Airborne && request.mode!=SpawnMode::Waterborne)) return false;
  if (request.body.motion==MotionKind::Fixed && request.mode!=SpawnMode::Grounded) return false;
  if (request.body.motion==MotionKind::Character && (Q(request.pose.rotation)*JPH::Vec3::sAxisY()).GetY()<0.99999f) return false;
  return request.mode!=SpawnMode::Grounded || (Finite(request.supportMinimumY) && Finite(request.supportMaximumY) &&
      request.supportMinimumY<request.supportMaximumY &&
      (!request.centerSupportY || (*request.centerSupportY>=request.supportMinimumY && *request.centerSupportY<=request.supportMaximumY)) &&
      std::isfinite(request.maximumSlopeRadians) &&
      request.maximumSlopeRadians>=0 && request.maximumSlopeRadians<=1.4 && std::isfinite(request.maximumSupportGap) &&
      request.maximumSupportGap>=kSkin && request.maximumSupportGap<=0.1);
}
JPH::RefConst<JPH::Shape> Shape(const BodyDefinition& body) {
  if (body.vehicleHull) return body.vehicleHull->shape;
  if (body.shape==ShapeKind::Box) return new JPH::BoxShape(V(body.dimensions),0.005f);
  if (body.dimensions.y==0) return new JPH::SphereShape(float(body.dimensions.x));
  return new JPH::CapsuleShape(float(body.dimensions.y),float(body.dimensions.x));
}
JPH::BodyCreationSettings Settings(const BodyDefinition& body,const Pose& pose) {
  const auto hull=Shape(body);
  const auto collision=IsChassis(body.motion) ? BuildChassisCollisionShape(body,hull) : hull;
  JPH::BodyCreationSettings settings(collision,R(pose.position),Q(pose.rotation).Normalized(),JPH::EMotionType::Dynamic,kUnit);
  // The mount stays at its admitted position. Its gun can traverse in yaw,
  // with contacts resolved by the same solver as those of other actors.
  if (body.motion==MotionKind::Fixed) settings.mAllowedDOFs=JPH::EAllowedDOFs::RotationY;
  settings.mOverrideMassProperties=JPH::EOverrideMassProperties::CalculateInertia;
  settings.mMassPropertiesOverride.mMass=float(body.mass);
  if (IsChassis(body.motion)) {
    // Guards reserve contact space but do not change the calibrated body's
    // mass distribution, COM, suspension equilibrium or buoyancy volume.
    settings.mOverrideMassProperties=JPH::EOverrideMassProperties::MassAndInertiaProvided;
    settings.mMassPropertiesOverride=hull->GetMassProperties();
    settings.mMassPropertiesOverride.ScaleToMass(float(body.mass));
  }
  settings.mFriction=float(body.friction);
  settings.mMotionQuality=JPH::EMotionQuality::LinearCast;
  settings.mAllowSleeping=false;
  // Suppress interior triangle-edge normals when a chassis grazes the road.
  settings.mEnhancedInternalEdgeRemoval=IsChassis(body.motion);
  if (body.motion==MotionKind::Drum) {
    // Use the mesh's baked active edges. Collecting all edges here can kick
    // a drum off a moving flat deck at a coplanar triangle seam.
    settings.mUseManifoldReduction=false; // Keep the support patches of the two drums distinct.
    settings.mLinearDamping=settings.mAngularDamping=0;
  }
  if (IsChassis(body.motion)) settings.mGravityFactor=float(body.chassis.gravity/9.81);
  if (IsFlight(body.motion)) settings.mGravityFactor=float(body.flight.gravity/9.81);
  settings.mUserData=body.unit;
  return settings;
}
std::uint64_t NextHandleGeneration() {
  static std::atomic<std::uint64_t> next{1};
  const auto result=next.fetch_add(1);
  Check(result!=0,"physics handle generation exhausted");
  return result;
}
struct DrumContacts final:JPH::ContactListener {
  DrumContacts(std::map<UnitId,UnitRecord>& records,const std::vector<JPH::BodyID>& surfaces)
      :units(records),statics(surfaces) {}
  std::map<UnitId,UnitRecord>& units;
  const std::vector<JPH::BodyID>& statics;
  mutable std::mutex contactsMutex;
  JPH::ValidateResult OnContactValidate(const JPH::Body& body,const JPH::Body& surface,JPH::RVec3Arg origin,
      const JPH::CollideShapeResult& hit) override {
    using Result=JPH::ValidateResult;
    // Jolt validates dynamic vs static/kinematic with the dynamic body first.
    if (body.GetObjectLayer()!=kUnit || surface.GetObjectLayer()!=kStatic)
      return Result::AcceptAllContactsForThisBodyPair;
    const auto unit=units.find(body.GetUserData());
    if (unit==units.end() || unit->second.definition.motion!=MotionKind::Drum)
      return Result::AcceptAllContactsForThisBodyPair;
    const auto& triangle=hit.mShape2Face;
    if (triangle.size()!=3 || DriveDrumIndex(*body.GetShape(),hit.mSubShapeID1)) return Result::AcceptContact;

    // At a sharp crest Jolt can report the end face of one hull piece as
    // a wall, even when the whole road triangle is below that piece. Keep
    // support normals, actual rises and all other contacts in the pair.
    const double slope=unit->second.definition.drum.slopeRadians;
    const auto up=body.GetRotation()*JPH::Vec3::sAxisY();
    const auto normal=(-hit.mPenetrationAxis).NormalizedOr(JPH::Vec3::sAxisY());
    const double minUp=std::cos(slope);
    if (up.GetY()<minUp || normal.GetY()>=minUp || normal.Dot(up)>std::sin(slope))
      return Result::AcceptContact;
    const auto face=(triangle[1]-triangle[0]).Cross(triangle[2]-triangle[0]);
    if (face.GetY()<=0 || face.GetY()<minUp*face.Length()) return Result::AcceptContact;

    // BuildVehicleHull installs each solid hull at the body origin with
    // identity rotation. The leaf's bounds are relative to its own COM.
    JPH::SubShapeID remainder;
    const auto* leaf=body.GetShape()->GetLeafShape(hit.mSubShapeID1,remainder);
    const float bottom=leaf->GetCenterOfMass().GetY()+leaf->GetLocalBounds().mMin.GetY();
    const auto offset=JPH::Vec3(body.GetCenterOfMassPosition()-origin);
    const auto height=[&](JPH::Vec3Arg p){ return (p-offset).Dot(up); };
    const float rise=std::max({height(triangle[0]),height(triangle[1]),height(triangle[2])})-bottom;
    return std::abs(rise)<=2*kSkin ? Result::RejectContact : Result::AcceptContact;
  }
  void Apply(const JPH::Body& a,const JPH::Body& b,const JPH::ContactManifold& manifold,JPH::ContactSettings& settings) const {
    const bool first=a.GetObjectLayer()==kUnit;
    const auto& body=first ? a : b;
    const auto& support=first ? b : a;
    if (body.GetObjectLayer()!=kUnit || support.GetObjectLayer()!=kStatic) return;
    const auto unit=units.find(body.GetUserData());
    if (unit==units.end() || unit->second.definition.motion!=MotionKind::Drum) return;
    auto& record=unit->second;
    const auto index=ApplyDrumTraction(record.definition.drum,record.permittedSpeed,record.permittedSteer,kSubstep,float(kSkin),
        body,support,first,manifold,settings);
    if (index) {
      const auto id=RegisteredSurface(statics,support.GetID());
      std::lock_guard<std::mutex> lock(contactsMutex);
      auto& contact=record.drumSupports[*index];
      const auto normal=first ? -manifold.mWorldSpaceNormal : manifold.mWorldSpaceNormal;
      const auto priority=[](JPH::Vec3Arg n){ return std::make_tuple(n.GetY(),n.GetX(),n.GetZ()); };
      if (!contact.lowestId || id<contact.lowestId ||
          (id==contact.lowestId && priority(normal)>priority(record.drumNormals[*index]))) {
        contact.lowestId=id;
        record.drumNormals[*index]=normal;
      }
      contact.highestId=std::max(id,contact.highestId);
      const auto up=body.GetRotation()*JPH::Vec3::sAxisY();
      const auto radius=(*record.definition.vehicleHull->drums)[*index].radius;
      contact.normalChangePerMetre=std::max(contact.normalChangePerMetre,
          up.Cross(manifold.mWorldSpaceNormal).Length()/float(radius));
    }
  }
  void OnContactAdded(const JPH::Body& a,const JPH::Body& b,const JPH::ContactManifold& m,JPH::ContactSettings& s) override {
    Apply(a,b,m,s);
  }
  void OnContactPersisted(const JPH::Body& a,const JPH::Body& b,const JPH::ContactManifold& m,JPH::ContactSettings& s) override {
    Apply(a,b,m,s);
  }
};
struct CharacterRecord {
  std::unique_ptr<JPH::CharacterVirtual> character;
  Point3 desired{0,0,0};
  Point3 measuredVelocity{0,0,0};
  Point3 tickStart{0,0,0}; // Scratch; overwritten before every tick, not saved.
};
// Reuse the inner bodies already indexed by Jolt instead of maintaining a
// second spatial tree or doing N*N character scans. Exact collision remains
// upstream CharacterVsCharacterCollisionSimple on the small candidate set.
class IndexedCharacters final : public JPH::CharacterVsCharacterCollision {
 public:
  void Initialize(const JPH::PhysicsSystem& system,unsigned capacity) { physics=&system; byBody.resize(capacity,nullptr); }
  void Add(JPH::CharacterVirtual* character) { byBody.at(character->GetInnerBodyID().GetIndex())=character; }
  void Remove(const JPH::CharacterVirtual* character) { byBody.at(character->GetInnerBodyID().GetIndex())=nullptr; }
  void CollideCharacter(const JPH::CharacterVirtual* character,JPH::RMat44Arg transform,
      const JPH::CollideShapeSettings& settings,JPH::RVec3Arg offset,JPH::CollideShapeCollector& hits) const override {
    auto bounds=character->GetShape()->GetWorldSpaceBounds(transform,JPH::Vec3::sReplicate(1));
    bounds.ExpandBy(JPH::Vec3::sReplicate(settings.mMaxSeparationDistance+float(kSkin)));
    JPH::CharacterVsCharacterCollisionSimple candidates;
    Collect(bounds,candidates);
    candidates.CollideCharacter(character,transform,settings,offset,hits);
  }
  void CastCharacter(const JPH::CharacterVirtual* character,JPH::RMat44Arg transform,JPH::Vec3Arg direction,
      const JPH::ShapeCastSettings& settings,JPH::RVec3Arg offset,JPH::CastShapeCollector& hits) const override {
    auto bounds=character->GetShape()->GetWorldSpaceBounds(transform,JPH::Vec3::sReplicate(1));
    const auto translated=JPH::AABox(bounds.mMin+direction,bounds.mMax+direction);
    bounds.Encapsulate(translated);
    bounds.ExpandBy(JPH::Vec3::sReplicate(settings.mExtraConvexRadius+float(kSkin)));
    JPH::CharacterVsCharacterCollisionSimple candidates;
    Collect(bounds,candidates);
    candidates.CastCharacter(character,transform,direction,settings,offset,hits);
  }
 private:
  void Collect(JPH::AABox bounds,JPH::CharacterVsCharacterCollisionSimple& output) const {
    // Broadphase stores float bounds. Expand outward for world-coordinate
    // rounding; this only admits extra candidates, never changes exact shapes.
    const float magnitude=(std::max)(bounds.mMin.Abs().ReduceMax(),bounds.mMax.Abs().ReduceMax());
    bounds.ExpandBy(JPH::Vec3::sReplicate(4*std::numeric_limits<float>::epsilon()*(magnitude+1)));
    struct ProxiesOnly final : JPH::ObjectLayerFilter {
      bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==kCharacterProxy; }
    } filter;
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> hits;
    physics->GetBroadPhaseQuery().CollideAABox(bounds,hits,{},filter);
    for (const auto id : hits.mHits) {
      auto* character=byBody.at(id.GetIndex());
      if (character && character->GetInnerBodyID()==id) output.Add(character);
    }
    std::sort(output.mCharacters.begin(),output.mCharacters.end(),[](const auto* a,const auto* b){ return a->GetID()<b->GetID(); });
  }
  const JPH::PhysicsSystem* physics=nullptr;
  std::vector<JPH::CharacterVirtual*> byBody;
};
}

Quaternion InterpolateRotation(Quaternion from,Quaternion to,double fraction) {
  return Q(Q(from).Normalized().SLERP(Q(to).Normalized(),float(fraction)));
}
Point3 RotateVector(Quaternion q,Point3 v) {
  const Point3 t{2*(q.y*v.z-q.z*v.y),2*(q.z*v.x-q.x*v.z),2*(q.x*v.y-q.y*v.x)};
  return {v.x+q.w*t.x+q.y*t.z-q.z*t.y,v.y+q.w*t.y+q.z*t.x-q.x*t.z,
      v.z+q.w*t.z+q.x*t.y-q.y*t.x};
}
Pose PoseForPlacement(const StaticPlacement& placement) {
  ValidatePlacement(placement);
  return {TransformPoint(placement,{0,0,0}),Rotation(placement)};
}

struct PhysicsWorld::Impl {
  std::shared_ptr<const WorldDefinition> definition;
  WorldLimits limits;
  BroadLayers layers;
  BroadFilter broadFilter;
  PairFilter pairs;
  ChassisSimulationFilter chassisContacts{kStatic};
  JPH::TempAllocatorImpl allocator{16*1024*1024};
  std::optional<JPH::JobSystemThreadPool> jobs;
  JPH::PhysicsSystem physics;
  // Registry must outlive every CharacterVirtual registered in it.
  CharacterContactPolicy characterContacts;
  IndexedCharacters characterCollisions;
  std::map<UnitId,CharacterRecord> characters;
  std::map<UnitId,std::unique_ptr<ChassisMotion>> chassis;
  std::vector<JPH::BodyID> statics;
  SurfaceId firstTerrainSurface=0;
  std::vector<SurfaceId> placementSurfaces;
  std::vector<SurfaceId> boxSurfaceIds;
  std::map<SurfaceId,BoxSurfaceState> boxSurfaces;
  std::map<SurfaceId,std::optional<Pose>> surfaceTargets;
  std::map<SurfaceId,double> surfaceSpeedLimits;
  float incomingSurfaceDistance=0;
  std::map<UnitId,UnitRecord> units;
  DrumContacts drumContacts{units,statics};
  std::vector<UnitId> slots;
  std::vector<std::uint8_t> sequences;
  std::uint64_t tick=0;
  bool failed=false;

  Impl(std::shared_ptr<const WorldDefinition> source,WorldLimits capacity) : definition(std::move(source)),limits(capacity) {
    Check(definition && !definition->identity.empty(),"missing physics geometry identity");
    if (definition->scene.waterHeight)
      Check(Finite(*definition->scene.waterHeight) && !definition->terrain.samples.empty(),"water surface requires finite height and terrain coverage");
    Check(Finite(definition->bounds.minimum) && Finite(definition->bounds.maximum) &&
        definition->bounds.minimum.x<definition->bounds.maximum.x && definition->bounds.minimum.y<definition->bounds.maximum.y &&
        definition->bounds.minimum.z<definition->bounds.maximum.z,"invalid physics world bounds");
    Check(limits.bodies>0 && limits.bodies<=262144 && limits.pairs>0 && limits.pairs<=1048576 &&
          limits.contacts>0 && limits.contacts<=1048576,"invalid physics capacity");
    physics.Init(limits.bodies,0,limits.pairs,limits.contacts,layers,broadFilter,pairs);
    physics.SetSimShapeFilter(&chassisContacts);
    characterCollisions.Initialize(physics,limits.bodies);
    auto tuning=physics.GetPhysicsSettings();
    for (const auto& placement : definition->scene.placements) {
      ValidatePlacement(placement);
      if (placement.kinematic) incomingSurfaceDistance=(std::max)(incomingSurfaceDistance,float(placement.maximumPointSpeed)*kSubstep);
    }
    for (const auto& box : definition->boxSurfaces) {
      Check(Finite(box.pose.position) && Valid(box.pose.rotation) && ValidBox(box.halfExtents) &&
          std::isfinite(box.maximumPointSpeed) && box.maximumPointSpeed>0 && box.maximumPointSpeed<=100,
          "invalid resizable surface definition");
      incomingSurfaceDistance=(std::max)(incomingSurfaceDistance,float(box.maximumPointSpeed)*kSubstep);
    }
    tuning.mPenetrationSlop=0.001f;
    // The backend default waits until one body moves 75% of its inner radius.
    // Two approaching units can already overlap visibly below that threshold.
    tuning.mLinearCastThreshold=0;
    physics.SetPhysicsSettings(tuning);
    std::vector<JPH::RefConst<JPH::Shape>> shapes;
    for (const auto& model : definition->scene.models)
      shapes.push_back(model.mesh.triangles.empty() ? nullptr : Mesh(model.mesh));
    statics.reserve(definition->scene.placements.size()+64);
    for (const auto& placement : definition->scene.placements) {
      ValidatePlacement(placement);
      const auto shape=shapes.at(placement.model);
      if (shape) AddStatic(shape,R(TransformPoint(placement,{0,0,0})),Q(Rotation(placement)).Normalized(),placement.kinematic ? placement.maximumPointSpeed : 0);
      placementSurfaces.push_back(shape ? Surface(statics.back()) : 0);
    }
    for (const auto& box : definition->boxSurfaces) {
      const auto shape=SurfaceBox(box.halfExtents);
      Check(Fits(*shape,box.pose),"resizable surface outside world bounds");
      AddStatic(shape,R(box.pose.position),Q(box.pose.rotation).Normalized(),box.maximumPointSpeed);
      const auto surface=Surface(statics.back());
      boxSurfaceIds.push_back(surface);
      boxSurfaces.emplace(surface,BoxSurfaceState{box.halfExtents,std::nullopt});
    }
    firstTerrainSurface=SurfaceId(statics.size()+1);
    const auto& terrain=definition->terrain;
    for (std::uint32_t row=0; row<terrain.height; row+=64)
      for (std::uint32_t x=0; x<terrain.width; x+=64) {
        const auto mesh=BuildTerrainMesh(terrain,{x,row,(std::min)(64u,terrain.width-x),(std::min)(64u,terrain.height-row)});
        const auto origin=mesh.vertices.front();
        AddStatic(Mesh(mesh,origin),R(origin),JPH::Quat::sIdentity());
      }
    physics.OptimizeBroadPhase();
    slots.resize(limits.bodies-statics.size(),0);
    sequences.resize(slots.size(),0);
  }
  void ConfigureDrumContacts() {
    const bool hasDrums=std::any_of(units.begin(),units.end(),[](const auto& entry) {
      return entry.second.definition.motion==MotionKind::Drum;
    });
    physics.SetContactListener(hasDrums ? &drumContacts : nullptr);
  }
  static float RotationSpeedBound(const JPH::Body& body) {
    const auto bounds=body.GetShape()->GetLocalBounds();
    const float radius=JPH::Vec3::sMax(bounds.mMin.Abs(),bounds.mMax.Abs()).Length();
    return radius*body.GetAngularVelocity().Length();
  }
  static float TravelBound(const JPH::Body& body) {
    return (body.GetLinearVelocity().Length()+RotationSpeedBound(body))*kSubstep;
  }
  float PairContactDistance(float base) const {
    if (units.empty() || (units.size()==1 && surfaceTargets.empty())) return base;
    // The owner calls this between solver updates, when the live registry and
    // native body poses are immutable. A remote fast body only widens the
    // broadphase search. It cannot increase the solver's contact distance.
    const auto& lookup=physics.GetBodyLockInterfaceNoLock();
    float maximum=0;
    for (const auto& entry:units) maximum=std::max(maximum,TravelBound(*lookup.TryGetBody(entry.second.body)));
    const float margin=float(kSkin)+physics.GetGravity().Length()*kSubstep*kSubstep;
    float distance=base;
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> nearby;
    const auto includeNearby=[&](const JPH::Body& body,float own) {
      if (own+maximum+margin<=distance) return;
      auto bounds=body.GetWorldSpaceBounds();
      bounds.ExpandBy(JPH::Vec3::sReplicate(own+maximum+margin));
      nearby.Reset();
      physics.GetBroadPhaseQuery().CollideAABox(bounds,nearby,
          JPH::SpecifiedBroadPhaseLayerFilter(layers.GetBroadPhaseLayer(kUnit)),UnitsOnly{});
      for (const auto id:nearby.mHits) if (id!=body.GetID()) {
        const auto& other=*lookup.TryGetBody(id);
        const float reach=own+TravelBound(other)+margin;
        if (reach<=distance) continue;
        auto swept=body.GetWorldSpaceBounds();
        swept.ExpandBy(JPH::Vec3::sReplicate(reach));
        if (swept.Overlaps(other.GetWorldSpaceBounds())) distance=reach;
      }
    };
    if (2*maximum+margin>base) for (const auto& entry:units) {
      const auto& body=*lookup.TryGetBody(entry.second.body);
      const float own=TravelBound(body);
      if (2*own+margin>distance) includeNearby(body,own); // Faster partner issues the query.
    }
    // A moving kinematic can cross a stationary unit between CCD updates.
    // Only its actual travel near a unit calls for longer solver contacts.
    // The asset's rated speed never changes a parked vehicle's road contacts.
    for (const auto& entry:surfaceTargets) if (entry.second) {
      const auto& body=*lookup.TryGetBody(SurfaceBody(entry.first));
      const auto travel=TravelBound(body);
      if (travel>0) includeNearby(body,travel);
    }
    return distance;
  }
  JPH::EPhysicsUpdateError StepNative(float drumReach) {
    // Geometry-only worlds never step. Create workers only for a running simulation.
    if (!jobs) {
      jobs.emplace(JPH::cMaxPhysicsJobs,JPH::cMaxPhysicsBarriers,0);
      try {
        const auto lanes=SimulationLanes();
        if (lanes>1) jobs->SetNumThreads(int(lanes)-1);
      } catch (const std::exception&) {
        // Join any threads created before a resource failure.
        jobs->SetNumThreads(0);
      }
      if (std::getenv("RR2NW_PROFILE_ROUTES"))
        std::printf("Physics simulation lanes %d\n",jobs->GetMaxConcurrency());
    }
    // For a CCD pair Jolt casts only the lower body ID. Its own sweep need
    // not reach the incoming body. Include the pair's relative motion in
    // speculative contacts for this substep; external placement queries
    // always observe the world's ordinary settings at a tick boundary.
    const auto original=physics.GetPhysicsSettings();
    const float distance=PairContactDistance(std::max(original.mSpeculativeContactDistance,drumReach));
    if (distance==original.mSpeculativeContactDistance) return physics.Update(kSubstep,1,&allocator,&*jobs);
    auto expanded=original;
    expanded.mSpeculativeContactDistance=distance;
    physics.SetPhysicsSettings(expanded);
    struct Reset {
      JPH::PhysicsSystem& world;
      const JPH::PhysicsSettings& settings;
      ~Reset() { world.SetPhysicsSettings(settings); }
    } reset{physics,original};
    return physics.Update(kSubstep,1,&allocator,&*jobs);
  }
  void YieldDrumsToUnits(UnitRecord& unit) const {
    unit.permittedSpeed=unit.drumSpeed;
    unit.permittedSteer=unit.drumSteer;
    if ((!unit.drumSpeed && !unit.drumSteer) || units.size()==1) return;
    const auto transform=physics.GetBodyInterface().GetCenterOfMassTransform(unit.body);
    const auto bounds=unit.definition.vehicleHull->shape->GetLocalBounds();
    const auto overlaps=[&](const JPH::Shape& shape,JPH::Vec3Arg center) {
      auto where=transform; where.SetTranslation(transform*center);
      JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> found;
      physics.GetNarrowPhaseQuery().CollideShape(&shape,JPH::Vec3::sOne(),where,{},where.GetTranslation(),found,
          {},UnitsOnly{},JPH::IgnoreSingleBodyFilter(unit.body));
      return found.HadHit() || WheelsOccupied(shape,where);
    };
    if (unit.drumSpeed) {
      const auto forward=transform.Multiply3x3(JPH::Vec3::sAxisZ());
      const double speed=physics.GetBodyInterface().GetLinearVelocity(unit.body).Dot(forward);
      const double brake=std::max(.5,std::min(7.,unit.definition.drum.brakeAcceleration)-std::abs(physics.GetGravity().Dot(forward)));
      const float horizon=float(.4+speed*speed/brake);
      auto range=bounds;
      // Reserve the leading half of the body and the stopping distance, so a
      // neighbour against the rear drum cannot prevent pulling away forwards.
      if (unit.drumSpeed>0) { range.mMin.SetZ(0); range.mMax.SetZ(bounds.mMax.GetZ()+horizon); }
      else { range.mMax.SetZ(0); range.mMin.SetZ(bounds.mMin.GetZ()-horizon); }
      const JPH::BoxShape space(range.GetExtent(),0);
      if (overlaps(space,range.GetCenter())) unit.permittedSpeed=0;
    }
    if (unit.drumSteer) {
      const auto radial=JPH::Vec3::sMax(bounds.mMin.Abs(),bounds.mMax.Abs());
      const float radius=std::hypot(radial.GetX(),radial.GetZ());
      const auto up=transform.Multiply3x3(JPH::Vec3::sAxisY());
      const double yaw=std::abs(physics.GetBodyInterface().GetAngularVelocity(unit.body).Dot(up));
      const auto& drive=unit.definition.drum;
      // Reserve the angle through braking plus one control step. A neighbour
      // beside a long drum need not block the first few degrees of a pivot.
      const double angle=std::min(3.141592653589793,yaw*yaw/drive.angularBrake+
          (2*kSubstep)*std::max(yaw,std::abs(unit.drumSteer)*drive.turnRate));
      const float pad=.05f+2*radius*float(std::sin(.5*angle));
      const JPH::BoxShape sweep(bounds.GetExtent()+JPH::Vec3(pad,0,pad),0);
      if (overlaps(sweep,bounds.GetCenter())) {
        const JPH::CylinderShape circle(bounds.GetExtent().GetY(),radius+.05f,0);
        if (overlaps(circle,{0,bounds.GetCenter().GetY(),0})) unit.permittedSteer=0;
      }
    }
  }
  void MeasureDrumRotation(UnitRecord& unit) const {
    const auto& bodies=physics.GetBodyLockInterfaceNoLock();
    const auto& body=*bodies.TryGetBody(unit.body);
    const auto axle=body.GetRotation()*JPH::Vec3::sAxisX();
    const auto& drums=*unit.definition.vehicleHull->drums;
    for (unsigned i=0;i<drums.size();++i) {
      const auto surface=unit.drumSupports[i].lowestId;
      if (surface) {
        const auto tangent=axle.Cross(unit.drumNormals[i]).NormalizedOr(JPH::Vec3::sZero());
        const auto& drum=drums[i];
        const auto center=body.GetWorldTransform()*JPH::Vec3(0,float(drum.y),float(drum.z));
        const auto contact=center+axle.Cross(tangent)*float(drum.radius);
        const auto& support=*bodies.TryGetBody(SurfaceBody(surface));
        const auto relative=body.GetPointVelocity(contact)-support.GetPointVelocity(contact);
        // Canonical angular samples for the presentation checkpoint. Fresh
        // and restored Jolt manifolds can differ below a nanoradian of
        // rolling travel. Quantize each substep before accumulating it.
        constexpr double unitsPerRadian=1073741824.;
        unit.drumAngleStep[i]=std::round(relative.Dot(tangent)*kSubstep/drum.radius*unitsPerRadian)/unitsPerRadian;
      }
      unit.drumRotation[i]+=unit.drumAngleStep[i];
    }
  }
  ~Impl() {
    physics.SetContactListener(nullptr);
    auto& bodies=physics.GetBodyInterface();
    chassis.clear();
    characters.clear();
    for (const auto& unit : units) if (unit.second.definition.motion!=MotionKind::Character) {
      bodies.RemoveBody(unit.second.body); bodies.DestroyBody(unit.second.body);
    }
    for (const auto id : statics) { bodies.RemoveBody(id); bodies.DestroyBody(id); }
  }
  void CreateChassis(const UnitRecord& unit) {
    chassis.emplace(unit.definition.unit,std::make_unique<ChassisMotion>(physics,unit.body,unit.definition,Shape(unit.definition)));
  }
  std::vector<SavedChassis> ChassisStates() const {
    std::vector<SavedChassis> states;
    // Backend restore reads constraint order, which need not equal UnitId or
    // creation order after removals. Keep its actual order in the checkpoint.
    for (const auto& constraint : physics.GetConstraints()) {
      const auto unit=constraint->GetUserData();
      const auto& motion=*chassis.at(unit);
      states.push_back({unit,motion.speed,motion.steering,motion.sideSpeed,motion.Boosted()});
    }
    return states;
  }
  void CreateCharacter(const UnitRecord& record,const Pose& pose) {
    const auto& unit=record.definition;
    JPH::CharacterVirtualSettings settings;
    settings.mID=JPH::CharacterID(record.body.GetIndexAndSequenceNumber());
    settings.mShape=Shape(unit);
    settings.mInnerBodyShape=settings.mShape;
    settings.mInnerBodyIDOverride=record.body;
    settings.mInnerBodyLayer=kCharacterProxy;
    settings.mMass=float(unit.mass);
    settings.mMaxStrength=0; // Units never bulldoze neighbouring units.
    settings.mMaxSlopeAngle=float(unit.character.slopeRadians);
    settings.mCharacterPadding=float(kSkin);
    // Include the entire possible incoming surface displacement. A stationary
    // character's own sweep cannot discover a fast wall outside its contact band.
    settings.mPredictiveContactDistance=(std::max)(settings.mPredictiveContactDistance,incomingSurfaceDistance+float(kSkin));
    settings.mSupportingVolume=JPH::Plane(JPH::Vec3::sAxisY(),float(unit.dimensions.y));
    auto insertion=characters.emplace(unit.unit,CharacterRecord{});
    try {
      auto& character=insertion.first->second.character;
      character=std::make_unique<JPH::CharacterVirtual>(&settings,R(pose.position),Q(pose.rotation),unit.unit,&physics);
      Check(!character->GetInnerBodyID().IsInvalid(),"character body allocation failed");
      characterCollisions.Add(character.get());
      character->SetCharacterVsCharacterCollision(&characterCollisions);
      character->SetListener(&characterContacts);
    } catch (...) { characters.erase(insertion.first); throw; }
  }
  std::vector<SavedCharacter> CharacterStates() const {
    std::vector<SavedCharacter> states;
    for (const auto& entry : characters) {
      JPH::StateRecorderImpl state;
      entry.second.character->SaveState(state);
      states.push_back({entry.first,entry.second.desired,entry.second.measuredVelocity,state.GetData()});
    }
    return states;
  }
  bool StepCharacter(JPH::CharacterVirtual& character,const UnitRecord& unit,Point3 input,
      const JPH::ObjectLayerFilter& queryLayers,const JPH::BodyFilter& self) {
    const auto& profile=unit.definition.character;
    auto velocity=character.GetLinearVelocity();
    auto desired=V(input); desired.SetY(0);
    const auto& swim=unit.definition.swim;
    const float speed=float((unit.swimming ? swim.speed : profile.speed)*profile.maximumSpeedFactor);
    if (desired.LengthSq()>speed*speed) desired=desired.Normalized()*speed;
    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    bool droveOnSupport=false;
    if (unit.swimming) {
      desired.SetY(float(input.y));
      // On a walkable bank the swimming motor must be able to drive along
      // the slope. Repeated small horizontal impulses into the floor can
      // otherwise lose every increment of speed to the same contact.
      if (character.GetGroundState()==JPH::CharacterVirtual::EGroundState::OnGround && Surface(character.GetGroundBodyID())) {
        const auto normal=character.GetGroundNormal();
        const float inward=desired.Dot(normal);
        if (inward<0) desired-=inward*normal;
      }
      auto change=desired-velocity;
      const float maximum=float(swim.acceleration)*kSubstep;
      if (change.LengthSq()>maximum*maximum) change=change.Normalized()*maximum;
      character.SetLinearVelocity(velocity+change);
      update.mWalkStairsStepUp=update.mStickToFloorStepDown=JPH::Vec3::sZero();
    } else {
      character.UpdateGroundVelocity();
      const bool supported=character.GetGroundState()==JPH::CharacterVirtual::EGroundState::OnGround &&
          Surface(character.GetGroundBodyID())!=0;
      const auto ground=supported ? character.GetGroundVelocity() : JPH::Vec3::sZero();
      // Jolt's average normal can include a neighbouring unit. Only the
      // supporting level face defines a walking surface.
      const auto* support=supported ? physics.GetBodyLockInterfaceNoLock().TryGetBody(character.GetGroundBodyID()) : nullptr;
      const auto normal=support ? support->GetWorldSpaceSurfaceNormal(character.GetGroundSubShapeID(),character.GetGroundPosition()) :
          JPH::Vec3::sAxisY();
      auto relative=velocity-ground;
      // Vertical momentum above the support velocity can come from a jump.
      // The motor's own change in elevation is consumed in this substep.
      const bool walking=support && normal.GetY()>0 && !character.IsSlopeTooSteep(normal) && relative.GetY()<.1f;
      droveOnSupport=walking;
      if (walking) {
        // Keep the requested compass direction on a banked road. Walking
        // speed is measured along the surface, including its rise or fall.
        const auto rise=[&](JPH::Vec3Arg v) {
          return -(v.GetX()*normal.GetX()+v.GetZ()*normal.GetZ())/normal.GetY();
        };
        const float pace=desired.Length();
        desired.SetY(rise(desired));
        desired=pace*desired.NormalizedOr(JPH::Vec3::sZero());
        relative.SetY(rise(relative));
      } else relative.SetY(0);
      auto change=desired-relative;
      const auto maximumChange=float(profile.acceleration)*kSubstep;
      if (change.LengthSq()>maximumChange*maximumChange) change=change.Normalized()*maximumChange;
      auto next=ground+relative+change;
      if (!walking) next.SetY(velocity.GetY()-9.81f*kSubstep);
      character.SetLinearVelocity(next);
      update.mWalkStairsStepUp=JPH::Vec3(0,float(profile.stepUp),0);
      update.mStickToFloorStepDown=JPH::Vec3(0,-float(profile.stepDown),0);
    }
    // Detect a unit before ExtendedUpdate can use it as a stair. Contact
    // filters still include it: disabling collision would hide overlap.
    const JPH::RShapeCast cast(character.GetShape(),JPH::Vec3::sReplicate(1),
        RigidTransform(character.GetRotation(),character.GetPosition()),
        character.GetLinearVelocity()*kSubstep);
    JPH::ShapeCastSettings castSettings;
    castSettings.mExtraConvexRadius=0.05f;
    JPH::AnyHitCollisionCollector<JPH::CastShapeCollector> hit;
    physics.GetNarrowPhaseQuery().CastShape(cast,castSettings,character.GetPosition(),hit,{},UnitsOnly{},self);
    if (hit.HadHit()) update.mWalkStairsStepUp=JPH::Vec3::sZero();
    const auto before=character.GetPosition();
    character.ExtendedUpdate(kSubstep,unit.swimming ? JPH::Vec3::sZero() : physics.GetGravity(),update,{},queryLayers,self,{},allocator);
    if (character.GetMaxHitsExceeded()) return false;
    // Retain achieved horizontal movement for the next acceleration step.
    // A wall must not store an invisible full-speed drive into itself. Cap
    // stair/depenetration displacement by the requested horizontal speed;
    // the vertical channel remains the controller's gravity/impulse state.
    auto resolved=character.GetLinearVelocity();
    // ExtendedUpdate clips displacement at a ceiling but keeps the requested
    // velocity. Remove the component into real overhead contacts so gravity
    // can start the descent as soon as the character hits its head.
    for (const auto& contact:character.GetActiveContacts()) {
      if (!contact.mHadCollision || contact.mWasDiscarded || contact.mContactNormal.GetY()>=0) continue;
      const float inward=(resolved-contact.mLinearVelocity).Dot(contact.mContactNormal);
      if (inward<0) resolved-=inward*contact.mContactNormal;
    }
    auto horizontal=JPH::Vec3(character.GetPosition()-before)/kSubstep;
    horizontal.SetY(0);
    const float maximumSquared=JPH::Vec3(resolved.GetX(),0,resolved.GetZ()).LengthSq();
    if (horizontal.LengthSq()>maximumSquared)
      horizontal=maximumSquared>0 ? horizontal.Normalized()*std::sqrt(maximumSquared) : JPH::Vec3::sZero();
    // A step up changes the published position. The motor's climb velocity
    // belongs to that support and must not become a jump at the next tread.
    const float vertical=droveOnSupport ? character.GetGroundVelocity().GetY() : resolved.GetY();
    character.SetLinearVelocity(horizontal+JPH::Vec3(0,vertical,0));
    return true;
  }
  void StepCharacters() {
    for (auto& entry : characters) {
      const auto& unit=units.at(entry.first);
      if (!StepCharacter(*entry.second.character,unit,entry.second.desired,CharacterQuery{},JPH::IgnoreSingleBodyFilter(unit.body))) {
        failed=true;
        throw std::runtime_error("character contact capacity exceeded; session stopped");
      }
    }
  }
  bool Swimming(const BodyDefinition& unit,const Pose& pose,bool previous) const {
    if (!unit.swim.enabled || !definition->scene.waterHeight) return false;
    const auto point=R(pose.position)+Q(pose.rotation)*JPH::Vec3(0,float(unit.swim.referenceHeight),0);
    double floor=0;
    const double water=*definition->scene.waterHeight;
    if (!SampleTerrainHeight(definition->terrain,point.GetX(),point.GetZ(),floor) || floor>=water) return false;
    return point.GetY()<water+(previous ? unit.swim.hysteresis : -unit.swim.hysteresis);
  }
  void RefreshSwimming() {
    const auto& bodies=physics.GetBodyInterface();
    for (auto& entry : units) if (entry.second.definition.swim.enabled) {
      auto& unit=entry.second;
      Pose pose;
      if (unit.definition.motion==MotionKind::Character) {
        const auto& character=*characters.at(entry.first).character;
        pose={P(character.GetPosition()),Q(character.GetRotation())};
      } else pose={P(bodies.GetPosition(unit.body)),Q(bodies.GetRotation(unit.body))};
      unit.swimming=Swimming(unit.definition,pose,unit.swimming);
    }
  }
  void AddStatic(const JPH::Shape* shape,JPH::RVec3 position,JPH::Quat rotation,double maximumSpeed=0) {
    const bool kinematic=maximumSpeed>0;
    JPH::BodyCreationSettings settings(shape,position,rotation,
        kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static,kStatic);
    // Explicit dry-ground baseline; do not inherit the backend's slippery 0.2.
    settings.mFriction=DrySurfaceFriction;
    if (kinematic) {
      // A mesh has no computable volume/inertia. Kinematic movement does not
      // use mass, but the backend requires valid motion properties.
      settings.mOverrideMassProperties=JPH::EOverrideMassProperties::MassAndInertiaProvided;
      settings.mMassPropertiesOverride.mMass=1;
      settings.mMassPropertiesOverride.mInertia=JPH::Mat44::sIdentity();
      settings.mAllowSleeping=false;
    }
    const auto id=physics.GetBodyInterface().CreateAndAddBody(settings,
        kinematic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    Check(!id.IsInvalid(),"static geometry exceeds body capacity");
    statics.push_back(id);
    if (kinematic) {
      surfaceTargets.emplace(Surface(id),std::nullopt);
      surfaceSpeedLimits.emplace(Surface(id),maximumSpeed);
    }
  }
  void StepSurfaces(unsigned substep) {
    auto& bodies=physics.GetBodyInterface();
    for (auto& entry : surfaceTargets) {
      const auto id=SurfaceBody(entry.first);
      auto position=bodies.GetPosition(id);
      auto rotation=bodies.GetRotation(id);
      if (entry.second) {
        const float fraction=substep==0 ? 0.5f : 1.0f;
        position+=(R(entry.second->position)-position)*fraction;
        rotation=rotation.SLERP(Q(entry.second->rotation).Normalized(),fraction);
      }
      bodies.MoveKinematic(id,position,rotation,kSubstep);
    }
  }
  SurfaceId Surface(JPH::BodyID body) const {
    return RegisteredSurface(statics,body);
  }
  JPH::BodyID SurfaceBody(SurfaceId surface) const {
    return surface>0 && surface<=statics.size() ? statics[surface-1] : JPH::BodyID();
  }
  const UnitRecord* Resolve(BodyHandle handle) const {
    const auto found=units.find(handle.unit);
    return found!=units.end() && found->second.generation==handle.generation ? &found->second : nullptr;
  }
  std::string State() const {
    JPH::StateRecorderImpl recorder;
    physics.SaveState(recorder);
    Check(!recorder.IsFailed(),"failed to capture physics state");
    return recorder.GetData();
  }
  bool Fits(const JPH::Shape& shape,const Pose& pose,float margin=0) const {
    auto box=shape.GetWorldSpaceBounds(RigidTransform(Q(pose.rotation),R(pose.position)),JPH::Vec3::sReplicate(1));
    box.ExpandBy(JPH::Vec3::sReplicate(margin));
    return Contains(definition->bounds,P(JPH::RVec3(box.mMin))) && Contains(definition->bounds,P(JPH::RVec3(box.mMax)));
  }
  std::map<JPH::uint32,float> UnitDepths(const JPH::AABox& box) const {
    const auto half=JPH::Vec3::sMax(box.GetExtent(),JPH::Vec3::sReplicate(0.00001f));
    const JPH::BoxShape shape(half,0);
    const auto center=JPH::RVec3(box.GetCenter());
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
    physics.GetNarrowPhaseQuery().CollideShape(&shape,JPH::Vec3::sReplicate(1),
        JPH::RMat44::sTranslation(center),{},center,hits,{},UnitsOnly{},{},ChassisHullQueryFilter{});
    std::map<JPH::uint32,float> result;
    for (const auto& hit : hits.mHits) {
      auto& depth=result[hit.mBodyID2.GetIndexAndSequenceNumber()];
      depth=(std::max)(depth,hit.mPenetrationDepth);
    }
    return result;
  }
  bool RotationClear(JPH::BodyID id,const Pose& target,double radius,double angle,JPH::Quat delta) const {
    if (angle<1e-7) return true;
    const auto& bodies=physics.GetBodyInterface();
    const auto shape=bodies.GetShape(id);
    const auto current=shape->GetWorldSpaceBounds(bodies.GetCenterOfMassTransform(id),JPH::Vec3::sReplicate(1));
    auto swept=current;
    swept.Encapsulate(shape->GetWorldSpaceBounds(RigidTransform(Q(target.rotation),R(target.position)),JPH::Vec3::sReplicate(1)));
    const auto axis=delta.GetXYZ().Normalized();
    // The arc lies within the endpoint chord plus its sagitta. Bound each
    // coordinate separately, so a yawing horizontal platform keeps a flat top.
    const auto padding=JPH::Vec3(std::sqrt((std::max)(0.0f,1-axis.GetX()*axis.GetX())),
        std::sqrt((std::max)(0.0f,1-axis.GetY()*axis.GetY())),std::sqrt((std::max)(0.0f,1-axis.GetZ()*axis.GetZ()))) * float(radius*(1-std::cos(angle*0.5)));
    swept.ExpandBy(padding);
    const bool horizontalYaw=std::abs(axis.GetY())>0.99999f &&
        std::abs(target.position.y-bodies.GetPosition(id).GetY())<1e-7;
    for (const auto& hit : UnitDepths(swept)) {
      if (hit.second<=0.0005f) continue;
      // A yaw cannot enter a passenger that is entirely above the highest
      // world plane of this surface. Do not exempt overlap with the old AABB:
      // that box may contain empty space beside an inclined/concave mesh.
      JPH::BodyLockRead unit(physics.GetBodyLockInterface(),JPH::BodyID(hit.first));
      if (!horizontalYaw || !unit.Succeeded()) return false;
      const auto& body=unit.GetBody();
      const auto vehicle=chassis.find(body.GetUserData());
      const auto* hull=vehicle==chassis.end() ? body.GetShape() : vehicle->second->Hull();
      const auto hullBounds=hull->GetWorldSpaceBounds(body.GetCenterOfMassTransform(),JPH::Vec3::sOne());
      if (hullBounds.mMin.GetY()<current.mMax.GetY()-2*float(kSkin)) return false;
    }
    const JPH::BoxShape sweptShape(JPH::Vec3::sMax(swept.GetExtent(),JPH::Vec3::sReplicate(0.00001f)),0);
    if (WheelsOccupied(sweptShape,JPH::RMat44::sTranslation(JPH::RVec3(swept.GetCenter())))) return false;
    return true;
  }
  bool CanMoveSurface(SurfaceId surface,const Pose& target,SurfaceAnimationFailure* failure) const {
    using Reason=SurfaceAnimationFailureReason;
    const auto found=surfaceTargets.find(surface);
    if (failed || found==surfaceTargets.end() || !Finite(target.position) || !Valid(target.rotation))
      return RefuseSurface(failure,Reason::Invalid,surface);
    const auto box=boxSurfaces.find(surface);
    if (box!=boxSurfaces.end() && box->second.updatedAt==tick) return RefuseSurface(failure,Reason::Invalid,surface);
    const auto id=SurfaceBody(surface);
    const auto& bodies=physics.GetBodyInterface();
    if (!Fits(*bodies.GetShape(id),target)) return RefuseSurface(failure,Reason::OutOfBounds,surface);
    const auto displacement=R(target.position)-bodies.GetPosition(id);
    const auto delta=Q(target.rotation).Normalized()*bodies.GetRotation(id).Conjugated();
    const auto turn=2*std::atan2(delta.GetXYZ().Length(),std::abs(delta.GetW()));
    const auto local=bodies.GetShape(id)->GetLocalBounds();
    // A folded box has an empty collision shape, but the outer edge still
    // moves during a turn and can become solid again on the next tick.
    const double radius=box!=boxSurfaces.end() ? V(box->second.halfExtents).Length() :
        JPH::Vec3::sMax(local.mMin.Abs(),local.mMax.Abs()).Length();
    if (displacement.Length()+radius*turn>surfaceSpeedLimits.at(surface)*(2*kSubstep) || turn>20.0*(2*kSubstep))
      return RefuseSurface(failure,Reason::SpeedLimit,surface);
    if (!RotationClear(id,target,radius,turn,delta)) return RefuseSurface(failure,Reason::Occupied,surface);
    return true;
  }
  bool ClearUprightSweep(const JPH::Shape* shape,JPH::RVec3Arg start,JPH::RVec3Arg end,
      const JPH::BodyFilter& ignore) const {
    const auto delta=JPH::Vec3(end-start);
    if (delta.IsNearZero()) return true;
    const JPH::RShapeCast cast(shape,JPH::Vec3::sOne(),RigidTransform(JPH::Quat::sIdentity(),start),delta);
    JPH::ShapeCastSettings settings;
    settings.mReturnDeepestPoint=true;
    settings.mBackFaceModeTriangles=JPH::EBackFaceMode::CollideWithBackFaces;
    struct Obstruction final:JPH::CastShapeCollector {
      JPH::Vec3 delta;
      bool blocked=false;
      explicit Obstruction(JPH::Vec3 d):delta(d) {}
      void AddHit(const JPH::ShapeCastResult& hit) override {
        auto normal=-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
        // At initial tangency Jolt can orient a two-sided triangle against
        // the cast even when the shape is leaving it. The swept shape
        // is convex and centered at the query origin, so its contact point
        // identifies which side actually contains the passenger.
        if (hit.mFraction==0 && hit.mPenetrationDepth<=kSkin && normal.Dot(hit.mContactPointOn1)>0)
          normal=-normal;
        if (normal.Dot(delta)<-1.e-6f) {
          blocked=true; ForceEarlyOut();
        }
      }
    } hits(delta);
    physics.GetNarrowPhaseQuery().CastShape(cast,settings,start,hits,{}, {},ignore);
    return !hits.blocked;
  }
  UnitId EnclosingChassis(const JPH::Shape& shape,Point3 center,Point3 dimensions,UnitId ignore) const {
    if (chassis.empty()) return 0;
    const auto bounds=shape.GetWorldSpaceBounds(JPH::RMat44::sTranslation(R(center)),JPH::Vec3::sOne());
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> nearby;
    physics.GetBroadPhaseQuery().CollideAABox(bounds,nearby,
        JPH::SpecifiedBroadPhaseLayerFilter(layers.GetBroadPhaseLayer(kUnit)),UnitsOnly{});
    UnitId enclosed=0;
    for (const auto id:nearby.mHits) {
      const auto* vehicle=physics.GetBodyLockInterfaceNoLock().TryGetBody(id);
      if (!vehicle) continue;
      const auto unit=vehicle->GetUserData();
      if (unit==ignore || (enclosed && unit>=enclosed) || !chassis.count(unit)) continue;
      // Only a single rigid assembly may deny the spawn. Never combine
      // nearby units into a barrier or depend on broadphase iteration order.
      const float radius=float(.6*dimensions.x);
      const auto sealed=[&](const JPH::Shape& core) {
        return EnclosesStance(*vehicle,center,.5*dimensions.x,core);
      };
      if (dimensions.y==0 ? sealed(JPH::SphereShape(radius)) :
          sealed(JPH::CapsuleShape(float(dimensions.y),radius))) enclosed=unit;
    }
    return enclosed;
  }
  bool WheelsOccupied(const JPH::Shape& shape,JPH::RMat44Arg transform,UnitId ignore=0) const {
    // Every chassis compound bounds the full steering and suspension travel.
    // Its broadphase box selects candidates; only live tyre cylinders can veto.
    auto bounds=shape.GetWorldSpaceBounds(transform,JPH::Vec3::sOne());
    bounds.ExpandBy(JPH::Vec3::sReplicate(float(kSkin)));
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> nearby;
    physics.GetBroadPhaseQuery().CollideAABox(bounds,nearby,
        JPH::SpecifiedBroadPhaseLayerFilter(layers.GetBroadPhaseLayer(kUnit)),UnitsOnly{});
    for (const auto id:nearby.mHits) {
      const auto unit=physics.GetBodyInterface().GetUserData(id);
      if (unit==ignore) continue;
      const auto found=chassis.find(unit);
      if (found!=chassis.end() && found->second->OverlapsWheels(shape,transform,
          units.at(unit).poseResetTick==tick)) return true;
    }
    return false;
  }
  bool Occupied(const JPH::Shape& shape,const Pose& pose,UnitId ignore=0,
                const JPH::ObjectLayerFilter& layerFilter={},float margin=0,std::vector<HullOverlap>* contacts=nullptr,
                UnitId* blockingUnit=nullptr) const {
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
    JPH::CollideShapeSettings settings;
    settings.mMaxSeparationDistance=margin;
    settings.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
    const bool cylinder=shape.GetSubType()==JPH::EShapeSubType::Cylinder;
    if (cylinder) settings.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
    const auto found=units.find(ignore);
    const JPH::IgnoreSingleBodyFilter self(found==units.end() ? JPH::BodyID() : found->second.body);
    physics.GetNarrowPhaseQuery().CollideShape(&shape,JPH::Vec3::sReplicate(1),
        RigidTransform(Q(pose.rotation),R(pose.position)),settings,R(pose.position),hits,{},layerFilter,self);
    bool occupied=false;
    if (blockingUnit) *blockingUnit=0;
    for (const auto& hit : hits.mHits) {
      const float depth=cylinder && margin==0 ? ContactNormalPenetration(hit,physics.GetPhysicsSettings(),R(pose.position))
                                 : hit.mPenetrationDepth;
      if (margin>0 ? depth>=-margin : depth>0.0005f) {
        occupied=true;
        if (!contacts && !blockingUnit) return true;
        const auto surface=Surface(hit.mBodyID2);
        const auto unit=surface ? 0 : physics.GetBodyInterface().GetUserData(hit.mBodyID2);
        if (contacts) contacts->push_back({surface,unit,P(R(pose.position)+hit.mContactPointOn2),depth});
        if (blockingUnit && unit && (!*blockingUnit || unit<*blockingUnit)) *blockingUnit=unit;
      }
    }
    return occupied;
  }
  SpawnStatus Water(const SpawnRequest& request,const JPH::Shape& shape,Pose& pose,const JPH::ObjectLayerFilter& occupancy,
      double immersion=0) const {
    if (request.body.motion!=MotionKind::Boat || request.requiredSurface!=0) return SpawnStatus::Invalid;
    if (!definition->scene.waterHeight) return SpawnStatus::NoSupport;
    const auto rotation=Q(pose.rotation).Normalized();
    if ((rotation*JPH::Vec3::sAxisY()).GetY()<0.99999f) return SpawnStatus::Invalid;
    const double height=*definition->scene.waterHeight;
    const auto& p=request.body.boat;
    pose.position.y=height-shape.GetLocalBounds().mMin.GetY()-p.draft-immersion;
    // Box hulls have a flat keel over their entire footprint. A ship with
    // flared sides only draws its full draft near the centreline.
    const auto enoughDepth=[&](float x,float z) {
      const auto point=R(pose.position)+rotation*JPH::Vec3(x,0,z);
      double floor=0;
      return SampleTerrainHeight(definition->terrain,point.GetX(),point.GetZ(),floor) && height-floor>=p.minimumDepth+immersion;
    };
    if (request.body.vehicleHull) {
      if (!enoughDepth(0,0)) return SpawnStatus::NoSupport;
    } else {
      const auto d=V(request.body.dimensions);
      for (float x : {-d.GetX(),0.0f,d.GetX()}) for (float z : {-d.GetZ(),0.0f,d.GetZ()})
        if (!enoughDepth(x,z)) return SpawnStatus::NoSupport;
    }
    if (Occupied(shape,pose,request.body.unit,occupancy)) return SpawnStatus::Occupied;
    // Validate clearance over the whole keel, including rocks between samples.
    const float clearance=float(p.minimumDepth-p.draft);
    if (clearance>0) {
      const auto origin=R(pose.position);
      const JPH::RShapeCast cast(&shape,JPH::Vec3::sOne(),RigidTransform(rotation,origin),JPH::Vec3(0,-clearance,0));
      JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
      const auto found=units.find(request.body.unit);
      const JPH::IgnoreSingleBodyFilter self(found==units.end() ? JPH::BodyID() : found->second.body);
      physics.GetNarrowPhaseQuery().CastShape(cast,{},origin,hit,{},occupancy,self);
      if (hit.HadHit()) return SpawnStatus::NoSupport;
    }
    return SpawnStatus::Created;
  }
  SpawnStatus CheckWheels(const BodyDefinition& unit,const Pose& pose,double length,const JPH::ObjectLayerFilter& occupancy) const {
    const auto& p=unit.chassis;
    const auto rotation=Q(pose.rotation);
    for (const auto& axle : p.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const JPH::CylinderShape tire(float(axle.width*0.5),float(axle.radius),0);
      const auto attachment=axle.attachment;
      Pose wheel;
      wheel.position=P(R(pose.position)+rotation*JPH::Vec3(float(axle.WheelX(i!=0)),float(attachment.y-length),float(attachment.z)));
      wheel.rotation=Q(rotation*JPH::Quat::sRotation(JPH::Vec3::sAxisZ(),JPH::JPH_PI*0.5f));
      if (!Fits(tire,wheel)) return SpawnStatus::OutOfBounds;
      if (Occupied(tire,wheel,unit.unit,occupancy)) return SpawnStatus::Occupied;
    }
    return SpawnStatus::Created;
  }
  SpawnStatus Ground(const SpawnRequest& request,const JPH::Shape& shape,Pose& pose,SurfaceId& surface,
      const JPH::ObjectLayerFilter& occupancy,unsigned& wheelCasts) const {
    if (request.requiredSurface && SurfaceBody(request.requiredSurface).IsInvalid()) return SpawnStatus::NoSupport;
    const OnlySurface filter(SurfaceBody(request.requiredSurface),statics,request.terrainOnly ? firstTerrainSurface : 0);
    if (IsChassis(request.body.motion)) {
      const auto current=units.find(request.body.unit);
      const auto ignored=current==units.end() ? JPH::BodyID() : current->second.body;
      std::optional<double> water;
      double floor=0;
      if (request.body.swim.enabled && definition->scene.waterHeight &&
          SampleTerrainHeight(definition->terrain,pose.position.x,pose.position.z,floor)) water=definition->scene.waterHeight;
      const auto result=FitChassisGround(physics,request,shape,definition->bounds,
          filter,occupancy,wheelCasts,ignored,water);
      pose=result.pose; surface=Surface(result.support);
      return result.status;
    }
    if (request.body.vehicleHull) {
      if (!request.body.vehicleHull->footprint && request.body.vehicleHull->landingVertices.empty()) return SpawnStatus::NoSupport;
      JPH::BodyID support;
      const auto status=FitFixedFootprint(physics,StaticOnly{},filter,request,kSkin,pose,support);
      if (status==SpawnStatus::Created) surface=Surface(support);
      return status;
    }
    const auto top=JPH::RVec3(pose.position.x,request.supportMaximumY,pose.position.z);
    const float length=float(request.supportMaximumY-request.supportMinimumY);
    const JPH::RRayCast ray(top,JPH::Vec3(0,-length,0));
    JPH::RayCastResult hit;
    if (!physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) return SpawnStatus::NoSupport;
    if (request.body.motion==MotionKind::Character) {
      const auto rotation=Q(pose.rotation).Normalized();
      if ((rotation*JPH::Vec3::sAxisY()).GetY()<.99999f) return SpawnStatus::Invalid;
      // The ray confirms a floor under the center. Fit the complete upright
      // capsule to the supporting faces in the requested layer and band.
      const auto bottomOffset=request.body.dimensions.y+request.body.dimensions.x;
      const auto start=top+JPH::Vec3(0,float(bottomOffset+2*kSkin),0);
      const auto drop=JPH::Vec3(0,-float(length+bottomOffset+2*kSkin),0);
      const JPH::RShapeCast cast(&shape,JPH::Vec3::sOne(),RigidTransform(rotation,start),drop);
      const double slope=std::min(request.maximumSlopeRadians,request.body.character.slopeRadians);
      struct Support final:JPH::CastShapeCollector {
        double origin,minimum,maximum,normalY;
        JPH::BodyID body;
        float fraction=1,up=0;
        void AddHit(const JPH::ShapeCastResult& hit) override {
          const auto y=origin+hit.mContactPointOn2.GetY();
          const float vertical=-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()).GetY();
          if (hit.mFraction>=fraction || vertical<normalY || y<minimum-kSkin || y>maximum+kSkin) return;
          fraction=hit.mFraction; up=vertical; body=hit.mBodyID2;
          if (!fraction) ForceEarlyOut(); else UpdateEarlyOutFraction(fraction);
        }
      } contact;
      contact.origin=start.GetY(); contact.minimum=request.supportMinimumY; contact.maximum=request.supportMaximumY;
      contact.normalY=std::cos(slope);
      physics.GetNarrowPhaseQuery().CastShape(cast,{},start,contact,{},StaticOnly{},filter);
      if (contact.body.IsInvalid() || kSkin/contact.up>request.maximumSupportGap+1e-7) return SpawnStatus::NoSupport;
      pose.position=P(start+contact.fraction*drop+JPH::Vec3(0,float(kSkin/contact.up),0));
      surface=Surface(contact.body);
      return SpawnStatus::Created;
    }
    const auto point=ray.GetPointOnRay(hit.mFraction);
    JPH::Vec3 normal;
    {
      JPH::BodyLockRead lock(physics.GetBodyLockInterface(),hit.mBodyID);
      if (!lock.Succeeded()) return SpawnStatus::NoSupport;
      normal=lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,point);
    }
    if (normal.GetY()<std::cos(request.maximumSlopeRadians)) return SpawnStatus::NoSupport;
    const auto initial=Q(pose.rotation).Normalized();
    if ((initial*JPH::Vec3::sAxisY()).GetY()<0.99999f) return SpawnStatus::Invalid;
    const auto rotation=(JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),normal)*initial).Normalized();
    pose.rotation=Q(rotation);
    const double halfHeight=request.body.dimensions.y+
        (request.body.shape==ShapeKind::Capsule ? request.body.dimensions.x : 0);
    pose.position=P(point+normal*float(halfHeight+kSkin));
    surface=Surface(hit.mBodyID);
    // Place against the selected supporting plane, then validate every foot
    // and the full volume. Casting down from above a bridge could select its
    // roof despite an explicit request for the ground underneath it.
    if (Occupied(shape,pose,request.body.unit,occupancy)) return SpawnStatus::Occupied;
    // A box needs support over its footprint; a capsule needs its low point.
    std::vector<JPH::Vec3> probes;
    if (request.body.shape==ShapeKind::Box) {
      const auto d=V(request.body.dimensions);
      for (float x : {-d.GetX(),d.GetX()}) for (float z : {-d.GetZ(),d.GetZ()})
        probes.emplace_back(x,-d.GetY(),z);
    } else probes.emplace_back(0.0f,-float(request.body.dimensions.x+request.body.dimensions.y),0.0f);
    for (const auto& local : probes) {
      const auto bottom=R(pose.position)+rotation*local;
      const float distance=float(request.maximumSupportGap+0.005);
      const JPH::RRayCast support(bottom+JPH::Vec3(0,0.005f,0),JPH::Vec3(0,-distance,0));
      JPH::RayCastResult foot;
      if (!physics.GetNarrowPhaseQuery().CastRay(support,foot,{},StaticOnly{},filter) ||
          support.GetPointOnRay(foot.mFraction).GetY()<request.supportMinimumY-kSkin ||
          support.GetPointOnRay(foot.mFraction).GetY()>request.supportMaximumY+kSkin) return SpawnStatus::NoSupport;
    }
    return SpawnStatus::Created;
  }
};

std::shared_ptr<const VehicleHull> PrepareVehicleHull(const std::vector<std::vector<Point3>>& hulls,
    std::optional<std::array<SupportDrum,2>> drums) {
  InitializeBackend();
  return BuildVehicleHull(hulls,drums);
}
std::shared_ptr<const VehicleHull> PrepareSkidHull(const std::vector<std::vector<Point3>>& hulls) {
  InitializeBackend();
  return BuildVehicleHull(hulls,std::nullopt,LandingGear::PairedSkids);
}
std::shared_ptr<const VehicleHull> PrepareLandingHull(const std::vector<std::vector<Point3>>& hulls) {
  InitializeBackend();
  return BuildVehicleHull(hulls,std::nullopt,LandingGear::RigidSole);
}
std::shared_ptr<const VehicleHull> PrepareChassisHull(const std::vector<std::vector<Point3>>& hulls,std::size_t groundBearingPart) {
  InitializeBackend();
  return BuildVehicleHull(hulls,std::nullopt,LandingGear::None,groundBearingPart);
}
std::shared_ptr<const VehicleHull> PrepareFootedHull(const std::vector<std::vector<Point3>>& hulls,
    std::initializer_list<std::size_t> footParts) {
  InitializeBackend();
  return BuildVehicleHull(hulls,std::nullopt,LandingGear::None,{},footParts);
}

PhysicsWorld::PhysicsWorld(std::shared_ptr<const WorldDefinition> definition,WorldLimits limits) {
  InitializeBackend();
  impl_=std::make_unique<Impl>(std::move(definition),limits);
}
PhysicsWorld::~PhysicsWorld()=default;

unsigned PhysicsWorld::QueryLanes() const {
  return impl_->jobs ? unsigned(impl_->jobs->GetMaxConcurrency()) : 1u;
}

void PhysicsWorld::ReadBatch(unsigned count,const std::function<void(unsigned)>& query) const {
  // A submitted job may start immediately. All writes belong to its own
  // output slot. Join even on allocation failure before references expire.
  if (count>8) throw std::invalid_argument("oversized physics query batch");
  auto& pool=impl_->jobs;
  if (count<2 || !pool || pool->GetMaxConcurrency()<=1) {
    for (unsigned i=0;i<count;++i) query(i);
    return;
  }
  std::array<std::exception_ptr,8> failures{};
  auto* barrier=pool->CreateBarrier();
  if (!barrier) {
    for (unsigned i=0;i<count;++i) query(i);
    return;
  }
  const auto run=[&](unsigned i) {
    try { query(i); } catch (...) { failures[i]=std::current_exception(); }
  };
  unsigned next=0;
  try {
    for (;next+1<count;++next)
      barrier->AddJob(pool->CreateJob("Navigation probe",JPH::Color::sGreen,[&,i=next] { run(i); }));
  } catch (const std::bad_alloc&) {
    // Complete the remaining work inline.
  }
  for (;next<count;++next) run(next);
  pool->WaitForJobs(barrier);
  pool->DestroyBarrier(barrier);
  for (unsigned i=0;i<count;++i) if (failures[i]) std::rethrow_exception(failures[i]);
}

std::optional<Bounds> GroundVehicleBounds(const BodyDefinition& body) {
  if (!Valid(body)) return {};
  JPH::AABox box;
  if (IsChassis(body.motion)) box=ChassisEnvelope(body);
  else if (body.motion==MotionKind::Drum) box=body.vehicleHull->shape->GetLocalBounds();
  else return {};
  return Bounds{P(JPH::RVec3(box.mMin)),P(JPH::RVec3(box.mMax))};
}

std::optional<Pose> PhysicsWorld::EstimateWheeledPose(const SpawnRequest& request) const {
  if (request.body.motion!=MotionKind::Wheeled || request.mode!=SpawnMode::Grounded ||
      !request.centerSupportY || !ValidRequest(request)) return {};
  const auto& world=*impl_;
  const OnlySurface filter(world.SurfaceBody(request.requiredSurface),world.statics,
      request.terrainOnly ? world.firstTerrainSurface : 0);
  return EstimateWheelPlane(world.physics,request,*Shape(request.body),filter);
}

PlacementResult PhysicsWorld::CheckPlacement(const SpawnRequest& request) const {
  return PlacementIgnoring(request,request.body.unit);
}

PlacementResult PhysicsWorld::CheckLevelPlacement(const SpawnRequest& request) const {
  return PlacementIgnoring(request,request.body.unit,true);
}

PlacementResult PhysicsWorld::PlacementIgnoring(const SpawnRequest& request,UnitId ignore,bool levelOnly) const {
  const JPH::ObjectLayerFilter all;
  const StaticOnly level;
  const JPH::ObjectLayerFilter& occupancy=levelOnly ? level : all;
  const auto& world=*impl_;
  Check(!world.failed,"physics world stopped after solver failure");
  PlacementResult result;
  if (!ValidRequest(request)) return result;
  auto pose=request.pose;
  const auto shape=Shape(request.body);
  if (request.mode==SpawnMode::Grounded) {
    result.status=world.Ground(request,*shape,pose,result.surface,occupancy,result.wheelCasts);
    if (result.status!=SpawnStatus::Created) return result;
  }
  if (request.mode==SpawnMode::Waterborne) {
    result.status=world.Water(request,*shape,pose,occupancy);
    if (result.status!=SpawnStatus::Created) return result;
  }
  result.pose=pose; // Preserve the fitted pose for clearance diagnostics.
  if (!world.Fits(*shape,pose)) { result.status=SpawnStatus::OutOfBounds; return result; }
  if (world.Occupied(*shape,pose,ignore,occupancy,0,nullptr,&result.blockingUnit)) {
    result.status=SpawnStatus::Occupied; return result;
  }
  // Keep level-only fitting and movement of an existing body independent
  // of the extra clearance needed to materialize a new pedestrian.
  if (!levelOnly && request.mode==SpawnMode::Grounded && request.body.motion==MotionKind::Character &&
      !world.units.count(request.body.unit)) {
    result.blockingUnit=world.EnclosingChassis(*shape,pose.position,request.body.dimensions,ignore);
    if (result.blockingUnit) { result.status=SpawnStatus::Occupied; return result; }
  }
  if (request.mode==SpawnMode::Airborne && IsChassis(request.body.motion)) {
    result.status=world.CheckWheels(request.body,pose,request.body.chassis.suspensionMaximum,occupancy);
    if (result.status!=SpawnStatus::Created) return result;
  }
  if (IsChassis(request.body.motion)) {
    // A live chassis already owns the immutable hull and wheel guards.
    // A placement probe may reuse the unit id with a different body.
    // Only share geometry, never an occupancy or suspension result.
    JPH::RefConst<JPH::Shape> collision;
    const auto live=world.units.find(request.body.unit);
    if (live!=world.units.end()) {
      const auto& a=live->second.definition;
      const auto& b=request.body;
      if (a.motion==b.motion && a.shape==b.shape && a.vehicleHull==b.vehicleHull &&
          a.dimensions.x==b.dimensions.x && a.dimensions.y==b.dimensions.y && a.dimensions.z==b.dimensions.z &&
          SameChassis(a.chassis,b.chassis))
        collision=world.physics.GetBodyInterface().GetShape(live->second.body);
    }
    if (!collision) collision=BuildChassisCollisionShape(request.body,shape);
    if (!world.Fits(*collision,pose)) { result.status=SpawnStatus::OutOfBounds; return result; }
    if (!levelOnly && world.Occupied(*collision,pose,ignore,UnitsOnly{},0,nullptr,&result.blockingUnit)) {
      result.status=SpawnStatus::Occupied; return result;
    }
  }
  result.status=SpawnStatus::Created;
  return result;
}

SpawnStatus PhysicsWorld::FindPassengerExit(BodyHandle vehicle,const BodyDefinition& passenger,
    Point3 passengerCenterAtSeat,Point3 preferred,SpawnRequest& exit,SpawnMode mode) const {
  const auto* carrier=impl_->Resolve(vehicle);
  if (!carrier || !Valid(passenger) || passenger.motion!=MotionKind::Character ||
      passenger.shape!=ShapeKind::Capsule || !Finite(passengerCenterAtSeat) || !Finite(preferred) ||
      (mode!=SpawnMode::Grounded && mode!=SpawnMode::Airborne) || impl_->units.count(passenger.unit))
    return SpawnStatus::Invalid;
  const auto kind=carrier->definition.motion;
  if (!PassengerCarrier(kind)) return SpawnStatus::Invalid;
  const auto& system=impl_->physics;
  const auto& bodies=system.GetBodyInterface();
  const auto center=bodies.GetPosition(carrier->body);
  const auto rotation=bodies.GetRotation(carrier->body);
  const auto bounds=IsChassis(kind) ? ChassisEnvelope(carrier->definition) :
      bodies.GetShape(carrier->body)->GetLocalBounds();
  const auto forward=rotation*JPH::Vec3::sAxisZ();
  const double yaw=std::atan2(forward.GetX(),forward.GetZ());
  const double radius=passenger.dimensions.x,height=radius+passenger.dimensions.y;
  const auto shape=Shape(passenger);
  if (!impl_->Fits(*shape,{passengerCenterAtSeat,{}})) return SpawnStatus::OutOfBounds;
  const auto bottom=center+rotation*JPH::Vec3(0,bounds.mMin.GetY(),0);
  SpawnRequest request;
  request.body=passenger;
  request.mode=mode;
  request.pose={P(center),{0,std::sin(yaw*.5),0,std::cos(yaw*.5)}};
  request.supportMinimumY=bottom.GetY()-height-passenger.character.stepDown;
  request.supportMaximumY=bottom.GetY()+height+passenger.character.stepUp;
  request.maximumSlopeRadians=passenger.character.slopeRadians;
  const auto start=R(passengerCenterAtSeat);
  auto status=SpawnStatus::NoSupport;
  // Use profile side preference, then the opposite side and both ends.
  const bool longitudinal=std::abs(preferred.z)>std::abs(preferred.x);
  const float sign=(longitudinal ? preferred.z : preferred.x)<0 ? -1.f : 1.f;
  const auto primary=longitudinal ? JPH::Vec3::sAxisZ()*sign : JPH::Vec3::sAxisX()*sign;
  const auto secondary=longitudinal ? JPH::Vec3::sAxisX() : JPH::Vec3::sAxisZ();
  for (const auto axis:{primary,-primary,secondary,-secondary}) {
    const float edge=JPH::Vec3::sMax(bounds.mMin*axis,bounds.mMax*axis).ReduceMax();
    const auto side=rotation*axis;
    const auto horizontal=JPH::Vec3(side.GetX(),0,side.GetZ()).NormalizedOr(JPH::Vec3::sZero());
    if (horizontal.IsNearZero()) continue;
    const auto door=center+horizontal*(edge+float(radius)+.04f);
    request.pose.position=P(door);
    if (mode==SpawnMode::Airborne) request.pose.position.y=passengerCenterAtSeat.y;
    const auto placed=CheckPlacement(request);
    if (placed.status!=SpawnStatus::Created) {
      if (placed.status==SpawnStatus::Occupied) status=SpawnStatus::Occupied;
      continue;
    }
    if (!impl_->ClearUprightSweep(shape,start,R(placed.pose.position),JPH::IgnoreSingleBodyFilter(carrier->body))) {
      status=SpawnStatus::Occupied; continue;
    }
    request.requiredSurface=placed.surface;
    if (CheckPlacement(request).status==SpawnStatus::Created) { exit=request; return SpawnStatus::Created; }
    request.requiredSurface=0;
  }
  return status;
}

SpawnResult PhysicsWorld::Spawn(const SpawnRequest& request) {
  return SpawnIgnoring(request,request.body.unit);
}
SpawnResult PhysicsWorld::ReleasePassengerAtSeat(BodyHandle carrier,const BodyDefinition& passenger,Point3 seat) {
  const auto* record=impl_->Resolve(carrier);
  if (!record || !Valid(passenger) || passenger.motion!=MotionKind::Character || !Finite(seat) ||
      !PassengerCarrier(record->definition.motion)) return {};
  const auto& bodies=impl_->physics.GetBodyInterface();
  auto cabin=bodies.GetShape(record->body)->GetLocalBounds();
  cabin.ExpandBy(JPH::Vec3(float(passenger.dimensions.x),float(passenger.dimensions.y+passenger.dimensions.x),float(passenger.dimensions.z)));
  const auto local=bodies.GetRotation(record->body).Conjugated()*JPH::Vec3(R(seat)-bodies.GetPosition(record->body));
  if (!cabin.Contains(local)) return {};
  SpawnRequest request;
  request.body=passenger; request.mode=SpawnMode::Airborne; request.pose.position=seat;
  const auto result=SpawnIgnoring(request,carrier.unit);
  if (result.status==SpawnStatus::Created) Check(Remove(carrier),"lost destroyed passenger carrier");
  return result;
}
SpawnResult PhysicsWorld::SpawnIgnoring(const SpawnRequest& request,UnitId ignore) {
  auto& world=*impl_;
  Check(!world.failed,"physics world stopped after solver failure");
  SpawnResult result;
  if (!ValidRequest(request)) return result;
  if (world.units.count(request.body.unit)) { result.status=SpawnStatus::DuplicateUnit; return result; }
  if (world.units.size()+world.statics.size()>=world.limits.bodies) { result.status=SpawnStatus::Capacity; return result; }
  const auto placement=PlacementIgnoring(request,ignore);
  result.status=placement.status; result.surface=placement.surface;
  if (result.status!=SpawnStatus::Created) return result;
  const auto pose=placement.pose;
  // Allocate the registry node before publishing a backend body. Failed
  // registration cannot leave a body without a stable gameplay owner.
  const auto inserted=world.units.emplace(request.body.unit,UnitRecord{request.body,{},NextHandleGeneration(),world.tick,{},{},{},false});
  auto& record=inserted.first->second;
  record.flight.attitude=pose.rotation;
  if (IsFlight(request.body.motion)) record.flight.powered=request.mode!=SpawnMode::Grounded;
  record.swimming=world.Swimming(request.body,pose,false);
  const auto slot=std::find(world.slots.begin(),world.slots.end(),UnitId(0))-world.slots.begin();
  const auto sequence=std::uint8_t(world.sequences[slot]+1);
  const JPH::BodyID id(static_cast<JPH::uint32>(world.statics.size()+slot),sequence);
  try {
    auto& bodies=world.physics.GetBodyInterface();
    record.body=id;
    if (request.body.motion==MotionKind::Boat) {
      const auto hull=Shape(request.body);
      const auto atRest=hull->GetLocalBounds().mMin.GetY()+request.body.boat.draft;
      const double displaced=HullImmersion(*hull,{},atRest);
      if (displaced<=0) { world.units.erase(inserted.first); result.status=SpawnStatus::Invalid; return result; }
      record.boatBuoyancy=float(1/displaced);
    }
    if (request.body.motion==MotionKind::Character) world.CreateCharacter(record,pose);
    else {
      if (!bodies.CreateBodyWithID(id,Settings(request.body,pose))) {
        world.units.erase(inserted.first); result.status=SpawnStatus::Capacity; return result;
      }
      bodies.AddBody(id,JPH::EActivation::Activate);
      if (IsChassis(request.body.motion)) {
        try { world.CreateChassis(record); }
        catch (...) { bodies.RemoveBody(id); bodies.DestroyBody(id); throw; }
      }
    }
    world.slots[slot]=request.body.unit;
    world.sequences[slot]=sequence;
    if (request.body.motion==MotionKind::Drum) world.ConfigureDrumContacts();
  } catch (...) { world.units.erase(inserted.first); throw; }
  result.status=SpawnStatus::Created;
  result.body={request.body.unit,record.generation};
  return result;
}
SpawnStatus PhysicsWorld::PlaceAtExit(BodyHandle handle,Point3 center,double supportCeiling) {
  BodyState state;
  if (impl_->failed || !Finite(center) || !Finite(supportCeiling) || !Read(handle,state)) return SpawnStatus::Invalid;
  auto& unit=impl_->units.at(handle.unit);
  SpawnRequest request;
  request.body=unit.definition;
  const auto kind=unit.definition.motion;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  request.pose={center,{0,std::sin(yaw*.5),0,std::cos(yaw*.5)}};
  if (kind==MotionKind::Boat) request.mode=SpawnMode::Waterborne;
  else if (IsFlight(kind)) {
    request.mode=SpawnMode::Airborne;
    request.pose.rotation=state.pose.rotation;
  } else {
    request.supportMaximumY=supportCeiling;
    if (kind==MotionKind::Character) request.maximumSlopeRadians=unit.definition.character.slopeRadians;
    if (!SelectGroundLayer(request,false)) return SpawnStatus::NoSupport;
  }
  const auto placement=CheckPlacement(request);
  if (placement.status!=SpawnStatus::Created) return placement.status;
  const auto& p=placement.pose;
  if (impl_->WheelsOccupied(*Shape(unit.definition),RigidTransform(Q(p.rotation),R(p.position)),handle.unit)) return SpawnStatus::Occupied;
  // A vehicle constraint caches its last road, suspension and transmission.
  // Recreate it at this discrete transition, preserving the visible axle phase.
  if (IsChassis(kind)) {
    auto& old=impl_->chassis.at(handle.unit);
    auto fresh=std::make_unique<ChassisMotion>(impl_->physics,unit.body,unit.definition,old->Hull());
    const auto& wheels=old->Constraint().GetWheels();
    for (std::size_t i=0;i<wheels.size();++i)
      fresh->Constraint().GetWheels()[i]->SetRotationAngle(wheels[i]->GetRotationAngle());
    old=std::move(fresh);
  }
  if (kind==MotionKind::Character) {
    auto& walker=impl_->characters.at(handle.unit);
    walker.character->SetPosition(R(p.position));
    walker.character->SetLinearVelocity(JPH::Vec3::sZero());
    walker.character->RefreshContacts({},CharacterQuery{},{},{},impl_->allocator);
    walker.desired=walker.measuredVelocity={};
  } else {
    auto& bodies=impl_->physics.GetBodyInterface();
    bodies.SetPositionRotationAndVelocity(unit.body,R(p.position),Q(p.rotation).Normalized(),JPH::Vec3::sZero(),JPH::Vec3::sZero());
    bodies.InvalidateContactCache(unit.body);
    bodies.ActivateBody(unit.body);
  }
  unit.poseResetTick=impl_->tick;
  unit.swimming=impl_->Swimming(unit.definition,p,false);
  unit.swim={}; unit.boat={}; unit.flight={{},p.rotation,IsFlight(kind)};
  unit.rotorStation.reset();
  unit.straightHeading.reset();
  unit.drumSpeed=unit.drumSteer=0;
  unit.drumSupports={}; unit.drumAngleStep={};
  return SpawnStatus::Created;
}
bool PhysicsWorld::Remove(BodyHandle handle) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed) return false;
  auto& bodies=impl_->physics.GetBodyInterface();
  impl_->chassis.erase(handle.unit);
  if (record->definition.motion==MotionKind::Character) {
    auto character=impl_->characters.find(handle.unit);
    impl_->characterCollisions.Remove(character->second.character.get());
    impl_->characters.erase(character);
  } else { bodies.RemoveBody(record->body); bodies.DestroyBody(record->body); }
  impl_->slots[record->body.GetIndex()-impl_->statics.size()]=0;
  const bool drum=record->definition.motion==MotionKind::Drum;
  impl_->units.erase(handle.unit);
  if (drum) impl_->ConfigureDrumContacts();
  return true;
}
BodyHandle PhysicsWorld::Find(UnitId unit) const {
  const auto found=impl_->units.find(unit);
  return found==impl_->units.end() ? BodyHandle{} : BodyHandle{unit,found->second.generation};
}
bool PhysicsWorld::Read(BodyHandle handle,BodyState& state) const {
  const auto* record=impl_->Resolve(handle);
  if (!record) return false;
  const auto& bodies=impl_->physics.GetBodyInterface();
  if (record->definition.motion==MotionKind::Character) {
    const auto& saved=impl_->characters.at(handle.unit);
    const auto& character=*saved.character;
    state.pose={P(character.GetPosition()),Q(character.GetRotation())};
    state.linearVelocity=saved.measuredVelocity;
    state.angularVelocity={0,0,0};
    return true;
  }
  state.pose={P(bodies.GetPosition(record->body)),Q(bodies.GetRotation(record->body))};
  state.linearVelocity=P(JPH::RVec3(bodies.GetLinearVelocity(record->body)));
  state.angularVelocity=P(JPH::RVec3(bodies.GetAngularVelocity(record->body)));
  return true;
}
bool PhysicsWorld::ReadDefinition(BodyHandle handle,BodyDefinition& definition) const {
  const auto* record=impl_->Resolve(handle);
  if (!record) return false;
  definition=record->definition;
  return true;
}
Bounds GroundObstacle::Envelope() const {
  Bounds box{base[0],{base[0].x,top,base[0].z}};
  for (const auto p:base) {
    box.minimum.x=std::min(box.minimum.x,p.x); box.maximum.x=std::max(box.maximum.x,p.x);
    box.minimum.z=std::min(box.minimum.z,p.z); box.maximum.z=std::max(box.maximum.z,p.z);
  }
  return box;
}
bool PhysicsWorld::ReadObstacle(BodyHandle handle,GroundObstacle& obstacle) const {
  const auto* record=impl_->Resolve(handle);
  if (!record) return false;
  const auto* body=impl_->physics.GetBodyLockInterfaceNoLock().TryGetBody(record->body);
  if (!body) return false;
  const bool chassis=IsChassis(record->definition.motion);
  const auto transform=chassis ? body->GetWorldTransform() : body->GetCenterOfMassTransform();
  const auto local=chassis ? ChassisEnvelope(record->definition) : body->GetShape()->GetLocalBounds();
  const auto forward=transform.Multiply3x3(JPH::Vec3::sAxisZ());
  const auto yaw=JPH::Quat::sRotation(JPH::Vec3::sAxisY(),std::atan2(forward.GetX(),forward.GetZ()));
  // Bound pitch and roll in a frame aligned with the actual vehicle heading.
  // A world-axis box can swallow both the stopped car and its destination
  // when a long truck is parked diagonally across the lane.
  const auto box=local.Transformed(JPH::Mat44::sRotation(yaw.Conjugated())*transform.GetRotation());
  const auto lo=box.mMin,hi=box.mMax;
  const auto corner=[&](float x,float z){return P(transform.GetTranslation()+yaw*JPH::Vec3(x,lo.GetY(),z));};
  obstacle.base={corner(lo.GetX(),lo.GetZ()),corner(lo.GetX(),hi.GetZ()),corner(hi.GetX(),hi.GetZ()),corner(hi.GetX(),lo.GetZ())};
  obstacle.top=transform.GetTranslation().GetY()+hi.GetY();
  return true;
}
bool PhysicsWorld::ReadCharacterSupport(BodyHandle handle,CharacterSupport& support) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Character) return false;
  const auto& character=*impl_->characters.at(handle.unit).character;
  support={};
  const auto surface=impl_->Surface(character.GetGroundBodyID());
  if (character.GetGroundState()==JPH::CharacterVirtual::EGroundState::OnGround && surface) {
    support.grounded=true;
    support.surface=surface;
    support.point=P(character.GetGroundPosition());
    support.normal=P(JPH::RVec3(character.GetGroundNormal()));
    support.velocity=P(JPH::RVec3(character.GetGroundVelocity()));
  }
  return true;
}
bool PhysicsWorld::ClearCharacterSweep(BodyHandle handle,Point3 from,Point3 to) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Character || !Finite(from) || !Finite(to)) return false;
  return impl_->ClearUprightSweep(impl_->characters.at(handle.unit).character->GetShape(),R(from),R(to),
      JPH::IgnoreSingleBodyFilter(record->body));
}
BodyHandle PhysicsWorld::BlockingWalkingContact(BodyHandle walker,Point3 direction) const {
  const auto* record=impl_->Resolve(walker);
  if (!record || record->definition.motion!=MotionKind::Character || !Finite(direction)) return {};
  const auto& character=*impl_->characters.at(walker.unit).character;
  const double length=std::hypot(direction.x,direction.z);
  if (length<.001) return {};
  double best=0.;
  BodyHandle blocker{};
  for (const auto& contact:character.GetActiveContacts()) {
    if (!contact.mHadCollision || contact.mWasDiscarded) continue;
    const auto normal=contact.mContactNormal;
    const double opposition=-(direction.x*normal.GetX()+direction.z*normal.GetZ())/length;
    if (opposition<=1.e-5 || opposition<best) continue;
    const auto id=contact.mUserData;
    const auto other=impl_->units.find(id);
    if (id==walker.unit || other==impl_->units.end() || other->second.body.IsInvalid()) continue;
    // CreateCharacter gives the virtual capsule its proxy body's index and sequence.
    // Match both contact kinds without dereferencing a potentially removed neighbour.
    const auto contactID=contact.mBodyB.IsInvalid() ? contact.mCharacterIDB.GetValue() :
        contact.mBodyB.GetIndexAndSequenceNumber();
    if (contactID!=other->second.body.GetIndexAndSequenceNumber()) continue;
    if (opposition>best || id<blocker.unit) {
      best=opposition;
      blocker=Find(id);
    }
  }
  return blocker;
}
bool PhysicsWorld::PreviewWalkingApproach(BodyHandle walker,Point3 target,unsigned& remainingSteps) const {
  const auto* unit=impl_->Resolve(walker);
  if (!unit || impl_->failed || unit->definition.motion!=MotionKind::Character || unit->swimming ||
      !Finite(target) || !remainingSteps) return false;
  const auto& live=*impl_->characters.at(walker.unit).character;
  WalkingPreview trial(live,unit->body,impl_->physics,impl_->allocator);
  auto& preview=trial.character;
  const auto& body=unit->definition;
  const auto water=impl_->definition->scene.waterHeight;
  const double radius=body.dimensions.x;
  const double tolerance=std::min(.05,radius*.125);
  const double heightTolerance=.025+tolerance*std::tan(body.character.slopeRadians);
  const double speed=std::min(body.character.speed,std::sqrt(2*body.character.acceleration*radius));
  const double cosine=std::cos(body.character.slopeRadians);
  double best=std::numeric_limits<double>::infinity();
  unsigned stagnant=0;
  for (;;) {
    const auto p=P(preview.GetPosition());
    if (preview.GetGroundState()!=JPH::CharacterVirtual::EGroundState::OnGround ||
        !impl_->Surface(preview.GetGroundBodyID())) return false;
    const double bottom=p.y-body.dimensions.y-radius;
    const double low=p.y-body.dimensions.y-(radius+kSkin)/cosine-.025;
    if (water && low<=*water) {
      double floor;
      if (!SampleWalkingFloor(p.x,p.z,low,bottom+.025,body.character.slopeRadians,floor) ||
          FloorIsSubmerged(floor,*water)) return false;
    }
    const double dx=target.x-p.x,dz=target.z-p.z,distance=std::hypot(dx,dz);
    if (distance<=tolerance) return std::abs(target.y-p.y)<=heightTolerance;
    if (distance<best-.001) { best=distance; stagnant=0; }
    else if (++stagnant>=20) return false;
    if (!remainingSteps) return false;
    --remainingSteps;
    const double gain=std::min(4.,speed/distance);
    if (!impl_->StepCharacter(preview,*unit,{dx*gain,0,dz*gain},trial.layers,trial.self)) return false;
  }
}
std::optional<Point3> PhysicsWorld::PreviewWalkingDescent(BodyHandle walker,Point3 velocity,double minimumCenterY,
    double distance,std::optional<Point3> departure) const {
  const auto* unit=impl_->Resolve(walker);
  if (!unit || impl_->failed || unit->definition.motion!=MotionKind::Character || unit->swimming ||
      !Finite(velocity) || !Finite(minimumCenterY) || !Finite(distance) || distance<=0 || velocity.y!=0) return {};
  const auto& live=*impl_->characters.at(walker.unit).character;
  const auto& body=unit->definition;
  const double speed=std::hypot(velocity.x,velocity.z);
  const auto origin=departure.value_or(P(live.GetPosition()));
  if (!Finite(origin)) return {};
  const double start=origin.y;
  if (speed<.001 || start-minimumCenterY<=body.character.stepDown) return {};
  if (live.GetGroundState()!=JPH::CharacterVirtual::EGroundState::OnGround ||
      !impl_->Surface(live.GetGroundBodyID())) return {};
  WalkingPreview trial(live,unit->body,impl_->physics,impl_->allocator,departure);
  auto& ghost=trial.character;
  const auto water=impl_->definition->scene.waterHeight;
  if (departure) {
    // Placement leaves a skin above the floor. Let the motor settle that
    // clearance without treating it as the start of the drop.
    if (!impl_->StepCharacter(ghost,*unit,{},trial.layers,trial.self) ||
        ghost.GetGroundState()!=JPH::CharacterVirtual::EGroundState::OnGround ||
        std::abs(ghost.GetPosition().GetY()-start)>body.character.stepDown) return {};
    const auto support=impl_->Surface(ghost.GetGroundBodyID());
    const double floor=ghost.GetPosition().GetY()-body.dimensions.y-body.dimensions.x;
    if (!support || impl_->surfaceTargets.count(support) || (water && FloorIsSubmerged(floor,*water))) return {};
  }
  bool airborne=false;
  // A single descent, bounded to 1.2 s including approach and landing.
  for (unsigned step=departure ? 1 : 0;step<96;++step) {
    if (!impl_->StepCharacter(ghost,*unit,velocity,trial.layers,trial.self)) return {};
    const auto p=P(ghost.GetPosition());
    const double along=((p.x-origin.x)*velocity.x+(p.z-origin.z)*velocity.z)/speed;
    if (p.y<minimumCenterY-kSkin || along>distance) return {};
    for (const auto& c:ghost.GetActiveContacts())
      if (c.mHadCollision && !c.mWasDiscarded && !impl_->Surface(c.mBodyB)) return {};
    if (ghost.GetGroundState()!=JPH::CharacterVirtual::EGroundState::OnGround) {
      airborne=true;
      continue;
    }
    const auto surface=impl_->Surface(ghost.GetGroundBodyID());
    if (!surface || impl_->surfaceTargets.count(surface)) return {};
    if (!airborne) continue;
    if (start-p.y<=body.character.stepDown) return {};
    // A contact with a lip is insufficient. Require dry, walkable ground
    // under the centre and through a full stop, including one reaction tick.
    const double floor=p.y-body.dimensions.y-body.dimensions.x;
    const double radius=body.dimensions.x;
    const double brake=speed*TickSeconds+speed*speed/(2*body.character.acceleration);
    if (along+brake>distance || brake>4*radius) return {};
    SpawnRequest stance;
    stance.body=body;
    stance.maximumSlopeRadians=body.character.slopeRadians;
    stance.supportMinimumY=floor-body.character.stepDown-.025;
    stance.supportMaximumY=floor+body.character.stepUp+.025;
    const double stop=radius+brake;
    const unsigned samples=unsigned(std::ceil(stop/radius));
    for (unsigned i=0;i<=samples;++i) {
      const double advance=stop*i/samples/speed;
      stance.pose.position={p.x+advance*velocity.x,p.y,p.z+advance*velocity.z};
      const auto fit=CheckPlacement(stance);
      if (fit.status!=SpawnStatus::Created || impl_->surfaceTargets.count(fit.surface) ||
          (water && FloorIsSubmerged(fit.pose.position.y-body.dimensions.y-radius,*water))) return {};
      // CheckPlacement adds a skin for spawning. Navigation follows the
      // settled capsule centre observed on the first landing.
      if (i==samples) return Point3{fit.pose.position.x,p.y,fit.pose.position.z};
    }
  }
  return {};
}
bool PhysicsWorld::CanReachCabin(BodyHandle passenger,BodyHandle vehicle,Point3 passengerCenterAtSeat,double activationDistance) const {
  const auto* person=impl_->Resolve(passenger);
  const auto* car=impl_->Resolve(vehicle);
  if (!person || !car || person->definition.motion!=MotionKind::Character || !PassengerCarrier(car->definition.motion) ||
      !Finite(passengerCenterAtSeat) || !Finite(activationDistance) || activationDistance<=0) return false;
  const auto& character=*impl_->characters.at(passenger.unit).character;
  const auto start=character.GetPosition();
  const auto seat=R(passengerCenterAtSeat);
  const auto delta=JPH::Vec3(seat-start);
  if (delta.Length()>activationDistance || !impl_->Fits(*character.GetShape(),{passengerCenterAtSeat,{}})) return false;
  JPH::IgnoreMultipleBodiesFilter ignore;
  ignore.IgnoreBody(person->body); ignore.IgnoreBody(car->body);
  return impl_->ClearUprightSweep(character.GetShape(),start,seat,ignore);
}
bool PhysicsWorld::ClearSegment(BodyHandle owner,BodyHandle other,Point3 from,Point3 to) const {
  const auto* source=impl_->Resolve(owner);
  if (!source || !Finite(from) || !Finite(to) || owner.unit==other.unit) return false;
  JPH::IgnoreMultipleBodiesFilter ignore;
  ignore.IgnoreBody(source->body);
  if (other.unit) {
    const auto* destination=impl_->Resolve(other);
    if (!destination) return false;
    ignore.IgnoreBody(destination->body);
  }
  const JPH::Vec3 delta(R(to)-R(from));
  if (delta.LengthSq()<1e-10f) return false;
  JPH::RayCastSettings settings;
  settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
  JPH::AnyHitCollisionCollector<JPH::CastRayCollector> hits;
  impl_->physics.GetNarrowPhaseQuery().CastRay({R(from),delta},settings,hits,{},{},ignore);
  return !hits.HadHit();
}
std::optional<FlightGround> PhysicsWorld::ReadRotorGround(BodyHandle handle) const {
  const auto* car=impl_->Resolve(handle);
  if (!car || !car->definition.flight.liftingRotor) return {};
  return RotorGround(impl_->physics,car->body).state;
}
bool PhysicsWorld::ReadVehicleGrounded(BodyHandle handle,bool& grounded) const {
  const auto* car=impl_->Resolve(handle);
  if (!car) return false;
  const auto kind=car->definition.motion;
  if (IsChassis(kind)) {
    std::vector<WheelState> wheels;
    if (!ReadWheels(handle,wheels)) return false;
    grounded=std::any_of(wheels.begin(),wheels.end(),[](const WheelState& w){ return w.contact && w.surface; });
    return true;
  }
  if (kind==MotionKind::Drum) {
    grounded=car->drumSupports[0].lowestId || car->drumSupports[1].lowestId;
    return true;
  }
  if (!IsFlight(kind) && kind!=MotionKind::Boat) return false;
  if (car->definition.flight.liftingRotor) {
    grounded=RotorGround(impl_->physics,car->body).state==FlightGround::Supported;
    return true;
  }
  grounded=FloorGap(impl_->physics,car->body,.02f).has_value();
  return true;
}
bool PhysicsWorld::ApplyImpulse(BodyHandle handle,Point3 impulse) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || !Finite(impulse) || record->definition.motion==MotionKind::Fixed) return false;
  if (record->definition.motion==MotionKind::Character) {
    auto& character=*impl_->characters.at(handle.unit).character;
    character.SetLinearVelocity(character.GetLinearVelocity()+V(impulse)/float(record->definition.mass));
  } else impl_->physics.GetBodyInterface().AddImpulse(record->body,V(impulse));
  return true;
}
bool PhysicsWorld::TurnFixedMount(BodyHandle handle,double radiansPerSecond) {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Fixed || impl_->failed || !Finite(radiansPerSecond) ||
      std::abs(radiansPerSecond)>JPH::JPH_PI*2) return false;
  impl_->physics.GetBodyInterface().SetAngularVelocity(record->body,{0,float(radiansPerSecond),0});
  return true;
}
bool PhysicsWorld::SetCharacterHeading(BodyHandle handle,double yaw) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || record->definition.motion!=MotionKind::Character || !Finite(yaw)) return false;
  auto& character=*impl_->characters.at(handle.unit).character;
  character.SetRotation(Q(Quaternion{0,std::sin(.5*yaw),0,std::cos(.5*yaw)}));
  return true;
}
double PhysicsWorld::WalkingCommandSpeed(BodyHandle handle) const {
  const auto* unit=impl_->Resolve(handle);
  if (!unit || unit->definition.motion!=MotionKind::Character || unit->swimming) return 0;
  const auto v=impl_->characters.at(handle.unit).desired;
  return std::hypot(v.x,v.z);
}
bool PhysicsWorld::MoveCharacter(BodyHandle handle,Point3 desiredVelocity) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || record->definition.motion!=MotionKind::Character || !Finite(desiredVelocity) ||
      (desiredVelocity.y!=0 && !record->definition.swim.enabled)) return false;
  auto desired=V(desiredVelocity);
  desired.SetY(0);
  const auto& water=record->definition.swim;
  const auto& gait=record->definition.character;
  const auto speed=float((std::max)(gait.speed,water.enabled ? water.speed : 0)*gait.maximumSpeedFactor);
  if (desired.LengthSq()>speed*speed) desired=desired.Normalized()*speed;
  if (water.enabled) {
    const double vertical=water.verticalSpeed*gait.maximumSpeedFactor;
    desired.SetY(float(std::clamp(desiredVelocity.y,-vertical,vertical)));
  }
  impl_->characters.at(handle.unit).desired=P(JPH::RVec3(desired));
  return true;
}
bool PhysicsWorld::ReadChassisTravel(BodyHandle handle,Point3& localVelocity) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || !IsChassis(record->definition.motion)) return false;
  const auto& drive=*impl_->chassis.at(handle.unit);
  localVelocity={drive.sideSpeed,0,drive.speed};
  return true;
}
bool PhysicsWorld::Drive(BodyHandle handle,double speed,double steering,double sideSpeed,bool boost) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || !Finite(speed) || !Finite(steering) || !Finite(sideSpeed) ||
      (sideSpeed!=0 && (record->definition.motion!=MotionKind::Tracked || !record->definition.chassis.articulatedPads))) return false;
  if (record->definition.motion==MotionKind::Drum) {
    auto& unit=impl_->units.at(handle.unit);
    unit.drumSpeed=std::clamp(speed,-unit.definition.drum.reverseSpeed,unit.definition.drum.speed);
    unit.drumSteer=std::clamp(steering,-1.,1.);
    return true;
  }
  if (record->definition.motion==MotionKind::Boat) {
    auto& control=impl_->units.at(handle.unit).boat;
    control.speed=std::clamp(speed,-record->definition.boat.reverseSpeed,record->definition.boat.speed);
    control.steering=std::clamp(steering,-1.0,1.0);
    return true;
  }
  if (!IsChassis(record->definition.motion)) return false;
  auto& control=*impl_->chassis.at(handle.unit);
  control.speed=std::clamp(speed,-record->definition.chassis.reverseSpeed,record->definition.chassis.speed);
  const double lateralLimit=record->definition.chassis.strafeSpeed.value_or(record->definition.chassis.speed);
  control.sideSpeed=std::clamp(sideSpeed,-lateralLimit,lateralLimit);
  if (control.speed && control.sideSpeed) {
    const auto& chassis=record->definition.chassis;
    const double forwardLimit=control.speed>0 ? chassis.speed : chassis.reverseSpeed;
    const double fraction=std::hypot(control.speed/forwardLimit,control.sideSpeed/lateralLimit);
    if (fraction>1.) { control.speed/=fraction; control.sideSpeed/=fraction; }
  }
  // Apply the retail multiplier to the normalized drive request once. A pivot
  // or a stop carries no powered translation and uses nominal steering/brakes.
  control.SetBoost(boost && (control.speed!=0 || control.sideSpeed!=0));
  if (control.Boosted()) {
    control.speed*=record->definition.chassis.boostFactor;
    control.sideSpeed*=record->definition.chassis.boostFactor;
  }
  control.steering=std::clamp(steering,-1.0,1.0);
  if (record->definition.swim.enabled) {
    auto& swim=impl_->units.at(handle.unit).swim;
    swim.velocity={0,0,std::clamp(speed,-record->definition.swim.speed,record->definition.swim.speed)};
    swim.steering=control.steering;
  }
  return true;
}
double PhysicsWorld::WheelBrakingDeceleration(BodyHandle handle,bool reverse) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Wheeled) return 0;
  if (record->poseResetTick==impl_->tick) return record->definition.chassis.brakeAcceleration;
  return impl_->chassis.at(handle.unit)->WheelBrakingDeceleration(reverse);
}
bool PhysicsWorld::ReadWheels(BodyHandle handle,std::vector<WheelState>& wheels) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || !IsChassis(record->definition.motion)) return false;
  impl_->chassis.at(handle.unit)->ReadWheels(wheels,record->poseResetTick==impl_->tick,impl_->statics);
  return true;
}
bool PhysicsWorld::ReadDrumSupports(BodyHandle handle,std::array<DrumSupport,2>& result,
    std::array<SupportDrum,2>* geometry) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Drum) return false;
  result=record->drumSupports;
  if (geometry) *geometry=*record->definition.vehicleHull->drums;
  return true;
}
bool PhysicsWorld::ReadDrumRotation(BodyHandle handle,std::array<double,2>& result) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Drum) return false;
  result=record->drumRotation;
  return true;
}
bool PhysicsWorld::CanPivotInTraffic(BodyHandle handle) const {
  if (!impl_->Resolve(handle)) return false;
  const auto found=impl_->chassis.find(handle.unit);
  return found!=impl_->chassis.end() && found->second->PivotClear();
}
bool PhysicsWorld::BlocksChassisPivot(BodyHandle obstacle,BodyHandle vehicle) const {
  const auto* other=impl_->Resolve(obstacle);
  if (!other || !impl_->Resolve(vehicle)) return false;
  const auto chassis=impl_->chassis.find(vehicle.unit);
  return chassis!=impl_->chassis.end() && !chassis->second->PivotClear(0,other->body);
}
bool PhysicsWorld::CanStartChassisTravel(BodyHandle handle,Point3 localTravel) const {
  if (!impl_->Resolve(handle) || !Finite(localTravel) || localTravel.y!=0) return false;
  const auto found=impl_->chassis.find(handle.unit);
  return found!=impl_->chassis.end() && found->second->TravelClear(localTravel.z,localTravel.x);
}
bool PhysicsWorld::CanDriveToPivot(BodyHandle handle,double travel) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || !std::isfinite(travel) || !travel || std::abs(travel)>100.) return false;
  const auto found=impl_->chassis.find(handle.unit);
  if (found==impl_->chassis.end() || !found->second->PivotClear(float(travel))) return false;
  const auto rotation=impl_->physics.GetBodyInterface().GetRotation(record->body);
  return found->second->TrafficLaneClear(rotation*JPH::Vec3(0,0,float(travel)));
}
bool PhysicsWorld::ChassisHullClearance(BodyHandle handle,double travel,double slope,double& distance,
    UnitId* blockingUnit,SurfaceId* blockingSurface) const {
  return ChassisHullClearance(handle,Point3{0,0,travel},slope,distance,blockingUnit,blockingSurface);
}
bool PhysicsWorld::ChassisHullClearance(BodyHandle handle,Point3 localTravel,double slope,double& distance,
    UnitId* blockingUnit,SurfaceId* blockingSurface,Point3* localNormal,const Pose* from,double margin) const {
  if (blockingUnit) *blockingUnit=0;
  if (blockingSurface) *blockingSurface=0;
  if (localNormal) *localNormal={};
  const auto* record=impl_->Resolve(handle);
  const double reach=std::hypot(localTravel.x,localTravel.z);
  if (!record || (from && (!Finite(from->position) || !Valid(from->rotation))) ||
      (!IsChassis(record->definition.motion) && record->definition.motion!=MotionKind::Drum) || localTravel.y!=0 ||
      !std::isfinite(reach) || reach>100 || !std::isfinite(slope) || slope<0 || slope>1.4 || !Finite(margin) || margin<0) return false;
  distance=reach;
  if (!reach) return true;
  const auto& system=impl_->physics;
  const auto current=system.GetBodyInterface().GetCenterOfMassTransform(record->body);
  const auto transform=from ? RigidTransform(Q(from->rotation),R(from->position)) : current;
  const auto direction=transform.Multiply3x3(V(localTravel));
  const auto shape=record->definition.motion==MotionKind::Drum ? record->definition.vehicleHull->shape.GetPtr() :
      impl_->chassis.at(handle.unit)->Hull();
  const JPH::RShapeCast cast(shape,JPH::Vec3::sOne(),transform,direction);
  JPH::ShapeCastSettings settings;
  settings.mReturnDeepestPoint=true;
  settings.mExtraConvexRadius=float(margin);
  const auto up=transform.Multiply3x3(JPH::Vec3::sAxisY());
  const double walkable=std::cos(slope);
  double loadedWheelTop=-std::numeric_limits<double>::infinity();
  if (IsChassis(record->definition.motion) && up.GetY()>=walkable)
    for (const auto* wheel:impl_->chassis.at(handle.unit)->Constraint().GetWheels()) {
      if (!wheel->HasContact() || wheel->GetSuspensionLambda()<=0) continue;
      const auto* axle=wheel->GetSettings();
      loadedWheelTop=std::max(loadedWheelTop,double(axle->mPosition.GetY()-axle->mSuspensionMinLength+axle->mRadius));
    }
  struct Blocker final:JPH::CastShapeCollector {
    const std::vector<JPH::BodyID>& surfaces;
    const JPH::PhysicsSystem& system;
    const VehicleHull* drums;
    double wheelTop;
    const std::array<DrumSupport,2>& supports;
    JPH::RVec3 origin;
    JPH::Vec3 up;
    JPH::Vec3 direction;
    JPH::Vec3 tyreAxis=JPH::Vec3::sZero();
    double walkable;
    double rollOverHeight=-std::numeric_limits<double>::infinity();
    const JPH::WheelSettings* tyre=nullptr;
    const JPH::Wheel* loadedTyre=nullptr;
    float fraction=1;
    JPH::BodyID hitBody;
    JPH::Vec3 hitNormal=JPH::Vec3::sZero();
    Blocker(const std::vector<JPH::BodyID>& ids,const JPH::PhysicsSystem& native,const UnitRecord& vehicle,
        JPH::RVec3Arg base,JPH::Vec3Arg localUp,JPH::Vec3Arg delta,double y,double wheelHeight)
        :surfaces(ids),system(native),drums(vehicle.definition.motion==MotionKind::Drum ? vehicle.definition.vehicleHull.get() : nullptr),
        wheelTop(wheelHeight),supports(vehicle.drumSupports),origin(base),up(localUp),direction(delta),walkable(y) {}
    bool ReachesBevelTop(const JPH::ShapeCastResult& hit,double hitHeight) const {
      if (!tyre) return false;
      const double stroke=tyre->mSuspensionMaxLength-tyre->mSuspensionMinLength;
      if (hitHeight>rollOverHeight+stroke) return false;
      const auto* road=system.GetBodyLockInterfaceNoLock().TryGetBody(hit.mBodyID2);
      const auto contact=origin+hit.mContactPointOn2;
      const auto face=road->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,contact);
      if (face.GetY()<=1.e-6f || face.GetY()>=walkable) return false;
      const auto solid=road->GetTransformedShape();
      const auto lateral=JPH::Vec3(tyreAxis.GetX(),0,tyreAxis.GetZ()).NormalizedOr(JPH::Vec3::sAxisX());
      const auto along=JPH::Vec3(-lateral.GetZ(),0,lateral.GetX());
      const auto heading=JPH::Vec3(direction.GetX(),0,direction.GetZ()).NormalizedOr(along);
      const double width=tyre->mWidth,diameter=2*tyre->mRadius;
      const double grade=std::sqrt(1-walkable*walkable)/walkable;
      using Faces=JPH::AllHitCollisionCollector<JPH::CollideShapeCollector>;
      const auto collect=[&](JPH::RVec3Arg center,float radius,Faces& faces) {
        const JPH::SphereShape probe(radius);
        JPH::CollideShapeSettings settings;
        settings.mActiveEdgeMode=JPH::EActiveEdgeMode::CollideWithAll;
        settings.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
        solid.CollideShape(&probe,JPH::Vec3::sOne(),JPH::RMat44::sTranslation(center),settings,center,faces);
      };
      // A crest must join the actual bevel to the top, including at a corner
      // shared by several triangles. An approach apron lies below the bevel.
      const auto reachableCrest=[&](JPH::Vec3Arg offset,JPH::Vec3Arg topNormal) {
        const double x=std::abs(offset.Dot(lateral)),z=std::abs(offset.Dot(along));
        if (offset.GetY()<-kSkin || offset.Dot(heading)<-kSkin || x>width+kSkin || z>diameter+kSkin) return false;
        const double fraction=std::max(x/width,z/diameter);
        const double span=fraction>1.e-6 ? std::hypot(x,z)/fraction : std::max(width,diameter);
        const auto joint=contact+offset;
        if (joint.GetY()>rollOverHeight+hit.mFraction*direction.GetY()+std::min(stroke,span*grade)+kSkin) return false;
        Faces touching;
        collect(joint,float(2*kSkin),touching);
        for (const auto& other:touching.mHits) {
          const auto normal=road->GetWorldSpaceSurfaceNormal(other.mSubShapeID2,joint+other.mContactPointOn2);
          if (normal.Dot(face)<.9999f) continue;
          JPH::Shape::SupportingFace slope;
          solid.GetSupportingFace(other.mSubShapeID2,-normal,joint,slope);
          const auto depth=[&](auto v){return v.Dot(topNormal);};
          if (std::all_of(slope.begin(),slope.end(),[&](auto v){return depth(v)<=2*kSkin;}) &&
              std::any_of(slope.begin(),slope.end(),[&](auto v){return depth(v)<-kSkin;})) return true;
        }
        return false;
      };
      Faces nearby;
      collect(contact,float(std::hypot(width,diameter,stroke)+kSkin),nearby);
      for (const auto& surface:nearby.mHits) {
        const auto normal=road->GetWorldSpaceSurfaceNormal(surface.mSubShapeID2,contact+surface.mContactPointOn2);
        if (normal.GetY()<walkable) continue;
        JPH::Shape::SupportingFace top;
        solid.GetSupportingFace(surface.mSubShapeID2,-normal,contact,top);
        // The upper face must extend behind the rising plane. Test vertices
        // and the closest point on an edge running along their intersection.
        if (std::any_of(top.begin(),top.end(),[&](auto v){return v.Dot(face)>2*kSkin;})) continue;
        for (unsigned i=0;i<top.size();++i) {
          const auto a=top[i],b=top[(i+1)%top.size()];
          if (std::abs(a.Dot(face))>2*kSkin) continue;
          if (reachableCrest(a,normal)) return true;
          const auto edge=b-a;
          if (std::abs(b.Dot(face))<=2*kSkin && edge.LengthSq()>1.e-10f) {
            const float nearest=std::clamp(-a.Dot(edge)/edge.LengthSq(),0.f,1.f);
            if (reachableCrest(a+nearest*edge,normal)) return true;
          }
        }
      }
      return false;
    }
    void AddHit(const JPH::ShapeCastResult& hit) override {
      if (hit.mFraction>=fraction) return;
      const auto n=-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
      if (n.Dot(direction)>=-1e-6f) return;
      if (const auto surface=RegisteredSurface(surfaces,hit.mBodyID2)) {
        if (n.GetY()>=walkable) return;
        const double hitHeight=origin.GetY()+hit.mContactPointOn2.GetY()-hit.mFraction*direction.GetY();
        if (hitHeight<=rollOverHeight || ReachesBevelTop(hit,hitHeight)) return;
        // A loaded tyre can roll off its bank onto a level seam at tread
        // height. Keep the hull, vertical faces and edges above the tread.
        if (loadedTyre && hit.mBodyID2==loadedTyre->GetContactBodyID() &&
            hitHeight<=loadedTyre->GetContactPosition().GetY()+kSkin) {
          const auto* ground=system.GetBodyLockInterfaceNoLock().TryGetBody(hit.mBodyID2);
          if (ground->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,origin+hit.mContactPointOn2).GetY()>0) return;
        }
        // Adjoining drivable faces can produce a sideways separation axis on
        // their shared edge, including the transition from a ramp to a deck.
        // Keep vertical faces and contacts above the loaded suspension.
        if (up.Dot(hit.mContactPointOn2-hit.mFraction*direction)<wheelTop) {
          const auto* ground=system.GetBodyLockInterfaceNoLock().TryGetBody(hit.mBodyID2);
          if (ground->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,origin+hit.mContactPointOn2).GetY()>=walkable) return;
        }
        // An edge can give a sideways separating axis on a drivable face.
        // For the belly use the road normal only below both axles and only
        // on a surface that a drum currently bears on. A vertical side of
        // the same mesh still stops the sweep.
        if (drums) {
          const auto index=DriveDrumIndex(*drums->shape,hit.mSubShapeID1);
          const auto& axles=*drums->drums;
          const bool onRoad=std::any_of(supports.begin(),supports.end(),[surface](const DrumSupport& s) {
            return s.lowestId==surface || s.highestId==surface;
          });
          const double axleY=index ? axles[*index].y : std::min(axles[0].y,axles[1].y);
          if ((index || onRoad) && up.Dot(hit.mContactPointOn2-hit.mFraction*direction)<axleY) {
            const auto* other=system.GetBodyLockInterfaceNoLock().TryGetBody(hit.mBodyID2);
            if (other->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,origin+hit.mContactPointOn2).GetY()>=walkable) return;
          }
        }
      }
      fraction=hit.mFraction;
      hitBody=hit.mBodyID2;
      hitNormal=n;
      if (fraction==0) ForceEarlyOut(); else UpdateEarlyOutFraction(fraction);
    }
  } hits(impl_->statics,system,*record,
      transform.GetTranslation(),up,direction,walkable,loadedWheelTop);
  if (record->definition.motion!=MotionKind::Wheeled) {
    system.GetNarrowPhaseQuery().CastShape(cast,settings,transform.GetTranslation(),hits,{}, {},
        JPH::IgnoreSingleBodyFilter(record->body));
  } else {
    // The motor will brake for the tyre guards even when the wheels at
    // their current steering angle would miss a neighbour. Use its shape
    // and minimum gap for traffic. Only the real tyres roll over kerbs.
    system.GetNarrowPhaseQuery().CastShape(cast,settings,transform.GetTranslation(),hits,{},StaticOnly{});
    const auto compound=system.GetBodyInterface().GetShape(record->body);
    const JPH::RShapeCast envelope(compound.GetPtr(),JPH::Vec3::sOne(),transform,direction);
    auto traffic=settings;
    traffic.mExtraConvexRadius=std::max(ChassisMotion::TrafficMargin,settings.mExtraConvexRadius);
    system.GetNarrowPhaseQuery().CastShape(envelope,traffic,transform.GetTranslation(),hits,{},UnitsOnly{},
        JPH::IgnoreSingleBodyFilter(record->body));
    const auto& suspension=impl_->chassis.at(handle.unit)->Constraint();
    for (unsigned i=0;i<suspension.GetWheels().size() && hits.fraction>0;++i) {
      const auto* wheel=suspension.GetWheel(i);
      const auto* geometry=wheel->GetSettings();
      const JPH::CylinderShape tyre(.5f*geometry->mWidth,geometry->mRadius,0);
      auto pose=suspension.GetWheelWorldTransform(i,JPH::Vec3::sAxisY(),JPH::Vec3::sAxisX());
      if (from) pose=transform*(current.InversedRotationTranslation()*pose);
      const JPH::RShapeCast travel(&tyre,JPH::Vec3::sOne(),pose,direction);
      // A tyre can roll over a small edge while the line from its centre
      // to the corner still makes a drivable contact angle.
      hits.rollOverHeight=pose.GetTranslation().GetY()-geometry->mRadius*walkable;
      hits.tyre=geometry;
      hits.tyreAxis=pose.GetAxisY();
      hits.loadedTyre=!from && wheel->HasContact() && wheel->GetSuspensionLambda()>0 ? wheel : nullptr;
      system.GetNarrowPhaseQuery().CastShape(travel,settings,transform.GetTranslation(),hits,{},StaticOnly{});
    }
  }
  distance*=hits.fraction;
  if (localNormal) {
    const auto n=transform.Multiply3x3Transposed(hits.hitNormal);
    *localNormal={n.GetX(),n.GetY(),n.GetZ()};
  }
  if (!hits.hitBody.IsInvalid() && (blockingUnit || blockingSurface)) {
    const auto surface=RegisteredSurface(impl_->statics,hits.hitBody);
    if (blockingSurface) *blockingSurface=surface;
    if (blockingUnit && !surface)
      *blockingUnit=system.GetBodyInterface().GetUserData(hits.hitBody);
  }
  return true;
}
bool PhysicsWorld::Fly(BodyHandle handle,const FlightIntent& intent) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || !IsFlight(record->definition.motion) || !Finite(intent.velocity) || !Valid(intent.attitude) ||
      (intent.wing && (record->definition.motion!=MotionKind::Plane || !std::isfinite(intent.wing->loadFactor) ||
          !std::isfinite(intent.wing->rudder)))) return false;
  auto& accepted=impl_->units.at(handle.unit).flight;
  const auto& p=record->definition.flight;
  accepted=intent;
  if (accepted.wing) {
    accepted.wing->loadFactor=std::clamp(accepted.wing->loadFactor,-1.,3.);
    accepted.wing->rudder=std::clamp(accepted.wing->rudder,-1.,1.);
  }
  accepted.velocity.x=std::clamp(intent.velocity.x,-p.strafeSpeed,p.strafeSpeed);
  accepted.velocity.y=std::clamp(intent.velocity.y,-p.climbSpeed,p.climbSpeed);
  accepted.velocity.z=std::clamp(intent.velocity.z,record->definition.motion==MotionKind::Plane ? 0.0 : -p.reverseSpeed,p.speed);
  return true;
}
bool PhysicsWorld::SteerHover(BodyHandle handle,Point3 velocity,double heading) {
  if (!Finite(heading)) return false;
  return SteerHover(handle,velocity,Quaternion{0,std::sin(.5*heading),0,std::cos(.5*heading)});
}
bool PhysicsWorld::SteerHover(BodyHandle handle,Point3 velocity,Quaternion attitude) {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Hover || !Finite(velocity) || !Valid(attitude)) return false;
  const auto q=impl_->physics.GetBodyInterface().GetRotation(record->body);
  const auto basis=record->definition.flight.liftingRotor ? RotorHeading(q) : q;
  const auto local=basis.Conjugated()*V(velocity);
  return Fly(handle,{{local.GetX(),local.GetY(),local.GetZ()},attitude,true});
}
bool PhysicsWorld::ClearHoverMotion(BodyHandle handle,const Pose& from,const Pose& to,double clearance) const {
  const auto* record=impl_->Resolve(handle);
  return record && record->definition.motion==MotionKind::Hover && ClearHullMotion(handle,from,to,clearance);
}
bool PhysicsWorld::ClearHullMotion(BodyHandle handle,const Pose& from,const Pose& to,double clearance) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || record->body.IsInvalid() || !Finite(from.position) || !Valid(from.rotation) ||
      !Finite(to.position) || !Valid(to.rotation) || !Finite(clearance) || clearance<0) return false;
  const auto hull=IsChassis(record->definition.motion) ? impl_->chassis.at(handle.unit)->Hull() :
      impl_->physics.GetBodyInterface().GetShape(record->body).GetPtr();
  const auto box=hull->GetLocalBounds();
  const double radius=JPH::Vec3::sMax(box.mMin.Abs(),box.mMax.Abs()).Length();
  const JPH::IgnoreSingleBodyFilter self(record->body);
  const auto clear=[&](Point3 center,Quaternion q,float margin) {
    const Pose pose{center,q};
    return impl_->Fits(*hull,pose,margin) && !impl_->Occupied(*hull,pose,handle.unit,{},margin);
  };
  const auto sweep=[&](Point3 a,Point3 b,Quaternion q,float margin) {
    if (!clear(a,q,margin)) return false;
    if (a.x==b.x && a.y==b.y && a.z==b.z) return true;
    if (!clear(b,q,margin)) return false;
    const JPH::RShapeCast cast(hull,JPH::Vec3::sOne(),RigidTransform(Q(q),R(a)),JPH::Vec3(R(b)-R(a)));
    JPH::ShapeCastSettings settings;
    settings.mBackFaceModeTriangles=JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mExtraConvexRadius=margin;
    JPH::AnyHitCollisionCollector<JPH::CastShapeCollector> hit;
    impl_->physics.GetNarrowPhaseQuery().CastShape(cast,settings,R(a),hit,{}, {},self);
    return !hit.HadHit();
  };
  unsigned visited=0;
  const auto segment=[&](const auto& split,Point3 a,JPH::Quat qa,Point3 b,JPH::Quat qb,unsigned depth)->bool {
    if (++visited>128) return false;
    if (qa.Dot(qb)<0) qb=-qb;
    // The quaternion chord is 2*sin(angle/4). Inflate the hull at the
    // midpoint attitude by the maximum distance to either end of that arc.
    const float chord=(qa-qb).GetXYZW().Length();
    if (chord==0) return sweep(a,b,Q(qa),float(clearance));
    const auto mid=Q((qa+qb).Normalized());
    const float margin=float(radius*chord)+.0001f;
    if (sweep(a,b,mid,margin+float(clearance))) return true;
    const Point3 center{.5*(a.x+b.x),.5*(a.y+b.y),.5*(a.z+b.z)};
    if (!depth || margin<.001f || !clear(center,mid,float(clearance))) return false;
    return split(split,a,qa,center,Q(mid),depth-1) && split(split,center,Q(mid),b,qb,depth-1);
  };
  return segment(segment,from.position,Q(from.rotation).Normalized(),to.position,Q(to.rotation).Normalized(),12);
}
// All upright headings must fit while the pilot turns during transit.
static JPH::CylinderShape HoverTurnEnvelope(const JPH::AABox& bounds) {
  const auto extent=JPH::Vec3::sMax(bounds.mMin.Abs(),bounds.mMax.Abs());
  return JPH::CylinderShape(bounds.GetExtent().GetY()+.02f,std::hypot(extent.GetX(),extent.GetZ())+.02f,0);
}

Point3 PhysicsWorld::FitHoverMarkerAboveTerrain(const BodyDefinition& body,Point3 center,double margin) const {
  if (body.motion!=MotionKind::Hover || !Valid(body) || !Finite(center) || !Finite(margin) || margin<0)
    throw std::invalid_argument("invalid hover patrol marker");
  const auto& terrain=impl_->definition->terrain;
  if (!terrain.width) return center;
  const auto bounds=Shape(body)->GetLocalBounds();
  const auto envelope=HoverTurnEnvelope(bounds);
  const double top=255*terrain.cellSize*terrain.heightRatio+envelope.GetHalfHeight()+kSkin;
  const double end=center.y+bounds.GetCenter().GetY()-margin-kSkin;
  if (end>=top) return center;
  const auto start=R({center.x,top,center.z});
  const JPH::RShapeCast down(&envelope,JPH::Vec3::sOne(),RigidTransform(JPH::Quat::sIdentity(),start),
      JPH::Vec3(0,float(end-top),0));
  const OnlySurface terrainOnly({},impl_->statics,impl_->firstTerrainSurface);
  JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
  impl_->physics.GetNarrowPhaseQuery().CastShape(down,{},start,hit,{},StaticOnly{},terrainOnly);
  if (hit.HadHit()) center.y+=(top-end)*(1.-hit.mHit.mFraction);
  return center;
}

bool PhysicsWorld::ClearHoverLeg(BodyHandle handle,Point3 from,Point3 to,std::optional<double> heading) const {
  if (heading) {
    if (!Finite(*heading)) return false;
    const double halfAngle=.5*heading.value();
    const Quaternion yaw{0,std::sin(halfAngle),0,std::cos(halfAngle)};
    return ClearHoverMotion(handle,{from,yaw},{to,yaw});
  }
  const auto* record=impl_->Resolve(handle);
  if (!record || record->definition.motion!=MotionKind::Hover || !Finite(from) || !Finite(to)) return false;
  const auto hull=impl_->physics.GetBodyInterface().GetShape(record->body);
  const JPH::IgnoreSingleBodyFilter ignore(record->body);
  // The pilot turns during transit. Enclose all upright headings, including
  // wings and an offset nose, for the entire continuous translation.
  const auto bounds=hull->GetLocalBounds();
  const auto envelope=HoverTurnEnvelope(bounds);
  from.y+=bounds.GetCenter().GetY(); to.y+=bounds.GetCenter().GetY();
  if (!impl_->Fits(envelope,{from,{}}) || !impl_->Fits(envelope,{to,{}}) ||
      impl_->Occupied(envelope,{from,{}},handle.unit) || impl_->Occupied(envelope,{to,{}},handle.unit)) return false;
  return impl_->ClearUprightSweep(&envelope,R(from),R(to),ignore);
}
bool PhysicsWorld::ClearHoverTurn(BodyHandle handle,Point3 center,double fromHeading,double toHeading) const {
  if (!Finite(fromHeading) || !Finite(toHeading)) return false;
  const Quaternion from{0,std::sin(.5*fromHeading),0,std::cos(.5*fromHeading)};
  const Quaternion to{0,std::sin(.5*toHeading),0,std::cos(.5*toHeading)};
  return ClearHoverMotion(handle,{center,from},{center,to});
}
bool PhysicsWorld::ClearWaterLeg(BodyHandle handle,Point3 from,Point3 to,double heading,double immersion,
    std::optional<double> arrivalImmersion,WaterObstacles obstacles) const {
  const auto* unit=impl_->Resolve(handle);
  const double atEnd=arrivalImmersion.value_or(immersion);
  if (!unit || unit->definition.motion!=MotionKind::Boat || !Finite(from) || !Finite(to) ||
      !Finite(heading) || !Finite(immersion) || immersion<0 || !Finite(atEnd) || atEnd<0) return false;
  const auto hull=impl_->physics.GetBodyInterface().GetShape(unit->body);
  SpawnRequest request;
  request.body=unit->definition;
  const Quaternion yaw{0,std::sin(.5*heading),0,std::cos(.5*heading)};
  const JPH::IgnoreSingleBodyFilter self(unit->body);
  const JPH::ObjectLayerFilter all;
  const StaticOnly level;
  const JPH::ObjectLayerFilter& layers=obstacles==WaterObstacles::LevelOnly ? level : all;
  Pose start{from,yaw},end{to,yaw};
  const auto clear=[&](Pose& pose,double depth) {
    return impl_->Water(request,*hull,pose,layers,depth)==SpawnStatus::Created && impl_->Fits(*hull,pose);
  };
  if (!clear(start,immersion)) return false;
  if (from.x==to.x && from.z==to.z && immersion==atEnd) return true;
  if (!clear(end,atEnd)) return false;
  const auto direction=JPH::Vec3(R(end.position)-R(start.position));
  if (direction.IsNearZero()) return true;
  const auto& query=impl_->physics.GetNarrowPhaseQuery();
  JPH::ShapeCastSettings settings;
  settings.mBackFaceModeTriangles=JPH::EBackFaceMode::CollideWithBackFaces;
  const auto sweep=[&](JPH::RVec3 origin) {
    const JPH::RShapeCast cast(hull,JPH::Vec3::sOne(),RigidTransform(Q(yaw),origin),direction);
    JPH::AnyHitCollisionCollector<JPH::CastShapeCollector> hit;
    query.CastShape(cast,settings,origin,hit,{},layers,self);
    return !hit.HadHit();
  };
  const auto origin=R(start.position);
  const double keelClearance=request.body.boat.minimumDepth-request.body.boat.draft;
  return sweep(origin) && (keelClearance==0 || sweep(origin-JPH::Vec3(0,float(keelClearance),0)));
}
std::vector<BoatEncounter> PhysicsWorld::BoatEncounters(BodyHandle ship,Point3 courseVelocity,double horizon,double sideMargin) const {
  std::vector<BoatEncounter> encounters;
  const auto* own=impl_->Resolve(ship);
  if (!own || own->definition.motion!=MotionKind::Boat || !Finite(courseVelocity) ||
      !Finite(horizon) || horizon<=0 || !Finite(sideMargin) || sideMargin<0) return encounters;
  const auto& bodies=impl_->physics.GetBodyLockInterfaceNoLock();
  const auto* observer=bodies.TryGetBody(own->body);
  if (!observer) return encounters;
  const auto& box=observer->GetWorldSpaceBounds();
  const JPH::Vec3 padding(float(sideMargin),0,float(sideMargin));
  for (const auto& [id,record]:impl_->units) {
    if (id==ship.unit || record.definition.motion!=MotionKind::Boat) continue;
    const auto* other=bodies.TryGetBody(record.body);
    if (!other) continue;
    const auto v=other->GetLinearVelocity();
    const auto& bounds=other->GetWorldSpaceBounds();
    const JPH::Vec3 relative(float(courseVelocity.x)-v.GetX(),0,float(courseVelocity.z)-v.GetZ());
    const auto entry=JPH::RayAABox(JPH::Vec3::sZero(),JPH::RayInvDirection(relative),
        bounds.mMin-box.mMax-padding,bounds.mMax-box.mMin+padding);
    if (entry<=horizon) encounters.push_back({{v.GetX(),v.GetY(),v.GetZ()},std::max(0.f,entry),id});
  }
  return encounters;
}
bool PhysicsWorld::ClearRecordedRoad(BodyHandle vehicle,double speed,double braking) const {
  const auto* own=impl_->Resolve(vehicle);
  if (!own || own->definition.motion!=MotionKind::Wheeled || own->swimming || !Finite(speed) ||
      !Finite(braking) || speed<=0 || braking<=0) return false;
  const auto& bodies=impl_->physics.GetBodyLockInterfaceNoLock();
  const auto* body=bodies.TryGetBody(own->body);
  if (!body) return false;
  // Switch back before the braking horizon, including closing speed,
  // yaw and a full input interval. The ordinary driver still tests the
  // actual tyres and the hull against the road and all other actors.
  const double seconds=TickSeconds+speed/braking;
  const double travel=1+speed*(TickSeconds+.5*speed/braking)+Impl::RotationSpeedBound(*body)*seconds;
  auto area=body->GetWorldSpaceBounds();
  area.ExpandBy(JPH::Vec3::sReplicate(float(travel)));
  for (const auto& [id,record]:impl_->units) {
    if (id==vehicle.unit) continue;
    const auto* other=bodies.TryGetBody(record.body);
    if (!other) return false;
    auto incoming=other->GetWorldSpaceBounds();
    double rate=Impl::TravelBound(*other)/kSubstep;
    if (record.definition.motion==MotionKind::Character) {
      const auto& request=impl_->characters.at(id).desired;
      rate=std::max(rate,std::hypot(request.x,request.y,request.z));
    }
    incoming.ExpandBy(JPH::Vec3::sReplicate(float(rate*seconds)));
    if (area.Overlaps(incoming)) return false;
  }
  for (const auto& entry:impl_->surfaceTargets) {
    const auto* surface=bodies.TryGetBody(impl_->SurfaceBody(entry.first));
    if (!surface) return false;
    auto swept=surface->GetWorldSpaceBounds();
    // A resting mechanism can start on the next tick. Resizing doors have
    // no pending rigid target, and a folded door has an empty Jolt shape.
    // Keep its remaining dimensions and bound every corner until we stop.
    if (const auto box=impl_->boxSurfaces.find(entry.first);box!=impl_->boxSurfaces.end()) {
      const auto h=V(box->second.halfExtents);
      swept=JPH::AABox(-h,h).Transformed(surface->GetWorldTransform());
    }
    swept.ExpandBy(JPH::Vec3::sReplicate(float(impl_->surfaceSpeedLimits.at(entry.first)*seconds+kSkin)));
    if (area.Overlaps(swept)) return false;
  }
  return true;
}
bool PhysicsWorld::ClearBoatPassingArea(BodyHandle ship,UnitId oncoming,double reach,double seconds) const {
  const auto* own=impl_->Resolve(ship);
  if (!own || own->definition.motion!=MotionKind::Boat || !Finite(reach) || reach<0 ||
      !Finite(seconds) || seconds<=0) return false;
  const auto& bodies=impl_->physics.GetBodyLockInterfaceNoLock();
  const auto* observer=bodies.TryGetBody(own->body);
  if (!observer) return false;
  for (const auto& [id,record]:impl_->units) {
    if (id==ship.unit || id==oncoming || record.definition.motion!=MotionKind::Boat) continue;
    const auto* other=bodies.TryGetBody(record.body);
    if (!other) continue;
    const auto velocity=other->GetLinearVelocity();
    const auto& profile=record.definition.boat;
    const double speed=std::max({profile.speed,profile.reverseSpeed,double(std::hypot(velocity.GetX(),velocity.GetZ()))});
    const float margin=float(reach+speed*seconds);
    auto area=observer->GetWorldSpaceBounds();
    area.ExpandBy(JPH::Vec3(margin,0,margin));
    if (area.Overlaps(other->GetWorldSpaceBounds())) return false;
  }
  return true;
}
bool PhysicsWorld::ReadBoatTrim(BodyHandle handle,BoatTrim& trim) const {
  const auto* unit=impl_->Resolve(handle);
  if (!unit || unit->definition.motion!=MotionKind::Boat || !impl_->definition->scene.waterHeight) return false;
  const auto& bodies=impl_->physics.GetBodyInterface();
  const auto bounds=bodies.GetShape(unit->body)->GetLocalBounds();
  const auto& p=unit->definition.boat;
  const double normalY=*impl_->definition->scene.waterHeight-bounds.mMin.GetY()-p.draft;
  trim={normalY-bodies.GetPosition(unit->body).GetY(),unit->boat.immersion,
      p.submersible ? bounds.GetSize().GetY()-p.draft : 0.,bounds.GetSize().GetX(),p.reverseSpeed,p.acceleration,p.turnRate};
  return true;
}
bool PhysicsWorld::SetBoatImmersion(BodyHandle handle,double depth) {
  BoatTrim trim;
  if (impl_->failed || !Finite(depth) || depth<0 || !ReadBoatTrim(handle,trim) || depth>trim.maximum) return false;
  impl_->units.at(handle.unit).boat.immersion=depth;
  return true;
}
bool PhysicsWorld::ReadContacts(BodyHandle handle,BodyContacts& contacts,bool includeSurfaces) const {
  contacts={};
  const auto* record=impl_->Resolve(handle);
  if (!record || record->body.IsInvalid()) return false;
  if (record->poseResetTick==impl_->tick) return true;
  if (includeSurfaces) for (std::size_t i=0;i<impl_->statics.size();++i)
    if (impl_->physics.WereBodiesInContact(record->body,impl_->statics[i])) contacts.surfaces.push_back(SurfaceId(i+1));
  for (const auto& [id,other]:impl_->units)
    if (id!=handle.unit && other.poseResetTick!=impl_->tick && !other.body.IsInvalid() &&
        impl_->physics.WereBodiesInContact(record->body,other.body)) contacts.units.push_back(id);
  return true;
}
bool PhysicsWorld::InspectHullOverlaps(BodyHandle handle,const Pose& pose,std::vector<HullOverlap>& contacts) const {
  contacts.clear();
  const auto* record=impl_->Resolve(handle);
  if (!record || record->body.IsInvalid() || !Finite(pose.position) || !Valid(pose.rotation)) return false;
  const auto shape=impl_->physics.GetBodyInterface().GetShape(record->body);
  if (IsChassis(record->definition.motion)) {
    // Wheel guards reserve suspension and steering travel against other units.
    // The chassis hull is the rigid shape that collides with the level.
    impl_->Occupied(*impl_->chassis.at(handle.unit)->Hull(),pose,handle.unit,StaticOnly{},0,&contacts);
    impl_->Occupied(*shape,pose,handle.unit,UnitsOnly{},0,&contacts);
  } else {
    impl_->Occupied(*shape,pose,handle.unit,{},0,&contacts);
  }
  return true;
}
UnitId PhysicsWorld::ChassisTrafficAt(BodyHandle handle,const Pose& pose) const {
  const auto* record=impl_->Resolve(handle);
  if (!record || !IsChassis(record->definition.motion) || record->body.IsInvalid() ||
      !Finite(pose.position) || !Valid(pose.rotation)) return 0;
  const auto shape=impl_->physics.GetBodyInterface().GetShape(record->body);
  UnitId unit=0;
  impl_->Occupied(*shape,pose,handle.unit,UnitsOnly{},0,nullptr,&unit);
  return unit;
}
bool PhysicsWorld::Swim(BodyHandle handle,Point3 localVelocity,double steering) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || !IsChassis(record->definition.motion) || !record->definition.swim.enabled ||
      !Finite(localVelocity) || !Finite(steering)) return false;
  Drive(handle,localVelocity.z,steering);
  auto& control=impl_->units.at(handle.unit).swim;
  const auto& p=record->definition.swim;
  control.velocity={std::clamp(localVelocity.x,-p.strafeSpeed,p.strafeSpeed),
      std::clamp(localVelocity.y,-p.verticalSpeed,p.verticalSpeed),std::clamp(localVelocity.z,-p.speed,p.speed)};
  return true;
}
bool PhysicsWorld::ReadSwimming(BodyHandle handle,bool& swimming) const {
  const auto* record=impl_->Resolve(handle);
  if (!record) return false;
  swimming=record->swimming;
  return true;
}
SurfaceId PhysicsWorld::SurfaceForPlacement(std::size_t placement) const {
  return placement<impl_->placementSurfaces.size() ? impl_->placementSurfaces[placement] : 0;
}
bool PhysicsWorld::IsTerrainSurface(SurfaceId id) const {
  return id>=impl_->firstTerrainSurface && id<=impl_->statics.size();
}
bool PhysicsWorld::SelectGroundLayer(SpawnRequest& request,bool terrainOnly) const {
  const auto& p=request.pose.position;
  double floor=0;
  if (terrainOnly) {
    if (!SampleTerrainHeight(impl_->definition->terrain,p.x,p.z,floor)) return false;
  } else if (request.body.motion==MotionKind::Character) {
    if (!SampleWalkingFloor(p.x,p.z,impl_->definition->bounds.minimum.y,request.supportMaximumY,
        request.body.character.slopeRadians,floor)) return false;
  } else if (!SampleDriveSurface(p.x,p.z,impl_->definition->bounds.minimum.y,request.supportMaximumY,floor)) return false;
  const auto& body=request.body;
  double reach=body.dimensions.x,slope=body.character.slopeRadians;
  if (const auto bounds=GroundVehicleBounds(body)) {
    reach=std::hypot(std::max(-bounds->minimum.x,bounds->maximum.x),std::max(-bounds->minimum.z,bounds->maximum.z));
    slope=body.motion==MotionKind::Drum ? body.drum.slopeRadians : body.chassis.slopeRadians;
  } else if ((IsFlight(body.motion) || body.motion==MotionKind::Rigid || body.motion==MotionKind::Fixed) && body.vehicleHull) {
    const auto box=body.vehicleHull->shape->GetLocalBounds();
    const auto extent=JPH::Vec3::sMax(box.mMin.Abs(),box.mMax.Abs());
    reach=std::hypot(extent.GetX(),extent.GetZ());
    slope=request.maximumSlopeRadians;
  } else if (body.motion!=MotionKind::Character) return false;
  const double band=reach*std::tan(slope)+.1;
  // A road can continue across separate meshes or meet the terrain flush.
  // Object-following actors may bear on both at the same physical level.
  request.terrainOnly=terrainOnly;
  request.requiredSurface=0;
  request.centerSupportY=floor;
  request.supportMinimumY=floor-band; request.supportMaximumY=floor+band;
  request.maximumSlopeRadians=slope;
  return true;
}
const Bounds& PhysicsWorld::WorldBounds() const { return impl_->definition->bounds; }
bool PhysicsWorld::SampleWalkingFloor(double x,double z,double low,double high,double slope,double& height,SurfaceId* surface) const {
  if (!Finite(x) || !Finite(z) || !Finite(low) || !Finite(high) || high<=low || !(slope>=0 && slope<=1.4)) return false;
  // A marker inside a canopy can see its underside before the road below.
  // Select the highest upward face that can actually support the character.
  const JPH::RRayCast ray({x,high,z},JPH::Vec3(0,float(low-high),0));
  const auto& system=impl_->physics;
  struct Floor final:JPH::CastRayCollector {
    const JPH::PhysicsSystem& system;
    const JPH::RRayCast& ray;
    double minUp;
    JPH::RayCastResult hit;
    Floor(const JPH::PhysicsSystem& system,const JPH::RRayCast& ray,double up):system(system),ray(ray),minUp(up) {}
    void AddHit(const JPH::RayCastResult& result) override {
      if (result.mFraction>=hit.mFraction) return;
      JPH::BodyLockRead lock(system.GetBodyLockInterface(),result.mBodyID);
      if (!lock.Succeeded() || lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2,ray.GetPointOnRay(result.mFraction)).GetY()<minUp) return;
      hit=result;
      UpdateEarlyOutFraction(result.mFraction);
    }
  } floor(system,ray,std::cos(slope));
  JPH::RayCastSettings settings;
  settings.mTreatConvexAsSolid=false;
  system.GetNarrowPhaseQuery().CastRay(ray,settings,floor,{},StaticOnly{});
  if (floor.hit.mBodyID.IsInvalid()) return false;
  height=ray.GetPointOnRay(floor.hit.mFraction).GetY();
  if (surface) *surface=impl_->Surface(floor.hit.mBodyID);
  return true;
}
bool PhysicsWorld::SampleDriveSurface(double x,double z,double low,double high,double& height,SurfaceId* surface,
    SurfaceId requiredSurface,bool terrainOnly,double minimumUp,double* surfaceUp,Point3* surfaceNormal) const {
  if (!Finite(x) || !Finite(z) || !Finite(low) || !Finite(high) || high<=low ||
      !(minimumUp>=0 && minimumUp<=1)) return false;
  const auto id=impl_->SurfaceBody(requiredSurface);
  if (requiredSurface && id.IsInvalid()) return false;
  const OnlySurface filter(id,impl_->statics,terrainOnly ? impl_->firstTerrainSurface : 0);
  const JPH::RRayCast ray({x,high,z},JPH::Vec3(0,float(low-high),0));
  JPH::RayCastResult hit;
  if (!impl_->physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) return false;
  if (minimumUp>0 || surfaceUp || surfaceNormal) {
    const auto normalAt=[&](const JPH::RayCastResult& face)->std::optional<JPH::Vec3> {
      JPH::BodyLockRead lock(impl_->physics.GetBodyLockInterface(),face.mBodyID);
      if (!lock.Succeeded()) return {};
      return lock.GetBody().GetWorldSpaceSurfaceNormal(face.mSubShapeID2,ray.GetPointOnRay(face.mFraction));
    };
    auto normal=normalAt(hit);
    if (normal && normal->GetY()<0) {
      // The fast mesh ray accepts both windings. On a double-sided slab it
      // may return the underside at exactly the height of the running face.
      JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> front;
      JPH::RayCastSettings settings;
      settings.mTreatConvexAsSolid=false;
      impl_->physics.GetNarrowPhaseQuery().CastRay(ray,settings,front,{},StaticOnly{},filter);
      if (!front.HadHit() || std::abs(double(front.mHit.mFraction)-hit.mFraction)*(high-low)>kSkin) return false;
      hit=front.mHit;
      normal=normalAt(hit);
    }
    if (!normal || normal->GetY()<minimumUp) return false;
    if (surfaceUp) *surfaceUp=normal->GetY();
    if (surfaceNormal) *surfaceNormal={normal->GetX(),normal->GetY(),normal->GetZ()};
  }
  height=ray.GetPointOnRay(hit.mFraction).GetY();
  if (surface) *surface=impl_->Surface(hit.mBodyID);
  return true;
}
bool PhysicsWorld::SampleTyreSupport(const ChassisAxle& wheel,Point3 axis,Point3 road,double band,double minimumUp,double& height) const {
  if (!Finite(road) || !Finite(axis) || !Finite(band) || band<=0 || !(minimumUp>0 && minimumUp<=1) ||
      !Finite(wheel.radius) || !Finite(wheel.width) || wheel.radius<=0 || wheel.width<=0) return false;
  const auto lateral=V(axis);
  if (!lateral.IsNormalized()) return false;
  const auto rotation=JPH::Quat::sFromTo(JPH::Vec3::sAxisY(),lateral);
  JPH::CylinderShape tyre(float(.5*wheel.width),float(wheel.radius),0);
  tyre.SetEmbedded();
  const double extent=wheel.radius*std::hypot(axis.x,axis.z)+.5*wheel.width*std::abs(axis.y);
  const JPH::RVec3 start(road.x,road.y+band+extent,road.z);
  const JPH::RShapeCast cast(&tyre,JPH::Vec3::sReplicate(1),RigidTransform(rotation,start),{0,float(-2*band),0});
  JPH::ShapeCastSettings settings;
  settings.mUseShrunkenShapeAndConvexRadius=true;
  settings.mReturnDeepestPoint=true;
  JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
  impl_->physics.GetNarrowPhaseQuery().CastShape(cast,settings,start,hit,{},StaticOnly{});
  if (!hit.HadHit()) return false;
  const auto& contact=hit.mHit;
  const auto point=start+contact.mContactPointOn2;
  if (std::abs(point.GetY()-road.y)>band || -contact.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()).GetY()<minimumUp) return false;
  JPH::BodyLockRead lock(impl_->physics.GetBodyLockInterface(),contact.mBodyID2);
  if (!lock.Succeeded() || lock.GetBody().GetWorldSpaceSurfaceNormal(contact.mSubShapeID2,point).GetY()<minimumUp) return false;
  height=point.GetY();
  return true;
}
SurfaceId PhysicsWorld::SurfaceForBox(std::size_t box) const {
  return box<impl_->boxSurfaceIds.size() ? impl_->boxSurfaceIds[box] : 0;
}
bool PhysicsWorld::ReadSurfaceBox(SurfaceId surface,Point3& halfExtents) const {
  const auto found=impl_->boxSurfaces.find(surface);
  if (found==impl_->boxSurfaces.end()) return false;
  halfExtents=found->second.halfExtents;
  return true;
}
bool PhysicsWorld::ReadSurfaceObstacle(SurfaceId surface,GroundObstacle& obstacle) const {
  const auto id=impl_->SurfaceBody(surface);
  if (id.IsInvalid() || IsTerrainSurface(surface)) return false;
  const auto box=impl_->physics.GetBodyLockInterfaceNoLock().TryGetBody(id)->GetWorldSpaceBounds();
  const auto lo=box.mMin,hi=box.mMax;
  if (lo.GetX()>=hi.GetX() || lo.GetZ()>=hi.GetZ() || lo.GetY()>=hi.GetY()) return false;
  obstacle.base={Point3{lo.GetX(),lo.GetY(),lo.GetZ()},{hi.GetX(),lo.GetY(),lo.GetZ()},
      {hi.GetX(),lo.GetY(),hi.GetZ()},{lo.GetX(),lo.GetY(),hi.GetZ()}};
  obstacle.top=hi.GetY();
  return true;
}
std::vector<Bounds> PhysicsWorld::MovingSurfaceBounds(const Bounds& region) const {
  return PassageObstacleBounds(region,0);
}
std::vector<Bounds> PhysicsWorld::PassageObstacleBounds(const Bounds& region,UnitId ship) const {
  std::vector<Bounds> result;
  const auto& bodies=impl_->physics.GetBodyLockInterfaceNoLock();
  const auto add=[&](JPH::BodyID id) {
    if (id.IsInvalid()) return;
    const auto* body=bodies.TryGetBody(id);
    if (!body) return;
    const auto& native=body->GetWorldSpaceBounds();
    const Bounds b{P(JPH::RVec3(native.mMin)),P(JPH::RVec3(native.mMax))};
    if (b.maximum.x>=region.minimum.x && b.minimum.x<=region.maximum.x &&
        b.maximum.y>=region.minimum.y && b.minimum.y<=region.maximum.y &&
        b.maximum.z>=region.minimum.z && b.minimum.z<=region.maximum.z) result.push_back(b);
  };
  for (const auto& entry:impl_->surfaceTargets) {
    const auto box=impl_->boxSurfaces.find(entry.first);
    if (box!=impl_->boxSurfaces.end()) {
      const auto h=box->second.halfExtents;
      if (h.x==0 || h.y==0 || h.z==0) continue;
    }
    add(impl_->SurfaceBody(entry.first));
  }
  if (ship) {
    for (const auto& [id,unit]:impl_->units)
      if (id!=ship) add(unit.body);
  }
  return result;
}
bool PhysicsWorld::TryResizeSurfaces(const std::vector<BoxSurfaceUpdate>& updates) {
  return TryAnimateSurfaces({},updates);
}
bool PhysicsWorld::TryAnimateSurfaces(const std::vector<RigidSurfaceUpdate>& rigid,
                                     const std::vector<BoxSurfaceUpdate>& updates,SurfaceAnimationFailure* failure) {
  using Reason=SurfaceAnimationFailureReason;
  if (failure) *failure={};
  if (impl_->failed) return RefuseSurface(failure,Reason::Invalid,0);
  auto& bodies=impl_->physics.GetBodyInterface();
  struct Prepared { BoxSurfaceUpdate update; JPH::RefConst<JPH::Shape> shape; };
  std::vector<Prepared> prepared;
  std::set<SurfaceId> seen;
  std::set<JPH::uint32> wake;
  for (const auto& update : rigid) {
    if (!seen.insert(update.surface).second) return RefuseSurface(failure,Reason::Invalid,update.surface);
    if (!impl_->CanMoveSurface(update.surface,update.pose,failure)) return false;
  }
  for (const auto& update : updates) {
    const auto found=impl_->boxSurfaces.find(update.surface);
    if (found==impl_->boxSurfaces.end() || !seen.insert(update.surface).second ||
        !Finite(update.pose.position) || !Valid(update.pose.rotation) || !ValidBox(update.halfExtents) ||
        found->second.updatedAt==impl_->tick || impl_->surfaceTargets.at(update.surface))
      return RefuseSurface(failure,Reason::Invalid,update.surface);
    const auto id=impl_->SurfaceBody(update.surface);
    const auto rotation=bodies.GetRotation(id);
    const auto delta=Q(update.pose.rotation).Normalized()*rotation.Conjugated();
    if (delta.GetXYZ().Length()>1e-7f) return RefuseSurface(failure,Reason::Invalid,update.surface);
    auto accepted=update;
    accepted.pose.rotation=Q(rotation); // Equivalence tolerance cannot accumulate a turn.
    const auto displacement=rotation.Conjugated()*JPH::Vec3(R(update.pose.position)-bodies.GetPosition(id));
    const auto oldHalf=V(found->second.halfExtents),newHalf=V(update.halfExtents);
    const auto halfChange=newHalf-oldHalf;
    double travel=0;
    for (unsigned corner=0; corner<8; ++corner) {
      const JPH::Vec3 signs((corner&1) ? 1.0f : -1.0f,(corner&2) ? 1.0f : -1.0f,(corner&4) ? 1.0f : -1.0f);
      travel=(std::max)(travel,double((displacement+signs*halfChange).Length()));
    }
    if (travel>impl_->surfaceSpeedLimits.at(update.surface)*(2*kSubstep)+1e-7)
      return RefuseSurface(failure,Reason::SpeedLimit,update.surface);
    const auto shape=SurfaceBox(update.halfExtents);
    if (!impl_->Fits(*shape,accepted.pose)) return RefuseSurface(failure,Reason::OutOfBounds,update.surface);
    // Every corner follows a straight segment in the unchanged local basis.
    // Their coordinate union bounds the entire changing solid, including an
    // empty endpoint. Query that oriented box, not a large world-axis AABB.
    const auto low=JPH::Vec3::sMin(-oldHalf,displacement-newHalf);
    const auto high=JPH::Vec3::sMax(oldHalf,displacement+newHalf);
    const bool removesOnly=update.halfExtents.x==0 || update.halfExtents.y==0 || update.halfExtents.z==0 ||
        (JPH::Vec3::sLessOrEqual(-oldHalf,displacement-newHalf).TestAllTrue() &&
         JPH::Vec3::sLessOrEqual(displacement+newHalf,oldHalf).TestAllTrue());
    const auto half=JPH::Vec3::sMax((high-low)*0.5f,JPH::Vec3::sReplicate(0.00001f));
    const JPH::BoxShape swept(half,0);
    const auto center=bodies.GetPosition(id)+rotation*((high+low)*0.5f);
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
    impl_->physics.GetNarrowPhaseQuery().CollideShape(&swept,JPH::Vec3::sReplicate(1),
        RigidTransform(rotation,center),{},center,hits,{},UnitsOnly{},{},ChassisHullQueryFilter{});
    for (const auto& hit : hits.mHits) {
      if (!removesOnly && hit.mPenetrationDepth>0.0005f) return RefuseSurface(failure,Reason::Occupied,update.surface);
      wake.insert(hit.mBodyID2.GetIndexAndSequenceNumber());
    }
    // Mechanisms interact with actual tyres, not the larger constant guards
    // used for Unit contacts. Keep clear space below a loaded wheel available.
    if (!removesOnly && impl_->WheelsOccupied(swept,RigidTransform(rotation,center)))
      return RefuseSurface(failure,Reason::Occupied,update.surface);
    prepared.push_back({accepted,shape});
  }
  // All validation and allocations precede the first mutation. SetShape also
  // invalidates old contact caches. A changed cap is geometry, not a rigid
  // center velocity: it must never impart false motion to a fixed top face.
  for (const auto& entry : prepared) {
    const auto& update=entry.update;
    const auto id=impl_->SurfaceBody(update.surface);
    bodies.SetShape(id,entry.shape,false,JPH::EActivation::Activate);
    bodies.SetPositionAndRotation(id,R(update.pose.position),Q(update.pose.rotation).Normalized(),JPH::EActivation::Activate);
    bodies.SetLinearAndAngularVelocity(id,JPH::Vec3::sZero(),JPH::Vec3::sZero());
    impl_->boxSurfaces.at(update.surface)={update.halfExtents,impl_->tick};
  }
  for (const auto id : wake) bodies.ActivateBody(JPH::BodyID(id));
  for (const auto& update : rigid) impl_->surfaceTargets.at(update.surface)=update.pose;
  return true;
}
bool PhysicsWorld::ReadSurface(SurfaceId surface,BodyState& state) const {
  const auto id=impl_->SurfaceBody(surface);
  if (id.IsInvalid()) return false;
  const auto& bodies=impl_->physics.GetBodyInterface();
  state={{P(bodies.GetPosition(id)),Q(bodies.GetRotation(id))},
      P(JPH::RVec3(bodies.GetLinearVelocity(id))),P(JPH::RVec3(bodies.GetAngularVelocity(id)))};
  return true;
}
bool PhysicsWorld::MoveSurface(SurfaceId surface,const Pose& target) {
  return TryAnimateSurfaces({{surface,target}},{});
}
void PhysicsWorld::Tick(SoloDriverSample* capture) {
  if (capture) Check(UnitCount()==1 && impl_->Resolve(capture->actor),"invalid isolated driver");
  Check(!impl_->failed,"physics world stopped after solver failure");
  for (auto& entry : impl_->characters)
    entry.second.tickStart=P(entry.second.character->GetPosition());
  impl_->RefreshSwimming();
  for (unsigned substep=0; substep<2; ++substep) {
    impl_->StepSurfaces(substep);
    float drumReach=0;
    for (auto& unit : impl_->units) {
      if (unit.second.definition.motion==MotionKind::Drum) {
        unit.second.drumSupports={};
        impl_->YieldDrumsToUnits(unit.second);
        // A parked roller's rated speed must not change contacts elsewhere
        // on the map. Cover only the travel of this motor and its coasting body.
        const auto& native=*impl_->physics.GetBodyLockInterfaceNoLock().TryGetBody(unit.second.body);
        const float advance=std::max(float(std::abs(unit.second.permittedSpeed))*kSubstep,Impl::TravelBound(native));
        drumReach=std::max(drumReach,advance+float(kSkin));
      }
      if (unit.second.definition.swim.enabled && IsChassis(unit.second.definition.motion)) {
        if (unit.second.swimming)
          StepSwimmer(impl_->physics,unit.second.body,unit.second.definition,unit.second.swim);
        if (impl_->definition->scene.waterHeight) {
          const auto position=impl_->physics.GetBodyInterface().GetPosition(unit.second.body);
          double floor=0;
          // Solid terrain excludes the hull from dry ground. A hull straddling
          // the shore can remain partly immersed even with its center on land.
          if (SampleTerrainHeight(impl_->definition->terrain,position.GetX(),position.GetZ(),floor))
            StepAmphibianBuoyancy(impl_->physics,unit.second.body,unit.second.definition,
                *impl_->chassis.at(unit.first)->Hull(),*impl_->definition->scene.waterHeight);
        }
      }
      if (IsFlight(unit.second.definition.motion)) {
        FlightContact ground;
        auto intent=unit.second.flight;
        const auto& flight=unit.second.definition.flight;
        if (flight.liftingRotor && intent.powered && intent.velocity.y<=0) {
          const bool settling=unit.second.rotorStation && intent.velocity.y<0 && !intent.velocity.x && !intent.velocity.z;
          ground=RotorGround(impl_->physics,unit.second.body,settling);
          if (intent.velocity.y<0 && ground.state!=FlightGround::Supported)
            intent.velocity.y=RotorDescent(impl_->physics,unit.second.body,flight,intent.velocity.y,ground);
        } else if (intent.powered && unit.second.definition.motion==MotionKind::Plane &&
            FloorGap(impl_->physics,unit.second.body,.02f))
          ground.state=FlightGround::Supported;
        StepFlight(impl_->physics,unit.second.body,unit.second.definition,intent,ground,unit.second.rotorStation);
      }
      if (unit.second.definition.motion==MotionKind::Boat && impl_->definition->scene.waterHeight) {
        const auto position=impl_->physics.GetBodyInterface().GetPosition(unit.second.body);
        double floor=0;
        if (SampleTerrainHeight(impl_->definition->terrain,position.GetX(),position.GetZ(),floor))
          StepBoat(impl_->physics,unit.second.body,unit.second.definition,unit.second.boat,*impl_->definition->scene.waterHeight,
              unit.second.boatBuoyancy,kSubstep);
      }
    }
    for (auto& [id,motion]:impl_->chassis) {
      auto& unit=impl_->units.at(id);
      motion->PrepareStep(!unit.swimming,kSubstep,unit.straightHeading);
    }
    impl_->StepCharacters();
    const auto error=impl_->StepNative(drumReach);
    if (error!=JPH::EPhysicsUpdateError::None) {
      impl_->failed=true;
      throw std::runtime_error("physics solver capacity exceeded; session stopped");
    }
    for (auto& entry:impl_->units)
      if (entry.second.definition.motion==MotionKind::Drum) impl_->MeasureDrumRotation(entry.second);
    impl_->RefreshSwimming();
    if (capture && substep==0) {
      Check(Read(capture->actor,capture->state),"lost isolated driver");
      const auto motor=impl_->chassis.find(capture->actor.unit);
      if (motor!=impl_->chassis.end()) {
        capture->speed=motor->second->speed;
        capture->steering=motor->second->steering;
      }
    }
  }
  // CharacterVirtual keeps its requested velocity after a wall stops motion.
  // Publish observed movement only after the whole tick succeeds. Never feed
  // vertical stair/stick-to-floor corrections back into controller momentum.
  for (auto& entry : impl_->characters) {
    auto& record=entry.second;
    const auto position=P(record.character->GetPosition());
    record.measuredVelocity={(position.x-record.tickStart.x)/TickSeconds,
        (position.y-record.tickStart.y)/TickSeconds,(position.z-record.tickStart.z)/TickSeconds};
  }
  for (auto& entry : impl_->surfaceTargets) entry.second.reset();
  ++impl_->tick;
}
std::uint64_t PhysicsWorld::TickNumber() const { return impl_->tick; }
std::size_t PhysicsWorld::UnitCount() const { return impl_->units.size(); }
bool PhysicsWorld::UsesDefinition(const std::shared_ptr<const WorldDefinition>& definition) const {
  return definition && definition==impl_->definition;
}
std::shared_ptr<const WorldDefinition> PhysicsWorld::Definition() const { return impl_->definition; }
WorldSnapshot PhysicsWorld::Capture() const {
  Check(!impl_->failed,"cannot save failed physics state");
  auto data=std::make_shared<WorldSnapshot::Data>();
  data->definition=impl_->definition; data->limits=impl_->limits; data->tick=impl_->tick;
  for (const auto& unit : impl_->units) data->units.push_back(unit.second);
  data->sequences=impl_->sequences;
  data->characters=impl_->CharacterStates();
  data->chassis=impl_->ChassisStates();
  data->surfaceTargets=impl_->surfaceTargets;
  data->boxSurfaces=impl_->boxSurfaces;
  data->backend=impl_->State();
  WorldSnapshot snapshot; snapshot.data_=std::move(data); return snapshot;
}
std::vector<std::uint8_t> PhysicsWorld::CaptureArchive(std::uint64_t buildIdentity) const {
  if (!buildIdentity) throw std::invalid_argument("missing physics build identity");
  return Capture().data_->Encode(buildIdentity);
}
bool PhysicsWorld::RestoreArchive(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
    const BodyProfileLookup& lookup,const RestoreCheck& beforeCommit) {
  if (!buildIdentity || !lookup) return false;
  auto data=std::make_shared<WorldSnapshot::Data>();
  data->definition=impl_->definition; data->limits=impl_->limits;
  data->surfaceTargets=impl_->surfaceTargets;
  data->boxSurfaces=impl_->boxSurfaces;
  data->sequences.resize(impl_->sequences.size());
  if (!data->Decode(bytes,buildIdentity,lookup)) return false;
  for (const auto& unit:data->units) if (!Valid(unit.definition)) return false;
  WorldSnapshot snapshot; snapshot.data_=std::move(data);
  return Restore(snapshot,beforeCommit);
}
bool PhysicsWorld::Restore(const WorldSnapshot& snapshot) {
  return Restore(snapshot,{});
}
PhysicsWorld::PhysicsWorld(std::unique_ptr<Impl> impl):impl_(std::move(impl)) {}
bool PhysicsWorld::Restore(const WorldSnapshot& snapshot,const RestoreCheck& beforeCommit) {
  if (!snapshot.data_ || snapshot.data_->definition!=impl_->definition) return false;
  const auto& data=*snapshot.data_;
  // No mutation of the live world before this independent replacement passes.
  auto replacement=std::make_unique<Impl>(data.definition,data.limits);
  auto& bodies=replacement->physics.GetBodyInterface();
  replacement->boxSurfaces=data.boxSurfaces;
  for (const auto& box : data.boxSurfaces)
    bodies.SetShape(replacement->SurfaceBody(box.first),SurfaceBox(box.second.halfExtents),false,JPH::EActivation::Activate);
  for (const auto& record : data.units) {
    auto insertion=replacement->units.emplace(record.definition.unit,record);
    auto& restored=insertion.first->second;
    restored.generation=NextHandleGeneration();
    // Actual poses, velocities and contacts are restored by the backend stream.
    if (record.definition.motion==MotionKind::Character) replacement->CreateCharacter(restored,{});
    else {
      const auto* body=bodies.CreateBodyWithID(record.body,Settings(record.definition,{}));
      if (!body) { replacement->units.erase(insertion.first); return false; }
      bodies.AddBody(record.body,JPH::EActivation::Activate);
    }
    replacement->slots[record.body.GetIndex()-replacement->statics.size()]=record.definition.unit;
  }
  replacement->ConfigureDrumContacts();
  replacement->sequences=data.sequences;
  replacement->surfaceTargets=data.surfaceTargets;
  for (const auto& state : data.chassis) {
    replacement->CreateChassis(replacement->units.at(state.unit));
    auto& motion=*replacement->chassis.at(state.unit);
    if (state.boost && (replacement->units.at(state.unit).definition.chassis.boostFactor<=1. ||
        (state.speed==0 && state.sideSpeed==0))) return false;
    motion.SetBoost(state.boost);
    motion.speed=state.speed; motion.steering=state.steering; motion.sideSpeed=state.sideSpeed;
  }
  JPH::StateRecorderImpl stream;
  stream.WriteBytes(data.backend.data(),data.backend.size()); stream.Rewind();
  if (!replacement->physics.RestoreState(stream) || stream.IsFailed()) return false;
  for (auto& entry:replacement->chassis) entry.second->RestoreWheelSteering();
  for (const auto& character : data.characters) {
    auto& destination=replacement->characters.at(character.unit);
    destination.desired=character.desired;
    destination.measuredVelocity=character.measuredVelocity;
    JPH::StateRecorderImpl state;
    state.WriteBytes(character.state.data(),character.state.size()); state.Rewind();
    destination.character->RestoreState(state);
    if (state.IsFailed()) return false;
    JPH::StateRecorderImpl restored;
    destination.character->SaveState(restored);
    if (restored.GetData()!=character.state) return false;
  }
  replacement->tick=data.tick;
  if (replacement->State()!=data.backend) return false;
  PhysicsWorld candidate(std::move(replacement));
  if (beforeCommit && !beforeCommit(candidate)) return false;
  impl_.swap(candidate.impl_);
  return true;
}
bool PhysicsWorld::SamePhysicalState(const WorldSnapshot& snapshot) const {
  if (!snapshot.data_ || impl_->failed || snapshot.data_->definition!=impl_->definition ||
      snapshot.data_->tick!=impl_->tick || snapshot.data_->units.size()!=impl_->units.size() ||
      snapshot.data_->sequences!=impl_->sequences) return false;
  if (snapshot.data_->boxSurfaces.size()!=impl_->boxSurfaces.size()) return false;
  for (const auto& box : impl_->boxSurfaces) {
    const auto found=snapshot.data_->boxSurfaces.find(box.first);
    if (found==snapshot.data_->boxSurfaces.end()) return false;
    const auto& a=box.second; const auto& b=found->second;
    if (a.halfExtents.x!=b.halfExtents.x || a.halfExtents.y!=b.halfExtents.y ||
        a.halfExtents.z!=b.halfExtents.z || a.updatedAt!=b.updatedAt) return false;
  }
  for (const auto& entry : impl_->surfaceTargets) {
    const auto found=snapshot.data_->surfaceTargets.find(entry.first);
    if (found==snapshot.data_->surfaceTargets.end() || bool(entry.second)!=bool(found->second)) return false;
    if (entry.second) {
      const auto& a=*entry.second; const auto& b=*found->second;
      if (a.position.x!=b.position.x || a.position.y!=b.position.y || a.position.z!=b.position.z ||
          a.rotation.x!=b.rotation.x || a.rotation.y!=b.rotation.y || a.rotation.z!=b.rotation.z || a.rotation.w!=b.rotation.w) return false;
    }
  }
  for (const auto& expected : snapshot.data_->units) {
    const auto found=impl_->units.find(expected.definition.unit);
    if (found==impl_->units.end() || found->second.body!=expected.body || found->second.poseResetTick!=expected.poseResetTick) return false;
    const auto& a=found->second.definition;
    const auto& b=expected.definition;
    if (a.profile!=b.profile || a.shape!=b.shape || a.vehicleHull!=b.vehicleHull || a.mass!=b.mass || a.friction!=b.friction || a.motion!=b.motion ||
        a.dimensions.x!=b.dimensions.x || a.dimensions.y!=b.dimensions.y || a.dimensions.z!=b.dimensions.z) return false;
    if (a.motion==MotionKind::Character && (a.character.speed!=b.character.speed || a.character.acceleration!=b.character.acceleration ||
        a.character.maximumSpeedFactor!=b.character.maximumSpeedFactor || a.character.slopeRadians!=b.character.slopeRadians || a.character.stepUp!=b.character.stepUp || a.character.stepDown!=b.character.stepDown)) return false;
    if (IsChassis(a.motion) && !SameChassis(a.chassis,b.chassis)) return false;
    if (a.motion==MotionKind::Drum && (!SameDrum(a.drum,b.drum) || found->second.drumSupports!=expected.drumSupports ||
        found->second.drumRotation!=expected.drumRotation || found->second.drumAngleStep!=expected.drumAngleStep ||
        found->second.drumSpeed!=expected.drumSpeed || found->second.drumSteer!=expected.drumSteer)) return false;
    if (found->second.straightHeading!=expected.straightHeading) return false;
    if (IsFlight(a.motion)) {
      if (!SameFlight(a.flight,b.flight) || found->second.rotorStation!=expected.rotorStation) return false;
      const auto& fa=found->second.flight; const auto& fb=expected.flight;
      if (fa.powered!=fb.powered || !(fa.wing==fb.wing) || fa.velocity.x!=fb.velocity.x || fa.velocity.y!=fb.velocity.y || fa.velocity.z!=fb.velocity.z ||
          fa.attitude.x!=fb.attitude.x || fa.attitude.y!=fb.attitude.y || fa.attitude.z!=fb.attitude.z || fa.attitude.w!=fb.attitude.w) return false;
    }
    if (a.motion==MotionKind::Boat && (!SameBoat(a.boat,b.boat) || found->second.boatBuoyancy!=expected.boatBuoyancy ||
        found->second.boat.speed!=expected.boat.speed ||
        found->second.boat.steering!=expected.boat.steering || found->second.boat.immersion!=expected.boat.immersion)) return false;
    if (!SameSwim(a.swim,b.swim) || found->second.swimming!=expected.swimming) return false;
    if (a.swim.enabled) {
      const auto& actual=found->second.swim;
      const auto& saved=expected.swim;
      if (actual.velocity.x!=saved.velocity.x || actual.velocity.y!=saved.velocity.y || actual.velocity.z!=saved.velocity.z ||
          actual.steering!=saved.steering) return false;
    }
  }
  const auto characters=impl_->CharacterStates();
  if (characters.size()!=snapshot.data_->characters.size()) return false;
  for (std::size_t i=0; i<characters.size(); ++i) {
    const auto& a=characters[i]; const auto& b=snapshot.data_->characters[i];
    if (a.unit!=b.unit || a.state!=b.state || a.desired.x!=b.desired.x || a.desired.y!=b.desired.y || a.desired.z!=b.desired.z ||
        a.measuredVelocity.x!=b.measuredVelocity.x || a.measuredVelocity.y!=b.measuredVelocity.y ||
        a.measuredVelocity.z!=b.measuredVelocity.z) return false;
  }
  const auto chassis=impl_->ChassisStates();
  if (chassis.size()!=snapshot.data_->chassis.size()) return false;
  for (std::size_t i=0; i<chassis.size(); ++i) {
    const auto& a=chassis[i]; const auto& b=snapshot.data_->chassis[i];
    if (a.unit!=b.unit || a.speed!=b.speed || a.steering!=b.steering || a.sideSpeed!=b.sideSpeed || a.boost!=b.boost) return false;
  }
  return impl_->sequences==snapshot.data_->sequences && impl_->State()==snapshot.data_->backend;
}
}
