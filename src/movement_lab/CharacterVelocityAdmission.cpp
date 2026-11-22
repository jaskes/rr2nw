#include "PhysicsWorld.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace rr2nw::physics;
constexpr UnitId kPerson=9001;
constexpr double kRadius=.35,kHalfCylinder=.7,kHeight=kRadius+kHalfCylinder;

void Require(bool condition,const char* message) {
  if (!condition) throw std::runtime_error(std::string("character velocity: ")+message);
}
bool Exact(Point3 a,Point3 b) { return a.x==b.x && a.y==b.y && a.z==b.z; }
double Horizontal(Point3 v) { return std::hypot(v.x,v.z); }
BodyState Read(const PhysicsWorld& world) {
  BodyState state;
  Require(world.Read(world.Find(kPerson),state),"body missing");
  return state;
}
void Box(WorldDefinition& world,Point3 center,Point3 half) {
  StaticModel model;
  for (unsigned i=0;i<8;++i)
    model.mesh.vertices.push_back({center.x+(i&1 ? half.x : -half.x),
        center.y+(i&2 ? half.y : -half.y),center.z+(i&4 ? half.z : -half.z)});
  model.mesh.triangles={{0,2,1},{1,2,3},{4,5,6},{5,7,6},{0,4,2},{2,4,6},
      {1,3,5},{3,7,5},{0,1,4},{1,5,4},{2,6,3},{3,6,7}};
  StaticPlacement placement{};
  placement.model=static_cast<std::uint32_t>(world.scene.models.size());
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  world.scene.models.push_back(std::move(model));
  world.scene.placements.push_back(placement);
}
std::shared_ptr<WorldDefinition> Scene(bool step) {
  auto world=std::make_shared<WorldDefinition>();
  world->identity=step ? "character-observed-step" : "character-observed-wall";
  world->bounds={{-30,-5,-10},{30,20,10}};
  Box(*world,{0,-.5,0},{20,.5,8});
  if (step) Box(*world,{2,.1,0},{2,.1,3}); // Top .2, extending x=0..4.
  else Box(*world,{4,2,0},{.1,2,4}); // Front face x=3.9, too high to step.
  return world;
}
void Spawn(PhysicsWorld& world,double x) {
  SpawnRequest request;
  request.body.unit=kPerson;
  request.body.motion=MotionKind::Character;
  request.body.shape=ShapeKind::Capsule;
  request.body.dimensions={kRadius,kHalfCylinder,kRadius};
  request.body.mass=85;
  request.body.character={3.5,14,.6981317007977318,.3,.2};
  request.pose.position={x,4,0};
  request.supportMinimumY=-.01; request.supportMaximumY=.01;
  Require(world.Spawn(request).status==SpawnStatus::Created,"spawn failed");
  Require(Exact(Read(world).linearVelocity,{0,0,0}),"spawn invented a completed motion sample");
}
BodyState Tick(PhysicsWorld& world) {
  const auto before=Read(world);
  world.Tick();
  const auto after=Read(world);
  const Point3 expected{(after.pose.position.x-before.pose.position.x)/PhysicsWorld::TickSeconds,
      (after.pose.position.y-before.pose.position.y)/PhysicsWorld::TickSeconds,
      (after.pose.position.z-before.pose.position.z)/PhysicsWorld::TickSeconds};
  Require(std::isfinite(after.linearVelocity.x) && std::isfinite(after.linearVelocity.y) &&
      std::isfinite(after.linearVelocity.z),"published nonfinite velocity");
  Require(std::abs(after.linearVelocity.x-expected.x)<=1e-9 &&
      std::abs(after.linearVelocity.y-expected.y)<=1e-9 &&
      std::abs(after.linearVelocity.z-expected.z)<=1e-9,
      "published velocity is not the whole completed tick displacement");
  return after;
}
void WallRestoreAndImpulse() {
  PhysicsWorld world(Scene(false));
  Spawn(world,-6);
  Require(world.MoveCharacter(world.Find(kPerson),{3.5,0,0}),"drive rejected");
  for (unsigned i=0;i<40;++i) Tick(world);
  const auto walking=Read(world);
  Require(walking.linearVelocity.x>3.4,"straight measured motion never reached speed");
  const auto checkpoint=world.Capture(); // Nonzero published sample must survive restore.
  const auto advance=[&]() {
    for (unsigned i=0;i<120;++i) {
      const auto state=Tick(world); // Original command remains held throughout.
      Require(state.pose.position.x<=3.9-kRadius+.0105,"body crossed wall");
      if (i>=80) {
        Require(state.pose.position.x>=3.9-kRadius-.05,"body stopped short of wall");
        Require(Horizontal(state.linearVelocity)<.01,"wall-blocked published velocity reports motion");
      }
    }
  };
  advance();
  const auto stopped=Read(world);
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"walking restore rejected");
  Require(Exact(Read(world).linearVelocity,walking.linearVelocity),"restore lost nonzero saved published velocity");
  advance();
  Require(Exact(Read(world).linearVelocity,stopped.linearVelocity) && world.SamePhysicalState(expected),
      "wall replay differs, including published sample");

  Require(world.MoveCharacter(world.Find(kPerson),{-3.5,0,0}),"wall reverse rejected");
  const auto reversing=Tick(world);
  std::cout << "character-reverse first_tick_vx=" << reversing.linearVelocity.x << '\n';
  Require(reversing.linearVelocity.x<-.1,"wall stores fictitious speed that delays reversing");
  Require(world.Restore(expected),"restore after reverse rejected");

  Require(world.MoveCharacter(world.Find(kPerson),{0,0,0}),"stop rejected");
  const auto beforeImpulse=Read(world);
  Require(world.ApplyImpulse(world.Find(kPerson),{0,170,0}),"impulse rejected");
  const auto pending=Read(world);
  Require(Exact(pending.linearVelocity,beforeImpulse.linearVelocity) &&
      Exact(pending.pose.position,beforeImpulse.pose.position),"impulse rewrote completed motion sample before tick");
  const auto pendingSnapshot=world.Capture();
  const auto jumped=Tick(world);
  Require(jumped.linearVelocity.y>.1 && jumped.pose.position.y>pending.pose.position.y,
      "impulse had no actual upward displacement on next tick");
  const auto jumpedSnapshot=world.Capture();
  Require(world.Restore(pendingSnapshot),"pending impulse restore rejected");
  Require(Exact(Read(world).linearVelocity,pending.linearVelocity),"pending impulse restore changed old published sample");
  const auto repeated=Tick(world);
  Require(Exact(repeated.linearVelocity,jumped.linearVelocity) && world.SamePhysicalState(jumpedSnapshot),
      "pending impulse replay changed published sample or control state");
}
void StepWithoutLaunch() {
  PhysicsWorld world(Scene(true));
  Spawn(world,-2);
  Require(world.MoveCharacter(world.Find(kPerson),{3.5,0,0}),"step drive rejected");
  bool climbed=false;
  double maximumObservedRise=0;
  for (unsigned i=0;i<100;++i) {
    const auto state=Tick(world);
    maximumObservedRise=(std::max)(maximumObservedRise,state.linearVelocity.y);
    Require(state.pose.position.y<=kHeight+.2+.02,"stair motion launched body above support");
    if (state.pose.position.x>.8 && std::abs(state.pose.position.y-(kHeight+.2))<.02) {
      climbed=true;
      break;
    }
  }
  Require(climbed && maximumObservedRise>.5,"fixture did not exercise a measured vertical step correction");
  Require(world.MoveCharacter(world.Find(kPerson),{0,0,0}),"step stop rejected");
  for (unsigned i=0;i<40;++i) {
    const auto state=Tick(world);
    Require(state.pose.position.x<3.5 && std::abs(state.pose.position.y-(kHeight+.2))<.02,
        "observed stair correction was fed back as ballistic momentum");
  }
  Require(std::abs(Read(world).linearVelocity.y)<.01,"stationary step kept observed vertical motion");
}

void JumpUnderCeiling() {
  auto scene=Scene(false);
  const double ceiling=2*kHeight+.5;
  Box(*scene,{-6,ceiling+.2,0},{2,.2,2});
  PhysicsWorld world(scene);
  Spawn(world,-6);
  for (unsigned i=0;i<5;++i) Tick(world);
  const auto floor=Read(world).pose.position.y;
  Require(world.ApplyImpulse(world.Find(kPerson),{0,85*7,0}),"jump impulse rejected");
  unsigned ceilingTick=0,fallTick=0;
  for (unsigned tick=1;tick<=80;++tick) {
    const auto state=Tick(world);
    const double top=state.pose.position.y+kHeight;
    Require(top<=ceiling+.01,"jump crossed ceiling");
    if (!ceilingTick && top>=ceiling-.03) ceilingTick=tick;
    if (ceilingTick && !fallTick && state.linearVelocity.y<-.08) fallTick=tick;
  }
  Require(ceilingTick && fallTick>=ceilingTick && fallTick<=ceilingTick+2,
          "character retained upward velocity against the ceiling");
  Require(std::abs(Read(world).pose.position.y-floor)<.01,"jump failed to return to floor");
}
} // namespace

void CheckCharacterVelocities() {
  WallRestoreAndImpulse();
  StepWithoutLaunch();
  JumpUnderCeiling();
  std::cout << "character-velocity PASS spawn-zero drive wall restore-exact impulse-timing stair-no-launch ceiling\n";
}
