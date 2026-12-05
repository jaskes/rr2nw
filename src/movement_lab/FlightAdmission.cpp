#include "PhysicsWorld.h"
#include "HoverFollower.h"
#include "PlaneFollower.h"
#include "PhysicsArchiveIO.h"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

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
void HoverPatrolTerrain() {
  auto scene=Scene();
  scene->scene.placements.front().transform[1][3]=25; // Deck over the hillside.
  auto& t=scene->terrain;
  t.width=t.height=16; t.cellSize=2; t.heightRatio=.5;
  for (unsigned row=0; row<t.height; ++row)
    for (unsigned x=0; x<t.width; ++x) t.samples.push_back(static_cast<std::uint8_t>(4+x));
  PhysicsWorld world(scene);
  auto request=Aircraft(1,MotionKind::Hover);
  const Point3 buried{12,8,-12};
  const auto fitted=world.FitHoverMarkerAboveTerrain(request.body,buried,.55);
  // Terrain at the centre is 10 m. The turning wing reaches farther uphill.
  Require(fitted.x==buried.x && fitted.z==buried.z && fitted.y>12 && fitted.y<13,
      "air marker did not fit the turning hull below the deck");
  const auto clear=world.FitHoverMarkerAboveTerrain(request.body,{12,19,-12},.55);
  Require(clear.y==19,"clear flight altitude changed");
  request.pose.position=fitted;
  const auto spawned=world.Spawn(request);
  Require(spawned.status==SpawnStatus::Created && world.ClearHoverLeg(spawned.body,fitted,clear),
      "terrain-fitted marker cannot depart");
  Require(!world.ClearHoverLeg(spawned.body,clear,{12,30,-12}),"flight crossed the overhead deck");
  std::cout<<"PASS hover patrol sloped terrain wing clearance and overhead deck\n";
}
void SkidParking() {
  PhysicsWorld world(Scene());
  std::vector<std::vector<Point3>> rails;
  for (double side:{-1.,1.}) {
    std::vector<Point3> rail;
    for (double x:{.6,.8}) for (double y:{-.5,-.3}) for (double z:{-1.,1.})
      rail.push_back({side*x,y,z});
    rails.push_back(std::move(rail));
  }
  auto request=Aircraft(31,MotionKind::Hover);
  request.mode=SpawnMode::Grounded;
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareSkidHull(rails);
  request.supportMinimumY=-.1; request.supportMaximumY=.1;
  const auto parked=world.Spawn(request);
  Require(parked.status==SpawnStatus::Created,"aircraft refused physical landing rails");
  Require(world.ApplyImpulse(parked.body,{0,3000,0}),"parked aircraft impulse rejected");
  Ticks(world,120);
  const auto rest=Read(world,parked.body);
  Require(std::abs(rest.pose.position.y-.5)<.005 && std::abs(rest.linearVelocity.y)<.05,
      "grounded aircraft counteracts gravity with engines off");
  request.body.unit=32; request.pose.position.x=3;
  request.supportMinimumY=1; request.supportMaximumY=2;
  Require(world.CheckPlacement(request).status==SpawnStatus::NoSupport,"skids selected a surface outside the requested layer");
  // Dropping one outer bottom corner makes a triangle instead of a complete
  // rectangular bearing surface. Its axis-aligned bounds still look correct.
  rails.back().erase(rails.back().begin()+4);
  bool invalid=false;
  try { PrepareSkidHull(rails); } catch (const std::invalid_argument&) { invalid=true; }
  Require(invalid,"incomplete skid footprint accepted from bounds only");
  std::cout<<"PASS skid-corners grounded-power-off support-layer\n";
}
void ThreeBearingFeet() {
  auto site=Scene();
  auto& ground=site->scene.models[0].mesh;
  for (auto& p:ground.vertices) p.y=-2;
  const Point3 feet[]={{-1,0,-1},{1,0,-1},{.3,.12,1},{-1.6,0,.8}};
  std::vector<std::vector<Point3>> parts;
  for (const auto& foot:feet) {
    std::vector<Point3> pad;
    for (double x:{-.12,.12}) for (double z:{-.12,.12}) for (double y:{-.5,-.2})
      pad.push_back({foot.x+x,y,foot.z+z});
    parts.push_back(std::move(pad));
    if (foot.x < -1) continue; // The fourth foot projects over the drop.
    const auto i=static_cast<std::uint32_t>(ground.vertices.size());
    for (const auto xz:{Point3{-.35,0,-.35},{-.35,0,.35},{.35,0,.35},{.35,0,-.35}})
      ground.vertices.push_back({foot.x+xz.x,foot.y,foot.z+xz.z});
    ground.triangles.push_back({i,i+1,i+2}); ground.triangles.push_back({i,i+2,i+3});
  }
  auto request=Aircraft(31,MotionKind::Hover);
  request.mode=SpawnMode::Grounded; request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareLandingHull(parts);
  request.supportMinimumY=-.3; request.supportMaximumY=.3;
  PhysicsWorld world(site);
  const auto parked=world.Spawn(request);
  Require(parked.status==SpawnStatus::Created,"uneven three-foot landing refused");
  const auto initial=Read(world,parked.body).pose;
  Ticks(world,80);
  const auto settled=Read(world,parked.body);
  Require(std::hypot(settled.pose.position.x-initial.position.x,settled.pose.position.y-initial.position.y,
      settled.pose.position.z-initial.position.z)<.03,"uneven three-foot landing tipped or dropped");
  request.pose.position.x+=1;
  Require(world.CheckPlacement(request).status==SpawnStatus::NoSupport,"feet on one side held the centre of mass");
}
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
void LiftingRotor() {
  auto site=Scene();
  site->boxSurfaces.push_back({{{0,4,0},{}},{100,1,150},1});
  PhysicsWorld world(site);
  auto request=Aircraft(2,MotionKind::Hover);
  request.body.flight.liftingRotor=true;
  const auto craft=world.Spawn(request);
  Require(craft.status==SpawnStatus::Created,"rotor spawn failed");
  FlightIntent input;
  input.velocity.y=5;
  Require(world.Fly(craft.body,input),"collective refused");
  Ticks(world,100);
  const auto climb=Read(world,craft.body);
  Require(climb.pose.position.y>29 && std::hypot(climb.pose.position.x,climb.pose.position.z)<.01,
      "rotor did not climb vertically");
  input.velocity={};
  world.Fly(craft.body,input); Ticks(world,120);
  const auto hover=Read(world,craft.body);
  input.velocity.z=14;
  world.Fly(craft.body,input); world.Tick();
  Require(std::abs(Read(world,craft.body).linearVelocity.z)<.03,"upright rotor produced instant forward thrust");
  Ticks(world,35);
  const auto accelerating=Read(world,craft.body);
  Require(RotateVector(accelerating.pose.rotation,{0,1,0}).z>.25 && accelerating.linearVelocity.z>1,
      "forward cyclic failed to tilt the lifting axis");
  Ticks(world,160);
  const auto cruise=Read(world,craft.body);
  Require(cruise.linearVelocity.z>10 && std::abs(cruise.pose.position.y-hover.pose.position.y)<.5,"rotor cruise lost height or speed");
  input.velocity={};
  world.Fly(craft.body,input); Ticks(world,45);
  const auto brake=Read(world,craft.body);
  Require(RotateVector(brake.pose.rotation,{0,1,0}).z<-.2 && brake.linearVelocity.z>0,"rotor failed to lean back to arrest progress");
  const auto checkpoint=world.Capture();
  Ticks(world,320);
  const auto stopped=Read(world,craft.body);
  Require(std::abs(stopped.linearVelocity.z)<.1 && std::abs(stopped.pose.position.y-hover.pose.position.y)<.5,"rotor failed to settle");
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"could not restore rotor during braking");
  Ticks(world,320);
  Require(world.SamePhysicalState(expected),"restored rotor diverged from original braking");
  const auto live=world.Find(request.body.unit);
  input.attitude={0,std::sin(pi/4),0,std::cos(pi/4)};
  world.Fly(live,input); Ticks(world,200);
  const auto yaw=Read(world,live);
  Require(RotateVector(yaw.pose.rotation,{0,0,1}).x>.99 &&
      std::hypot(yaw.pose.position.x-stopped.pose.position.x,yaw.pose.position.z-stopped.pose.position.z)<.15,
      "stationary rotor failed to yaw in place");
  input.powered=false;
  world.Fly(live,input); Ticks(world,40);
  Require(Read(world,live).linearVelocity.y < -8,"unpowered rotor still holds altitude");
  input.powered=true;
  input.velocity.y=-request.body.flight.climbSpeed;
  world.Fly(live,input);
  std::optional<double> approachSpeed;
  bool support=false;
  for (unsigned i=0;i<600 && !support;++i) {
    const double down=-Read(world,live).linearVelocity.y;
    world.Tick();
    const auto ground=world.ReadRotorGround(live);
    Require(ground.has_value(),"lost rotor clearance");
    if (!approachSpeed && *ground!=FlightGround::Airborne) approachSpeed=down;
    support=*ground==FlightGround::Supported;
  }
  Require(support && approachSpeed && *approachSpeed>0 && *approachSpeed<2.5 && std::abs(Read(world,live).pose.position.y-5.5)<.05,
      "full descent command missed the raised deck or hit it hard");
  std::cout<<"PASS rotor vertical-climb banked-acceleration counter-tilt braking restore stationary-yaw engine-out deck-touchdown_mps="<<*approachSpeed<<'\n';
}
void RotorSupportAtEdge() {
  auto site=Scene();
  site->boxSurfaces.push_back({{{-4,4,0},{}},{4,1,25},1});
  // A pair of independent ledges bears the aircraft with a gap under its centre.
  for (double x:{8.2,9.8}) site->boxSurfaces.push_back({{{x,4,0},{}},{.2,1,3},1});
  site->boxSurfaces.push_back({{{20,4,0},{}},{3,1,4},3});
  for (double x:{28.,32.}) site->boxSurfaces.push_back({{{x,4,0},{}},{.25,1,3},1});
  PhysicsWorld world(site);
  auto request=Aircraft(1,MotionKind::Hover);
  request.body.flight.liftingRotor=true;
  const auto place=[&](double x,double z,double clearance) {
    ++request.body.unit;
    request.pose.position={x,5.5+clearance,z};
    const auto craft=world.Spawn(request);
    Require(craft.status==SpawnStatus::Created,"could not stage rotor above deck");
    return craft.body;
  };
  const auto grounded=[&](BodyHandle craft) {
    bool supported=false;
    Require(world.ReadVehicleGrounded(craft,supported),"rotor support query failed");
    return supported;
  };
  const auto deck=place(-4,0,.001);
  Require(grounded(deck),"whole rotor footprint did not bear on the pad");
  Require(!grounded(place(.7,10,.001)),"one edge over the drop was reported as a landing");
  Require(!grounded(place(-4,-10,.015)),"hover above the deck was reported as a landing");
  Require(grounded(place(9,0,.001)),"two separate ledges failed to bear the centre of mass");
  Require(world.ApplyImpulse(deck,{3000,0,0}) && !grounded(deck),"a craft sliding across its skids was reported as settled");
  Require(world.ApplyImpulse(deck,{-3000,0,0}),"could not cancel lateral impulse");
  Require(world.ApplyImpulse(deck,{0,-6000,0}) && !grounded(deck),"a descending impact was reported as a settled landing");
  const auto lift=place(20,0,.001);
  const auto part=[](double width,double low,double high) {
    std::vector<Point3> points;
    for (double x:{-width,width}) for (double y:{low,high}) for (double z:{-1.,1.}) points.push_back({x,y,z});
    return points;
  };
  ++request.body.unit;
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareLandingHull({part(.5,-1,1),part(2.5,1,1.2)});
  request.pose.position={30,4.001,0};
  const auto hung=world.Spawn(request);
  Require(hung.status==SpawnStatus::Created && world.ReadRotorGround(hung.body)==FlightGround::Touching,
      "a cabin hanging by its upper surfaces was reported as landed");
  for (unsigned tick=1;tick<=80;++tick) {
    Require(world.MoveSurface(world.SurfaceForBox(3),{{20,4+.025*tick,0},{}}),"moving deck command failed");
    world.Tick();
    if (tick>5) Require(grounded(lift),"vertical motion with its deck broke rotor support");
  }
  Require(std::abs(Read(world,lift).pose.position.y-7.5)<.02,"elevator failed to carry the rotor");
  std::cout<<"PASS rotor supported on separated ledges and a moving deck; edge, hover and impact refused\n";
}
void RotorSlopeLanding() {
  auto site=Scene();
  for (auto& p:site->scene.models.front().mesh.vertices) p.y=.22*p.x;
  PhysicsWorld world(site);
  auto request=Aircraft(4,MotionKind::Hover);
  request.body.flight.liftingRotor=true;
  const auto craft=world.Spawn(request);
  Require(craft.status==SpawnStatus::Created,"rotor slope spawn failed");
  FlightIntent controls; controls.velocity.y=-20;
  world.Fly(craft.body,controls);
  Ticks(world,440);
  const auto down=Read(world,craft.body);
  controls.velocity.y=0;
  world.Fly(craft.body,controls); Ticks(world,200);
  const auto parked=Read(world,craft.body);
  const auto up=RotateVector(parked.pose.rotation,{0,1,0});
  bool support=false;
  Require(world.ReadVehicleGrounded(craft.body,support),"lost rotor on slope");
  std::cout<<"rotor slope grounded="<<support<<" normal_x="<<up.x<<" drift_m="<<parked.pose.position.x-down.pose.position.x
           <<" horizontal_mps="<<parked.linearVelocity.x<<'\n';
  Require(support && std::abs(up.x+.215)<.05 &&
      std::abs(parked.pose.position.x-down.pose.position.x)<.1 && std::abs(parked.linearVelocity.x)<.1,
      "collective or levelling pushed the landed rotor off the slope");
  controls.velocity.y=4;
  world.Fly(craft.body,controls); Ticks(world,120);
  Require(Read(world,craft.body).pose.position.y>parked.pose.position.y+8,"rotor could not lift again from slope");
  std::cout<<"PASS rotor slope landing weight transfer and departure\n";
}
void RotorOrders() {
  using namespace rr2nw::navigation;
  PhysicsWorld world(Scene());
  auto request=Aircraft(3,MotionKind::Hover);
  request.body.flight.liftingRotor=true;
  const auto craft=world.Spawn(request);
  Require(craft.status==SpawnStatus::Created,"rotor route spawn failed");
  HoverFollower pilot;
  for (Point3 stop:{Point3{0,24,65},Point3{48,20,65},Point3{-12,26,15}}) {
    unsigned tick=0;
    for (;tick<600;++tick) {
      const auto status=pilot.Update(world,craft.body,stop,25);
      Require(status==HoverStatus::Moving || status==HoverStatus::Arrived,"clear rotor order rejected");
      world.Tick();
      if (status==HoverStatus::Arrived) break;
    }
    const auto state=Read(world,craft.body);
    Require(tick<600 && std::hypot(state.pose.position.x-stop.x,state.pose.position.y-stop.y,state.pose.position.z-stop.z)<.6 &&
        std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.8,"rotor overshot its marker or failed to settle");
  }
  std::cout<<"PASS rotor orders brake to three 3D markers\n";
}
void LandOnSlopes() {
  const auto box=[](Point3 half,double y) {
    std::vector<Point3> points;
    for (double x:{-half.x,half.x}) for (double dy:{-half.y,half.y}) for (double z:{-half.z,half.z})
      points.push_back({x,y+dy,z});
    return points;
  };
  // A narrow gondola below a wide rotor can stand on the slope in a fitted
  // pose. It also has to reach that pose through a real powered descent.
  const auto hull=PrepareLandingHull({box({.45,.25,1.1},-.75),box({5,.1,4},2)});
  for (double grade:{.0,.12,.25,.35}) for (double yaw:{0.,pi/2}) {
    auto site=Scene();
    for (auto& p:site->scene.models.front().mesh.vertices) p.y=grade*p.x;
    PhysicsWorld world(site);
    auto request=Aircraft(1,MotionKind::Hover);
    request.body.flight.liftingRotor=true;
    request.body.shape=ShapeKind::VehicleHull;
    request.body.vehicleHull=hull;
    request.pose.rotation={0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
    auto landing=request;
    landing.mode=SpawnMode::Grounded;
    landing.supportMaximumY=request.pose.position.y;
    Require(world.SelectGroundLayer(landing,false),"slope layer unavailable");
    const auto fitted=world.CheckPlacement(landing);
    Require(fitted.status==SpawnStatus::Created,"gondola cannot be parked on the test slope");
    const auto craft=world.Spawn(request);
    FlightIntent controls;
    controls.attitude=request.pose.rotation;
    controls.velocity.y=-8;
    Require(craft.status==SpawnStatus::Created && world.Fly(craft.body,controls),"gondola could not descend");
    Ticks(world,560);
    const auto rest=Read(world,craft.body);
    const auto up=RotateVector(rest.pose.rotation,{0,1,0});
    const auto required=RotateVector(fitted.pose.rotation,{0,1,0});
    const double alignment=up.x*required.x+up.y*required.y+up.z*required.z;
    const double drift=std::hypot(rest.pose.position.x,rest.pose.position.z);
    if (world.ReadRotorGround(craft.body)!=FlightGround::Supported || drift>=1 || alignment<.995 ||
        std::hypot(rest.linearVelocity.x,rest.linearVelocity.y,rest.linearVelocity.z)>.1) {
      std::cerr<<"gondola grade="<<grade<<" yaw="<<yaw<<" drift="<<drift<<" alignment="<<alignment<<'\n';
      throw std::runtime_error("gondola failed to settle on a feasible inclined pad");
    }
    controls.velocity.y=4;
    controls.attitude={0,std::sin((yaw+pi/2)*.5),0,std::cos((yaw+pi/2)*.5)};
    Require(world.Fly(craft.body,controls),"vertical departure refused");
    Ticks(world,100);
    const auto departure=Read(world,craft.body).pose.position;
    Require(departure.y-rest.pose.position.y>7 &&
        std::hypot(departure.x-rest.pose.position.x,departure.z-rest.pose.position.z)<.3,
        "gondola drifted away from its sloped pad during vertical departure");
  }
  std::cout<<"PASS narrow gondola landed and departed vertically on four grades in two headings\n";
}
void LandAcrossTriangleSeam() {
  auto site=Scene();
  auto& ground=site->scene.models.front().mesh;
  // Two upward-facing triangles meet along X + Z = 0. One slopes in
  // both horizontal directions, the other slopes only along Z.
  ground.vertices={{-50,-12.5,50},{50,0,50},{50,12.5,-50},{-50,12.5,-50}};
  ground.triangles={{0,1,2},{0,2,3}};
  const auto hull=PrepareLandingHull({
      {{-.55,-1,-.65},{.55,-1,-.65},{-.3,-1,.9},{.3,-1,.9},
       {-.95,.1,-1.3},{.95,.1,-1.3},{-.65,.1,1.6},{.65,.1,1.6}},
      {{-.1,-1,-.6},{.1,-1,-.6},{0,-1,-4},{-.1,-.7,-.6},{.1,-.7,-.6},{0,-.7,-4.2}},
      {{-5,2,0},{5,2,0},{0,2,4},{0,2,-4},{0,2.3,0}}});
  for (unsigned heading=0;heading<360;heading+=45) {
    PhysicsWorld world(site);
    auto request=Aircraft(1,MotionKind::Hover);
    request.body.shape=ShapeKind::VehicleHull;
    request.body.vehicleHull=hull;
    auto& flight=request.body.flight;
    flight.liftingRotor=true; flight.speed=20; flight.climbSpeed=30; flight.acceleration=80;
    flight.turnRate=pi/2; flight.angularAcceleration=flight.turnRate/.8;
    const double halfYaw=heading*pi/360;
    request.pose.rotation={0,std::sin(halfYaw),0,std::cos(halfYaw)};
    const auto craft=world.Spawn(request);
    FlightIntent down; down.attitude=request.pose.rotation; down.velocity.y=-flight.climbSpeed;
    Require(craft.status==SpawnStatus::Created && world.Fly(craft.body,down),"seam approach refused");
    Ticks(world,560);
    Require(world.ReadRotorGround(craft.body)==FlightGround::Supported,"gear failed to bear across the seam");
    down.powered=false;
    Require(world.Fly(craft.body,down),"seam landing engine shutdown refused");
    Ticks(world,40);
    const auto state=Read(world,craft.body);
    Require(world.ReadRotorGround(craft.body)==FlightGround::Supported &&
        std::hypot(state.pose.position.x,state.pose.position.z)<.3 &&
        std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z)<.1,
        "landed aircraft drifted or lost its footing with power off");
  }
  std::cout<<"PASS rotor landed across two grades at all eight headings\n";
}
void RotorHoldsStation() {
  PhysicsWorld world(Scene());
  auto request=Aircraft(5,MotionKind::Hover);
  request.body.flight.liftingRotor=true;
  const auto craft=world.Spawn(request);
  Require(craft.status==SpawnStatus::Created && world.Fly(craft.body,{}),"could not establish hover");
  Ticks(world,40);
  const auto origin=Read(world,craft.body).pose.position;
  Require(world.ApplyImpulse(craft.body,{5000,0,0}),"hover disturbance refused");
  Ticks(world,30);
  const auto displaced=Read(world,craft.body).pose.position;
  Require(displaced.x>origin.x+1,"rotor absorbed the impulse without travelling");
  const auto archive=world.CaptureArchive(15);
  Ticks(world,600);
  const auto end=Read(world,craft.body);
  Require(std::hypot(end.pose.position.x-origin.x,end.pose.position.z-origin.z)<.2 &&
      std::hypot(end.linearVelocity.x,end.linearVelocity.z)<.1,"rotor could not regain its hover point");
  const auto expected=world.Capture();
  Require(world.RestoreArchive(archive,15,[&](auto,auto){return request.body;}),"hover point archive refused");
  Ticks(world,600);
  Require(world.SamePhysicalState(expected),"restored hover point or flight diverged");
  std::cout<<"PASS rotor returns from lateral impulse and restores station from disk format\n";
}
void NarrowStationExit() {
  using namespace rr2nw::navigation;
  auto level=Scene();
  // The vehicle must back out of a slot slightly wider than its hull.
  for (double x:{-1.5,1.5})
    level->boxSurfaces.push_back({{{x,20,0},{}},{.25,3,12},1});
  PhysicsWorld world(level);
  auto request=Aircraft(1,MotionKind::Hover);
  request.body.shape=ShapeKind::Box;
  request.body.dimensions={1,.8,4};
  const auto vehicle=world.Spawn(request);
  Require(vehicle.status==SpawnStatus::Created,"station vehicle spawn");
  const auto start=request.pose.position;
  const Point3 goal{0,20,-20};
  Require(!world.ClearHoverLeg(vehicle.body,start,goal) && world.ClearHoverLeg(vehicle.body,start,goal,0.) &&
      !world.ClearHoverLeg(vehicle.body,start,goal,pi/2),"slot must accept only the aligned hull");
  Require(world.ClearHoverTurn(vehicle.body,start,2*pi-.02,.02) &&
      !world.ClearHoverTurn(vehicle.body,start,0,pi/4),"slot turn must use the swept angle of the hull");
  HoverFollower pilot;
  for (unsigned tick=0;tick<400;++tick) {
    const auto status=pilot.Update(world,vehicle.body,goal,8,true);
    const auto state=Read(world,vehicle.body);
    Require(std::abs(state.pose.rotation.y)<.001 && std::abs(state.pose.position.x)<.01,"vehicle turned into the wall");
    if (status==HoverStatus::Arrived) {
      Require(std::abs(state.pose.position.z-goal.z)<.55,"station exit reported a distant arrival");
      Require(world.Remove(vehicle.body),"station exit could not clear first vehicle");
      request.body.flight.reverseSpeed=0;
      const auto forwardOnly=world.Spawn(request);
      HoverFollower restricted;
      Require(forwardOnly.status==SpawnStatus::Created &&
          restricted.Update(world,forwardOnly.body,goal,8,true)==HoverStatus::Waiting,
          "station accepted a reverse manoeuvre without a reverse drive");
      return;
    }
    Require(status==HoverStatus::Moving,"aligned vehicle failed to leave station");
    world.Tick();
  }
  throw std::runtime_error("station exit timed out");
}
void CornerPost() {
  auto level=Scene();
  level->boxSurfaces.push_back({{{2.6,20,2.6},{}},{.15,2,.15},1});
  PhysicsWorld world(level);
  auto request=Aircraft(1,MotionKind::Hover);
  request.body.dimensions={.5,.6,4};
  const auto vehicle=world.Spawn(request);
  const auto p=request.pose.position;
  Require(vehicle.status==SpawnStatus::Created &&
      world.ClearHoverLeg(vehicle.body,p,p,pi/2) &&
      !world.ClearHoverTurn(vehicle.body,p,0,pi/2) && world.ClearHoverTurn(vehicle.body,p,0,-pi/2),
      "turn must detect a post between two clear headings and allow the opposite arc");
  const Pose from{{-1,20,0},{}};
  const Pose to{{1,20,0},{0,std::sin(pi/4),0,std::cos(pi/4)}};
  Require(world.ClearHoverMotion(vehicle.body,from,from) && world.ClearHoverMotion(vehicle.body,to,to) &&
      !world.ClearHoverMotion(vehicle.body,from,to),"moving and turning hull missed the post between its endpoints");
  const Pose opposite{to.position,{0,-std::sin(pi/4),0,std::cos(pi/4)}};
  Require(world.ClearHoverMotion(vehicle.body,from,opposite) &&
      !world.ClearHoverMotion(vehicle.body,from,{to.position,{0,0,0,0}}),"invalid or clear motion misclassified");
  const Pose nearPost{{1.85,20,2.6},{}};
  Require(world.ClearHoverMotion(vehicle.body,nearPost,nearPost) && !world.ClearHoverMotion(vehicle.body,nearPost,nearPost,.25) &&
      !world.ClearHoverMotion(vehicle.body,from,opposite,-1),"hover path ignored the requested clearance");
}
void InclinedPassage() {
  using namespace rr2nw::navigation;
  const double pitch=.32;
  const Quaternion slope{-std::sin(.5*pitch),0,0,std::cos(.5*pitch)};
  auto level=Scene();
  const Point3 end{0,20+24*std::tan(pitch),24};
  // Floor and ceiling admit the pitched hull throughout this incline.
  const auto normal=RotateVector(slope,{0,1,0});
  for (double h:{-1.1,1.1}) {
    const Point3 center{0,end.y+h*normal.y,end.z+h*normal.z};
    level->boxSurfaces.push_back({{center,slope},{7,.2,9},1});
  }
  PhysicsWorld world(level);
  auto request=Aircraft(3,MotionKind::Hover);
  request.body.dimensions={1,.6,4};
  const auto vehicle=world.Spawn(request);
  Require(vehicle.status==SpawnStatus::Created && !world.ClearHoverLeg(vehicle.body,end,end,0.) &&
      world.ClearHoverMotion(vehicle.body,{end,slope},{end,slope}),"slope must require a pitched hull");
  std::vector<HullOverlap> hits;
  Require(world.InspectHullOverlaps(vehicle.body,{end,{}},hits) && !hits.empty(),"missing incline overlap");
  for (const auto& hit:hits)
    Require(hit.surface && !hit.unit && hit.depth>0 && std::abs(hit.point.z-end.z)<6,
        "incline overlap lost its world surface or contact coordinates");
  Require(world.InspectHullOverlaps(vehicle.body,{end,slope},hits) && hits.empty(),"stale incline overlap in clear pose");
  const Point3 com{0,1.7,0},offset=RotateVector(slope,com);
  const Point3 marker{end.x-offset.x,end.y-offset.y,end.z-offset.z};
  GuidewayPassage passage({end,slope},request.pose.position,8.25);
  std::vector<Pose> path;
  auto search=GuidewayPassage::Result::Searching;
  search=passage.Advance(world,vehicle.body,request.pose,path);
  Require(search==GuidewayPassage::Result::Searching,"fixture connected before the search could be checkpointed");
  archive::Writer frontier;
  passage.WriteState(frontier);
  const auto frontierBytes=frontier.Seal();
  auto frontierIn=archive::Reader::Open(frontierBytes);
  auto resumed=GuidewayPassage::ReadState(frontierIn);
  Require(frontierIn.pos==frontierIn.end,"trailing guideway search data");
  std::vector<Pose> resumedPath;
  for (unsigned tick=0;tick<200 && search==GuidewayPassage::Result::Searching;++tick) {
    search=passage.Advance(world,vehicle.body,request.pose,path);
    Require(resumed.Advance(world,vehicle.body,request.pose,resumedPath)==search,"loaded search advanced on a different tick");
  }
  Require(path.size()==resumedPath.size(),"loaded search returned a different manoeuvre");
  for (std::size_t i=0;i<path.size();++i) {
    archive::Writer a,b;
    a(path[i].position,path[i].rotation); b(resumedPath[i].position,resumedPath[i].rotation);
    Require(a.bytes==b.bytes,"loaded aperture search chose a different pose");
  }
  Require(search==GuidewayPassage::Result::Connected && !path.empty() && path.back().position.z==end.z,
      "backwards search did not connect the incline to its target");
  auto from=request.pose;
  for (const auto& pose:path) {
    Require(world.ClearHoverMotion(vehicle.body,from,pose),"passage contained an unchecked link");
    from=pose;
  }
  GuidewayPassage departure({end,slope},request.pose.position,8.25,true);
  search=GuidewayPassage::Result::Searching;
  for (unsigned tick=0;tick<200 && search==GuidewayPassage::Result::Searching;++tick)
    search=departure.Advance(world,vehicle.body,request.pose,path);
  Require(search==GuidewayPassage::Result::Connected && !path.empty() && path.back().position.z==request.pose.position.z,
      "outgoing search ended at its own starting gate");
  from={end,slope};
  for (const auto& pose:path) {
    Require(world.ClearHoverMotion(vehicle.body,from,pose),"outgoing link was only clear in reverse");
    from=pose;
  }
  HoverFollower pilot;
  PhysicsWorld receiver(level);
  std::optional<HoverFollower> restored;
  for (unsigned tick=0;tick<900;++tick) {
    if (tick==25) {
      Require(receiver.Restore(world.Capture()),"could not load flight world");
      archive::Writer out; pilot.WriteState(out);
      const auto bytes=out.Seal();
      auto in=archive::Reader::Open(bytes);
      restored=HoverFollower::ReadState(in,request.body.flight,{});
      Require(in.pos==in.end,"trailing hover course data");
    }
    const auto status=pilot.Update(world,vehicle.body,marker,10,true,com);
    Require(status!=HoverStatus::Invalid,"pitched hover intent rejected");
    if (restored) {
      Require(restored->Update(receiver,receiver.Find(request.body.unit),marker,10,true,com)==status,
          "loaded hover changed its arrival tick");
      receiver.Tick();
    }
    world.Tick();
    const auto state=Read(world,vehicle.body);
    if (status==HoverStatus::Arrived) {
      Require(restored && receiver.SamePhysicalState(world.Capture()),"loaded inclined flight diverged");
      const auto actual=RotateVector(state.pose.rotation,com);
      const auto p=state.pose.position;
      Require(std::hypot(p.x-actual.x-marker.x,p.y-actual.y-marker.y,p.z-actual.z-marker.z)<.55,
          "pitched vehicle advanced while its model origin was outside the marker");
      return;
    }
  }
  throw std::runtime_error("hover vehicle failed to enter the inclined passage");
}
void CookedGuideway() {
  using namespace rr2nw::navigation;
  const auto directory=std::filesystem::temp_directory_path()/("rr2nw-guideway-test-"+
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  Require(std::filesystem::create_directory(directory),"could not reserve guideway test directory");
  struct Cleanup {
    std::filesystem::path path;
    ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path,ec); }
  } cleanup{directory};
  const Pose start{{0,20,0},{}},finish{{0,20,20},{}};
  const GuidewayRecording saved{start,{{{0,20,10},{}},finish}};
  Require(WriteGuidewayRecording(directory,finish.position,saved),"could not cook guideway");
  GuidewayRecording loaded;
  Require(ReadGuidewayRecording(directory,finish.position,start,loaded) && loaded.stops.size()==2 &&
      !ReadGuidewayRecording(directory,finish.position,{{3,20,0},{}},loaded),"guideway approach mismatch");
  const GuidewayFileSource bundled=[&](const std::filesystem::path& name){ return directory/name; };
  Require(ReadGuidewayRecording({},finish.position,start,loaded,bundled) &&
      !ReadGuidewayRecording({},finish.position,{{3,20,0},{}},loaded,bundled),"packaged guideway lost its approach check");
  Require(ReadGuidewayRecording(directory,finish.position,start,loaded,[](const auto&){return std::filesystem::path{};}),
      "missing Level guideway hid a valid local recording");
  PhysicsWorld world(Scene());
  const auto aircraft=world.Spawn(Aircraft(7,MotionKind::Hover));
  HoverFollower pilot;
  pilot.SetPassageDirectory({},false,bundled);
  Require(pilot.Update(world,aircraft.body,finish.position,8,true)==HoverStatus::Moving && pilot.LoadedPassages()==1,
      "follower did not use the cooked manoeuvre");
  auto blocker=Aircraft(8,MotionKind::Hover);
  blocker.pose.position={0,20,8};
  Require(world.Spawn(blocker).status==SpawnStatus::Created &&
      !world.ClearHoverMotion(aircraft.body,start,loaded.stops.front()),"moving obstruction absent from cooked path");
  const auto status=pilot.Update(world,aircraft.body,finish.position,8,true);
  Require(status!=HoverStatus::Arrived && pilot.LoadedPassages()==1,"obstructed recording replayed or advanced the route");
  const auto file=std::filesystem::directory_iterator(directory)->path();
  { std::ofstream damaged(file); damaged<<"2\n0 20 0 0 0 0 1\n0 20 10 0 0 0 1\n"; }
  Require(!ReadGuidewayRecording(directory,finish.position,start,loaded),"truncated guideway accepted");
}
void OffsetStationMarker() {
  using namespace rr2nw::navigation;
  auto level=Scene();
  for (double x:{-1.5,1.5})
    level->boxSurfaces.push_back({{{x,20,0},{}},{.25,3,20},1});
  PhysicsWorld world(level);
  auto request=Aircraft(2,MotionKind::Hover);
  request.body.dimensions={1,.8,4};
  const auto vehicle=world.Spawn(request);
  const Point3 marker{.55,20,-8};
  Require(vehicle.status==SpawnStatus::Created && !world.ClearHoverLeg(vehicle.body,marker,marker,0.),
      "fixture must place the centred wagon in the wall");
  HoverFollower pilot;
  for (unsigned tick=0;tick<600;++tick) {
    const auto status=pilot.Update(world,vehicle.body,marker,8,true);
    Require(status!=HoverStatus::Invalid,"lost station vehicle");
    world.Tick();
    const auto p=Read(world,vehicle.body).pose.position;
    Require(std::abs(p.x)<.251,"station approach clipped the side wall");
    if (status==HoverStatus::Arrived) {
      Require(std::hypot(p.x-marker.x,p.y-marker.y,p.z-marker.z)<.55,"advanced outside mission radius");
      return;
    }
  }
  throw std::runtime_error("vehicle failed to reach the clear part of the marker");
}
void HoverRoute() {
  using namespace rr2nw::navigation;
  auto level=Scene(true);
  for (auto& vertex:level->scene.models[1].mesh.vertices) {
    vertex.x*=.12;
    vertex.y*=.025;
  }
  PhysicsWorld world(level);
  const auto aircraft=world.Spawn(Aircraft(81,MotionKind::Hover));
  Require(aircraft.status==SpawnStatus::Created,"route aircraft spawn");
  const Point3 goal{0,24,50};
  Require(!world.ClearHoverLeg(aircraft.body,Read(world,aircraft.body).pose.position,goal),"direct leg missed wall");
  HoverFollower train;
  const auto station=Read(world,aircraft.body).pose.position;
  for (int tick=0;tick<45;++tick) {
    Require(train.Update(world,aircraft.body,goal,15,true)==HoverStatus::Waiting,"rail vehicle left blocked guideway");
    world.Tick();
  }
  const auto held=Read(world,aircraft.body).pose.position;
  Require(std::hypot(held.x-station.x,held.y-station.y,held.z-station.z)<.03,"rail vehicle drifted while waiting");
  HoverFollower route;
  BodyState previous=Read(world,aircraft.body);
  bool crossed=false,arrived=false;
  for (int tick=0;tick<1800 && !arrived;++tick) {
    const auto status=route.Update(world,aircraft.body,goal,15);
    Require(status!=HoverStatus::Invalid && status!=HoverStatus::Waiting,"route failed to plan around wall");
    arrived=status==HoverStatus::Arrived;
    world.Tick();
    const auto state=Read(world,aircraft.body);
    const auto a=previous.pose.position,b=state.pose.position;
    Require(std::hypot(b.x-a.x,b.y-a.y,b.z-a.z)<.5,"route jumped through space");
    if (a.z<=20 && b.z>20) {
      Require(b.y>25.5 || std::abs(b.x)>13,"route crossed wall");
      crossed=true;
    }
    previous=state;
  }
  const auto p=previous.pose.position;
  Require(crossed && arrived && std::hypot(goal.x-p.x,goal.y-p.y,goal.z-p.z)<.55,"hover missed 3D goal");
  auto obstacle=Aircraft(82,MotionKind::Hover);
  const Point3 occupied{10,27,48};
  obstacle.pose.position=occupied;
  const auto other=world.Spawn(obstacle);
  Require(other.status==SpawnStatus::Created,"obstacle spawn");
  Require(route.Update(world,aircraft.body,occupied,10)==HoverStatus::Waiting,"route accepted occupied destination");
  Require(route.Update(world,aircraft.body,{10,30,38},10)==HoverStatus::Moving,"new order ignored during retry delay");
  Require(route.Update(world,aircraft.body,occupied,10)==HoverStatus::Waiting,"obsolete leg survived new order");
  Require(world.Remove(other.body),"obstacle removal");
  for (unsigned tick=0;tick<600;++tick) {
    const auto status=route.Update(world,aircraft.body,occupied,10);
    Require(status!=HoverStatus::Invalid,"retry invalid");
    if (status==HoverStatus::Arrived) {
      std::cout<<"PASS hover-route wall-clearance altitude occupied-goal retarget retry\n";
      return;
    }
    world.Tick();
  }
  throw std::runtime_error("route failed to resume after clearance");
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
  // Keep the stick centred and cut the throttle. A moving wing carries the
  // fuselage through the first second of the glide, even with the engine off.
  cruise.velocity={}; cruise.powered=false;
  world.Fly(flying.body,cruise); Ticks(world,40);
  const auto glide=Read(world,flying.body);
  Require(glide.pose.position.z>after.pose.position.z+15 && glide.pose.position.y>after.pose.position.y-1 &&
      glide.linearVelocity.z<after.linearVelocity.z,"plane lost its wing or did not shed speed in the glide");
  bool grounded=false;
  for (unsigned i=0;i<2400 && !grounded;++i) {
    world.Tick();
    Require(world.ReadVehicleGrounded(flying.body,grounded),"lost gliding aircraft");
  }
  const auto touchdown=Read(world,flying.body);
  Ticks(world,300);
  const auto parked=Read(world,flying.body);
  Require(grounded && touchdown.linearVelocity.z>2 && parked.pose.position.z>touchdown.pose.position.z+1 &&
      std::hypot(parked.linearVelocity.x,parked.linearVelocity.z)<.1,"wing failed touchdown and rollout");
  std::cout << "PASS plane minimum-speed-lift no-stationary-or-slow-hover profile-gravity glide rollout_m="
            <<parked.pose.position.z-touchdown.pose.position.z<<'\n';
}
void PlaneTurn() {
  PhysicsWorld world(Scene());
  const auto plane=world.Spawn(Aircraft(1,MotionKind::Plane));
  Require(plane.status==SpawnStatus::Created,"banked turn fixture");
  FlightIntent intent; intent.velocity.z=20;
  world.Fly(plane.body,intent); Ticks(world,120);
  const auto start=Read(world,plane.body);
  // Ask for a heading off the nose. The lift from the banked wing has to
  // change the flight path. The pilot never requests lateral velocity.
  intent.attitude={0,std::sin(pi/4),0,std::cos(pi/4)};
  world.Fly(plane.body,intent);
  double bank=0;
  for (unsigned tick=0;tick<120;++tick) {
    world.Tick();
    const auto body=Read(world,plane.body);
    bank=std::max(bank,RotateVector(body.pose.rotation,{0,1,0}).x);
  }
  const auto end=Read(world,plane.body);
  Require(bank>.5 && end.pose.position.x>start.pose.position.x+6 && end.linearVelocity.x>8,
      "heading command did not fly a banked turn");
  const auto turning=world.Capture();
  Ticks(world,120);
  const auto expected=world.Capture();
  Require(world.Restore(turning),"banked turn restore refused");
  Ticks(world,120);
  Require(world.SamePhysicalState(expected),"banked turn diverged after restore");
  std::cout<<"PASS plane banked-turn bank_x="<<bank<<" crossrange="<<end.pose.position.x-start.pose.position.x<<'\n';
}
void WingPatrol() {
  using rr2nw::navigation::FlyPlaneLeg;
  // A rising and descending circuit, flown in both senses from different
  // spawn positions. The third circuit has a short closing segment between
  // two ordinary, separately observed markers.
  for (unsigned variant=0;variant<3;++variant) {
    const int side=variant==0 ? -1 : 1;
    PhysicsWorld world(Scene());
    auto request=Aircraft(1,MotionKind::Plane);
    const unsigned count=variant==2 ? 13 : 12;
    std::vector<Point3> points(count);
    for (unsigned i=0;i<count;++i) {
      const double a=i==12 ? 2*pi-.0125 : 2*pi*i/12;
      points[i]={side*(90-90*std::cos(a))+side*120,70+12*std::sin(2*a),110*std::sin(a)};
    }
    request.pose.position=points.front();
    const auto course=rr2nw::navigation::PlanPlaneCourse(points,0,request.body.flight,18.);
    const auto craft=world.Spawn(request);
    Require(craft.status==SpawnStatus::Created,"fixed-wing patrol fixture refused");
    auto handle=craft.body;
    unsigned from=0;
    double worst=0,lowestSpeed=100;
    for (unsigned tick=0;tick<3600 && from<count;++tick) {
      const auto body=Read(world,handle);
      const auto& leg=course[from];
      const auto intent=FlyPlaneLeg(leg,body,request.body.flight,leg.cruise,course[(from+1)%count].cruise);
      Require(world.Fly(handle,intent),"fixed-wing pilot was refused");
      if (tick==350) {
        const auto archive=world.CaptureArchive(19);
        Ticks(world,20);
        const auto expected=world.Capture();
        Require(world.RestoreArchive(archive,19,[&](auto,auto){return request.body;}),"wing pilot archive refused");
        Ticks(world,20);
        Require(world.SamePhysicalState(expected),"wing pilot controls changed across archive");
        Require(world.RestoreArchive(archive,19,[&](auto,auto){return request.body;}),"wing patrol rewind refused");
        handle=world.Find(request.body.unit);
      }
      world.Tick();
      const auto after=Read(world,handle);
      const auto p=after.pose.position;
      const double error=std::hypot(p.x-leg.end.x,p.y-leg.end.y,p.z-leg.end.z);
      if (error<.55) {
        lowestSpeed=std::min(lowestSpeed,std::hypot(after.linearVelocity.x,after.linearVelocity.y,after.linearVelocity.z));
        worst=std::max(worst,error);
        ++from;
      }
    }
    Require(from==count && lowestSpeed>request.body.flight.minimumFlyingSpeed,"wing missed or stopped at a circuit marker");
    std::cout<<"PASS wing circuit side="<<side<<" markers="<<from<<" worst_m="<<worst<<" minimum_marker_mps="<<lowestSpeed<<'\n';
  }
}
void CoordinatedTurn() {
  // Hold the same level-turn command as the cockpit at two world gravities.
  // Heading is measured from velocity, so yawing the model alone cannot pass.
  for (double gravity:{6.,9.81}) {
    PhysicsWorld world(Scene());
    auto request=Aircraft(2,MotionKind::Plane);
    request.pose.position.y=150;
    request.body.flight.gravity=gravity;
    request.body.flight.speed=35;
    const auto craft=world.Spawn(request);
    Require(craft.status==SpawnStatus::Created,"coordinated turn spawn refused");
    FlightIntent intent;
    intent.velocity.z=request.body.flight.speed;
    world.Fly(craft.body,intent); Ticks(world,160);
    const auto start=Read(world,craft.body).pose.position;
    double course=0;
    unsigned tick=0;
    for (;tick<400 && course<pi/4;++tick) {
      const double command=course+1.;
      intent.attitude={0,std::sin(command/2),0,std::cos(command/2)};
      world.Fly(craft.body,intent); world.Tick();
      const auto body=Read(world,craft.body);
      course=std::atan2(body.linearVelocity.x,body.linearVelocity.z);
    }
    const double descent=start.y-Read(world,craft.body).pose.position.y;
    std::cout<<"coordinated turn gravity="<<gravity<<" ticks="<<tick<<" descent_m="<<descent<<'\n';
    Require(course>=pi/4 && std::abs(descent)<2.,"centred elevator failed to maintain height in a banked turn");
  }
}
void TaxiPlane() {
  PhysicsWorld world(Scene());
  auto request=Aircraft(1,MotionKind::Plane);
  request.mode=SpawnMode::Grounded;
  request.supportMinimumY=-1; request.supportMaximumY=1;
  const auto plane=world.Spawn(request);
  Require(plane.status==SpawnStatus::Created,"taxi fixture refused");
  FlightIntent taxi; taxi.velocity.z=5;
  world.Fly(plane.body,taxi); Ticks(world,80);
  const auto start=Read(world,plane.body);
  taxi.attitude={0,std::sin(pi/4),0,std::cos(pi/4)};
  world.Fly(plane.body,taxi); Ticks(world,40);
  const auto corner=world.Capture();
  Ticks(world,160);
  const auto end=Read(world,plane.body);
  bool onGround=false;
  const auto nose=RotateVector(end.pose.rotation,{0,0,1});
  Require(world.ReadVehicleGrounded(plane.body,onGround) && onGround && nose.x>.6 &&
      end.pose.position.x>start.pose.position.x+2,"plane could not taxi around a ground corner below flying speed");
  const auto expected=world.Capture();
  Require(world.Restore(corner),"taxi checkpoint refused");
  Ticks(world,160);
  Require(world.SamePhysicalState(expected),"ground steering changed after restore");
  std::cout<<"PASS plane taxi below flying speed crossrange="<<end.pose.position.x-start.pose.position.x<<'\n';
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
  try { HoverPatrolTerrain(); SkidParking(); ThreeBearingFeet(); Hover(); HoverRoute(); NarrowStationExit(); CornerPost(); OffsetStationMarker(); InclinedPassage(); CookedGuideway();
    LiftingRotor(); RotorSupportAtEdge(); RotorSlopeLanding(); RotorOrders(); RotorHoldsStation(); LandOnSlopes(); LandAcrossTriangleSeam();
    Plane(); PlaneTurn(); CoordinatedTurn(); WingPatrol(); TaxiPlane(); CollisionAndRestore(); Contacts(); return 0; }
  catch (const std::exception& e) { std::cerr << "flight FAIL " << e.what() << '\n'; return 1; }
}
