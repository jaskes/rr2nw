#include "RetailAmphibians.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
SpawnRequest Profile(MotionKind kind) {
  SpawnRequest request;
  request.body.unit=1; request.body.motion=kind; request.body.swim.enabled=true;
  request.mode=SpawnMode::Airborne;
  request.pose.rotation={0,std::sqrt(0.5),0,std::sqrt(0.5)};
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule; request.body.dimensions={0.335,0.705,0.335}; request.body.mass=80;
  } else {
    request.body.dimensions={1,0.4,2}; request.body.mass=1500;
    request.body.chassis.wheelRadius=0.3;
    request.body.chassis.axles={{0.85,-0.3,-1.5},{0.85,-0.3,1.5}};
  }
  return request;
}
Point3 FindCourse(PhysicsWorld& world,const WorldDefinition& definition) {
  const double water=*definition.scene.waterHeight,cell=definition.terrain.cellSize;
  for (unsigned row=16; row+16<definition.terrain.height; row+=4)
    for (unsigned column=16; column+16<definition.terrain.width; column+=4) {
      const double x=column*cell,z=-double(row)*cell;
      double first=0,last=0;
      SampleTerrainHeight(definition.terrain,x,z,first);
      SampleTerrainHeight(definition.terrain,x+8*cell,z,last);
      if (first>=water-4 || last<=water+4) continue;
      bool clear=true;
      double previous=first;
      for (double offset=0; offset<=8*cell && clear; offset+=2) {
        double height=0; SampleTerrainHeight(definition.terrain,x+offset,z,height);
        if (height<previous-1e-6 || height-previous>0.8+1e-6) { clear=false; break; }
        previous=height;
        for (const auto kind : {MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
          auto request=Profile(kind);
          request.pose.position={x+offset,(std::max)(water-2,height+2),z};
          if (world.CheckPlacement(request).status!=SpawnStatus::Created) { clear=false; break; }
        }
      }
      if (clear) return {x,water-2,z};
    }
  throw std::runtime_error("no clear moderate retail shore course found");
}
}
void RunRetailAmphibians(std::shared_ptr<const rr2nw::physics::WorldDefinition> definition) {
  using namespace rr2nw::physics;
  Require(definition->scene.waterHeight.has_value(),"retail swimming waterline missing");
  PhysicsWorld probe(definition);
  const auto start=FindCourse(probe,*definition);
  const double length=8*definition->terrain.cellSize;
  std::cout << "retail-shore course x=" << start.x << " z=" << start.z << " length=" << length
            << " water=" << *definition->scene.waterHeight << '\n';
  for (const auto kind : {MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(definition);
    auto request=Profile(kind); request.pose.position=start;
    const auto spawned=world.Spawn(request);
    Require(spawned.status==SpawnStatus::Created,"retail amphibian spawn failed");
    const auto saved=world.Capture();
    auto exercise=[&]() {
      const auto body=world.Find(1);
      unsigned ticks=0;
      for (const int direction : {1,-1}) {
        if (kind==MotionKind::Character) world.MoveCharacter(body,{direction*4.0,0,0});
        else world.Drive(body,direction*4.0,0);
        bool arrived=false;
        BodyState previous; world.Read(body,previous);
        for (unsigned i=0; i<2400; ++i) {
          world.Tick(); ++ticks;
          BodyState state; bool swimming=false;
          Require(world.Read(body,state) && world.ReadSwimming(body,swimming),"retail amphibian unavailable");
          Require(std::hypot(state.pose.position.x-previous.pose.position.x,state.pose.position.y-previous.pose.position.y)<0.3,
              "retail shore motion has a position jump");
          previous=state;
          arrived=direction>0 ? state.pose.position.x>=start.x+length && !swimming : state.pose.position.x<=start.x && swimming;
          if (arrived) break;
        }
        if (!arrived) std::cerr << "retail-shore stalled kind=" << int(kind) << " direction=" << direction
            << " x=" << previous.pose.position.x << " y=" << previous.pose.position.y << " z=" << previous.pose.position.z << '\n';
        Require(arrived,"retail amphibian did not complete shore transition");
      }
      return ticks;
    };
    const auto ticks=exercise(); const auto expected=world.Capture();
    Require(world.Restore(saved),"retail shore restore failed");
    Require(exercise()==ticks && world.SamePhysicalState(expected),"retail shore replay differs");
    std::cout << "retail-amphibian PASS kind=" << int(kind) << " ticks=" << ticks << " shore=both-directions restore=exact\n";
  }
}
