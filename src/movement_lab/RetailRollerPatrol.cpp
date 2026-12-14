#include "RetailVehicleAdmission.h"
#include "GroundCharacterFollower.h"
#include "GroundVehicleFollower.h"
#include "GroundNavigation.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
void Require(bool ok,const std::string& message) { if (!ok) throw std::runtime_error(message); }
// Independent check when neither drum has a traction contact. Sample the visible
// model against the full road geometry, including the crest above plain terrain.
double DrumRoadGap(const PhysicsWorld& world,const Pose& pose,Point3 com) {
  const auto model=LegacyModelPlacement(pose,com);
  // Coordinates measured on the two visible retail model drums (Y,Z,radius,half-width).
  constexpr SupportDrum drums[]={{1.5,2.8,1.5,2},{.9,-4.25,.9,1}};
  double lowest=std::numeric_limits<double>::infinity();
  for (const auto& drum:drums) for (int lateral=-8;lateral<=8;++lateral) for (int deg=-60;deg<=60;++deg) {
    const double angle=deg*3.141592653589793/180;
    const Point3 local{lateral*.125*drum.halfWidth,drum.y-drum.radius*std::cos(angle),drum.z+drum.radius*std::sin(angle)};
    const auto sample=TransformPoint(model,local);
    double floor=0;
    Require(world.SampleDriveSurface(sample.x,sample.z,sample.y-4,sample.y+.25,floor),"drum sample outside road");
    lowest=std::min(lowest,sample.y-floor);
  }
  return lowest;
}
}

void CheckRetailStationDeparture(const std::shared_ptr<const WorldDefinition>& definition,const SpawnRequest& player,
    const BodyDefinition& roller) {
  PhysicsWorld world(definition);
  auto spawn=player;
  const Point3 departure{1997.46620250654,84.057917035081,-2496.18587741625};
  spawn.pose.position=departure;
  spawn.requiredSurface=0;
  spawn.terrainOnly=false;
  spawn.supportMinimumY=82.4; spawn.supportMaximumY=83.55;
  spawn.maximumSlopeRadians=spawn.body.character.slopeRadians;
  Require(world.SelectGroundLayer(spawn,false),"station exit surface missing");
  auto actor=world.Spawn(spawn);
  Require(actor.status==SpawnStatus::Created,"station exit capsule could not stand on the roadside");
  for (unsigned i=0;i<4;++i) world.Tick();
  GroundBakeSettings settings;
  settings.tileSize=16;
  const unsigned x=unsigned((departure.x-definition->bounds.minimum.x)/settings.tileSize);
  const unsigned z=unsigned((departure.z-definition->bounds.minimum.z)/settings.tileSize);
  const GroundTileRect tiles{x-1,z-1,3,3};
  const auto mesh=BakeGroundNavigation(definition,spawn.body,tiles,settings,{},nullptr,&world);
  CharacterSupport foot;
  BodyState state;
  Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot) && foot.grounded,
      "station exit capsule lost support");
  const auto start=ResolveWalkingDeparture(mesh,world,actor.body,1.);
  std::cout<<"station departure xyz="<<state.pose.position.x<<','<<state.pose.position.y<<','<<state.pose.position.z
      <<" surface="<<foot.surface<<" contact="<<foot.point.x<<','<<foot.point.y<<','<<foot.point.z
      <<" start="<<GroundReasonName(start.reason)<<'\n';
  Require(start.reason==GroundReason::None,"grounded station passenger has no walking departure");
  const auto roadSurface=foot.surface;

  // The failed replan happened after the passenger had walked alongside the
  // Roller. Recreate dismount first so the two bodies start on the same tick.
  Require(world.Remove(actor.body),"station baseline passenger removal failed");
  SpawnRequest vehicle;
  vehicle.body=roller;
  vehicle.mode=SpawnMode::Airborne;
  vehicle.pose={{1999.07210526499,83.7624290076632+.05,-2499.40204819553},
      {-.00739812524989247,-.083853006362915,.130932122468948,-.987811088562012}};
  const auto placement=world.CheckPlacement(vehicle);
  Require(placement.status==SpawnStatus::Created,"station Roller placement status="+
      std::to_string(int(placement.status))+" blocking_unit="+std::to_string(placement.blockingUnit));
  const auto parked=world.Spawn(vehicle);
  Require(parked.status==SpawnStatus::Created && world.Drive(parked.body,0,0),"station parking setup failed");
  spawn.pose.position={1995.58579538318,84.501191225628,-2498.78809877681};
  spawn.requiredSurface=0;
  Require(world.SelectGroundLayer(spawn,false),"missing dismount support");
  actor=world.Spawn(spawn);
  Require(actor.status==SpawnStatus::Created,"could not place the passenger at dismount");
  for (unsigned i=0;i<40;++i) world.Tick();
  for (unsigned tick=0;tick<160;++tick) {
    Require(world.Read(actor.body,state),"station passenger disappeared on approach");
    const double dx=departure.x-state.pose.position.x,dz=departure.z-state.pose.position.z;
    const double remaining=std::hypot(dx,dz);
    if (remaining<.12) break;
    const double gain=std::min(6.,2./remaining);
    Require(world.MoveCharacter(actor.body,{dx*gain,0,dz*gain}),"station approach input refused");
    world.Tick();
  }
  Require(world.MoveCharacter(actor.body,{0,0,0}),"station passenger could not stop");
  for (unsigned i=0;i<40;++i) world.Tick();
  GroundObstacle obstacle;
  Require(world.ReadObstacle(parked.body,obstacle),"lost parked Roller footprint");
  Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot),"lost station passenger");
  std::cout<<"station passenger xyz="<<state.pose.position.x<<','<<state.pose.position.y<<','<<state.pose.position.z
      <<" grounded="<<foot.grounded<<" support="<<foot.surface<<"\n";
  Require(foot.grounded,"station traffic passenger has no ground contact");
  const auto p=state.pose.position;
  Require(std::hypot(p.x-departure.x,p.z-departure.z)<.15 && foot.surface==roadSurface,
      "passenger did not reach the recorded roadside position and support");
  const auto a=obstacle.base[0];
  for (const auto end:{obstacle.base[1],obstacle.base[3]}) {
    const double dx=end.x-a.x,dz=end.z-a.z,along=(p.x-a.x)*dx+(p.z-a.z)*dz;
    Require(along>=0 && along<=dx*dx+dz*dz,"station setup did not reproduce the pedestrian inside the parked outline");
  }
  settings.obstacles.push_back(obstacle);
  const auto detour=BakeGroundNavigation(definition,spawn.body,tiles,settings,{},nullptr,&world);
  const auto before=world.Capture();
  const auto exit=ResolveWalkingDeparture(detour,world,actor.body,1.);
  Require(world.SamePhysicalState(before),"planning dismount changed the live physics state");
  Require(exit.reason==GroundReason::None,"station pedestrian could not connect to a route around the parked Roller");
  const auto distance=[&] { return std::hypot(exit.point.x-state.pose.position.x,exit.point.z-state.pose.position.z); };
  const double initial=distance();
  Require(initial>spawn.body.dimensions.x,"station obstacle did not exclude the starting capsule");
  double floor=0;
  Require(world.SampleWalkingFloor(exit.point.x,exit.point.z,exit.point.y-1,exit.point.y+1,
      spawn.body.character.slopeRadians,floor),"no walkable floor under the departure polygon");
  GroundCharacterFollower follower(world,detour,actor.body);
  const bool planned=follower.Begin(1,{exit.point.x,exit.point.z,floor-.15,floor+.15});
  Require(planned,"station pedestrian could not start the walking order: "+std::string(GroundReasonName(follower.Reason())));
  unsigned ticks=0;
  for (;ticks<160 && follower.Status()!=FollowStatus::Arrived;++ticks) {
    follower.Update();
    world.Tick();
  }
  Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot) && foot.grounded &&
      follower.Status()==FollowStatus::Arrived,"station walking order failed to reach the exit, status="+
      std::to_string(int(follower.Status()))+" reason="+GroundReasonName(follower.Reason()));
  std::cout<<"station traffic departure distance_m="<<initial<<" elapsed_ticks="<<ticks
      <<" remaining_m="<<distance()<<" surface="<<foot.surface<<'\n';
}

// The road beside the S22 station drops one metre across its bevel. Start on
// the upper road, then brake and turn on the bevel as when acquiring a target.
void CheckRetailRollerStation(const std::shared_ptr<const WorldDefinition>& definition,const BodyDefinition& roller) {
  PhysicsWorld world(definition);
  double road=0,lower=0;
  Require(world.SampleDriveSurface(1994,-2595,81,85,road) &&
      world.SampleDriveSurface(1989,-2595,81,85,lower) && std::abs(road-lower-1.)<.01,
      "S22 station road cross section changed");
  for (double steering:{-.25,-.5,-1.}) {
    SpawnRequest request;
    request.body=roller;
    request.pose.position={1994,road,-2611};
    request.supportMaximumY=road+.1;
    Require(world.SelectGroundLayer(request,false),"missing upper station road");
    const auto spawn=world.Spawn(request);
    Require(spawn.status==SpawnStatus::Created,"could not place the Roller on the station road: "+
        std::to_string(int(spawn.status)));
    BodyState state;
    double minUp=1;
    unsigned brakingTicks=0;
    for (unsigned tick=0;tick<360 && brakingTicks<100;++tick) {
      Require(world.Read(spawn.body,state),"station turn lost the Roller");
      if (state.pose.position.x<1991.5 || brakingTicks) ++brakingTicks;
      const auto turn=state.pose.position.z<-2605 ? 0. : steering;
      Require(world.Drive(spawn.body,brakingTicks ? 0. : roller.drum.speed,brakingTicks ? -1. : turn),
          "station turn input rejected");
      world.Tick();
      minUp=std::min(minUp,RotateVector(state.pose.rotation,{0,1,0}).y);
    }
    Require(world.Read(spawn.body,state),"lost the Roller after the station turn");
    const auto p=state.pose.position;
    Require(world.Drive(spawn.body,3.,0.),"station departure input rejected");
    for (unsigned i=0;i<120;++i) world.Tick();
    Require(world.Read(spawn.body,state),"lost the Roller after leaving the bevel");
    const auto travel=std::hypot(state.pose.position.x-p.x,state.pose.position.z-p.z);
    std::cout<<"station turn steering="<<steering<<" speed_limit="<<roller.drum.speed<<" turn_rate="<<roller.drum.turnRate
        <<" x="<<p.x<<" y="<<p.y<<" z="<<p.z<<" min_up="<<minUp<<" departure_m="<<travel
        <<" final_up="<<RotateVector(state.pose.rotation,{0,1,0}).y<<'\n';
    Require(brakingTicks==100 && minUp>.6 && RotateVector(state.pose.rotation,{0,1,0}).y>.6 && travel>1.,
        "Roller could not brake, turn and leave the station bevel upright");
    Require(world.Remove(spawn.body),"station turn cleanup failed");
  }
  // Reproduce the attacker's acquisition at the station: it brakes and
  // countersteers towards the road while coasting across the outer bevel.
  SpawnRequest approachSpawn;
  approachSpawn.body=roller;
  approachSpawn.pose.position={1994,road,-2617};
  approachSpawn.supportMaximumY=road+.1;
  Require(world.SelectGroundLayer(approachSpawn,false) && world.Spawn(approachSpawn).status==SpawnStatus::Created,
      "station approach placement refused");
  for (unsigned tick=0;tick<40;++tick) world.Tick();
  const auto initial=world.Capture();
  unsigned cases=0,failed=0;
  double lowestVertical=1;
  for (double approach:{-.08,-.11,-.14,-.17,-.24,-.30,-.34}) for (int n=0;n<15;++n) {
    const double edge=1990.4+.12*n;
    Require(world.Restore(initial),"station approach restore refused");
    const auto handle=world.Find(roller.unit);
    BodyState s;
    unsigned braking=0;
    double minUp=1.;
    for (unsigned tick=0;tick<600 && braking<160;++tick) {
      Require(world.Read(handle,s),"station approach lost body");
      const auto dir=RotateVector(s.pose.rotation,{0,0,1});
      if (s.pose.position.x<edge || braking) ++braking;
      const auto steer=std::clamp(3*(approach-std::atan2(dir.x,dir.z)),-1.,1.);
      Require(world.Drive(handle,braking ? 0. : roller.drum.speed,braking ? .45 : steer),"station approach input refused");
      world.Tick();
      minUp=std::min(minUp,RotateVector(s.pose.rotation,{0,1,0}).y);
    }
    Require(world.Read(handle,s),"lost the Roller after countersteering");
    const double vertical=RotateVector(s.pose.rotation,{0,1,0}).y;
    lowestVertical=std::min({lowestVertical,minUp,vertical});
    ++cases;
    if (braking!=160 || minUp<.5 || vertical<.7) {
      ++failed;
      std::cout<<"station countersteer failed heading="<<approach<<" brake_x="<<edge<<" min_up="<<minUp
          <<" final_up="<<vertical<<" braking_ticks="<<braking<<'\n';
    }
  }
  std::cout<<"station countersteer cases="<<cases<<" failed="<<failed<<" min_up="<<lowestVertical<<'\n';
  Require(failed==0,"Roller failed to reach the bevel or overturned under countersteering");
}
namespace {
struct Crossing {
  double advance=-11,minUp=1,drift=0,low=1e6,high=-1e6,peakSpeed=0;
  std::optional<double> stoppedSpeed;
  unsigned freeTicks=0;
};
// Give one straight order from a grounded start. Brake locations are measured
// along the road normal from the centre of the deck. No steering corrections.
Crossing CrossRoad(PhysicsWorld& world,const BodyDefinition& roller,Point3 centre,int side,int degrees,int speed,
    std::optional<double> brake,unsigned budget) {
  const double angle=degrees*3.14159265358979323846/180.;
  const double dx=side*std::cos(angle),dz=std::sin(angle);
  const double yaw=std::atan2(dx,dz)+(speed<0 ? 3.14159265358979323846 : 0.);
  const double start=-11/std::abs(dx);
  SpawnRequest r;
  r.body=roller;
  r.pose={{centre.x+start*dx,centre.y+.9,centre.z+start*dz},{0,std::sin(.5*yaw),0,std::cos(.5*yaw)}};
  r.supportMinimumY=centre.y-1; r.supportMaximumY=centre.y+.5;
  const auto spawn=world.Spawn(r);
  Require(spawn.status==SpawnStatus::Created,"raised road spawn failed");
  Crossing result;
  double best=-100;
  unsigned hold=0,stalled=0,free=0;
  for (unsigned tick=0;tick<budget;++tick) {
    if (brake && !hold && !result.stoppedSpeed && result.advance>=*brake) hold=100;
    if (!world.Drive(spawn.body,tick<30 || hold ? 0. : speed,0)) throw std::runtime_error("road input refused");
    world.Tick();
    BodyState state;
    std::array<DrumSupport,2> contacts;
    if (!world.Read(spawn.body,state) || !world.ReadDrumSupports(spawn.body,contacts))
      throw std::runtime_error("lost road vehicle");
    const auto p=state.pose.position,v=state.linearVelocity;
    result.advance=side*(p.x-centre.x);
    result.drift=std::max(result.drift,std::abs((p.x-centre.x)*dz-(p.z-centre.z)*dx));
    result.low=std::min(result.low,p.y-centre.y);
    result.high=std::max(result.high,p.y-centre.y);
    result.peakSpeed=std::max(result.peakSpeed,std::hypot(v.x,v.z));
    result.minUp=std::min(result.minUp,RotateVector(state.pose.rotation,{0,1,0}).y);
    if (tick>=30) {
      free=contacts[0].lowestId || contacts[1].lowestId ? 0 : free+1;
      result.freeTicks=std::max(result.freeTicks,free);
      if (result.advance>best+.05 || hold) { best=result.advance; stalled=0; }
      else ++stalled;
    }
    if (hold && !--hold) result.stoppedSpeed=std::hypot(v.x,v.z);
    if (stalled>=140 || result.advance>10 || result.minUp<0) break;
  }
  Require(world.Remove(spawn.body),"road cleanup failed");
  return result;
}
void CrossRaisedRoad(const std::shared_ptr<const WorldDefinition>& definition,const BodyDefinition& roller) {
  PhysicsWorld world(definition);
  constexpr std::array<std::optional<double>,8> marks={-4.,-2.5,-1.,0.,1.,2.5,4.,std::nullopt};
  unsigned runs=0,stops=0;
  for (int side:{-1,1}) for (int speed:{2,4,-2,-4})
    for (const auto brake:marks) {
      const auto tag=" side="+std::to_string(side)+" speed="+std::to_string(speed)+
          " brake="+(brake ? std::to_string(*brake) : "none");
      const auto trip=CrossRoad(world,roller,{2035,82.5,-2691},side,0,speed,brake,900);
      Require(trip.drift<1 && trip.low>.8 && trip.high<2.5 && trip.minUp>.9,"unstable raised road crossing"+tag);
      Require(trip.advance>10,"stalled on raised road"+tag+" progress="+std::to_string(trip.advance));
      if (brake) {
        Require(trip.stoppedSpeed && *trip.stoppedSpeed<.1,"road brake failed"+tag);
        ++stops;
      }
      ++runs;
    }
  std::cout<<"raised-road crossings="<<runs<<" restarts="<<stops<<'\n';
}
struct Embankment { double width,height,run; };
std::shared_ptr<WorldDefinition> RaisedStrip(Embankment e) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="drum-crest";
  scene->bounds={{-90,-15,-90},{90,50,90}};
  StaticModel floor;
  const double edge=e.width*.5;
  for (double x:{-60.,-edge-e.run,-edge,edge,edge+e.run,60.}) {
    for (double z:{-55.,55.}) floor.mesh.vertices.push_back({x,std::abs(x)<=edge ? e.height : 0.,z});
    if (floor.mesh.vertices.size()==2) continue;
    const auto i=std::uint32_t(floor.mesh.vertices.size()-4);
    floor.mesh.triangles.push_back({i,i+1,i+2});
    floor.mesh.triangles.push_back({i+1,i+3,i+2});
  }
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement placement{};
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  scene->scene.placements.push_back(placement);
  return scene;
}
}
// This is a survey of mobility limits, separate from the pass/fail road test.
void MeasureRetailRollerCrests(const BodyDefinition& roller) {
  constexpr Embankment roads[]={{3,.6,1},{5,.85,1.25},{5,1,1.5},{6,1,2},{7,.75,1.5},{9,1.25,2}};
  constexpr std::array<std::optional<double>,4> stops={-3.,0.,3.,std::nullopt};
  unsigned total=0,crossed=0;
  for (auto e:roads) {
    PhysicsWorld world(RaisedStrip(e));
    for (int side:{-1,1}) for (int gear:{1,-1}) for (int angle:{0,-15,30,45})
      for (int speed:{2,4}) for (const auto brake:stops) {
        const auto trip=CrossRoad(world,roller,{},side,angle,gear*speed,brake,1700);
        ++total;
        if (trip.advance>10) ++crossed;
        std::cout<<"drum-crest deck_m="<<e.width<<" height_m="<<e.height<<" ramp_m="<<e.run<<" side="<<side
                 <<" angle_deg="<<angle<<" speed_mps="<<gear*speed<<" brake_at_m="<<(brake ? std::to_string(*brake) : "none")
                 <<" crossed="<<(trip.advance>10)<<" end_m="<<trip.advance<<" min_up_y="<<trip.minUp
                 <<" max_free_ticks="<<trip.freeTicks<<" peak_mps="<<trip.peakSpeed<<'\n';
        Require(trip.minUp>0 && trip.peakSpeed<12,"overturn or excessive impulse during crest survey");
      }
  }
  std::cout<<"drum-crest-summary total="<<total<<" crossed="<<crossed<<" incomplete="<<total-crossed<<'\n';
}
void CheckRetailRollerRoadEdge(const std::shared_ptr<const WorldDefinition>& definition,const BodyDefinition& roller) {
  CrossRaisedRoad(definition,roller);
  // Observed S22 approach to node 13. Start just above the physical road so
  // the real hull acquires its own pitch, roll and load-bearing contacts.
  PhysicsWorld world(definition);
  SpawnRequest request;
  request.body=roller; request.mode=SpawnMode::Airborne;
  const double yaw=std::atan2(2017.67-2036.64,-2703.45+2690.12);
  request.pose={{2036.64,85.2,-2690.12},{0,std::sin(.5*yaw),0,std::cos(.5*yaw)}};
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"road edge setup rejected");
  for (unsigned i=0;i<50;++i) world.Tick();
  double height=0;
  SurfaceId road=0;
  Require(world.SampleDriveSurface(2036.64,-2690.12,82,84,height,&road) && !world.IsTerrainSurface(road),
      "retail road fixture lost its raised surface");
  Require(world.Drive(spawn.body,3,0),"road traversal command rejected");
  unsigned bearing=0,falseStops=0;
  BodyState state;
  for (unsigned i=0;i<220;++i) {
    Require(world.Read(spawn.body,state),"road edge vehicle disappeared");
    if (state.pose.position.x<2031) break;
    std::array<DrumSupport,2> contacts;
    Require(world.ReadDrumSupports(spawn.body,contacts),"road support missing");
    if (std::any_of(contacts.begin(),contacts.end(),[road](const DrumSupport& s){return s.lowestId==road || s.highestId==road;})) {
      ++bearing;
      double clearance=0;
      SurfaceId blocking=0;
      Require(world.ChassisHullClearance(spawn.body,.5,roller.drum.slopeRadians,clearance,nullptr,&blocking),
          "road approach sweep rejected");
      if (blocking==road && clearance<.35) ++falseStops;
    }
    world.Tick();
  }
  std::cout<<"retail-road-edge bearing_ticks="<<bearing<<" false_stops="<<falseStops<<" final_x="<<state.pose.position.x<<'\n';
  Require(state.pose.position.x<2031 && bearing>20 && !falseStops,"driveable supporting road reported as an obstacle");
}
void CheckRetailRollerPatrol(PhysicsWorld& world,const std::shared_ptr<const WorldDefinition>& definition,UnitId id,Point3 com,
    const LegacyPeopleRoute& route,unsigned waitTicks) {
  const auto& terrain=definition->terrain;
  Require(route.nodes.size()==15 && route.previous==0 && route.next==1 && route.repeatFrom==13u,
      "unexpected S22 route topology");
  const auto read=[&]() {
    BodyState state;
    Require(world.Read(world.Find(id),state),"lost S22 vehicle");
    return state;
  };
  const auto start=read().pose.position;
  for (unsigned i=0;i<waitTicks;++i) {
    world.Tick();
    const auto p=read().pose.position;
    Require(std::hypot(std::hypot(p.x-start.x,p.z-start.z),p.y-start.y)<.02,"S22 moved before departure");
  }
  std::vector<VehiclePathPoint> points{{start,1,.8,0,true}};
  for (unsigned i=1;i<route.nodes.size();++i) {
    const auto p=route.nodes[i],prev=route.nodes[i-1];
    const double dx=p.x-prev.x,dz=p.z-prev.z,length=std::hypot(dx,dz);
    Require(length>0 && com.x==0,"invalid S22 route geometry");
    const double x=p.x-com.z*dx/length,z=p.z-com.z*dz/length;
    double floor=0;
    Require(SampleTerrainHeight(terrain,x,z,floor),"S22 point outside terrain");
    points.push_back({{x,floor+com.y,z},1,.8,0,true});
  }
  BodyDefinition profile;
  Require(world.ReadDefinition(world.Find(id),profile) && profile.motion==MotionKind::Drum,"missing S22 drum profile");
  GroundBakeSettings bake;
  bake.cellSize=.25; bake.cellHeight=.1;
  unsigned x0=~0u,z0=~0u,x1=0,z1=0;
  for (const auto& point:points) {
    const auto x=unsigned((point.center.x-definition->bounds.minimum.x)/bake.tileSize);
    const auto z=unsigned((point.center.z-definition->bounds.minimum.z)/bake.tileSize);
    x0=std::min(x0,x); x1=std::max(x1,x); z0=std::min(z0,z); z1=std::max(z1,z);
  }
  Require(x0>0 && z0>0,"S22 fixture needs one neighbouring tile on each side");
  const auto mesh=BakeGroundNavigation(definition,profile,{x0-1,z0-1,x1-x0+3,z1-z0+3},bake);
  std::vector<GroundEndpoint> endpoints;
  for (std::size_t i=0;i<points.size();++i) {
    const auto p=points[i].center;
    SpawnRequest request;
    request.body=profile; request.pose.position=p;
    request.supportMinimumY=p.y-com.y-3.5; request.supportMaximumY=p.y-com.y+3.5;
    const auto endpoint=ResolveGroundEndpoint(mesh,world,request,2,GroundEndpointUse::SurfaceTransit);
    Require(endpoint.reason==GroundReason::None,"S22 corridor endpoint node="+std::to_string(i)+" reason="+GroundReasonName(endpoint.reason));
    endpoints.push_back(endpoint);
  }
  const auto authored=points;
  points.resize(1);
  std::vector<std::optional<std::size_t>> missionNode{0};
  std::size_t repeat=0;
  const auto via=[&](Point3 p) {
    points.push_back({{p.x,p.y+com.y,p.z},.35,.8});
    missionNode.push_back(std::nullopt);
  };
  const auto leg=[&](std::size_t from,std::size_t to,bool wrap) {
    auto search=BeginGroundPath(mesh,endpoints[from],endpoints[to]);
    const GroundPathResult* path;
    do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
    if (path->status!=GroundPathStatus::Full || path->corners.size()<2) {
      std::cout<<"roller-plan from="<<from<<" to="<<to<<" start="<<endpoints[from].point.x<<','<<endpoints[from].point.z
               <<" end="<<endpoints[to].point.x<<','<<endpoints[to].point.z<<" status="<<int(path->status)
               <<" reason="<<GroundReasonName(path->reason)<<" corners="<<path->corners.size()<<'\n';
      for (const auto p:path->corners) std::cout<<"roller-plan partial x="<<p.x<<" z="<<p.z<<'\n';
      throw std::runtime_error("S22 failed to plan leg "+std::to_string(from)+" to "+std::to_string(to));
    }
    for (std::size_t i=0;i<path->corners.size();++i) {
      const auto p=path->corners[i];
      if (i==0 || i+1==path->corners.size()) {
        const auto goal=authored[i==0 ? from : to];
        Require(std::hypot(goal.center.x-p.x,goal.center.z-p.z)<=goal.radius,
            "S22 navigation anchor outside the authored goal tolerance");
        continue;
      }
      via(p);
    }
    if (!wrap) {
      if (to==*route.repeatFrom) repeat=points.size();
      points.push_back(authored[to]); missionNode.push_back(to);
    }
  };
  for (std::size_t i=1;i<authored.size();++i) leg(i-1,i,false);
  leg(authored.size()-1,*route.repeatFrom,true);
  GroundVehicleFollower follow(world,world.Find(id),points,profile.drum.speed,{1,repeat});
  const auto beginning=world.Capture();
  const auto cursor=follow.Capture();
  std::optional<WorldSnapshot> hill;
  GroundVehicleFollower::Checkpoint hillCursor;
  const auto run=[&](bool trace,std::optional<std::uint64_t> end={}) {
    unsigned lastVisits=0,noTraction=0,longestWithoutTraction=0;
    double travelled=0,low=read().pose.position.y,high=low,largestGap=0,largestHullGap=0;
    auto previous=read().pose.position;
    const auto first=world.TickNumber();
    while (world.TickNumber()-first<16000) {
      const auto target=follow.Next();
      const auto state=read();
      const auto p=state.pose.position,goal=points[target].center;
      const auto q=state.pose.rotation;
      Require(1-2*(q.x*q.x+q.z*q.z)>.6,"S22 overturned");
      const double step=std::hypot(std::hypot(p.x-previous.x,p.z-previous.z),p.y-previous.y);
      Require(step<profile.drum.speed*PhysicsWorld::TickSeconds*1.35,"S22 unbounded displacement");
      travelled+=step; previous=p; low=std::min(low,p.y); high=std::max(high,p.y);
      std::array<DrumSupport,2> supports;
      Require(world.ReadDrumSupports(world.Find(id),supports),"lost drum supports");
      noTraction=(supports[0].lowestId || supports[1].lowestId) ? 0 : noTraction+1;
      longestWithoutTraction=std::max(longestWithoutTraction,noTraction);
      if (trace && noTraction) {
        const double gap=DrumRoadGap(world,state.pose,com);
        SpawnRequest lower;
        lower.body=profile; lower.mode=SpawnMode::Airborne;
        double hullGap=1.;
        for (const double drop:{.001,.002,.005,.01,.02,.05,.1,.25}) {
          lower.pose=state.pose; lower.pose.position.y-=drop;
          if (world.CheckPlacement(lower).status==SpawnStatus::Occupied) { hullGap=drop; break; }
        }
        largestGap=std::max(largestGap,gap);
        largestHullGap=std::max(largestHullGap,hullGap);
        lower.pose=state.pose; lower.pose.position.y+=.02;
        Require(world.CheckPlacement(lower).status==SpawnStatus::Created,"S22 hull penetration outside contact allowance");
        std::cout<<"roller-no-contact tick="<<world.TickNumber()<<" node="<<target<<" gap="<<gap<<" hull_gap_bound="<<hullGap
                 <<" vy="<<state.linearVelocity.y<<" x="<<p.x<<" z="<<p.z<<'\n';
      }
      const auto status=follow.Update();
      if (trace && (follow.Next()!=target || status!=VehicleFollowStatus::Driving)) {
        std::cout<<"roller-patrol tick="<<world.TickNumber()<<" target="<<target<<" node="<<(missionNode[target] ? int(*missionNode[target]) : -1)<<" status="<<int(status)
                 <<" x="<<p.x<<" y="<<p.y<<" z="<<p.z<<" error="<<std::hypot(goal.x-p.x,goal.z-p.z)
                 <<" dy="<<p.y-goal.y<<" support="<<supports[0].lowestId<<','<<supports[1].lowestId<<'\n';
      }
      Require(status==VehicleFollowStatus::Driving,"S22 patrol stopped at node "+std::to_string(target));
      if (follow.Next()!=target) {
        Require(follow.Next()==(target+1==points.size() ? repeat : target+1) &&
            std::hypot(p.x-goal.x,p.z-goal.z)<=points[target].radius && std::abs(p.y-goal.y)<=points[target].verticalTolerance,
            "S22 advanced outside waypoint");
        for (const auto& drum:supports)
          Require(drum.lowestId && (!points[target].terrainOnly || (world.IsTerrainSurface(drum.lowestId) &&
              world.IsTerrainSurface(drum.highestId))),"S22 wrong contact layer");
        if (missionNode[target]==authored.size()-1) ++lastVisits;
      }
      if (trace && !hill && p.y>start.y+8 && missionNode[target]==10u) { hill=world.Capture(); hillCursor=follow.Capture(); }
      if (end ? world.TickNumber()==*end : lastVisits==3) {
        if (trace) {
          std::cout<<"roller-patrol travelled_m="<<travelled<<" height_range_m="<<high-low
                   <<" longest_ticks_without_drum_traction="<<longestWithoutTraction<<" largest_sampled_drum_gap="<<largestGap
                   <<" maximum_chassis_gap_bound="<<largestHullGap<<" last_visits="<<lastVisits<<'\n';
          Require(high-low>18 && largestHullGap<=.002 && largestGap<=.005 && longestWithoutTraction<=4,
              "S22 missed the hill or exceeded supported crest clearance");
        }
        return world.TickNumber();
      }
      world.Tick();
    }
    throw std::runtime_error("S22 patrol exceeded its tick budget");
  };
  const auto last=run(true);
  const auto finish=world.Capture();
  const auto endTarget=follow.Next();
  Require(hill && world.Remove(world.Find(id)) && world.Restore(*hill) && follow.Restore(hillCursor),"S22 uphill restore failed");
  run(false,last);
  Require(world.SamePhysicalState(finish) && follow.Next()==endTarget,"S22 uphill resume diverged");
  Require(world.Restore(beginning) && follow.Restore(cursor),"S22 full restore failed");
  run(false,last);
  Require(world.SamePhysicalState(finish) && follow.Next()==endTarget,"S22 full replay diverged");
  std::cout<<"retail-roller-patrol PASS route="<<route.name<<" ticks="<<last<<" nodes="<<authored.size()<<" planned_points="<<points.size()
           <<" last_visits=3 replay=exact uphill_resume=exact\n";
}
