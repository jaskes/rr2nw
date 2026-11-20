#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
constexpr double pi=3.14159265358979323846;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
std::shared_ptr<WorldDefinition> Scene(bool wall=false) {
  auto result=std::make_shared<WorldDefinition>();
  result->identity="flight-fixture-v1";
  result->bounds={{-1200,-10,-1200},{1200,1200,1200}};
  StaticModel floor;
  floor.mesh.vertices={{-1000,0,-1000},{-1000,0,1000},{1000,0,1000},{1000,0,-1000}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  result->scene.models.push_back(floor);
  if (wall) {
    StaticModel barrier;
    barrier.mesh.vertices={{-100,0,20},{100,0,20},{100,1000,20},{-100,1000,20}};
    barrier.mesh.triangles={{0,2,1},{0,3,2}};
    result->scene.models.push_back(barrier);
  }
  for (unsigned i=0; i<result->scene.models.size(); ++i) {
    StaticPlacement placement{}; placement.model=i;
    for (unsigned axis=0; axis<3; ++axis) placement.transform[axis][axis]=1;
    result->scene.placements.push_back(placement);
  }
  return result;
}
SpawnRequest Aircraft(UnitId unit,MotionKind kind,double x=0) {
  SpawnRequest request;
  request.body.unit=unit; request.body.motion=kind;
  request.body.dimensions={1,0.5,2}; request.body.mass=1000;
  request.mode=SpawnMode::Airborne; request.pose.position={x,20,0};
  return request;
}
BodyState Read(PhysicsWorld& world,BodyHandle handle) {
  BodyState state; Require(world.Read(handle,state),"aircraft handle unavailable"); return state;
}
void Ticks(PhysicsWorld& world,unsigned count) { while (count--) world.Tick(); }
void Hover() {
  PhysicsWorld world(Scene());
  const auto aircraft=world.Spawn(Aircraft(1,MotionKind::Hover));
  Require(aircraft.status==SpawnStatus::Created,"hover spawn failed");
  Ticks(world,2000);
  Require(std::abs(Read(world,aircraft.body).pose.position.y-20)<0.02,"hover lost altitude at rest");
  FlightIntent intent; intent.velocity={0,3,8};
  Require(world.Fly(aircraft.body,intent),"hover command rejected");
  Ticks(world,80);
  const auto moving=Read(world,aircraft.body);
  Require(moving.pose.position.y>24 && moving.pose.position.z>12,"hover failed climb/forward motion");
  intent.velocity={0,0,0};
  world.Fly(aircraft.body,intent); Ticks(world,80);
  Require(std::hypot(Read(world,aircraft.body).linearVelocity.y,Read(world,aircraft.body).linearVelocity.z)<0.01,"hover failed to brake");
  intent.attitude={0,std::sin(pi/4),0,std::cos(pi/4)};
  world.Fly(aircraft.body,intent);
  for (unsigned i=0; i<160; ++i) {
    world.Tick();
    Require(std::abs(Read(world,aircraft.body).angularVelocity.y)<1.59,"aircraft ignores turn-rate limit");
  }
  const auto turned=Read(world,aircraft.body);
  Require(std::abs(turned.pose.rotation.y-std::sin(pi/4))<0.01,"hover attitude target not reached");
  const auto unchanged=world.Capture();
  intent.velocity.x=std::numeric_limits<double>::quiet_NaN();
  Require(!world.Fly(aircraft.body,intent) && world.SamePhysicalState(unchanged),"invalid flight command changes state");
  intent.velocity={0,0,-200};
  world.Fly(aircraft.body,intent); Ticks(world,80);
  const auto reversing=Read(world,aircraft.body);
  Require(reversing.linearVelocity.x<-14 && reversing.linearVelocity.x>-15.1,"hover reverse limit or local frame is wrong");
  std::cout << "PASS hover hold-2000-ticks climb brake attitude reverse command-validation\n";
}
void Plane() {
  PhysicsWorld world(Scene());
  auto request=Aircraft(2,MotionKind::Plane);
  request.body.flight.gravity=6;
  const auto stalled=world.Spawn(request);
  request.body.unit=3; request.pose.position.x=10;
  const auto flying=world.Spawn(request);
  request.body.unit=4; request.pose.position.x=-10;
  const auto slow=world.Spawn(request);
  Require(stalled.status==SpawnStatus::Created && flying.status==SpawnStatus::Created && slow.status==SpawnStatus::Created,"plane spawn failed");
  FlightIntent climb; climb.velocity={0,30,0};
  world.Fly(stalled.body,climb);
  climb.velocity.z=5; world.Fly(slow.body,climb);
  FlightIntent cruise; cruise.velocity={0,0,20};
  world.Fly(flying.body,cruise);
  Ticks(world,20);
  Require(Read(world,stalled.body).pose.position.y<19.5,"stationary plane can hover with vertical input");
  Ticks(world,100);
  Require(Read(world,slow.body).pose.position.y<15,"sub-stall plane defeats gravity using climb command");
  const auto before=Read(world,flying.body);
  Require(before.pose.position.z>50 && before.pose.position.y>19,"plane cannot establish level flight");
  Ticks(world,80);
  const auto after=Read(world,flying.body);
  Require(std::abs(after.pose.position.y-before.pose.position.y)<0.03,"plane cannot hold height at flying speed");
  cruise.powered=false; world.Fly(flying.body,cruise); Ticks(world,20);
  Require(Read(world,flying.body).pose.position.y<after.pose.position.y-0.5,"unpowered plane retains lift controller");
  std::cout << "PASS plane minimum-speed-lift no-stationary-or-slow-hover profile-gravity power-off\n";
}
void CollisionAndRestore() {
  for (const auto kind : {MotionKind::Hover,MotionKind::Plane}) {
    PhysicsWorld world(Scene(true));
    const auto aircraft=world.Spawn(Aircraft(10,kind));
    Require(aircraft.status==SpawnStatus::Created,"flight collision fixture spawn");
    FlightIntent intent; intent.velocity={0,0,30};
    world.Fly(aircraft.body,intent);
    for (unsigned i=0; i<100; ++i) {
      world.Tick();
      Require(Read(world,aircraft.body).pose.position.z<18.01,"flight controller crossed solid wall");
    }
    Require(Read(world,aircraft.body).pose.position.z>17.9,"aircraft never reached test wall");
    const auto saved=world.Capture();
    Ticks(world,200);
    const auto expected=world.Capture();
    Require(world.Remove(aircraft.body) && world.Restore(saved),"aircraft topology restore failed");
    Ticks(world,200);
    Require(world.SamePhysicalState(expected),"flight contact continuation differs after restore");
  }
  std::cout << "PASS hover-and-plane wall-contact topology-restore\n";
}
void Contacts() {
  PhysicsWorld wall(Scene(true));
  const auto fast=wall.Spawn(Aircraft(20,MotionKind::Hover));
  Require(fast.status==SpawnStatus::Created && wall.ApplyImpulse(fast.body,{0,0,500000}),"fast flight impulse fixture failed");
  for (unsigned i=0; i<80; ++i) {
    wall.Tick();
    Require(Read(wall,fast.body).pose.position.z<18.01,"fast aircraft tunnels through wall");
  }
  PhysicsWorld world(Scene());
  auto first=Aircraft(21,MotionKind::Hover); first.pose.position.z=-10;
  auto second=Aircraft(22,MotionKind::Hover); second.pose.position.z=10; second.pose.rotation={0,1,0,0};
  const auto a=world.Spawn(first),b=world.Spawn(second);
  Require(a.status==SpawnStatus::Created && b.status==SpawnStatus::Created,"opposing flight fixture failed");
  FlightIntent forward; forward.velocity={0,0,10};
  world.Fly(a.body,forward); forward.attitude=second.pose.rotation; world.Fly(b.body,forward);
  for (unsigned i=0; i<160; ++i) {
    world.Tick();
    const auto left=Read(world,a.body),right=Read(world,b.body);
    const auto gap=right.pose.position.z-left.pose.position.z;
    if (gap<=3.995) std::cerr << "flight-contact tick=" << i << " separation=" << gap
        << " q1=" << left.pose.rotation.x << ',' << left.pose.rotation.y << ',' << left.pose.rotation.z << ',' << left.pose.rotation.w
        << " q2=" << right.pose.rotation.x << ',' << right.pose.rotation.y << ',' << right.pose.rotation.z << ',' << right.pose.rotation.w << '\n';
    Require(gap>3.995,"opposing aircraft overlap");
  }
  std::cout << "PASS flight fast-wall-ccd opposing-aircraft-contact\n";
}
}
int main() {
  try { Hover(); Plane(); CollisionAndRestore(); Contacts(); return 0; }
  catch (const std::exception& e) { std::cerr << "flight FAIL " << e.what() << '\n'; return 1; }
}
