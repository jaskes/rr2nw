#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* text) { if (!value) throw std::runtime_error(text); }
std::shared_ptr<WorldDefinition> Scene(Point3 offset) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="cylinder-occupancy-normal-depth-v1";
  scene->bounds={{offset.x-10,offset.y-10,offset.z-10},{offset.x+10,offset.y+10,offset.z+10}};
  StaticModel floor;
  constexpr unsigned width=33;
  for (unsigned x=0;x<width;++x) for (unsigned z=0;z<width;++z)
    floor.mesh.vertices.push_back({double(x)*.25-4,0,double(z)*.25-4});
  for (unsigned x=0;x+1<width;++x) for (unsigned z=0;z+1<width;++z) {
    const auto a=x*width+z,b=a+1,c=a+width,d=c+1;
    floor.mesh.triangles.push_back({a,b,c});
    floor.mesh.triangles.push_back({c,b,d});
  }
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement placement{};
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  placement.transform[0][3]=offset.x;
  placement.transform[1][3]=offset.y;
  placement.transform[2][3]=offset.z;
  scene->scene.placements.push_back(placement);
  return scene;
}
SpawnRequest Request(MotionKind kind,Point3 offset,double yaw,double penetration) {
  SpawnRequest request;
  request.body.unit=1;
  request.body.motion=kind;
  request.body.mass=1500;
  request.body.dimensions={1,.4,2};
  request.body.chassis.axles={{{.85,-.3,-1.5},.3,.16},{{.85,-.3,1.5},.3,.16}};
  request.mode=SpawnMode::Airborne;
  request.pose.rotation={0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
  // The positive-X rear tire is centered over a mesh vertex. At full droop
  // its analytical bottom is offset.y-penetration; the hull remains clear.
  const double x=.85*std::cos(yaw)-1.5*std::sin(yaw);
  const double z=-.85*std::sin(yaw)-1.5*std::cos(yaw);
  request.pose.position={offset.x-x,offset.y+1.05-penetration,offset.z-z};
  return request;
}
void Case(MotionKind kind,Point3 offset,double yaw) {
  PhysicsWorld world(Scene(offset));
  const auto request=Request(kind,offset,yaw,1e-6);
  const auto empty=world.Capture();
  const auto first=world.CheckPlacement(request),again=world.CheckPlacement(request);
  Require(first.status==SpawnStatus::Created && again.status==SpawnStatus::Created,
      "micrometre cylinder contact incorrectly classified as Occupied");
  Require(world.SamePhysicalState(empty) && world.UnitCount()==0,
      "cylinder placement query changed physical state");
  const auto spawned=world.Spawn(request);
  Require(spawned.status==SpawnStatus::Created && world.UnitCount()==1,
      "accepted cylinder contact failed to spawn");
  BodyState state;
  Require(world.Read(spawned.body,state),"cylinder spawn state missing");
  Require(state.pose.position.x==request.pose.position.x &&
      state.pose.position.y==request.pose.position.y && state.pose.position.z==request.pose.position.z,
      "cylinder occupancy correction moved the accepted pose");
  const auto occupied=world.Capture();
  Require(world.CheckPlacement(request).status==SpawnStatus::Created && world.SamePhysicalState(occupied),
      "cylinder placement did not ignore its own existing body");
  Require(world.Remove(spawned.body),"cylinder regression cleanup failed");

  const auto penetrating=Request(kind,offset,yaw,.01);
  const auto before=world.Capture();
  Require(world.CheckPlacement(penetrating).status==SpawnStatus::Occupied &&
      world.Spawn(penetrating).status==SpawnStatus::Occupied,
      "real ten-millimetre cylinder penetration was admitted");
  Require(world.SamePhysicalState(before) && world.UnitCount()==0,
      "rejected cylinder penetration changed physical state");
}
}

void CheckCylinderOccupancyDepth() {
  unsigned cases=0;
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
    for (const auto offset:{Point3{0,0,0},Point3{12,3,-12}})
      for (const double yaw:{0.0,1e-6,-2e-5,.3}) {
        Case(kind,offset,yaw);
        ++cases;
      }
  std::cout << "PASS cylinder occupancy normal-depth " << cases
            << " yaw/translation cases; 1um admitted, 10mm rejected, query/rejection state unchanged\n";
  // Proved horizontal floor. Sample quarter-grid seams in both wheel tracks.
  PhysicsWorld floor(Scene({0,0,0}));
  unsigned poses=0;
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
    for (double yaw:{0.,1e-6,-1e-6,1e-5,-1e-5,2e-5,-2e-5})
      for (double x:{0.,.0001,.000764,.001,.12}) for (double z:{0.,.00001,.0003,.001,.12}) {
        auto request=Request(kind,{},yaw,0);
        request.pose.position.x+=x;
        request.pose.position.z+=z;
        request.pose.position.y=99;
        request.mode=SpawnMode::Grounded;
        request.supportMinimumY=-.01;
        request.supportMaximumY=.01;
        request.maximumSupportGap=.001;
        const auto placed=floor.CheckPlacement(request);
        const auto spawned=floor.Spawn(request);
        Require(placed.status==SpawnStatus::Created&&spawned.status==SpawnStatus::Created,
            "failed to ground four wheels on a flat mesh");
        std::vector<WheelState> wheels;
        Require(floor.ReadWheels(spawned.body,wheels)&&wheels.size()==4,"missing first-frame wheel states");
        Require(std::abs(placed.pose.position.y-.9)<.001,"spawned chassis outside expected equilibrium height");
        for (const auto& wheel:wheels)
          Require(wheel.contact&&std::abs(wheel.suspensionLength-.3)<.001,"initial wheel unloaded or unsupported");
        Require(floor.Remove(spawned.body),"could not remove grounded chassis");
        ++poses;
      }
  std::cout << "PASS grounded four-wheel support on " << poses << " flat mesh seam poses\n";
}
