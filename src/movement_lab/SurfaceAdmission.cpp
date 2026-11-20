#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

void CheckResizableSurfaces();
void CheckResizableSurfaceReview();
namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void Ticks(PhysicsWorld& world,unsigned count) { while (count--) world.Tick(); }
BodyState Read(PhysicsWorld& world,UnitId unit) {
  BodyState state; Require(world.Read(world.Find(unit),state),"unit unavailable"); return state;
}
std::shared_ptr<WorldDefinition> Scene(bool wall=false) {
  auto world=std::make_shared<WorldDefinition>();
  world->identity="moving-surface-fixture-v1";
  world->bounds={{-50,-10,-50},{50,50,50}};
  StaticModel floor,platform;
  floor.mesh.vertices={{-40,0,-40},{-40,0,40},{40,0,40},{40,0,-40}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  platform.mesh.vertices=wall ? std::vector<Point3>{{0,0,-8},{0,8,-8},{0,8,8},{0,0,8}} :
      std::vector<Point3>{{-8,0,-8},{-8,0,8},{8,0,8},{8,0,-8}};
  platform.mesh.triangles=floor.mesh.triangles;
  world->scene.models={floor,platform};
  for (unsigned i=0; i<2; ++i) {
    StaticPlacement placement{};
    placement.model=i; placement.kinematic=i==1;
    for (unsigned a=0; a<3; ++a) placement.transform[a][a]=1;
    placement.transform[1][3]=i==1 && !wall ? 2 : 0;
    world->scene.placements.push_back(placement);
  }
  return world;
}
SpawnRequest Unit(MotionKind kind,double height=2) {
  SpawnRequest request;
  request.body.unit=1; request.body.motion=kind;
  request.supportMinimumY=height-1; request.supportMaximumY=height+1;
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule; request.body.dimensions={0.335,0.705,0.335}; request.body.mass=80;
  } else if (kind==MotionKind::Wheeled || kind==MotionKind::Tracked) {
    request.body.dimensions={1,0.4,2}; request.body.mass=1500;
    request.body.chassis.wheelRadius=0.3;
    request.body.chassis.axles={{0.85,-0.3,-1.5},{0.85,-0.3,1.5}};
  }
  return request;
}
void Platform(MotionKind kind) {
  PhysicsWorld world(Scene());
  const auto surface=world.SurfaceForPlacement(1);
  const auto spawn=world.Spawn(Unit(kind));
  Require(surface!=0 && spawn.status==SpawnStatus::Created && spawn.surface==surface,"moving support spawn failed");
  Ticks(world,80);
  const auto initial=Read(world,1);
  const auto saved=world.Capture();
  auto exercise=[&]() {
    for (unsigned tick=1; tick<=160; ++tick) {
      Pose pose; pose.position={tick*0.025,2+tick*0.00625,0};
      Require(world.MoveSurface(surface,pose),"platform target rejected");
      world.Tick();
      const auto state=Read(world,1);
      Require(std::abs(state.pose.position.y-initial.pose.position.y-tick*0.00625)<0.05,"unit loses moving support height");
    }
  };
  exercise();
  const auto final=Read(world,1); const auto expected=world.Capture();
  std::cout << "platform kind=" << int(kind) << " dx=" << final.pose.position.x-initial.pose.position.x
            << " dy=" << final.pose.position.y-initial.pose.position.y << '\n';
  Require(std::abs(final.pose.position.x-initial.pose.position.x-4)<0.15,"platform does not carry unit");
  Require(world.Restore(saved),"moving support restore failed"); exercise();
  Require(world.SamePhysicalState(expected),"moving support continuation differs");
  Pose next; next.position={4.025,3.00625,0};
  Require(world.MoveSurface(surface,next),"queued target rejected");
  const auto pending=world.Capture(); world.Tick(); const auto after=world.Capture();
  Require(world.Restore(pending),"queued surface target restore failed"); world.Tick();
  Require(world.SamePhysicalState(after),"queued surface target not restored");
  Ticks(world,80);
  BodyState stopped; Require(world.ReadSurface(surface,stopped),"surface state unavailable");
  Require(std::abs(stopped.pose.position.x-next.position.x)<0.00001 && stopped.linearVelocity.x==0,
      "uncommanded surface keeps moving");
}
void Refusals() {
  PhysicsWorld world(Scene());
  const auto saved=world.Capture();
  Pose target; target.position={0,2,0};
  Require(!world.MoveSurface(0,target) && !world.MoveSurface(world.SurfaceForPlacement(0),target),"static or invalid surface moved");
  target.position.x=3;
  Require(!world.MoveSurface(world.SurfaceForPlacement(1),target),"surface speed limit ignored");
  target.position.x=0; target.rotation={0,1,0,0};
  Require(!world.MoveSurface(world.SurfaceForPlacement(1),target),"surface angular speed limit ignored");
  target.rotation={}; target.position.x=std::numeric_limits<double>::quiet_NaN();
  Require(!world.MoveSurface(world.SurfaceForPlacement(1),target) && world.SamePhysicalState(saved),"rejected surface command changed state");
}
void MovingWall(MotionKind kind,double speed=1) {
  auto definition=Scene(true); definition->scene.placements[1].maximumPointSpeed=speed;
  PhysicsWorld world(definition);
  auto request=Unit(kind,0); request.pose.position.x=3;
  Require(world.Spawn(request).status==SpawnStatus::Created,"wall fixture spawn failed");
  for (unsigned tick=1; tick<=unsigned(6/(speed*0.025))+1; ++tick) {
    Pose target; target.position={tick*speed*0.025,0,0};
    Require(world.MoveSurface(world.SurfaceForPlacement(1),target),"wall command rejected");
    world.Tick();
    const double radius=request.body.dimensions.x;
    const auto position=Read(world,1).pose.position;
    if (position.x<target.position.x+radius-0.01)
      std::cerr << "wall kind=" << int(kind) << " tick=" << tick << " x=" << position.x
                << " target=" << target.position.x << " y=" << position.y << '\n';
    Require(position.x>=target.position.x+radius-0.01,"moving wall crossed unit");
  }
}
void RotatingPlatform() {
  PhysicsWorld world(Scene());
  auto request=Unit(MotionKind::Character); request.pose.position.x=3;
  Require(world.Spawn(request).status==SpawnStatus::Created,"rotating support spawn failed");
  Ticks(world,40);
  for (unsigned tick=1; tick<=160; ++tick) {
    const double angle=tick*1.5707963267948966/160;
    Pose target; target.position={0,2,0}; target.rotation={0,std::sin(angle/2),0,std::cos(angle/2)};
    Require(world.MoveSurface(world.SurfaceForPlacement(1),target),"rotating support command rejected");
    world.Tick();
  }
  const auto position=Read(world,1).pose.position;
  Require(std::hypot(position.x,position.z+3)<0.15,"rotating support loses its passenger");
}
void RotatingWall() {
  auto definition=Scene(true); definition->scene.placements[1].maximumPointSpeed=100;
  PhysicsWorld world(definition);
  auto request=Unit(MotionKind::Character,0); request.pose.position={3,0,3};
  Require(world.Spawn(request).status==SpawnStatus::Created,"rotating wall fixture failed");
  Ticks(world,40);
  bool blocked=false;
  for (unsigned tick=1; tick<=10; ++tick) {
    const double angle=tick*0.15; // Six rad/s, comparable to retail machinery.
    Pose target; target.rotation={0,std::sin(angle/2),0,std::cos(angle/2)};
    const auto before=world.Capture();
    if (!world.MoveSurface(world.SurfaceForPlacement(1),target)) {
      Require(world.SamePhysicalState(before),"blocked rotation changed world state");
      Require(world.Remove(world.Find(1)) && world.MoveSurface(world.SurfaceForPlacement(1),target),"clear rotation failed to resume");
      world.Tick(); blocked=true; break;
    }
    world.Tick();
    const auto position=Read(world,1).pose.position;
    const double gap=position.x*std::cos(angle)-position.z*std::sin(angle);
    if (gap<request.body.dimensions.x-0.01) std::cerr << "rotating-wall tick=" << tick << " gap=" << gap << '\n';
    Require(gap>=request.body.dimensions.x-0.01,"rotating wall crossed character");
  }
  Require(blocked,"occupied rotating sweep was not stopped");
}
void AngledWall() {
  auto definition=Scene(true);
  auto& placement=definition->scene.placements[1];
  const double angle=0.7853981633974483;
  placement.transform[0][0]=placement.transform[2][2]=std::cos(angle);
  placement.transform[0][2]=std::sin(angle); placement.transform[2][0]=-std::sin(angle);
  placement.maximumPointSpeed=100;
  PhysicsWorld world(definition);
  auto request=Unit(MotionKind::Character,0); request.pose.position={3,0,0};
  Require(world.Spawn(request).status==SpawnStatus::Created,"angled-wall empty-AABB fixture failed");
  const auto before=world.Capture();
  Pose target; target.rotation={0,std::sin((angle+0.1)/2),0,std::cos((angle+0.1)/2)};
  Require(!world.MoveSurface(world.SurfaceForPlacement(1),target) && world.SamePhysicalState(before),
      "empty space in current AABB bypasses rotating occupancy guard");
}
}
int main() {
  try {
    CheckResizableSurfaces();
    CheckResizableSurfaceReview();
    Refusals();
    for (auto kind : {MotionKind::Rigid,MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) Platform(kind);
    MovingWall(MotionKind::Rigid); MovingWall(MotionKind::Character);
    MovingWall(MotionKind::Rigid,18); MovingWall(MotionKind::Character,18);
    MovingWall(MotionKind::Rigid,100); MovingWall(MotionKind::Character,100);
    RotatingPlatform(); RotatingWall(); AngledWall();
    std::cout << "PASS moving-surfaces carry stop push command-refusal exact-restore\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << "surface FAIL " << error.what() << '\n'; return 1; }
}
