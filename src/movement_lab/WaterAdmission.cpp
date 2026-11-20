#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void Ticks(PhysicsWorld& world,unsigned count) { while (count--) world.Tick(); }
BodyState Read(PhysicsWorld& world,BodyHandle handle) {
  BodyState state; Require(world.Read(handle,state),"boat handle unavailable"); return state;
}
std::shared_ptr<WorldDefinition> Lake() {
  auto world=std::make_shared<WorldDefinition>();
  world->identity="water-fixture-v1";
  world->bounds={{0,-10,-256},{256,100,0}};
  world->terrain.width=world->terrain.height=16;
  world->terrain.cellSize=16; world->terrain.heightRatio=1.0/16;
  world->terrain.samples.resize(256,0);
  for (unsigned row=0; row<16; ++row) for (unsigned x=8; x<16; ++x)
    world->terrain.samples[row*16+x]=x<10 ? 4 : 8;
  world->scene.waterHeight=5;
  StaticModel bridge;
  bridge.mesh.vertices={{70,8,-140},{70,8,-110},{90,8,-110},{90,8,-140}};
  bridge.mesh.triangles={{0,1,2},{0,2,3}};
  world->scene.models.push_back(bridge);
  StaticPlacement placement{};
  for (unsigned axis=0; axis<3; ++axis) placement.transform[axis][axis]=1;
  world->scene.placements.push_back(placement);
  return world;
}
SpawnRequest Boat(UnitId unit,double x=64,double z=-128) {
  SpawnRequest request;
  request.body.unit=unit; request.body.motion=MotionKind::Boat;
  request.body.dimensions={2,1,4}; request.body.mass=1000;
  request.mode=SpawnMode::Waterborne; request.pose.position={x,99,z};
  return request;
}
void TerrainSampling() {
  LegacyTerrain terrain;
  terrain.width=terrain.height=2; terrain.cellSize=2; terrain.heightRatio=0.5;
  terrain.samples={0,10,20,40};
  double height=0;
  Require(SampleTerrainHeight(terrain,1.5,-0.5,height) && height==15,"terrain sample uses wrong first triangle");
  Require(SampleTerrainHeight(terrain,0.5,-1.5,height) && height==20,"terrain sample uses wrong second triangle");
  Require(SampleTerrainHeight(terrain,4,-4,height) && height==0,"terrain terminal seam differs from mesh");
  Require(!SampleTerrainHeight(terrain,4.01,-4,height),"terrain sample wraps world position");
  std::cout << "PASS water-terrain-depth exact-triangles finite-boundary\n";
}
void Placement() {
  PhysicsWorld world(Lake());
  const auto boat=world.Spawn(Boat(1));
  Require(boat.status==SpawnStatus::Created && std::abs(Read(world,boat.body).pose.position.y-5.5)<0.001,"boat spawn ignores draft/water surface");
  const auto before=world.Capture();
  const auto same=world.CheckPlacement(Boat(1));
  Require(same.status==SpawnStatus::Created && same.pose.position.y==5.5,"placement query does not ignore own body");
  Require(world.CheckPlacement(Boat(2)).status==SpawnStatus::Occupied,"placement query ignores another unit");
  Require(world.Spawn(Boat(2)).status==SpawnStatus::Occupied,"overlapping boat spawn accepted");
  Require(world.Spawn(Boat(3,190)).status==SpawnStatus::NoSupport,"boat spawned underneath dry terrain");
  auto shallow=Boat(4,136); shallow.body.boat.minimumDepth=1.5;
  Require(world.Spawn(shallow).status==SpawnStatus::NoSupport,"boat with insufficient depth accepted");
  auto edge=Boat(5,1);
  Require(world.Spawn(edge).status==SpawnStatus::NoSupport,"boat footprint beyond water coverage accepted");
  auto invalid=Boat(6,30); invalid.body.boat.draft=3;
  Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"invalid boat draft accepted");
  Require(world.SamePhysicalState(before),"failed water placement changes state");
  Require(world.Spawn(Boat(7,80)).status==SpawnStatus::Created,"bridge incorrectly removes water below it");
  auto dry=Lake(); dry->scene.waterHeight.reset();
  PhysicsWorld noWater(dry);
  Require(noWater.Spawn(Boat(8)).status==SpawnStatus::NoSupport,"waterborne spawn without water accepted");
  std::cout << "PASS waterborne-spawn draft shallow dry bridge occupied atomic-refusal\n";
}
void MotionAndRestore() {
  PhysicsWorld world(Lake());
  const auto boat=world.Spawn(Boat(10));
  Require(boat.status==SpawnStatus::Created,"boat motion fixture spawn");
  for (unsigned i=0; i<400; ++i) {
    world.Tick();
    Require(std::abs(Read(world,boat.body).pose.position.y-5.5)<0.02,"boat spawn requires visible settling");
  }
  world.Drive(boat.body,5,0); Ticks(world,120);
  const auto forward=Read(world,boat.body);
  std::cout << "boat-forward dz=" << forward.pose.position.z+128 << " y=" << forward.pose.position.y << '\n';
  Require(forward.pose.position.z>-118,"boat fails forward propulsion");
  world.Drive(boat.body,0,0); Ticks(world,120);
  const auto stopped=Read(world,boat.body);
  Require(std::hypot(stopped.linearVelocity.x,stopped.linearVelocity.z)<0.02,"boat fails to brake");
  world.Drive(boat.body,-2,0); Ticks(world,120);
  Require(Read(world,boat.body).pose.position.z<stopped.pose.position.z-3,"boat fails reverse propulsion");
  world.Drive(boat.body,0,1); Ticks(world,80);
  Require(Read(world,boat.body).pose.rotation.y>0.2,"boat cannot turn through water");
  world.Drive(boat.body,4,0);
  const auto saved=world.Capture();
  Ticks(world,120);
  const auto expected=world.Capture();
  Require(world.Remove(boat.body) && world.Restore(saved),"boat topology restore failed");
  Ticks(world,120);
  Require(world.SamePhysicalState(expected),"boat continuation differs after restore");
  const auto final=Read(world,world.Find(10));
  Require(std::abs(final.pose.position.y-5.5)<0.5,"boat lost flotation during manoeuvres");
  std::cout << "PASS boat float drive brake reverse turn topology-restore\n";
}
void OpposingBoats() {
  PhysicsWorld world(Lake());
  auto request=Boat(20,64,-96);
  const auto a=world.Spawn(request);
  request.body.unit=21; request.pose.position.z=-64; request.pose.rotation={0,1,0,0};
  const auto b=world.Spawn(request);
  Require(a.status==SpawnStatus::Created && b.status==SpawnStatus::Created,"opposing boat fixture failed");
  world.Drive(a.body,6,0); world.Drive(b.body,6,0);
  for (unsigned i=0; i<240; ++i) {
    world.Tick();
    const auto first=Read(world,a.body),second=Read(world,b.body);
    Require(second.pose.position.z-first.pose.position.z>7.99,"opposing boats overlap");
    Require(std::abs(first.pose.position.y-5.5)<0.2 && std::abs(second.pose.position.y-5.5)<0.2,"boat climbs another hull");
  }
  std::cout << "PASS boat opposing-contact no-hull-climbing\n";
}
}
int main() {
  try { TerrainSampling(); Placement(); MotionAndRestore(); OpposingBoats(); return 0; }
  catch (const std::exception& e) { std::cerr << "water FAIL " << e.what() << '\n'; return 1; }
}
