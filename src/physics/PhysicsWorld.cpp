#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
constexpr JPH::ObjectLayer kStatic=0,kUnit=1;
constexpr float kSubstep=0.0125f;
constexpr double kSkin=0.001;
void Check(bool valid,const char* message) { if (!valid) throw std::runtime_error(message); }
bool Finite(double x) { return std::isfinite(x) && std::abs(x)<=1e7; }
bool Finite(Point3 p) { return Finite(p.x) && Finite(p.y) && Finite(p.z); }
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

void InitializeBackend() {
  struct Lifetime {
    Lifetime() {
      Check(JPH::Factory::sInstance==nullptr,"Jolt was initialized by another owner");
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
  bool ShouldCollide(JPH::ObjectLayer a,JPH::ObjectLayer b) const override { return a!=kStatic || b!=kStatic; }
};
struct StaticOnly final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer==kStatic; }
};
struct OnlySurface final : JPH::BodyFilter {
  explicit OnlySurface(JPH::BodyID value) : id(value) {}
  bool ShouldCollide(const JPH::BodyID& other) const override { return id.IsInvalid() || id==other; }
  JPH::BodyID id;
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
JPH::Quat Rotation(const StaticPlacement& placement) {
  const auto& m=placement.transform;
  return JPH::Mat44(JPH::Vec4(float(m[0][0]),float(m[1][0]),float(m[2][0]),0),
      JPH::Vec4(float(m[0][1]),float(m[1][1]),float(m[2][1]),0),
      JPH::Vec4(float(m[0][2]),float(m[1][2]),float(m[2][2]),0),JPH::Vec4(0,0,0,1)).GetQuaternion().Normalized();
}
bool Valid(const BodyDefinition& body) {
  const auto d=body.dimensions;
  return body.unit!=0 && Finite(d) && d.x>=0.02 && d.y>=0.02 && d.z>=0.02 &&
      d.x<=100 && d.y<=100 && d.z<=100 && std::isfinite(body.mass) && body.mass>0 && body.mass<=1e7 &&
      std::isfinite(body.friction) && body.friction>=0 && body.friction<=4 &&
      (body.shape==ShapeKind::Box || (body.shape==ShapeKind::Capsule && d.x==d.z));
}
JPH::RefConst<JPH::Shape> Shape(const BodyDefinition& body) {
  if (body.shape==ShapeKind::Box) return new JPH::BoxShape(V(body.dimensions),0.005f);
  return new JPH::CapsuleShape(float(body.dimensions.y),float(body.dimensions.x));
}
JPH::BodyCreationSettings Settings(const BodyDefinition& body,const Pose& pose) {
  JPH::BodyCreationSettings settings(Shape(body),R(pose.position),Q(pose.rotation).Normalized(),JPH::EMotionType::Dynamic,kUnit);
  settings.mOverrideMassProperties=JPH::EOverrideMassProperties::CalculateInertia;
  settings.mMassPropertiesOverride.mMass=float(body.mass);
  settings.mFriction=float(body.friction);
  settings.mMotionQuality=JPH::EMotionQuality::LinearCast;
  settings.mAllowSleeping=false;
  settings.mUserData=body.unit;
  return settings;
}
std::uint64_t NextHandleGeneration() {
  static std::atomic<std::uint64_t> next{1};
  const auto result=next.fetch_add(1);
  Check(result!=0,"physics handle generation exhausted");
  return result;
}
struct UnitRecord { BodyDefinition definition; JPH::BodyID body; std::uint64_t generation; };
}

struct WorldSnapshot::Data {
  std::shared_ptr<const WorldDefinition> definition;
  WorldLimits limits;
  std::vector<UnitRecord> units;
  std::vector<std::uint8_t> sequences;
  std::string backend;
  std::uint64_t tick=0;
};

struct PhysicsWorld::Impl {
  std::shared_ptr<const WorldDefinition> definition;
  WorldLimits limits;
  BroadLayers layers;
  BroadFilter broadFilter;
  PairFilter pairs;
  JPH::TempAllocatorImpl allocator{16*1024*1024};
  JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
  JPH::PhysicsSystem physics;
  std::vector<JPH::BodyID> statics;
  std::map<UnitId,UnitRecord> units;
  std::vector<UnitId> slots;
  std::vector<std::uint8_t> sequences;
  std::uint64_t tick=0;
  bool failed=false;

  Impl(std::shared_ptr<const WorldDefinition> source,WorldLimits capacity) : definition(std::move(source)),limits(capacity) {
    Check(definition && !definition->identity.empty(),"missing physics geometry identity");
    Check(Finite(definition->bounds.minimum) && Finite(definition->bounds.maximum) &&
        definition->bounds.minimum.x<definition->bounds.maximum.x && definition->bounds.minimum.y<definition->bounds.maximum.y &&
        definition->bounds.minimum.z<definition->bounds.maximum.z,"invalid physics world bounds");
    Check(limits.bodies>0 && limits.bodies<=262144 && limits.pairs>0 && limits.pairs<=1048576 &&
          limits.contacts>0 && limits.contacts<=1048576,"invalid physics capacity");
    physics.Init(limits.bodies,0,limits.pairs,limits.contacts,layers,broadFilter,pairs);
    auto tuning=physics.GetPhysicsSettings();
    tuning.mPenetrationSlop=0.001f;
    physics.SetPhysicsSettings(tuning);
    std::vector<JPH::RefConst<JPH::Shape>> shapes;
    for (const auto& model : definition->scene.models)
      shapes.push_back(model.mesh.triangles.empty() ? nullptr : Mesh(model.mesh));
    statics.reserve(definition->scene.placements.size()+64);
    for (const auto& placement : definition->scene.placements) {
      ValidatePlacement(placement);
      const auto shape=shapes.at(placement.model);
      if (shape) AddStatic(shape,R(TransformPoint(placement,{0,0,0})),Rotation(placement));
    }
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
  ~Impl() {
    auto& bodies=physics.GetBodyInterface();
    for (const auto& unit : units) { bodies.RemoveBody(unit.second.body); bodies.DestroyBody(unit.second.body); }
    for (const auto id : statics) { bodies.RemoveBody(id); bodies.DestroyBody(id); }
  }
  void AddStatic(const JPH::Shape* shape,JPH::RVec3 position,JPH::Quat rotation) {
    JPH::BodyCreationSettings settings(shape,position,rotation,JPH::EMotionType::Static,kStatic);
    const auto id=physics.GetBodyInterface().CreateAndAddBody(settings,JPH::EActivation::DontActivate);
    Check(!id.IsInvalid(),"static geometry exceeds body capacity");
    statics.push_back(id);
  }
  SurfaceId Surface(JPH::BodyID body) const {
    const auto found=std::find(statics.begin(),statics.end(),body);
    return found==statics.end() ? 0 : SurfaceId(found-statics.begin()+1);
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
  bool Fits(const JPH::Shape& shape,const Pose& pose) const {
    const auto box=shape.GetWorldSpaceBounds(JPH::RMat44::sRotationTranslation(Q(pose.rotation),R(pose.position)),JPH::Vec3::sReplicate(1));
    return Contains(definition->bounds,P(JPH::RVec3(box.mMin))) && Contains(definition->bounds,P(JPH::RVec3(box.mMax)));
  }
  bool Occupied(const JPH::Shape& shape,const Pose& pose) const {
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
    JPH::CollideShapeSettings settings;
    settings.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
    physics.GetNarrowPhaseQuery().CollideShape(&shape,JPH::Vec3::sReplicate(1),
        JPH::RMat44::sRotationTranslation(Q(pose.rotation),R(pose.position)),settings,R(pose.position),hits);
    for (const auto& hit : hits.mHits) if (hit.mPenetrationDepth>0.0005f) return true;
    return false;
  }
  SpawnStatus Ground(const SpawnRequest& request,const JPH::Shape& shape,Pose& pose,SurfaceId& surface) const {
    if (request.requiredSurface && SurfaceBody(request.requiredSurface).IsInvalid()) return SpawnStatus::NoSupport;
    const OnlySurface filter(SurfaceBody(request.requiredSurface));
    const auto top=JPH::RVec3(pose.position.x,request.supportMaximumY,pose.position.z);
    const float length=float(request.supportMaximumY-request.supportMinimumY);
    const JPH::RRayCast ray(top,JPH::Vec3(0,-length,0));
    JPH::RayCastResult hit;
    if (!physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{},filter)) return SpawnStatus::NoSupport;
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
    if (Occupied(shape,pose)) return SpawnStatus::Occupied;
    // A box needs support over its footprint; a capsule needs its low point.
    // Chassis suspension placement will have its own support geometry in P2.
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

PhysicsWorld::PhysicsWorld(std::shared_ptr<const WorldDefinition> definition,WorldLimits limits) {
  InitializeBackend();
  impl_=std::make_unique<Impl>(std::move(definition),limits);
}
PhysicsWorld::~PhysicsWorld()=default;

SpawnResult PhysicsWorld::Spawn(const SpawnRequest& request) {
  auto& world=*impl_;
  Check(!world.failed,"physics world stopped after solver failure");
  SpawnResult result;
  if (!Valid(request.body) || !Finite(request.pose.position) || !Valid(request.pose.rotation) ||
      (request.mode!=SpawnMode::Grounded && request.mode!=SpawnMode::Airborne)) return result;
  if (request.mode==SpawnMode::Grounded && (!Finite(request.supportMinimumY) || !Finite(request.supportMaximumY) ||
      request.supportMinimumY>=request.supportMaximumY || !std::isfinite(request.maximumSlopeRadians) ||
      request.maximumSlopeRadians<0 || request.maximumSlopeRadians>1.4 || !std::isfinite(request.maximumSupportGap) ||
      request.maximumSupportGap<kSkin || request.maximumSupportGap>0.1)) return result;
  if (world.units.count(request.body.unit)) { result.status=SpawnStatus::DuplicateUnit; return result; }
  if (world.units.size()+world.statics.size()>=world.limits.bodies) { result.status=SpawnStatus::Capacity; return result; }
  auto pose=request.pose;
  const auto shape=Shape(request.body);
  if (request.mode==SpawnMode::Grounded) {
    result.status=world.Ground(request,*shape,pose,result.surface);
    if (result.status!=SpawnStatus::Created) return result;
  }
  if (!world.Fits(*shape,pose)) { result.status=SpawnStatus::OutOfBounds; return result; }
  if (world.Occupied(*shape,pose)) { result.status=SpawnStatus::Occupied; return result; }
  // Allocate the registry node before publishing a backend body. Failed
  // registration cannot leave a body without a stable gameplay owner.
  const auto inserted=world.units.emplace(request.body.unit,UnitRecord{request.body,{},NextHandleGeneration()});
  auto& record=inserted.first->second;
  const auto slot=std::find(world.slots.begin(),world.slots.end(),UnitId(0))-world.slots.begin();
  const auto sequence=std::uint8_t(world.sequences[slot]+1);
  const JPH::BodyID id(static_cast<JPH::uint32>(world.statics.size()+slot),sequence);
  try {
    auto& bodies=world.physics.GetBodyInterface();
    if (!bodies.CreateBodyWithID(id,Settings(request.body,pose))) {
      world.units.erase(inserted.first); result.status=SpawnStatus::Capacity; return result;
    }
    bodies.AddBody(id,JPH::EActivation::Activate);
    record.body=id;
    world.slots[slot]=request.body.unit;
    world.sequences[slot]=sequence;
  } catch (...) { world.units.erase(inserted.first); throw; }
  result.status=SpawnStatus::Created;
  result.body={request.body.unit,record.generation};
  return result;
}
bool PhysicsWorld::Remove(BodyHandle handle) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed) return false;
  auto& bodies=impl_->physics.GetBodyInterface();
  bodies.RemoveBody(record->body); bodies.DestroyBody(record->body);
  impl_->slots[record->body.GetIndex()-impl_->statics.size()]=0;
  impl_->units.erase(handle.unit);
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
  state.pose={P(bodies.GetPosition(record->body)),Q(bodies.GetRotation(record->body))};
  state.linearVelocity=P(JPH::RVec3(bodies.GetLinearVelocity(record->body)));
  state.angularVelocity=P(JPH::RVec3(bodies.GetAngularVelocity(record->body)));
  return true;
}
bool PhysicsWorld::ApplyImpulse(BodyHandle handle,Point3 impulse) {
  const auto* record=impl_->Resolve(handle);
  if (!record || impl_->failed || !Finite(impulse)) return false;
  impl_->physics.GetBodyInterface().AddImpulse(record->body,V(impulse));
  return true;
}
void PhysicsWorld::Tick() {
  Check(!impl_->failed,"physics world stopped after solver failure");
  for (unsigned substep=0; substep<2; ++substep) {
    const auto error=impl_->physics.Update(kSubstep,1,&impl_->allocator,&impl_->jobs);
    if (error!=JPH::EPhysicsUpdateError::None) {
      impl_->failed=true;
      throw std::runtime_error("physics solver capacity exceeded; session stopped");
    }
  }
  ++impl_->tick;
}
std::uint64_t PhysicsWorld::TickNumber() const { return impl_->tick; }
std::size_t PhysicsWorld::UnitCount() const { return impl_->units.size(); }
WorldSnapshot PhysicsWorld::Capture() const {
  Check(!impl_->failed,"cannot save failed physics state");
  auto data=std::make_shared<WorldSnapshot::Data>();
  data->definition=impl_->definition; data->limits=impl_->limits; data->tick=impl_->tick;
  for (const auto& unit : impl_->units) data->units.push_back(unit.second);
  data->sequences=impl_->sequences;
  data->backend=impl_->State();
  WorldSnapshot snapshot; snapshot.data_=std::move(data); return snapshot;
}
bool PhysicsWorld::Restore(const WorldSnapshot& snapshot) {
  if (!snapshot.data_ || snapshot.data_->definition!=impl_->definition) return false;
  const auto& data=*snapshot.data_;
  // No mutation of the live world before this independent replacement passes.
  auto replacement=std::make_unique<Impl>(data.definition,data.limits);
  auto& bodies=replacement->physics.GetBodyInterface();
  for (const auto& record : data.units) {
    auto insertion=replacement->units.emplace(record.definition.unit,record);
    auto& restored=insertion.first->second;
    restored.generation=NextHandleGeneration();
    // Actual poses, velocities and contacts are restored by the backend stream.
    const auto* body=bodies.CreateBodyWithID(record.body,Settings(record.definition,{}));
    if (!body) { replacement->units.erase(insertion.first); return false; }
    bodies.AddBody(record.body,JPH::EActivation::Activate);
    replacement->slots[record.body.GetIndex()-replacement->statics.size()]=record.definition.unit;
  }
  replacement->sequences=data.sequences;
  JPH::StateRecorderImpl stream;
  stream.WriteBytes(data.backend.data(),data.backend.size()); stream.Rewind();
  if (!replacement->physics.RestoreState(stream) || stream.IsFailed()) return false;
  replacement->tick=data.tick;
  if (replacement->State()!=data.backend) return false;
  impl_.swap(replacement);
  return true;
}
bool PhysicsWorld::SamePhysicalState(const WorldSnapshot& snapshot) const {
  if (!snapshot.data_ || impl_->failed || snapshot.data_->definition!=impl_->definition ||
      snapshot.data_->tick!=impl_->tick || snapshot.data_->units.size()!=impl_->units.size()) return false;
  for (const auto& expected : snapshot.data_->units) {
    const auto found=impl_->units.find(expected.definition.unit);
    if (found==impl_->units.end() || found->second.body!=expected.body) return false;
    const auto& a=found->second.definition;
    const auto& b=expected.definition;
    if (a.profile!=b.profile || a.shape!=b.shape || a.mass!=b.mass || a.friction!=b.friction ||
        a.dimensions.x!=b.dimensions.x || a.dimensions.y!=b.dimensions.y || a.dimensions.z!=b.dimensions.z) return false;
  }
  return impl_->sequences==snapshot.data_->sequences && impl_->State()==snapshot.data_->backend;
}
}
