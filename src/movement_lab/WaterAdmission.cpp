#include "PhysicsWorld.h"
#include "WaterFollower.h"
#include "GroundVehicleFollower.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <array>
#include <string_view>
#include <vector>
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
  Require(world.PlacementClearOfLevel(Boat(2)),"occupied berth was reported as a level obstruction");
  Require(world.Spawn(Boat(2)).status==SpawnStatus::Occupied,"overlapping boat spawn accepted");
  Require(world.Spawn(Boat(3,190)).status==SpawnStatus::NoSupport,"boat spawned underneath dry terrain");
  auto shallow=Boat(4,136); shallow.body.boat.minimumDepth=1.5;
  Require(world.Spawn(shallow).status==SpawnStatus::NoSupport,"boat with insufficient depth accepted");
  Require(!world.PlacementClearOfLevel(shallow),"shallow water incorrectly counted as a free berth");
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
void DrySuperstructure() {
  PhysicsWorld world(Lake());
  std::array<double,2> speeds{};
  std::array<BodyHandle,2> boats{};
  for (unsigned i=0;i<boats.size();++i) {
    auto request=Boat(i+1,30+20*i,-180);
    std::vector<Point3> hull,mast;
    for (double x:{-1.5,1.5}) for (double z:{-4.,4.}) for (double y:{-.1,1.}) hull.push_back({x,y,z});
    for (double x:{-.1,.1}) for (double z:{-.1,.1}) for (double y:{1.,i ? 9. : 1.5}) mast.push_back({x,y,z});
    request.body.shape=ShapeKind::VehicleHull;
    request.body.vehicleHull=PrepareVehicleHull({hull,mast});
    request.body.boat.draft=.3;
    request.body.mass=1000*DisplacementAtDraft(*request.body.vehicleHull,.3).volume;
    const auto spawn=world.Spawn(request);
    Require(spawn.status==SpawnStatus::Created,"mast comparison spawn");
    boats[i]=spawn.body;
  }
  for (unsigned tick=0;tick<240;++tick) {
    for (const auto handle:boats) Require(world.Drive(handle,4,0),"mast comparison helm");
    world.Tick();
  }
  for (unsigned i=0;i<boats.size();++i) {
    const auto state=Read(world,boats[i]);
    Require(RotateVector(state.pose.rotation,{0,1,0}).y>.99,"mast comparison lost level trim");
    speeds[i]=state.linearVelocity.z;
  }
  std::cout<<"dry mast forward speed_mps="<<speeds[0]<<','<<speeds[1]<<'\n';
  Require(speeds[0]>3 && speeds[1]>3,"boats did not reach cruising speed");
  Require(std::abs(speeds[0]-speeds[1])<.1,"a taller dry mast slowed the same immersed hull");
}
void FlaredHull() {
  PhysicsWorld world(Lake());
  auto request=Boat(1);
  request.body.shape=ShapeKind::VehicleHull;
  std::vector<Point3> hull,mast;
  for (double y:{-1.,.6}) for (double z:{-2.,2.}) for (double side:{-1.,1.})
    hull.push_back({side*(y<0 ? .4 : 1.4),y,z});
  for (double x:{-.15,.15}) for (double z:{-.15,.15}) for (double y:{.6,4.}) mast.push_back({x,y,z});
  request.body.boat.draft=.75; request.body.boat.minimumDepth=1;
  // Use the same ballast location as the ship importer before testing the
  // helm. An unballasted slender mast is a different stability experiment.
  const auto wet=DisplacementAtDraft(*PrepareVehicleHull({hull,mast}),request.body.boat.draft);
  const double ballastY=wet.center.y-.04*request.body.boat.draft;
  for (auto* part:{&hull,&mast}) for (auto& p:*part) p.y-=ballastY;
  request.body.vehicleHull=PrepareVehicleHull({hull,mast});
  request.body.mass=1000*wet.volume;
  const auto boat=world.Spawn(request);
  Require(boat.status==SpawnStatus::Created,"compound boat refused");
  for (unsigned i=0;i<300;++i) world.Tick();
  const auto pose=Read(world,boat.body).pose;
  Require(std::abs(pose.position.y-(5.25+ballastY))<.015 && RotateVector(pose.rotation,{0,1,0}).y>.999,
      "compound buoyancy did not balance at its actual draft");
  const Point3 farBank{99,0,-128};
  constexpr double east=1.5707963267948966;
  Require(world.ClearWaterLeg(boat.body,farBank,farBank,east) &&
      !world.ClearWaterLeg(boat.body,pose.position,farBank,east),"mast crossed the bridge between two free berths");
  Require(!world.ClearWaterLeg(boat.body,pose.position,farBank,east,0,{},WaterObstacles::LevelOnly),
      "waterway survey missed the bridge between the two berths");
  Require(world.ClearWaterLeg(boat.body,pose.position,farBank,east,2),"submerged hull did not clear the bridge");
  Require(!world.ClearWaterLeg(boat.body,pose.position,farBank,east,5),"immersed keel passed through the bed");
  Require(!world.SetBoatImmersion(boat.body,2),"surface vessel accepted ballast");
  request.body.boat.submersible=true;
  PhysicsWorld channel(Lake());
  const auto sub=channel.Spawn(request);
  Require(sub.status==SpawnStatus::Created && channel.SetBoatImmersion(sub.body,2),"submarine refused immersion");
  Ticks(channel,30);
  const auto diving=channel.Capture();
  Ticks(channel,340);
  BoatTrim trim;
  Require(channel.ReadBoatTrim(sub.body,trim) && std::abs(trim.immersion-2)<.04,"submarine failed to hold depth");
  const auto submerged=channel.Capture();
  Require(channel.Restore(diving),"could not restore dive");
  Ticks(channel,340);
  Require(channel.SamePhysicalState(submerged),"dive continuation diverged");
  Require(channel.SetBoatImmersion(channel.Find(1),0),"submarine refused surfacing");
  Ticks(channel,360);
  Require(channel.ReadBoatTrim(channel.Find(1),trim) && std::abs(trim.immersion)<.04,"submarine failed to surface");
  std::cout<<"PASS compound-ship waterline from displaced volume\n";

  const auto cross=[&](PhysicsWorld& water,BodyHandle handle,bool dives) {
    using namespace rr2nw::navigation;
    WaterFollower pilot;
    bool passedBridge=false;
    double deepest=0;
    for (auto destination:{farBank,Point3{110,0,-128}}) {
      VehiclePathPoint goal{destination,.2,.5};
      unsigned tick=0;
      for (;tick<3600;++tick) {
        const auto status=pilot.Update(water,handle,goal,5);
        if (status==VehicleFollowStatus::Arrived) break;
        Require(status==VehicleFollowStatus::Driving,"pilot could not negotiate bridge");
        water.Tick();
        BoatTrim depth;
        Require(water.ReadBoatTrim(handle,depth),"lost pilot trim");
        deepest=(std::max)(deepest,depth.immersion);
        const auto state=Read(water,handle);
        if (RotateVector(state.pose.rotation,{0,1,0}).y<=.99) {
          std::cerr<<"heel on passage dives="<<dives<<" tick="<<tick<<" pos="<<state.pose.position.x<<","
                   <<state.pose.position.y<<","<<state.pose.position.z<<" depth="<<depth.immersion<<'\n';
          throw std::runtime_error("hull heeled into bridge");
        }
        if (state.pose.position.x>=75 && state.pose.position.x<=85) {
          Require(dives ? depth.immersion>1.20 : std::abs(state.pose.position.z+125)>15,
              "pilot crossed the bridge without clearance");
          passedBridge=true;
        }
      }
      Require(tick<3600,"pilot did not reach destination");
    }
    BoatTrim end;
    Require(passedBridge && water.ReadBoatTrim(handle,end) && std::abs(end.immersion)<.1 &&
        (dives ? deepest>1.20 : deepest<.1),"pilot did not complete the expected water passage");
  };
  cross(world,boat.body,false);
  cross(channel,channel.Find(1),true);
  std::cout<<"PASS sailing around bridge and submarine diving under bridge\n";
}
void OccupiedPassage() {
  using namespace rr2nw::navigation;
  PhysicsWorld lake(Lake());
  const auto boat=lake.Spawn(Boat(1,50,-85));
  const auto moored=lake.Spawn(Boat(2,50,-65));
  Require(boat.status==SpawnStatus::Created && moored.status==SpawnStatus::Created,"occupied passage setup failed");
  const auto start=Read(lake,boat.body).pose.position;
  const auto occupied=Read(lake,moored.body).pose.position;
  const Point3 beyond{50,start.y,-45};
  const Bounds channel{{40,0,-95},{60,15,-35}};
  Require(lake.MovingSurfaceBounds(channel).empty() && lake.PassageObstacleBounds(channel,boat.body.unit).size()==1,
      "channel watch did not isolate the occupied berth");
  Require(lake.ClearWaterLeg(boat.body,start,start,0) && lake.ClearWaterLeg(boat.body,beyond,beyond,0),
      "pilot rejected its own hull or the free berth");
  Require(!lake.ClearWaterLeg(boat.body,occupied,occupied,0) && !lake.ClearWaterLeg(boat.body,start,beyond,0),
      "pilot admitted a course through a moored hull");
  Require(lake.ClearWaterLeg(boat.body,start,occupied,0,0,{},WaterObstacles::LevelOnly),
      "a moored hull closed the underlying waterway");
  WaterFollower pilot;
  PhysicsWorld receiver(lake.Definition());
  std::optional<WaterFollower> restored;
  for (unsigned tick=0;tick<2400;++tick) {
    if (tick==25) {
      BoatTrim trim;
      Require(receiver.Restore(lake.Capture()) && receiver.ReadBoatTrim(receiver.Find(boat.body.unit),trim),
          "could not load the occupied waterway");
      archive::Writer out; pilot.WriteState(out);
      const auto bytes=out.Seal();
      auto in=archive::Reader::Open(bytes);
      restored=WaterFollower::ReadState(in,trim);
      Require(in.pos==in.end,"trailing water course data");
    }
    const auto status=pilot.Update(lake,boat.body,{beyond,.3,.5},4);
    if (restored)
      Require(restored->Update(receiver,receiver.Find(boat.body.unit),{beyond,.3,.5},4)==status,
          "loaded boat changed its arrival tick");
    if (status==VehicleFollowStatus::Arrived) {
      Require(restored && receiver.SamePhysicalState(lake.Capture()),"loaded boat changed its course around the mooring");
      Require(lake.Remove(moored.body) && lake.PassageObstacleBounds(channel,boat.body.unit).empty() &&
          lake.ClearWaterLeg(boat.body,start,beyond,0),"channel stayed occupied after the moored hull departed");
      std::cout<<"PASS pilot sailed around occupied waterway\n";
      return;
    }
    Require(status==VehicleFollowStatus::Driving,"pilot stalled beside moored hull");
    lake.Tick();
    if (restored) receiver.Tick();
    BodyContacts contact;
    Require(lake.ReadContacts(boat.body,contact) && contact.units.empty(),"helm struck the moored hull");
  }
  throw std::runtime_error("pilot never reached free berth beyond traffic");
}
void TrafficEnteringWaterCourse() {
  using namespace rr2nw::navigation;
  PhysicsWorld lake(Lake());
  const auto boat=lake.Spawn(Boat(1,50,-94));
  Require(boat.status==SpawnStatus::Created,"could not launch the approaching boat");
  WaterFollower pilot;
  const VehiclePathPoint berth{{50,5.5,-40},.3,.5};
  for (unsigned tick=0;tick<60;++tick) {
    Require(pilot.Update(lake,boat.body,berth,5)==VehicleFollowStatus::Driving,"approach stopped before traffic arrived");
    lake.Tick();
  }
  const auto moored=lake.Spawn(Boat(2,50,-65));
  Require(moored.status==SpawnStatus::Created,"could not moor across the active water course");
  const auto fixed=Read(lake,moored.body).pose.position;
  PhysicsWorld receiver(lake.Definition());
  BoatTrim trim;
  Require(receiver.Restore(lake.Capture()) && receiver.ReadBoatTrim(receiver.Find(boat.body.unit),trim),
      "could not restore the newly occupied channel");
  archive::Writer out; pilot.WriteState(out);
  const auto bytes=out.Seal();
  auto in=archive::Reader::Open(bytes);
  auto restored=WaterFollower::ReadState(in,trim);
  Require(in.pos==in.end,"trailing traffic pilot state");
  for (unsigned tick=0;tick<2800;++tick) {
    const auto status=pilot.Update(lake,boat.body,berth,5);
    Require(restored.Update(receiver,receiver.Find(boat.body.unit),berth,5)==status,
        "restored pilot reacted to new traffic on a different tick");
    if (status==VehicleFollowStatus::Arrived) {
      const auto p=Read(lake,boat.body).pose.position;
      Require(std::hypot(p.x-berth.center.x,p.z-berth.center.z)<=berth.radius,"traffic detour missed the berth");
      Require(receiver.SamePhysicalState(lake.Capture()),"restored traffic diversion changed the ships");
      std::cout<<"PASS pilot diverted around traffic entering an open water course\n";
      return;
    }
    Require(status==VehicleFollowStatus::Driving,"new traffic left a navigable channel blocked");
    lake.Tick(); receiver.Tick();
    const auto p=Read(lake,moored.body).pose.position;
    Require(std::hypot(p.x-fixed.x,p.z-fixed.z)<.07,"pilot pushed the boat that entered its course");
  }
  throw std::runtime_error("pilot failed to finish after the waterway became occupied");
}
void CrossingBoatOrders(bool mirror) {
  using namespace rr2nw::navigation;
  PhysicsWorld lake(Lake());
  const double sign=mirror ? -1. : 1.;
  const auto first=lake.Spawn(Boat(1,50,-102));
  auto request=Boat(2,50-28*sign,-74);
  request.pose.rotation={0,std::sin(sign*.7853981633974483),0,std::cos(sign*.7853981633974483)};
  const auto second=lake.Spawn(request);
  Require(first.body.unit && second.body.unit,"could not launch crossing patrols");
  const BodyHandle boats[]={first.body,second.body};
  const VehiclePathPoint goals[]={{{50,5.5,-42},.5,.5},{{50+38*sign,5.5,-74},.5,.5}};
  WaterFollower pilots[2];
  bool arrived[2]{};
  for (unsigned tick=0;tick<2400;++tick) {
    for (unsigned i=0;i<2;++i) {
      if (arrived[i]) { lake.Drive(boats[i],0,0); continue; }
      const auto status=pilots[i].Update(lake,boats[i],goals[i],5);
      Require(status==VehicleFollowStatus::Arrived || status==VehicleFollowStatus::Driving,
          "a crossing patrol abandoned its reachable destination");
      arrived[i]=status==VehicleFollowStatus::Arrived;
    }
    lake.Tick();
    BodyContacts contacts;
    Require(lake.ReadContacts(first.body,contacts,false) &&
        std::find(contacts.units.begin(),contacts.units.end(),second.body.unit)==contacts.units.end(),
        "two patrol boats collided at the crossing");
    if (arrived[0] && arrived[1]) return;
  }
  throw std::runtime_error("crossing patrols did not resume both orders");
}
void BerthBecomesAvailable(bool occupiedAtDeparture) {
  using namespace rr2nw::navigation;
  PhysicsWorld lake(Lake());
  const auto boat=lake.Spawn(Boat(1,50,-104));
  Require(boat.status==SpawnStatus::Created,"could not launch for the distant berth");
  const VehiclePathPoint berth{{50,5.5,-40},.3,.5};
  WaterFollower pilot;
  if (!occupiedAtDeparture) {
    Require(pilot.Update(lake,boat.body,berth,5)==VehicleFollowStatus::Driving,"clear berth rejected");
    lake.Tick();
  }
  const auto moored=lake.Spawn(Boat(2,50,-40));
  Require(moored.status==SpawnStatus::Created,"could not occupy the distant berth");
  const auto start=Read(lake,boat.body).pose.position;
  for (unsigned tick=0;tick<1000;++tick) {
    const auto status=pilot.Update(lake,boat.body,berth,5);
    if (status==VehicleFollowStatus::Stalled) {
      const auto p=Read(lake,boat.body).pose.position;
      Require(p.z>start.z+15 && p.z<berth.center.z-8,
          "pilot waited for distant traffic too soon or after hull contact");
      Require(lake.Remove(moored.body),"could not clear berth");
      for (unsigned t=0;t<1200;++t) {
        const auto resume=pilot.Update(lake,boat.body,berth,5);
        if (resume==VehicleFollowStatus::Arrived) {
          std::cout<<"PASS pilot entered the cleared berth, occupied "
              <<(occupiedAtDeparture ? "at departure" : "during the approach")<<"\n";
          return;
        }
        Require(resume==VehicleFollowStatus::Driving,"pilot retained the obstructed course");
        lake.Tick();
      }
      break;
    }
    Require(status==VehicleFollowStatus::Driving,"occupied berth accepted");
    lake.Tick();
    BodyContacts contacts;
    Require(lake.ReadContacts(boat.body,contacts,false) &&
        std::find(contacts.units.begin(),contacts.units.end(),moored.body.unit)==contacts.units.end(),
        "pilot contacted the hull before giving way");
  }
  throw std::runtime_error("pilot did not wait for and enter the occupied berth");
}
struct CrossingCourse {
  Point3 start,berth;
  double heading,speed;
  unsigned departureTick;
  Point3 halfSize{2,1,4};
};
struct CrossingResult {
  unsigned arrived=0,contactTicks=0,stalls=0;
};
CrossingResult SailCrossing(const std::vector<CrossingCourse>& courses,unsigned limit) {
  using namespace rr2nw::navigation;
  struct Patrol {
    BodyHandle boat;
    WaterFollower pilot;
    unsigned retryTick=0;
    bool arrived=false;
  };
  PhysicsWorld lake(Lake());
  std::vector<Patrol> patrols(courses.size());
  CrossingResult result;
  for (unsigned tick=0;tick<limit && result.arrived<patrols.size();++tick) {
    for (unsigned i=0;i<patrols.size();++i) {
      auto& patrol=patrols[i];
      const auto& course=courses[i];
      if (tick<course.departureTick) continue;
      if (!patrol.boat.unit) {
        auto request=Boat(i+1,course.start.x,course.start.z);
        request.body.dimensions=course.halfSize;
        request.pose.rotation={0,std::sin(course.heading/2),0,std::cos(course.heading/2)};
        patrol.boat=lake.Spawn(request).body;
        Require(patrol.boat.unit!=0,"failed to launch an approaching patrol");
      }
      if (patrol.arrived) {
        Require(lake.Drive(patrol.boat,0,0),"arrived boat could not hold position");
        continue;
      }
      if (tick<patrol.retryTick) continue;
      const auto status=patrol.pilot.Update(lake,patrol.boat,{course.berth,.5,.5},course.speed);
      Require(status!=VehicleFollowStatus::Invalid,"water patrol lost its course");
      if (status==VehicleFollowStatus::Arrived) {
        patrol.arrived=true;
        ++result.arrived;
      } else if (status==VehicleFollowStatus::Stalled) {
        ++result.stalls;
        patrol.retryTick=tick+40;
      }
    }
    lake.Tick();
    for (const auto& patrol:patrols) {
      if (!patrol.boat.unit) continue;
      BodyContacts contacts;
      Require(lake.ReadContacts(patrol.boat,contacts,false),"missing water patrol contacts");
      if (!contacts.units.empty()) { ++result.contactTicks; break; }
    }
  }
  return result;
}
CrossingResult HarbourCrossing(unsigned count,double cruise,unsigned stagger,unsigned limit) {
  std::vector<CrossingCourse> courses;
  for (unsigned i=0;i<count;++i) {
    const double heading=i*6.283185307179586/count,dx=std::sin(heading),dz=std::cos(heading);
    courses.push_back({{60-30*dx,5.5,-85-30*dz},{60+44*dx,5.5,-85+44*dz},heading,cruise,i*stagger});
  }
  return SailCrossing(courses,limit);
}
void TurnWithApproachingTraffic() {
  const auto result=HarbourCrossing(4,3,12,4500);
  Require(!result.contactTicks,"a turning hull struck an approaching boat");
  Require(result.arrived==4 && !result.stalls,"turning patrols did not clear the crossing");
}
CrossingResult ParallelCourses(bool overtaking,double offset,double otherBeam,unsigned delay) {
  // A faster patrol catches the other from astern, or meets its bow.
  // Both continue to separate berths after the manoeuvre.
  const CrossingCourse fast{{60,0,-117},{60,0,-43},0,6.,overtaking ? delay : 0u};
  const CrossingCourse other{{60+offset,0,overtaking ? -95. : -43.},
      {60+offset,0,overtaking ? -22. : -117.},overtaking ? 0. : std::acos(-1.),
      overtaking ? 2. : 4.,overtaking ? 0u : delay,{otherBeam/2,1,otherBeam}};
  return SailCrossing({fast,other},5500);
}
void RestoreOncomingPass() {
  using namespace rr2nw::navigation;
  PhysicsWorld lake(Lake());
  auto opposing=Boat(2,60,-43);
  opposing.pose.rotation={0,1,0,0};
  Require(lake.Spawn(Boat(1,60,-117)).status==SpawnStatus::Created &&
      lake.Spawn(opposing).status==SpawnStatus::Created,"could not launch opposing patrols");
  const std::array<VehiclePathPoint,2> berths{{{{60,0,-43},.5,.5},{{60,0,-117},.5,.5}}};
  std::array<WaterFollower,2> pilots;
  std::array<bool,2> arrived{};
  const auto advance=[&] {
    for (unsigned i=0;i<pilots.size();++i) {
      const auto boat=lake.Find(i+1);
      if (arrived[i]) {
        Require(lake.Drive(boat,0,0),"arrived patrol lost its berth");
        continue;
      }
      const auto status=pilots[i].Update(lake,boat,berths[i],i==0 ? 6. : 4.);
      Require(status==VehicleFollowStatus::Driving || status==VehicleFollowStatus::Arrived,
          "oncoming patrol abandoned its order");
      arrived[i]=status==VehicleFollowStatus::Arrived;
    }
    lake.Tick();
    BodyContacts contacts;
    Require(lake.ReadContacts(lake.Find(1),contacts,false) && contacts.units.empty(),"opposing patrols touched");
  };
  while (Read(lake,lake.Find(1)).pose.position.x<61 && Read(lake,lake.Find(2)).pose.position.x>59) {
    Require(lake.TickNumber()<1200,"neither oncoming patrol moved to starboard");
    advance();
  }
  const auto meeting=lake.Capture();
  archive::Writer out;
  for (const auto& pilot:pilots) pilot.WriteState(out);
  const auto bytes=out.Seal();
  const auto finish=[&] {
    while (!arrived[0] || !arrived[1]) {
      Require(lake.TickNumber()<5500,"oncoming patrol failed to reach its berth");
      advance();
    }
  };
  finish();
  const auto expected=lake.Capture();
  Require(lake.Restore(meeting),"could not restore the head-on encounter");
  auto in=archive::Reader::Open(bytes);
  for (unsigned i=0;i<pilots.size();++i) {
    BoatTrim trim;
    Require(lake.ReadBoatTrim(lake.Find(i+1),trim),"lost an oncoming ship");
    pilots[i]=WaterFollower::ReadState(in,trim);
  }
  Require(in.pos==in.end,"trailing head-on pilot state");
  arrived.fill(false);
  finish();
  Require(lake.SamePhysicalState(expected),"restored ship changed its pass or arrival tick");
  std::cout<<"PASS opposing patrols pass to starboard and resume their berths after restore\n";
}
int TrafficSurvey() {
  unsigned failures=0;
  std::cout<<"course,boats,angle_deg,speed_mps,stagger_ticks,arrivals,contact_ticks,stalls,offset_m,other_beam_m\n";
  const auto report=[&](const char* course,unsigned count,int angle,double speed,unsigned stagger,CrossingResult result,
      double offset=0.,double otherBeam=4.) {
    std::cout<<course<<','<<count<<','<<angle<<','<<speed<<','<<stagger<<','<<result.arrived<<','
        <<result.contactTicks<<','<<result.stalls<<','<<offset<<','<<otherBeam<<'\n';
    if (result.arrived!=count || result.contactTicks) ++failures;
  };
  for (int angle:{-120,-90,-55,55,90,120}) for (double speed:{3.,5.}) for (unsigned delay:{0u,40u}) {
    const double radians=angle*3.141592653589793/180.,dx=std::sin(radians),dz=std::cos(radians);
    const Point3 depart{60-28*dx,0,-74-28*dz},goal{60+38*dx,0,-74+38*dz};
    const double heading=std::atan2(goal.x-depart.x,goal.z-depart.z);
    const auto result=SailCrossing({{{60,0,-102},{60,0,-42},0,speed,0},
        {depart,goal,heading,speed==3. ? 4. : 5.,delay}},4000);
    report("pair",2,angle,speed,delay,result);
  }
  for (unsigned n:{3u,4u}) for (double speed:{3.,5.}) for (unsigned delay:{0u,12u})
    report("harbour",n,0,speed,delay,HarbourCrossing(n,speed,delay,4500));
  for (unsigned n:{3u,4u,5u}) for (double speed:{2.,4.,6.}) for (unsigned delay:{0u,6u,16u,29u})
    report("harbour",n,0,speed,delay,HarbourCrossing(n,speed,delay,7500));
  for (bool overtaking:{false,true}) for (double offset:{-8.,-3.,0.,3.,8.})
    for (double beam:{2.,4.,8.}) for (unsigned delay:{0u,25u})
      report(overtaking ? "overtake" : "head_on",2,overtaking ? 0 : 180,6.,delay,
          ParallelCourses(overtaking,offset,beam,delay),offset,beam);
  return failures ? 1 : 0;
}
void LongRiverBend() {
  using namespace rr2nw::navigation;
  auto river=std::make_shared<WorldDefinition>();
  river->identity="long-river-bend";
  auto& terrain=river->terrain;
  terrain.width=terrain.height=64; terrain.cellSize=16.; terrain.heightRatio=1./16.;
  river->bounds={{0,-8,-1024},{1024,32,0}};
  river->scene.waterHeight=8.;
  terrain.samples.resize(64*64);
  // A headland splits the river. The only passage to the eastern reach
  // follows the north channel past x=800 before turning south.
  for (unsigned row=0;row<64;++row) for (unsigned x=0;x<64;++x) {
    const bool water=(row>=6 && row<=10) || (x>=50 && x<=55 && row>=6 && row<=54);
    terrain.samples[row*64+x]=water ? 0 : 24;
  }
  PhysicsWorld world(river);
  auto spawn=Boat(1,96,-128);
  spawn.pose.rotation={0,std::sqrt(.5),0,std::sqrt(.5)};
  const auto boat=world.Spawn(spawn);
  Require(boat.status==SpawnStatus::Created,"river departure berth unavailable");
  VehiclePathPoint goal{{840,0,-820},.4,.5};
  WaterFollower helm;
  auto status=VehicleFollowStatus::Driving;
  bool rounded=false;
  for (int i=0;i<18000 && status==VehicleFollowStatus::Driving;++i) {
    status=helm.Update(world,boat.body,goal,6.);
    world.Tick();
    const auto p=Read(world,boat.body).pose.position;
    if (p.x>792 && p.z>-180) rounded=true;
  }
  Require(rounded && status==VehicleFollowStatus::Arrived,"boat did not round the headland on its long river leg");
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
SpawnRequest Amphibian(UnitId unit,MotionKind kind,double x) {
  SpawnRequest request;
  request.body.unit=unit; request.body.motion=kind; request.body.swim.enabled=true;
  request.mode=SpawnMode::Airborne; request.pose.position={x,3,-192};
  request.pose.rotation={0,std::sqrt(0.5),0,std::sqrt(0.5)};
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule;
    request.body.dimensions={0.335,0.705,0.335}; request.body.mass=80;
  } else {
    request.body.dimensions={1,0.4,2}; request.body.mass=1500;
    request.body.chassis.axles={{{0.85,-0.3,-1.5},0.3,0.2},{{0.85,-0.3,1.5},0.3,0.2}};
  }
  return request;
}
bool Swimming(PhysicsWorld& world,BodyHandle body) {
  bool swimming=false; Require(world.ReadSwimming(body,swimming),"swimmer state unavailable"); return swimming;
}
void Command(PhysicsWorld& world,BodyHandle body,MotionKind kind,double speed,double vertical=0) {
  Require(kind==MotionKind::Character ? world.MoveCharacter(body,{speed,vertical,0}) :
      world.Swim(body,{0,vertical,speed},0),"swimming command rejected");
}
void SubmergedMotion() {
  for (const auto kind : {MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(Lake());
    const auto body=world.Spawn(Amphibian(30,kind,64));
    Require(body.status==SpawnStatus::Created && Swimming(world,body.body),"underwater spawn lacks swimming state");
    Ticks(world,80);
    Require(std::abs(Read(world,body.body).pose.position.y-3)<0.02,"neutral swimmer sinks or rises at rest");
    Command(world,body.body,kind,4,1); Ticks(world,40);
    const auto moved=Read(world,body.body);
    Require(moved.pose.position.x>66.5 && moved.pose.position.y>3.7,"swimmer cannot move vertically and horizontally");
    const auto saved=world.Capture(); Ticks(world,40); const auto expected=world.Capture();
    Require(world.Restore(saved),"swimmer restore failed"); Ticks(world,40);
    Require(world.SamePhysicalState(expected),"swimmer command/state continuation differs");
    auto disabled=Amphibian(31,kind,32); disabled.body.swim.enabled=false;
    const auto sinking=world.Spawn(disabled);
    Require(sinking.status==SpawnStatus::Created && !Swimming(world,sinking.body),"disabled swimmer entered water mode");
    Ticks(world,20);
    Require(Read(world,sinking.body).pose.position.y<2.5,"non-swimmer received neutral buoyancy");
  }
  std::cout << "PASS amphibian neutral-depth vertical-motion capability-gate exact-restore\n";
}
void SubmergedContact() {
  for (const auto kind : {MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(Lake());
    auto request=Amphibian(32,kind,32);
    request.mode=SpawnMode::Grounded;
    request.supportMinimumY=-1; request.supportMaximumY=1;
    const auto grounded=world.Spawn(request);
    Require(grounded.status==SpawnStatus::Created && Swimming(world,grounded.body),"submerged ground placement failed");
    const auto initial=Read(world,grounded.body).pose.position;
    Ticks(world,80);
    Require(std::abs(Read(world,grounded.body).pose.position.y-initial.y)<0.05,"submerged placement requires visible settling");
    const auto a=world.Spawn(Amphibian(33,kind,48));
    const auto b=world.Spawn(Amphibian(34,kind,72));
    Require(a.status==SpawnStatus::Created && b.status==SpawnStatus::Created,"submerged contact fixture failed");
    Command(world,a.body,kind,4); Command(world,b.body,kind,-4);
    const double clearance=kind==MotionKind::Character ? 0.67 : 4.0;
    for (unsigned i=0; i<200; ++i) {
      world.Tick();
      const auto first=Read(world,a.body).pose.position,second=Read(world,b.body).pose.position;
      Require(second.x-first.x>clearance-0.01,"submerged units overlap");
      Require(std::abs(first.y-3)<0.05 && std::abs(second.y-3)<0.05,"submerged unit climbs its neighbour");
    }
  }
  std::cout << "PASS amphibian submerged-placement opposing-contact no-climbing\n";
}
void ShallowSubmergedPlacement() {
  for (const auto kind : {MotionKind::Wheeled,MotionKind::Tracked}) for (const double water : {0.4,0.7,1.0,1.3,1.6}) {
    auto definition=Lake(); definition->scene.waterHeight=water;
    PhysicsWorld world(definition);
    auto request=Amphibian(35,kind,32);
    request.mode=SpawnMode::Grounded;
    request.supportMinimumY=-1; request.supportMaximumY=1;
    const auto spawned=world.Spawn(request);
    Require(spawned.status==SpawnStatus::Created,"shallow amphibian ground placement failed");
    const double initialY=Read(world,spawned.body).pose.position.y;
    double maximumDrift=0;
    unsigned modeChanges=0;
    bool swimming=Swimming(world,spawned.body);
    WorldSnapshot midway;
    for (unsigned tick=0; tick<80; ++tick) {
      world.Tick();
      maximumDrift=(std::max)(maximumDrift,std::abs(Read(world,spawned.body).pose.position.y-initialY));
      const bool next=Swimming(world,spawned.body);
      if (next!=swimming) ++modeChanges;
      swimming=next;
      if (tick==39) midway=world.Capture();
    }
    std::cout << "shallow-ground kind=" << int(kind) << " water=" << water << " initial_y=" << initialY
              << " maximum_drift=" << maximumDrift << " mode_changes=" << modeChanges << '\n';
    Require(maximumDrift<0.02,"shallow spawn mixes loaded suspension with weightless swimming");
    const auto expected=world.Capture();
    Require(world.Restore(midway),"shallow contact restore failed"); Ticks(world,40);
    Require(world.SamePhysicalState(expected),"shallow buoyancy continuation differs");
  }
  std::cout << "PASS amphibian shallow-water spawn-equilibrium\n";
}
void ShoreTransitions() {
  for (const auto kind : {MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(Lake());
    auto body=world.Spawn(Amphibian(40,kind,110)).body;
    Require(body.unit!=0,"shore fixture spawn failed");
    Command(world,body,kind,4);
    WorldSnapshot transition;
    unsigned transitionTick=0;
    auto previous=Read(world,body).pose.position;
    bool lastSwimming=true;
    for (unsigned tick=0; tick<800; ++tick) {
      world.Tick();
      const auto position=Read(world,body).pose.position;
      Require(std::hypot(position.x-previous.x,position.y-previous.y)<0.3,"amphibian shore motion teleports");
      previous=position;
      const bool active=Swimming(world,body);
      if (lastSwimming && !active && transition.Empty()) { transition=world.Capture(); transitionTick=tick; }
      lastSwimming=active;
    }
    std::cout << "shore-out kind=" << int(kind) << " x=" << previous.x << " y=" << previous.y << " swimming=" << lastSwimming << '\n';
    Require(previous.x>170 && !lastSwimming && !transition.Empty(),"amphibian failed water-to-land transition");
    const auto expected=world.Capture();
    Require(world.Restore(transition),"shore transition restore failed");
    Ticks(world,799-transitionTick);
    Require(world.SamePhysicalState(expected),"shore transition continuation differs");
    body=world.Find(40);
    // Land walkers are capped at 3.5 m/s; allow the complete return across the
    // shallow plateau before requiring the original deep-water x coordinate.
    Command(world,body,kind,-4); Ticks(world,880);
    const auto returned=Read(world,body).pose.position;
    std::cout << "shore-in kind=" << int(kind) << " x=" << returned.x << " y=" << returned.y << " swimming=" << Swimming(world,body) << '\n';
    Require(returned.x<110 && Swimming(world,body) && returned.y>1,"amphibian failed land-to-water transition");
  }
  std::cout << "PASS amphibian shore-both-directions continuous-motion transition-restore\n";
}
void FollowShoreCrossing() {
  using namespace rr2nw::navigation;
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    auto scene=Lake();
    for (unsigned row=0;row<16;++row) for (unsigned x=0;x<5;++x)
      scene->terrain.samples[row*16+x]=x<3 ? 8 : 4;
    PhysicsWorld world(scene);
    auto request=Amphibian(41,kind,176);
    request.mode=SpawnMode::Grounded;
    request.supportMinimumY=7.9; request.supportMaximumY=8.1;
    request.pose.rotation={0,-std::sqrt(.5),0,std::sqrt(.5)};
    const auto unit=world.Spawn(request);
    Require(unit.status==SpawnStatus::Created,"amphibian could not start on the bank");
    const auto start=Read(world,unit.body).pose.position;
    GroundVehicleFollower route(world,unit.body,{{{24,start.y,start.z},.5,.4}},4.);
    auto status=VehicleFollowStatus::Driving;
    bool swam=false;
    for (int tick=0;tick<2400 && status==VehicleFollowStatus::Driving;++tick) {
      status=route.Update();
      world.Tick();
      swam|=Swimming(world,unit.body);
    }
    Require(swam && status==VehicleFollowStatus::Arrived && !Swimming(world,unit.body),
        "autonomous amphibian failed to drive between banks through water");
  }
}
}
int main(int argc,char** argv) {
  try {
    if (argc==2 && std::string_view(argv[1])=="--traffic-survey") return TrafficSurvey();
    Require(argc==1,"usage: rr2nw_water_admission [--traffic-survey]");
    TerrainSampling(); Placement(); DrySuperstructure(); FlaredHull(); OccupiedPassage(); TrafficEnteringWaterCourse(); CrossingBoatOrders(false); CrossingBoatOrders(true); TurnWithApproachingTraffic(); RestoreOncomingPass(); BerthBecomesAvailable(false); BerthBecomesAvailable(true); LongRiverBend(); MotionAndRestore(); OpposingBoats(); SubmergedMotion(); SubmergedContact(); ShallowSubmergedPlacement(); ShoreTransitions(); FollowShoreCrossing(); return 0; }
  catch (const std::exception& e) { std::cerr << "water FAIL " << e.what() << '\n'; return 1; }
}
