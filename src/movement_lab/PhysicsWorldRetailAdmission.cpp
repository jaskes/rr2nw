#include "PhysicsWorld.h"
#include "RetailAmphibians.h"
#include "LegacySceneGeometry.h"
#include "RecoveredDrawableSceneRuntime.h"
#include "RecoveredLevelRuntime.h"
#include "RecoveredLevelAssets.h"
#include "RecoveredSoftwareGraph.h"
#include "GameEntryRuntimeState.h"
#include "ZavShutdownState.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace rr2nw::physics;
using Clock=std::chrono::steady_clock;
void Require(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }
void Run(std::shared_ptr<const WorldDefinition> definition,unsigned count,unsigned mode,bool movingSurface=false) {
  PhysicsWorld world(definition);
  // Controller load on imported geometry; this is not a campaign route test.
  unsigned created=0,rejected=0;
  std::vector<BodyHandle> bodies;
  for (double x=128; x<definition->bounds.maximum.x-128 && created<count; x+=8)
    for (double z=-128; z>definition->bounds.minimum.z+128 && created<count; z-=8) {
      SpawnRequest request;
      request.body.unit=created+1;
      const bool large=created%5==0;
      request.body.dimensions=large ? Point3{2.5,1.5,3} : Point3{0.335,1.04,0.335};
      request.body.mass=large ? 5000 : 80;
      if (mode!=0 && !large) {
        request.body.shape=ShapeKind::Capsule;
        request.body.dimensions={0.335,0.705,0.335};
        request.body.motion=MotionKind::Character;
      }
      if (mode>=2 && large) {
        request.body.motion=(created/5)%2==0 ? MotionKind::Wheeled : MotionKind::Tracked;
        request.body.chassis.axles={{2.1,-1.3,-2.3},{2.1,-1.3,2.3}};
        request.body.chassis.wheelRadius=0.6;
      }
      request.pose.position={x,1000,z};
      request.supportMinimumY=40;
      request.supportMaximumY=1000;
      if (mode==3 && large && created%20<10) {
        request.body.motion=created%20==0 ? MotionKind::Hover : MotionKind::Plane;
        request.body.mass=1000;
        request.mode=SpawnMode::Airborne;
      }
      const auto result=world.Spawn(request);
      if (result.status!=SpawnStatus::Created) { ++rejected; continue; }
      ++created;
      bodies.push_back(result.body);
    }
  Require(created==count,"insufficient supported baseline placements");
  for (unsigned i=0; i<40; ++i) world.Tick();
  FlightIntent flight; flight.velocity={0,0,20};
  for (const auto body : bodies)
    if (!world.MoveCharacter(body,{0,0,3.5}) && !world.Drive(body,3.5,0) && !world.Fly(body,flight))
      Require(world.ApplyImpulse(body,{10,0,0}),"baseline impulse failed");
  const auto checkpoint=world.Capture();
  auto advance=[&](unsigned tick) {
    if (movingSurface) {
      Pose target; target.position={512+20*std::sin((tick+1)*0.025),1000,-512};
      Require(world.MoveSurface(world.SurfaceForPlacement(definition->scene.placements.size()-1),target),"retail moving surface command failed");
    }
    world.Tick();
  };
  std::vector<double> times;
  for (unsigned tick=0; tick<400; ++tick) {
    const auto before=Clock::now();
    advance(tick);
    times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-before).count());
  }
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"retail owner restore failed");
  for (unsigned tick=0; tick<400; ++tick) advance(tick);
  Require(world.SamePhysicalState(expected),"retail owner continuation differs");
  for (unsigned unit=1; unit<=created; ++unit) {
    BodyState state;
    Require(world.Read(world.Find(unit),state),"retail unit missing after restore");
    Require(state.pose.position.y>38,"retail baseline body fell through support");
  }
  std::sort(times.begin(),times.end());
  std::cout << "retail-owner PASS population=" << created << " controller_mode=" << mode << " candidate_refusals=" << rejected
            << " moving_surface=" << movingSurface
            << " ticks=400 restore=exact p95_ms=" << times[times.size()*95/100]
            << " p99_ms=" << times[times.size()*99/100] << '\n';
}
void WaterRun(std::shared_ptr<const WorldDefinition> definition) {
  Require(definition->scene.waterHeight.has_value(),"retail waterline missing");
  PhysicsWorld world(definition);
  SpawnRequest request;
  request.body.unit=9000; request.body.motion=MotionKind::Boat;
  request.body.dimensions={2,1,4}; request.body.mass=1000;
  request.mode=SpawnMode::Waterborne;
  bool found=false;
  for (double x=64; x<definition->bounds.maximum.x-64 && !found; x+=32)
    for (double z=-128; z>definition->bounds.minimum.z+64 && !found; z-=32) {
      found=true;
      for (double step=0; step<=48; step+=2) {
        request.pose.position={x,999,z+step};
        if (world.CheckPlacement(request).status!=SpawnStatus::Created) { found=false; break; }
      }
      if (found) request.pose.position={x,999,z};
    }
  Require(found,"no clear retail water course found");
  const auto created=world.Spawn(request);
  Require(created.status==SpawnStatus::Created,"retail boat placement failed");
  const auto start=request.pose.position;
  world.Drive(created.body,5,0);
  const auto saved=world.Capture();
  auto advance=[&]() {
    for (unsigned tick=0; tick<400; ++tick) {
      world.Tick();
      BodyState state; Require(world.Read(world.Find(9000),state),"retail boat disappeared");
      Require(std::abs(state.pose.position.y-(*definition->scene.waterHeight+0.5))<0.05,"retail boat lost water support");
    }
  };
  advance();
  BodyState finish; world.Read(created.body,finish);
  Require(finish.pose.position.z-start.z>35,"retail boat failed clear-course progress");
  const auto expected=world.Capture();
  Require(world.Restore(saved),"retail boat restore failed"); advance();
  Require(world.SamePhysicalState(expected),"retail boat continuation differs");
  std::cout << "retail-water PASS height=" << *definition->scene.waterHeight << " x=" << start.x << " z=" << start.z
            << " travelled=" << finish.pose.position.z-start.z << " ticks=400 restore=exact\n";
}
}
int main(int argc,char** argv) {
  if (argc<2 || argc>3 || (argc==3 && std::string(argv[2])!="--water" && std::string(argv[2])!="--amphibious" && std::string(argv[2])!="--surfaces")) {
    std::cerr << "expected retail Level directory [--water|--amphibious|--surfaces]\n"; return 1;
  }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); } } lifetime;
  try {
    if (!RecoveredSoftwareGraph_Initialize(nullptr)) throw std::runtime_error("graph initialization failed");
    GameEntry_UseRecoveredRuntime();
    if (!RecoveredLevelRuntime_Prepare(argv[1]) || !RecoveredLevelAssets_Initialize() || !RecoveredDrawableScene_Initialize())
      throw std::runtime_error("scene initialization failed");
    auto definition=std::make_shared<WorldDefinition>();
    definition->scene=ExportLegacySceneGeometry(*RecoveredDrawableScene_Get());
    const auto directory=std::filesystem::path(RecoveredLevelRuntime_Directory());
    definition->terrain=LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    definition->identity=directory.string();
    definition->bounds={{0,-4096,-double(definition->terrain.height)*definition->terrain.cellSize},
        {definition->terrain.width*definition->terrain.cellSize,4096,0}};
    if (argc==3 && std::string(argv[2])=="--surfaces") {
      // Compare the contact-prediction cost, with the same unit placements.
      for (unsigned count : {209u,418u}) Run(definition,count,2);
      StaticModel platform;
      platform.mesh.vertices={{-8,0,-8},{-8,0,8},{8,0,8},{8,0,-8}};
      platform.mesh.triangles={{0,1,2},{0,2,3}};
      StaticPlacement placement{};
      placement.model=unsigned(definition->scene.models.size()); placement.kinematic=true;
      for (unsigned axis=0; axis<3; ++axis) placement.transform[axis][axis]=1;
      placement.transform[0][3]=512; placement.transform[1][3]=1000; placement.transform[2][3]=-512;
      definition->scene.models.push_back(platform); definition->scene.placements.push_back(placement);
      for (unsigned count : {209u,418u}) Run(definition,count,2,true);
    }
    else if (argc==3 && std::string(argv[2])=="--amphibious") RunRetailAmphibians(definition);
    else if (argc==3) WaterRun(definition);
    else for (unsigned mode : {0u,1u,2u,3u}) for (unsigned count : {209u,418u}) Run(definition,count,mode);
    return 0;
  } catch (const std::exception& error) { std::cerr << "retail-owner FAIL " << error.what() << '\n'; return 1; }
}
