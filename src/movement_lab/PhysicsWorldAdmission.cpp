#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }

std::shared_ptr<WorldDefinition> Scene() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="physics-owner-fixture-v1";
  scene->bounds={{-30,-10,-30},{30,100,30}};
  StaticModel floor;
  floor.mesh.vertices={{-20,0,-20},{-20,0,20},{20,0,20},{20,0,-20}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  StaticModel bridge;
  bridge.mesh.vertices={{-3,5,-3},{-3,5,3},{3,5,3},{3,5,-3}};
  bridge.mesh.triangles=floor.mesh.triangles;
  scene->scene.models={floor,bridge};
  for (unsigned i=0; i<2; ++i) {
    StaticPlacement placement{};
    placement.model=i;
    for (unsigned row=0; row<3; ++row) placement.transform[row][row]=1;
    scene->scene.placements.push_back(placement);
  }
  return scene;
}
SpawnRequest Ground(UnitId id,double x=0,double z=0) {
  SpawnRequest request;
  request.body.unit=id;
  request.body.dimensions={0.5,1,0.5};
  request.pose.position={x,99,z}; // Deliberately wrong marker height.
  request.supportMinimumY=-1;
  request.supportMaximumY=2;
  return request;
}
BodyState Read(PhysicsWorld& world,BodyHandle body) {
  BodyState result;
  Require(world.Read(body,result),"body handle rejected");
  return result;
}

void SpawnAndHandles() {
  PhysicsWorld world(Scene());
  const auto ground=world.Spawn(Ground(1));
  Require(ground.status==SpawnStatus::Created && ground.surface==1,"ground spawn failed");
  Require(std::abs(Read(world,ground.body).pose.position.y-1)<0.005,"spawn used marker altitude");
  const auto unchanged=world.Capture();
  Require(world.Spawn(Ground(1,3)).status==SpawnStatus::DuplicateUnit,"duplicate unit accepted");
  Require(world.Spawn(Ground(2)).status==SpawnStatus::Occupied,"occupied spawn accepted");
  Require(world.Spawn(Ground(3,25)).status==SpawnStatus::NoSupport,"unsupported spawn accepted");
  auto invalid=Ground(4); invalid.pose.position.x=std::numeric_limits<double>::quiet_NaN();
  Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"NaN spawn accepted");
  invalid=Ground(4); invalid.body.dimensions.x=-1;
  Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"negative shape accepted");
  auto airborne=Ground(4); airborne.mode=SpawnMode::Airborne; airborne.pose.position={30,10,0};
  Require(world.Spawn(airborne).status==SpawnStatus::OutOfBounds,"partial out-of-bounds body accepted");
  Require(world.SamePhysicalState(unchanged) && world.UnitCount()==1,"rejected spawn changed world");
  auto upper=Ground(5);
  upper.supportMinimumY=4; upper.supportMaximumY=6; upper.requiredSurface=2;
  const auto onBridge=world.Spawn(upper);
  Require(onBridge.status==SpawnStatus::Created && onBridge.surface==2,"explicit bridge layer failed");
  Require(std::abs(Read(world,onBridge.body).pose.position.y-6)<0.005,"bridge spawn snapped below bridge");
  auto overhang=upper; overhang.body.unit=6; overhang.pose.position.x=3.2;
  Require(world.Spawn(overhang).status==SpawnStatus::NoSupport,"unsupported footprint accepted");
  auto tooTall=Ground(7,2); tooTall.body.dimensions.y=3;
  Require(world.Spawn(tooTall).status==SpawnStatus::Occupied,"ceiling intersection accepted");
  Require(world.Remove(ground.body),"remove failed");
  const auto replacement=world.Spawn(Ground(1));
  Require(replacement.status==SpawnStatus::Created,"reuse of removed unit ID failed");
  BodyState ignored;
  Require(!world.Read(ground.body,ignored) && !world.ApplyImpulse(ground.body,{1,0,0}) &&
          !world.Remove(ground.body),"stale handle aliases new body");
  for (unsigned i=0; i<200; ++i) world.Tick();
  Require(std::abs(Read(world,replacement.body).pose.position.y-1)<0.005,"grounded body sank or floated");
  Require(std::abs(Read(world,onBridge.body).pose.position.y-6)<0.005,"bridge body sank or floated");
  std::cout << "PASS transactional-spawn layers footprint ceiling stale-handles\n";
}

void RestoreTopology() {
  const auto definition=Scene();
  PhysicsWorld world(definition);
  auto first=world.Spawn(Ground(21,-8,8));
  auto second=world.Spawn(Ground(22,8,8));
  Require(first.status==SpawnStatus::Created && second.status==SpawnStatus::Created,"restore fixture spawn");
  Require(world.ApplyImpulse(first.body,{400,30,0}),"fixture impulse");
  for (unsigned i=0; i<7; ++i) world.Tick();
  const auto start=world.Capture();
  for (unsigned i=0; i<2000; ++i) world.Tick();
  const auto expected=world.Capture();
  Require(world.Remove(first.body),"fixture delete before restore");
  Require(world.Spawn(Ground(23,-8,-8)).status==SpawnStatus::Created,"fixture new topology");
  Require(world.Restore(start),"transactional topology restore failed");
  Require(world.UnitCount()==2 && world.Find(21).unit==21 && world.Find(23).unit==0,"restored topology differs");
  BodyState ignored;
  Require(!world.Read(second.body,ignored),"restore retained stale external handle");
  Require(world.SamePhysicalState(start),"exact restored state differs before continuation");
  for (unsigned i=0; i<2000; ++i) world.Tick();
  Require(world.SamePhysicalState(expected),"2000 tick continuation differs after topology restore");
  const auto beforeRejected=world.Capture();
  PhysicsWorld other(Scene());
  Require(!world.Restore(other.Capture()) && !world.Restore({}),"foreign/empty snapshot accepted");
  Require(world.SamePhysicalState(beforeRejected),"rejected restore mutated world");
  Require(world.Restore(start) && world.Restore(start),"repeated restore failed");
  std::cout << "PASS topology-restore exact-2000-ticks foreign-rejection repeated-load\n";
}

void Capacity() {
  PhysicsWorld world(Scene(),{3,128,128}); // Two statics plus one dynamic.
  const auto created=world.Spawn(Ground(31,-8));
  Require(created.status==SpawnStatus::Created,"capacity fixture spawn failed");
  const auto before=world.Capture();
  Require(world.Spawn(Ground(32,8)).status==SpawnStatus::Capacity,"capacity failure not reported");
  Require(world.SamePhysicalState(before),"capacity failure changed world");
  Require(world.Remove(created.body) && world.Spawn(Ground(32,8)).status==SpawnStatus::Created,"body capacity not reusable");
  std::cout << "PASS bounded-capacity atomic-refusal reuse\n";
}
void FutureTopology() {
  PhysicsWorld world(Scene());
  const auto removed=world.Spawn(Ground(41,-8));
  Require(removed.status==SpawnStatus::Created && world.Remove(removed.body),"future topology fixture");
  const auto emptyWithHistory=world.Capture();
  auto continueWithSpawn=[&]() {
    const auto body=world.Spawn(Ground(42,8));
    Require(body.status==SpawnStatus::Created,"future topology spawn");
    world.ApplyImpulse(body.body,{10,10,0});
    for (unsigned i=0; i<20; ++i) world.Tick();
  };
  continueWithSpawn();
  const auto expected=world.Capture();
  Require(world.Restore(emptyWithHistory),"empty topology restore");
  continueWithSpawn();
  Require(world.SamePhysicalState(expected),"future body IDs differ after restoring allocation history");
  std::cout << "PASS restored-allocation-history future-spawn\n";
}
void SlopesAndCapsule() {
  auto scene=Scene();
  scene->scene.placements.resize(1);
  const double angle=0.3;
  for (auto& p : scene->scene.models[0].mesh.vertices) p.y=p.x*std::tan(angle);
  PhysicsWorld world(scene);
  auto spawn=Ground(51);
  const auto box=world.Spawn(spawn);
  Require(box.status==SpawnStatus::Created,"box on supported slope rejected");
  const auto pose=Read(world,box.body).pose;
  Require(std::abs(pose.rotation.z-std::sin(angle/2))<1e-5,"body not aligned to support normal");
  spawn=Ground(52,3); spawn.maximumSlopeRadians=0.2;
  Require(world.Spawn(spawn).status==SpawnStatus::NoSupport,"slope above profile accepted");
  spawn=Ground(53,-4); spawn.body.shape=ShapeKind::Capsule; spawn.body.dimensions={0.335,0.705,0.335};
  spawn.supportMinimumY=-3; spawn.supportMaximumY=0;
  const auto capsule=world.Spawn(spawn);
  Require(capsule.status==SpawnStatus::Created,"capsule on supported slope rejected");
  Require(std::isfinite(Read(world,capsule.body).pose.position.y),"capsule unavailable");
  // Reject a bridge footprint extending beyond its supported edge even when
  // the center ray succeeds. This catches the common center-ray-only spawn.
  PhysicsWorld flat(Scene());
  spawn=Ground(54,2.8); spawn.supportMinimumY=4; spawn.supportMaximumY=6;
  Require(flat.Spawn(spawn).status==SpawnStatus::NoSupport,"center-supported overhang accepted");
  std::cout << "PASS slope-limit alignment capsule full-footprint\n";
}
}
int main() {
  try { SpawnAndHandles(); RestoreTopology(); Capacity(); FutureTopology(); SlopesAndCapsule(); return 0; }
  catch (const std::exception& error) { std::cerr << "physics-owner FAIL " << error.what() << '\n'; return 1; }
}
