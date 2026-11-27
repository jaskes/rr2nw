#include "PhysicsWorld.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
enum class Road { Flat, Lip, Ramp };
std::shared_ptr<WorldDefinition> Course(Road road) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="drum-drive-"+std::to_string(int(road));
  scene->bounds={{-25,-30,-20},{25,45,70}};
  StaticModel floor;
  for (int i=-40;i<=220;++i) {
    const double z=i*.25;
    double y=0;
    if (road==Road::Lip && z>=10 && z<=30) y=.25;
    if (road==Road::Ramp) y=std::clamp(std::min(z-10.,40.-z),0.,10.)*std::tan(.4363323129985824);
    floor.mesh.vertices.push_back({-15,y,z});
    floor.mesh.vertices.push_back({15,y,z});
    if (i==-40) continue;
    const auto j=std::uint32_t(floor.mesh.vertices.size()-4);
    floor.mesh.triangles.push_back({j,j+2,j+1});
    floor.mesh.triangles.push_back({j+1,j+2,j+3});
  }
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement place{};
  for (unsigned i=0;i<3;++i) place.transform[i][i]=1;
  scene->scene.placements.push_back(place);
  return scene;
}
SpawnRequest Vehicle() {
  SpawnRequest r;
  std::vector<Point3> hull;
  for (double x:{-1.,1.}) for (double y:{-.45,1.5}) for (double z:{-2.,2.}) hull.push_back({x,y,z});
  const std::array<SupportDrum,2> drums={{{-.05,-3.35,1.5,2.},{-.65,3.7,.9,1.}}};
  r.body.vehicleHull=PrepareVehicleHull({hull},drums);
  r.body.motion=MotionKind::Drum; r.body.shape=ShapeKind::VehicleHull;
  r.body.unit=1; r.body.mass=4000;
  r.supportMinimumY=-.1; r.supportMaximumY=.1;
  return r;
}
BodyState Read(PhysicsWorld& world) {
  BodyState s;
  Require(world.Read(world.Find(1),s),"lost drum vehicle");
  return s;
}
std::array<double,2> Rotation(PhysicsWorld& world) {
  std::array<double,2> result;
  Require(world.ReadDrumRotation(world.Find(1),result),"lost drum angles");
  return result;
}
void CheckRollingDistance(PhysicsWorld& world,std::array<double,2> initial,double distance,double tolerance) {
  const auto angle=Rotation(world);
  const auto rear=(angle[0]-initial[0])*1.5,front=(angle[1]-initial[1])*.9;
  if (std::abs(rear-distance)>=tolerance || std::abs(front-distance)>=tolerance)
    throw std::runtime_error("drum rolling distance expected="+std::to_string(distance)+
        " rear="+std::to_string(rear)+" front="+std::to_string(front));
}
void ExpectSupport(PhysicsWorld& world,SurfaceId expected) {
  std::array<DrumSupport,2> supports;
  Require(world.ReadDrumSupports(world.Find(1),supports),"lost native drum contacts");
  for (std::size_t i=0;i<supports.size();++i) {
    const auto& support=supports[i];
    if (support.lowestId!=expected || support.highestId!=expected)
      throw std::runtime_error("drum "+std::to_string(i)+" support at tick "+std::to_string(world.TickNumber())+
          " expected="+std::to_string(expected)+" observed="+std::to_string(support.lowestId)+
          ".."+std::to_string(support.highestId));
  }
}
void Traverse(Road road) {
  PhysicsWorld world(Course(road));
  auto r=Vehicle();
  const auto vehicle=world.Spawn(r);
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,6,0),"drum start failed");
  double highest=0;
  auto probe=r;
  probe.mode=SpawnMode::Airborne;
  unsigned tick=0;
  std::array<double,2> steadyAngles{};
  double steadyZ=0;
  for (;tick<420 && Read(world).pose.position.z<43;++tick) {
    world.Tick();
    const auto state=Read(world);
    const auto p=state.pose.position;
    const auto q=state.pose.rotation;
    if (road==Road::Flat && tick>=100 && tick<=150) {
      ExpectSupport(world,world.SurfaceForPlacement(0));
      if (tick==100) { steadyAngles=Rotation(world); steadyZ=p.z; }
      else CheckRollingDistance(world,steadyAngles,p.z-steadyZ,.005);
    }
    Require(1-2*(q.x*q.x+q.z*q.z)>.65 && std::abs(p.x)<3,"drum overturned or veered off the test road");
    highest=std::max(highest,p.y);
    // These test floors have no overhangs. A vertical lift by the contact
    // allowance minus the query skin must clear the entire native shape.
    probe.pose=state.pose;
    probe.pose.position.y+=.014;
    Require(world.CheckPlacement(probe).status==SpawnStatus::Created,"drum exceeded the terrain penetration allowance");
  }
  if (Read(world).pose.position.z<43) {
    const auto s=Read(world);
    std::cerr<<"road="<<int(road)<<" stopped x,y,z="<<s.pose.position.x<<','<<s.pose.position.y<<','<<s.pose.position.z
             <<" v="<<s.linearVelocity.x<<','<<s.linearVelocity.y<<','<<s.linearVelocity.z<<'\n';
    throw std::runtime_error("drum failed to traverse the road");
  }
  if (road==Road::Ramp) Require(highest>5.9,"drum missed the ramp summit");
  if (road==Road::Lip) Require(highest>1.78,"drum missed the raised road");
  Require(world.Drive(vehicle.body,0,0),"drum brake rejected");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto rest=Read(world);
  ExpectSupport(world,world.SurfaceForPlacement(0));
  Require(std::hypot(rest.linearVelocity.x,rest.linearVelocity.z)<.1,"drum failed to brake");
  std::cout<<"drum road="<<int(road)<<" ticks="<<tick<<" summit="<<highest<<" stop_z="<<rest.pose.position.z<<'\n';
}
void UnsupportedAndTurn() {
  PhysicsWorld world(Course(Road::Flat));
  auto r=Vehicle();
  r.mode=SpawnMode::Airborne;
  r.pose.position={0,25,0};
  auto vehicle=world.Spawn(r);
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,6,1),"air test rejected");
  for (unsigned i=0;i<20;++i) world.Tick();
  const auto air=Read(world);
  Require(Rotation(world)==std::array<double,2>{},"unsupported drums spun");
  ExpectSupport(world,0);
  Require(air.pose.position.y<25 && std::hypot(air.pose.position.x,air.pose.position.z)<1e-5 &&
      std::abs(air.angularVelocity.y)<1e-5,"drum accelerated without ground");
  Require(world.Remove(vehicle.body),"air cleanup failed");
  vehicle=world.Spawn(Vehicle());
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,0,1),"pivot refused");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto turned=Read(world);
  const auto pivotAngles=Rotation(world);
  Require(turned.angularVelocity.y>.4 && std::hypot(turned.pose.position.x,turned.pose.position.z)<.3,"failed drum pivot");
  const auto q=turned.pose.rotation;
  const Point3 forward{2*(q.w*q.y+q.x*q.z),0,1-2*(q.x*q.x+q.y*q.y)};
  Require(world.Drive(vehicle.body,-3,0),"reverse refused");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto p=Read(world).pose.position;
  const auto reversed=Rotation(world);
  Require(reversed[0]<pivotAngles[0]-2 && reversed[1]<pivotAngles[1]-3,"drums did not reverse");
  Require((p.x-turned.pose.position.x)*forward.x+(p.z-turned.pose.position.z)*forward.z < -3,"drum failed to reverse");
}
void MovingRoad() {
  auto scene=Course(Road::Flat);
  scene->scene.placements.front().kinematic=true;
  scene->scene.placements.front().maximumPointSpeed=4;
  PhysicsWorld world(scene);
  const auto surface=world.SurfaceForPlacement(0);
  auto r=Vehicle(); r.requiredSurface=surface;
  const auto vehicle=world.Spawn(r);
  Require(vehicle.status==SpawnStatus::Created && vehicle.surface==surface,"drum platform placement failed");
  for (unsigned i=1;i<=100;++i) {
    if (i==41) Require(world.Drive(vehicle.body,3,0),"drum platform drive refused");
    Pose road; road.position.x=.04*i; road.position.z=.01*i;
    Require(world.MoveSurface(surface,road),"moving road refused");
    world.Tick();
    const auto p=Read(world).pose.position;
    if (i>2) ExpectSupport(world,surface);
    Require(std::abs(p.x-road.position.x)<.15,"drum motor failed to follow platform velocity");
    CheckRollingDistance(world,{},p.z-road.position.z,.03);
    if (i<=40) Require(std::abs(p.z-road.position.z)<.06,"idle drum advanced on platform");
  }
  Require(Read(world).pose.position.z-1>3.2,"drum failed to drive relative to its moving road");
}
void UnitIsNotRoad() {
  PhysicsWorld world(Course(Road::Flat));
  SpawnRequest base;
  base.body.unit=2; base.body.dimensions={8,.3,8}; base.body.mass=1000000;
  base.supportMinimumY=-.1; base.supportMaximumY=.1;
  Require(world.Spawn(base).status==SpawnStatus::Created,"unit fixture failed");
  auto r=Vehicle();
  r.mode=SpawnMode::Airborne; r.pose.position.y=2.17;
  const auto vehicle=world.Spawn(r);
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,6,1),"unit fixture drum failed");
  for (unsigned i=0;i<120;++i) world.Tick();
  const auto s=Read(world);
  ExpectSupport(world,0);
  Require(s.pose.position.y>2.1 && std::hypot(s.pose.position.x,s.pose.position.z)<.1 &&
      std::abs(s.angularVelocity.y)<.02,"a Unit acted as a powered surface or lost solid contact");
}
void ParkedMotorIsolation() {
  const auto traverse=[](double parkedSpeed) {
    PhysicsWorld world(Course(Road::Lip));
    auto request=Vehicle();
    const auto moving=world.Spawn(request);
    request.body.unit=2;
    request.pose.position.x=10;
    request.body.drum.speed=parkedSpeed;
    Require(moving.status==SpawnStatus::Created && world.Spawn(request).status==SpawnStatus::Created &&
        world.Drive(moving.body,6,0),"remote parking fixture failed");
    std::vector<Point3> trace;
    for (unsigned i=0;i<240;++i) { world.Tick(); trace.push_back(Read(world).pose.position); }
    return trace;
  };
  const auto slow=traverse(4),fast=traverse(30);
  for (std::size_t i=0;i<slow.size();++i)
    Require(std::hypot(slow[i].x-fast[i].x,slow[i].y-fast[i].y,slow[i].z-fast[i].z)<1.e-7,
        "an idle vehicle's rated speed changed another roller's path");
}

void YieldAndBackAway() {
  PhysicsWorld world(Course(Road::Flat));
  auto spawn=world.Spawn(Vehicle());
  SpawnRequest neighbour;
  neighbour.body.unit=2; neighbour.body.mass=80; neighbour.body.dimensions={.45,.8,.45};
  neighbour.pose.position.z=9; neighbour.supportMinimumY=-.1; neighbour.supportMaximumY=.1;
  const auto other=world.Spawn(neighbour);
  Require(spawn.status==SpawnStatus::Created && other.status==SpawnStatus::Created &&
      world.Drive(spawn.body,6,0),"traffic fixture rejected");
  for (unsigned i=0;i<160;++i) world.Tick();
  BodyState held;
  Require(world.Read(other.body,held) && std::abs(held.pose.position.z-9)<.03,"drum pushed a lighter unit");
  const auto stopped=Read(world);
  Require(stopped.pose.position.z>2.5 && stopped.pose.position.z<4 &&
      std::abs(stopped.linearVelocity.z)<.1,"drum failed to yield before contact");
  Require(world.Drive(spawn.body,-3,0),"drum backing command refused");
  for (unsigned i=0;i<60;++i) world.Tick();
  Require(Read(world).pose.position.z<stopped.pose.position.z-2,"unit ahead prevented backing away");
}
void PivotBesideUnit() {
  PhysicsWorld world(Course(Road::Flat));
  const auto roller=world.Spawn(Vehicle());
  SpawnRequest neighbour;
  neighbour.body.unit=2; neighbour.body.mass=80; neighbour.body.dimensions={.4,.8,.4};
  neighbour.pose.position={3.4,0,-2}; neighbour.supportMinimumY=-.1; neighbour.supportMaximumY=.1;
  const auto other=world.Spawn(neighbour);
  Require(roller.status==SpawnStatus::Created && other.status==SpawnStatus::Created &&
      world.Drive(roller.body,0,-1),"side pivot fixture rejected");
  for (unsigned i=0;i<160;++i) world.Tick();
  const auto s=Read(world);
  const auto direction=RotateVector(s.pose.rotation,{0,0,1});
  BodyState beside;
  Require(direction.x<-.15,"unit outside the swept turn prevented steering");
  Require(world.Read(other.body,beside) && std::hypot(beside.pose.position.x-3.4,beside.pose.position.z+2)<.03 &&
      std::abs(s.angularVelocity.y)<.04,"drum failed to yield before swinging into a neighbour");
}
void RoadWithUprightFace() {
  auto scene=Course(Road::Flat);
  auto& mesh=scene->scene.models[0].mesh;
  const auto a=std::uint32_t(mesh.vertices.size());
  mesh.vertices.insert(mesh.vertices.end(),{{-8,0,8},{-8,.7,8},{8,.7,8},{8,0,8}});
  mesh.triangles.push_back({a,a+1,a+2}); mesh.triangles.push_back({a,a+2,a+3});
  PhysicsWorld world(scene);
  auto r=Vehicle();
  const auto spawn=world.Spawn(r);
  Require(spawn.status==SpawnStatus::Created,"road face setup failed");
  for (unsigned i=0;i<20;++i) world.Tick();
  const auto road=world.SurfaceForPlacement(0);
  ExpectSupport(world,road);
  double clearance=0; SurfaceId obstruction=0;
  Require(world.ChassisHullClearance(spawn.body,8,r.body.drum.slopeRadians,clearance,nullptr,&obstruction) &&
      obstruction==road && clearance>3 && clearance<4,"upright face on load-bearing road failed to block");
}
}
int main() {
  try {
    for (Road r:{Road::Flat,Road::Lip,Road::Ramp}) Traverse(r);
    UnsupportedAndTurn(); MovingRoad(); UnitIsNotRoad(); YieldAndBackAway(); PivotBesideUnit(); ParkedMotorIsolation(); RoadWithUprightFace();
    std::cout<<"drum-drive PASS\n"; return 0;
  }
  catch (const std::exception& e) { std::cerr<<"drum-drive FAIL "<<e.what()<<'\n'; return 1; }
}
