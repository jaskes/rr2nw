#include "WheeledPathFollower.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
void Require(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
void Run() {
  auto def=std::make_shared<WorldDefinition>();
  def->bounds={{-40,-5,-40},{40,30,40}};
  def->identity="wheeled-path";
  def->boxSurfaces={{{{0,-.5,0},{}},{25,.5,25},1},{{{0,2,7},{}},{8,2,.4},1}};
  PhysicsWorld world(def);
  SpawnRequest r;
  r.body.unit=1; r.body.motion=MotionKind::Wheeled; r.body.mass=1450;
  r.body.dimensions={.8,.45,1.5};
  r.body.chassis.axles={{{.9,-.25,-1},.45,.2},{{.9,-.25,1},.45,.2}};
  r.pose.position={0,7,0}; r.supportMinimumY=-1; r.supportMaximumY=1;
  const auto spawn=world.Spawn(r);
  Require(spawn.status==SpawnStatus::Created,"fixture spawn");
  const auto floor=world.SurfaceForBox(0),wall=world.SurfaceForBox(1);
  BodyState state;
  Require(world.Read(spawn.body,state),"missing car");
  const auto start=state.pose.position;
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(spawn.body,wheels) && wheels.size()==4,"initial wheel sample");
  for (const auto& w:wheels) Require(w.contact && w.surface==floor,"initial wheel support identity");
  double clearance=0;
  Require(world.ChassisHullClearance(spawn.body,12,.61,clearance) && std::abs(clearance-5.1)<.02,
      "forward sweep missed the wall");
  Require(world.ChassisHullClearance(spawn.body,-12,.61,clearance) && clearance==12,"wall blocked backing away");
  const auto saved=world.Capture();
  const auto run=[&](std::vector<WheelPathPoint> path,WheelFollowStatus expected) {
    WheeledPathFollower follow(world,world.Find(1),std::move(path),4);
    for (unsigned i=0;i<1200;++i) {
      const auto status=follow.Update();
      const auto next=follow.Next();
      Require(follow.Update()==status && follow.Next()==next,"duplicate update advanced waypoint");
      if (status!=WheelFollowStatus::Driving) {
        if (status!=expected) {
          world.Read(world.Find(1),state);
          std::cerr<<"unexpected path result tick="<<i<<" waypoint="<<next<<" actual="<<int(status)
                   <<" expected="<<int(expected)<<" x="<<state.pose.position.x<<" z="<<state.pose.position.z<<'\n';
        }
        Require(status==expected,"unexpected path status"); return;
      }
      world.Tick();
    }
    throw std::runtime_error("wheel follower timeout");
  };
  run({{start,.2,.2,wall}},WheelFollowStatus::Stalled);
  Require(world.Read(spawn.body,state) && std::hypot(state.pose.position.x,state.pose.position.z)<.1,"wrong-layer drift");
  Require(world.Restore(saved),"restore for wall");
  run({{{0,start.y,15},.45,.35,floor}},WheelFollowStatus::Stalled);
  Require(world.Read(world.Find(1),state) && state.pose.position.z>3 && state.pose.position.z<4.95 &&
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.2,"vehicle failed to stop before the wall");
  std::cout<<"wheel-wall remaining_hull_gap="<<5.1-state.pose.position.z<<'\n';
  Require(world.Restore(saved),"restore for open course");
  run({{{0,start.y,-6},.8,.35,floor},{{-4,start.y,-10},.5,.35,floor}},WheelFollowStatus::Arrived);
  Require(world.Read(world.Find(1),state) && std::hypot(state.pose.position.x+4,state.pose.position.z+10)<.51 &&
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)<=.15,"premature final waypoint");
  Require(world.Restore(saved),"restore for cyclic course");
  const std::vector<WheelPathPoint> patrol{{start,.55,.35,floor},{{0,start.y,-6},.55,.35,floor},
      {{0,start.y,-14},.55,.35,floor}};
  for (WheelPathTraversal invalid: {WheelPathTraversal{3,0},WheelPathTraversal{1,2}}) {
    WheeledPathFollower bad(world,world.Find(1),patrol,4,invalid);
    Require(bad.Update()==WheelFollowStatus::Invalid,"invalid traversal accepted");
  }
  WheeledPathFollower loop(world,world.Find(1),patrol,4,{1,0});
  for (std::size_t expected:{1u,2u,0u,1u,2u,0u}) {
    Require(loop.Next()==expected,"cyclic path selected the wrong node");
    unsigned frames=0;
    while (loop.Next()==expected && frames++<600) {
      Require(loop.Update()==WheelFollowStatus::Driving,"cyclic course stopped");
      if (loop.Next()!=expected) {
        Require(world.Read(world.Find(1),state) && std::hypot(state.pose.position.x,
            state.pose.position.z-patrol[expected].center.z)<=patrol[expected].radius,"cyclic waypoint skipped");
      }
      world.Tick();
    }
    Require(loop.Next()!=expected,"cyclic leg timed out");
  }
  Require(world.Remove(world.Find(1)),"tracked course setup failed");
  r.body.motion=MotionKind::Tracked;
  const auto tracked=world.Spawn(r);
  Require(tracked.status==SpawnStatus::Created,"tracked spawn failed");
  run({{start,.2,.2,0,true}},WheelFollowStatus::Stalled); // Platform is not terrain.
  run({{{-8,start.y,-3},.6,.35,floor},{{-2,start.y,-10},.5,.35,floor}},WheelFollowStatus::Arrived);
  Require(world.Read(tracked.body,state) && std::hypot(state.pose.position.x+2,state.pose.position.z+10)<=.5 &&
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)<=.15,"tracked turn missed final waypoint");
}
}
int main() {
  try { Run(); std::cout<<"wheeled-path PASS\n"; return 0; }
  catch (const std::exception& e) { std::cerr<<"wheeled-path FAIL "<<e.what()<<'\n'; return 1; }
}
