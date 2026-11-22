#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
std::shared_ptr<WorldDefinition> Scene() {
  auto definition=std::make_shared<WorldDefinition>();
  definition->identity="character-support-readback";
  definition->bounds={{-20,-5,-20},{20,30,20}};
  for (const double y:{0.0,3.0}) {
    StaticModel model;
    const double width=y==0 ? 10 : 3;
    model.mesh.vertices={{-width,y,-width},{-width,y,width},{width,y,width},{width,y,-width}};
    model.mesh.triangles={{0,1,2},{0,2,3}};
    StaticPlacement placement{};
    placement.model=static_cast<unsigned>(definition->scene.models.size());
    for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
    definition->scene.models.push_back(std::move(model));
    definition->scene.placements.push_back(placement);
  }
  return definition;
}
void BridgeSupport(const CharacterSupport& support,SurfaceId bridge) {
  Require(support.grounded&&support.surface==bridge,"character lost actual bridge support identity");
  Require(std::abs(support.point.y-3)<1e-5&&support.normal.y>.999,
      "support point/normal does not describe the actual bridge plane");
  Require(support.velocity.x==0&&support.velocity.y==0&&support.velocity.z==0,
      "static support acquired a velocity");
}
}

void CheckCharacterSupportReadback() {
  PhysicsWorld world(Scene());
  SpawnRequest request;
  request.body.unit=7001; request.body.profile=1001;
  request.body.shape=ShapeKind::Capsule; request.body.motion=MotionKind::Character;
  request.body.dimensions={.35,.7,.35}; request.body.mass=85;
  request.pose.position={0,20,0};
  request.supportMinimumY=2.9; request.supportMaximumY=3.1;
  request.requiredSurface=world.SurfaceForPlacement(1);
  const auto grounded=world.Spawn(request);
  Require(grounded.status==SpawnStatus::Created,"support readback bridge spawn failed");
  for (unsigned i=0;i<8;++i) world.Tick();
  const auto before=world.Capture();
  CharacterSupport support;
  BodyDefinition actual;
  Require(world.ReadDefinition(grounded.body,actual)&&actual.unit==request.body.unit&&
      actual.profile==1001&&actual.motion==MotionKind::Character&&
      actual.dimensions.x==.35&&actual.dimensions.y==.7&&actual.mass==85,
      "read definition did not return the admitted body profile");
  Require(world.ReadCharacterSupport(grounded.body,support),"character support readback refused");
  BridgeSupport(support,request.requiredSurface);
  Require(world.SamePhysicalState(before),"support/definition readback mutated the world");

  auto falling=request;
  falling.body.unit=7002; falling.mode=SpawnMode::Airborne;
  falling.pose.position={6,10,0}; falling.requiredSurface=0;
  const auto air=world.Spawn(falling);
  Require(air.status==SpawnStatus::Created,"airborne support fixture failed");
  world.Tick();
  Require(world.ReadCharacterSupport(air.body,support)&&!support.grounded&&support.surface==0,
      "airborne character falsely reported ground support");
  auto rigid=falling;
  rigid.body.unit=7003; rigid.body.motion=MotionKind::Rigid; rigid.pose.position.x=-6;
  const auto box=world.Spawn(rigid);
  Require(box.status==SpawnStatus::Created&&!world.ReadCharacterSupport(box.body,support),
      "non-character admitted by character support query");

  const auto saved=world.Capture();
  Require(world.Restore(saved),"support readback restore failed");
  Require(!world.ReadDefinition(grounded.body,actual)&&!world.ReadCharacterSupport(grounded.body,support),
      "support/definition readback accepted a stale generation");
  const auto restored=world.Find(request.body.unit);
  Require(world.ReadCharacterSupport(restored,support),"restored character support unavailable");
  BridgeSupport(support,request.requiredSurface);
  Require(world.SamePhysicalState(saved),"restored support readback changed physical state");
  Require(world.Remove(restored)&&!world.ReadCharacterSupport(restored,support)&&
      !world.ReadDefinition(restored,actual),"removed character accepted by readback");
  std::cout << "PASS character support readback bridge-layer airborne stale-generation restore read-only\n";
}
