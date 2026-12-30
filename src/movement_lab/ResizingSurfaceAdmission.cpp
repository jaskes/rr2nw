#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void Ticks(PhysicsWorld& world,unsigned count) { while (count--) world.Tick(); }
std::shared_ptr<WorldDefinition> Scene(Point3 half={2,0,0.25}) {
  auto world=std::make_shared<WorldDefinition>();
  world->identity="resizing-surface-fixture-v1";
  world->bounds={{-50,-10,-50},{50,50,50}};
  StaticModel floor;
  floor.mesh.vertices={{-40,0,-40},{-40,0,40},{40,0,40},{40,0,-40}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  world->scene.models={floor};
  StaticPlacement placement{};
  for (unsigned a=0; a<3; ++a) placement.transform[a][a]=1;
  world->scene.placements.push_back(placement);
  world->boxSurfaces={{{{0,3,0},{}},half,100},{{{20,3,0},{}},half,100}};
  return world;
}
SpawnRequest Person() {
  SpawnRequest request;
  request.body.unit=1; request.body.motion=MotionKind::Character;
  request.body.shape=ShapeKind::Capsule; request.body.dimensions={0.335,0.705,0.335}; request.body.mass=80;
  request.mode=SpawnMode::Airborne; request.pose.position={0,3,0};
  return request;
}
void Door() {
  PhysicsWorld world(Scene());
  const auto first=world.SurfaceForBox(0),second=world.SurfaceForBox(1);
  Require(first && second && world.SurfaceForBox(2)==0,"box surface mapping failed");
  Require(world.Spawn(Person()).status==SpawnStatus::Created,"empty door blocks spawn");
  const auto before=world.Capture();
  BoxSurfaceUpdate close{first,{{0,3,0},{}},{2,2,0.25}};
  BoxSurfaceUpdate other{second,{{20,3,0},{}},{2,2,0.25}};
  Require(!world.TryResizeSurfaces({other,close}) && world.SamePhysicalState(before),"occupied batch partially committed");
  Require(world.Remove(world.Find(1)),"door occupant removal failed");
  Require(world.TryResizeSurfaces({close,other}),"clear doors failed to close");
  const auto changed=world.Capture();
  close.pose.position.y+=0.1;
  Require(!world.TryResizeSurfaces({close}) && world.SamePhysicalState(changed),"repeated call bypasses per-tick speed bound");
  Require(!world.MoveSurface(first,close.pose),"rigid move bypasses resize budget");
  world.Tick();
  const auto closed=world.Capture();
  Require(world.CheckPlacement(Person()).status==SpawnStatus::Occupied,"closed door not solid");
  BoxSurfaceUpdate open{first,{{0,3,0},{}},{2,0,0.25}};
  Require(world.TryResizeSurfaces({open}),"door did not become empty");
  Require(world.CheckPlacement(Person()).status==SpawnStatus::Created,"empty door leaves a collision slab");
  const auto empty=world.Capture();
  world.Tick();
  Require(world.Restore(closed) && world.SamePhysicalState(closed),"solid box shape restore failed");
  Require(world.CheckPlacement(Person()).status==SpawnStatus::Occupied,"restored closed door is empty");
  Require(world.Restore(empty) && world.SamePhysicalState(empty),"empty box shape restore failed");
  Require(world.CheckPlacement(Person()).status==SpawnStatus::Created,"restored empty door is solid");
  Require(!world.TryResizeSurfaces({close}),"restore lost resize tick budget");
  world.Tick();
  auto thin=open; thin.halfExtents.y=0.001;
  Require(world.TryResizeSurfaces({thin}) && world.CheckPlacement(Person()).status==SpawnStatus::Occupied,
      "positive thin box was incorrectly treated as empty");
  const auto saved=world.Capture();
  world.Tick(); world.Tick(); const auto expected=world.Capture();
  Require(world.Restore(saved),"resizing continuation restore failed"); world.Tick(); world.Tick();
  Require(world.SamePhysicalState(expected),"resizing continuation differs");
}
void Passenger() {
  auto definition=Scene({2,1,2});
  definition->boxSurfaces[0].pose.position.y=2;
  PhysicsWorld world(definition);
  const auto surface=world.SurfaceForBox(0);
  SpawnRequest request; request.body.unit=1;
  request.supportMinimumY=2.5; request.supportMaximumY=3.5;
  Require(world.Spawn(request).status==SpawnStatus::Created,"passenger spawn failed");
  Ticks(world,100);
  BodyState before; Require(world.Read(world.Find(1),before),"passenger unavailable");
  BoxSurfaceUpdate grow{surface,{{0,2.5,0},{}},{2,1.5,2}};
  const auto held=world.Capture();
  Require(!world.TryResizeSurfaces({grow}) && world.SamePhysicalState(held),"growth crushed passenger");
  BoxSurfaceUpdate shrink{surface,{{0,2.5,0},{}},{2,0.5,2}};
  Require(world.TryResizeSurfaces({shrink}),"subset shrink rejected resting passenger");
  Ticks(world,40);
  BodyState same; Require(world.Read(world.Find(1),same),"passenger unavailable after shrink");
  Require(std::abs(same.pose.position.y-before.pose.position.y)<0.01 && std::abs(same.linearVelocity.y)<0.01,
      "fixed top imparted resizing center velocity to passenger");
  BoxSurfaceUpdate vanish{surface,{{0,3,0},{}},{2,0,2}};
  Require(world.TryResizeSurfaces({vanish}),"loaded support could not disappear");
  Ticks(world,40);
  Require(world.Read(world.Find(1),same) && same.pose.position.y<1,"passenger stayed suspended over empty support");
}
void FoldedRotation() {
  auto scene=Scene({9,0,.25});
  scene->boxSurfaces[0].maximumPointSpeed=9.;
  PhysicsWorld world(scene);
  const auto surface=world.SurfaceForBox(0);
  const auto before=world.Capture();
  SurfaceAnimationFailure failure;
  Pose pose{{0,3,0},{0,std::sin(.1),0,std::cos(.1)}};
  Require(!world.TryAnimateSurfaces({{surface,pose}},{},&failure) &&
      failure.reason==SurfaceAnimationFailureReason::SpeedLimit && world.SamePhysicalState(before),
      "folded door exceeded tip speed");
  pose.rotation={0,std::sin(.01),0,std::cos(.01)};
  Require(world.MoveSurface(surface,pose),"safe turn of folded door refused");
  world.Tick();
  BodyState state;
  Require(world.ReadSurface(surface,state) && std::abs(state.pose.rotation.y-pose.rotation.y)<1e-6 &&
      world.TryResizeSurfaces({{surface,state.pose,{9,.1,.25}}}),"turned door could not unfold");
}
void Refusals() {
  PhysicsWorld world(Scene());
  const auto surface=world.SurfaceForBox(0);
  BoxSurfaceUpdate update{surface,{{0,3,0},{}},{2,2,0.25}};
  const auto before=world.Capture();
  Require(!world.TryResizeSurfaces({update,update}),"duplicate box update accepted");
  Require(!world.TryAnimateSurfaces({{surface,update.pose}},{update}),"mixed duplicate accepted");
  update.pose.rotation={0,std::sin(0.1),0,std::cos(0.1)};
  Require(!world.TryResizeSurfaces({update}),"resize changes orientation");
  update.pose.rotation={}; update.halfExtents.y=3;
  Require(!world.TryResizeSurfaces({update}),"cap speed limit ignored");
  update.halfExtents.y=-1;
  Require(!world.TryResizeSurfaces({update}),"negative box extent accepted");
  update.halfExtents.y=std::numeric_limits<double>::quiet_NaN();
  Require(!world.TryResizeSurfaces({update}) && world.SamePhysicalState(before),"invalid resize changed state");
  update.halfExtents.y=2;
  Require(!world.TryAnimateSurfaces({{world.SurfaceForPlacement(0),update.pose}},{update}) && world.SamePhysicalState(before),
      "invalid rigid part allowed partial resize");
  Require(world.MoveSurface(surface,update.pose),"box rigid target failed");
  const auto queued=world.Capture();
  Require(!world.TryResizeSurfaces({update}) && world.SamePhysicalState(queued),"resize overwrote queued rigid motion");
}
void FailureReasons() {
  using Reason=SurfaceAnimationFailureReason;
  PhysicsWorld world(Scene());
  const auto surface=world.SurfaceForBox(0);
  BoxSurfaceUpdate close{surface,{{0,3,0},{}},{2,2,0.25}};
  SurfaceAnimationFailure failure;
  Require(world.Spawn(Person()).status==SpawnStatus::Created,"failure reason fixture failed");
  const auto occupied=world.Capture();
  Require(!world.TryAnimateSurfaces({}, {close}, &failure) && failure.reason==Reason::Occupied &&
      failure.surface==surface && world.SamePhysicalState(occupied),"occupancy must allow an authored clock hold");
  Require(world.Remove(world.Find(1)),"failure reason fixture removal failed");
  auto tooFast=close; tooFast.halfExtents.y=3;
  Require(!world.TryAnimateSurfaces({}, {tooFast}, &failure) && failure.reason==Reason::SpeedLimit &&
      failure.surface==surface,"invalid authored speed was reported as occupancy");
  Require(!world.TryAnimateSurfaces({}, {close,close}, &failure) && failure.reason==Reason::Invalid,
      "duplicate animation command was reported as occupancy");
  Require(world.TryAnimateSurfaces({}, {close}, &failure) && failure.reason==Reason::None && failure.surface==0,
      "successful animation retained a stale refusal");
  auto definition=Scene(); definition->boxSurfaces.resize(1); definition->bounds.maximum.x=2.1;
  PhysicsWorld bounded(definition);
  close.surface=bounded.SurfaceForBox(0); close.pose.position.x=0.2;
  Require(!bounded.TryAnimateSurfaces({}, {close}, &failure) && failure.reason==Reason::OutOfBounds,
      "world boundary was reported as occupancy");
}
}
void CheckResizableSurfaces() {
  Door(); Passenger(); FoldedRotation(); Refusals(); FailureReasons();
  std::cout << "resizing-surfaces empty solid occupied-batch fixed-top gravity exact-restore PASS\n";
}
