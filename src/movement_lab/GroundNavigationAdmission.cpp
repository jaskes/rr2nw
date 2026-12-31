#include "GroundNavigation.h"
#include "FollowingSlot.h"
#include "GroundCharacterFollower.h"
#include "GroundVehicleFollower.h"
#include "WheeledManeuver.h"
#include "PatrolTurn.h"
#include "PatrolRecording.h"
#include "PatrolWalk.h"
#include "NavigationArchive.h"
#include "GroundTileArchive.h"
#include "TerrainRoute.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
constexpr double kPi=3.14159265358979323846;
unsigned checks=0;
void Require(bool condition,const char* message) {
  if (!condition) throw std::runtime_error(message);
  ++checks;
}
BodyDefinition Soldier() {
  BodyDefinition body;
  body.unit=1001; body.profile=1001; body.motion=MotionKind::Character;
  body.shape=ShapeKind::Capsule; body.dimensions={.35,.70,.35}; body.mass=85;
  body.character={3.5,14,40*kPi/180,.30,.20};
  return body;
}
BodyDefinition Walker() {
  auto body=Soldier(); body.unit=1002; body.profile=1002;
  body.dimensions={1.95,1.05,1.95}; body.mass=2500;
  body.character={8,12,35*kPi/180,.55,.35}; return body;
}
GroundBakeSettings Settings(const BodyDefinition& body) {
  GroundBakeSettings settings;
  settings.tileSize=8; // Small known scenes exercise the same tiled builder.
  // The ledge filter compares the full min/max neighbour range, not one
  // neighbour's step. .5m cells discard a valid walker30deg ramp (.577m>.55m).
  settings.cellSize=body.profile==1002 ? .25 : .125;
  return settings;
}
StaticPlacement Identity() {
  StaticPlacement placement{};
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  return placement;
}
std::shared_ptr<WorldDefinition> Scene(const std::string& identity) {
  auto world=std::make_shared<WorldDefinition>();
  world->identity=identity; world->bounds={{0,-10,-16},{32,50,0}};
  world->scene.models.resize(1); world->scene.placements.push_back(Identity());
  return world;
}
void Quad(TriangleMesh& mesh,Point3 a,Point3 b,Point3 c,Point3 d) {
  const auto base=static_cast<std::uint32_t>(mesh.vertices.size());
  mesh.vertices.insert(mesh.vertices.end(),{a,b,c,d});
  mesh.triangles.push_back({base,base+1,base+2}); mesh.triangles.push_back({base,base+2,base+3});
}
void Floor(WorldDefinition& world,double x0=0,double x1=32,double z0=-16,double z1=0,double y=0) {
  Quad(world.scene.models[0].mesh,{x0,y,z0},{x0,y,z1},{x1,y,z1},{x1,y,z0});
}
void Box(WorldDefinition& world,Point3 low,Point3 high) {
  auto& mesh=world.scene.models[0].mesh;
  const Point3 a{low.x,low.y,low.z},b{high.x,low.y,low.z},c{high.x,low.y,high.z},d{low.x,low.y,high.z};
  const Point3 e{low.x,high.y,low.z},f{high.x,high.y,low.z},g{high.x,high.y,high.z},h{low.x,high.y,high.z};
  Quad(mesh,e,h,g,f); Quad(mesh,a,b,c,d); Quad(mesh,a,e,f,b);
  Quad(mesh,d,c,g,h); Quad(mesh,a,d,h,e); Quad(mesh,b,f,g,c);
}
void Corridor(WorldDefinition& world,double width) {
  Floor(world);
  Box(world,{12,0,-16},{20,10,-8-width*.5});
  Box(world,{12,0,-8+width*.5},{20,10,0});
}
SpawnRequest Request(const BodyDefinition& body,Point3 foot,double band=.15) {
  SpawnRequest request;
  request.body=body;
  request.pose.position={foot.x,foot.y+body.dimensions.x+body.dimensions.y,foot.z};
  request.supportMinimumY=foot.y-band; request.supportMaximumY=foot.y+band;
  request.maximumSlopeRadians=body.character.slopeRadians;
  return request;
}
GroundPathResult Run(GroundPathSearch& search,unsigned slice=256,const GroundArrivalArea* area=nullptr) {
  for (unsigned i=0;i<65537;++i) {
    const auto& result=AdvanceGroundPath(search,slice,area);
    if (result.status!=GroundPathStatus::Pending) return result;
  }
  throw std::runtime_error("query did not respect finite work budget");
}

void OccupiedFollowingSlot(bool narrow) {
  auto scene=Scene("following slot under bridge");
  if (narrow) Corridor(*scene,1.4);
  else Floor(*scene);
  Floor(*scene,0,32,-16,0,6);
  PhysicsWorld world(scene);
  auto person=Soldier();
  const auto follower=world.Spawn(Request(person,{9,0,-8})).body;
  person.unit++;
  auto facing=Request(person,{17,0,-8});
  facing.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto leader=world.Spawn(facing).body;
  constexpr double gap=1.4;
  const auto slot=FindFollowingSlot(world,follower,leader,gap,0);
  Require(slot && slot->index==0 && slot->marker.x<16 && std::abs(slot->marker.y)<.05 &&
      std::abs(slot->marker.z+8)<.05,"follower lost the road level or heading in the aisle");
  ++person.unit;
  const auto occupant=world.Spawn(Request(person,slot->marker)).body;
  Require(occupant.unit!=0,"third walker failed to occupy the rear slot");
  const auto alternative=FindFollowingSlot(world,follower,leader,gap,0);
  if (narrow) Require(!alternative,"follower chose an occupied slot or one inside an aisle wall");
  else Require(alternative && alternative->index!=0 && std::abs(alternative->marker.z+8)>1,
      "follower failed to find a clear rear quarter");
  Require(world.Remove(occupant),"failed to clear the occupied slot");
  const auto reopened=FindFollowingSlot(world,follower,leader,gap,0);
  Require(reopened && reopened->index==0,"follower missed the reopened slot");
  std::cout<<"PASS following slot width="<<(narrow ? "1.4m" : "open")
      <<" occupied="<<(alternative ? "alternate" : "wait")<<" reopened=1 deck=lower\n";
}
GroundPathResult Route(const GroundNavMesh& mesh,const PhysicsWorld& physics,const BodyDefinition& body,
    Point3 from,Point3 to,const GroundQueryLimits& limits={},unsigned slice=256) {
  const auto start=ResolveGroundEndpoint(mesh,physics,Request(body,from));
  const auto goal=ResolveGroundEndpoint(mesh,physics,Request(body,to));
  if (start.reason!=GroundReason::None||goal.reason!=GroundReason::None) {
    std::cerr << "endpoint failure start=" << GroundReasonName(start.reason)
              << " goal=" << GroundReasonName(goal.reason) << '\n';
    throw std::runtime_error("expected physically valid analytical endpoints");
  }
  auto search=BeginGroundPath(mesh,start,goal,limits);
  return Run(search,slice);
}
void ExpectPath(std::shared_ptr<WorldDefinition> definition,const BodyDefinition& body,
    Point3 from,Point3 to,GroundPathStatus expected,const char* label,GroundTileRect tiles={0,0,4,2}) {
  const auto mesh=BakeGroundNavigation(definition,body,tiles,Settings(body));
  PhysicsWorld physics(definition);
  const auto result=Route(mesh,physics,body,from,to);
  if (result.status!=expected)
    std::cerr << label << " status=" << int(result.status) << " reason=" << GroundReasonName(result.reason)
              << " details=" << result.nativeDetails << " polygons=" << mesh.Report().polygons << '\n';
  Require(result.status==expected,label);
  Require(!result.corridor.empty()&&!result.corners.empty(),"completed full/partial result lost its prefix");
  if (expected==GroundPathStatus::Full) {
    Require(result.reason==GroundReason::None&&result.nativeDetails==0,"full path contains failure details");
    Require(std::abs(result.corners.back().x-to.x)<1e-5&&std::abs(result.corners.back().z-to.z)<1e-5,
        "full path does not terminate at requested horizontal point");
  }
  std::cout << "PASS " << label << " profile=" << body.profile << " tiles=" << mesh.Report().tiles
      << " polygons=" << mesh.Report().polygons << " scratch_peak=" << mesh.Report().scratchPeakBytes
      << " resident=" << mesh.Report().residentBytes << " walkable_before_ledges=" << mesh.Report().walkableBeforeLedges
      << " ledge_filtered=" << mesh.Report().ledgeFilteredSpans << '\n';
}
template<class Action> void ExpectBakeFailure(GroundReason expected,Action action,const char* message) {
  bool matched=false;
  try { action(); }
  catch (const GroundNavigationError& error) {
    matched=error.Reason()==expected;
    if (!matched) std::cerr << "unexpected bake rejection " << GroundReasonName(error.Reason()) << ": " << error.what() << '\n';
  }
  Require(matched,message);
}
void EmptyMemory() {
  const auto memory=ReadGroundNavigationMemory();
  Require(memory.scratchBytes==0&&memory.residentBytes==0&&memory.queryBytes==0&&memory.trackedAllocations==0,
      "navigation allocation outlived its owner");
}

BodyDefinition Chassis(MotionKind kind) {
  BodyDefinition body;
  body.unit=21; body.profile=21; body.motion=kind; body.mass=1450;
  body.dimensions={.8,.45,1.5};
  body.chassis.axles={{{.9,-.25,-1},.45,.2},{{.9,-.25,1},.45,.2}};
  return body;
}
void WheeledDeckJoint() {
  for (double side:{-1.,1.}) {
    auto scene=Scene("wheeled-deck-joint");
    scene->bounds={{0,-5,-40},{32,10,0}};
    const double low=side<0 ? 14.85 : 0, high=side>0 ? 17.15 : 32;
    scene->scene.models.resize(3);
    // Two road sections and a narrow filler between them. With the axles
    // astride the filler no tyre touches it, even when the centre is above it.
    const double edges[]={-40,-20.1,-19.9,0};
    for (unsigned i=0;i<3;++i) {
      if (i) {
        auto deck=Identity();
        deck.model=i;
        scene->scene.placements.push_back(deck);
      }
      Quad(scene->scene.models[i].mesh,{low,0,edges[i]},{low,0,edges[i+1]},
          {high,0,edges[i+1]},{high,0,edges[i]});
    }
    PhysicsWorld world(scene);
    const auto car=Chassis(MotionKind::Wheeled);
    const auto approach=world.SurfaceForPlacement(0),joint=world.SurfaceForPlacement(1),exit=world.SurfaceForPlacement(2);
    auto request=Request(car,{16,0,-19.6});
    for (bool reverse:{false,true}) {
      request.pose.rotation=reverse ? Quaternion{0,1,0,0} : Quaternion{0,0,0,1};
      for (double z:{-19.6,-20.,-20.4}) {
        request.pose.position.z=z;
        request.supportMaximumY=.1;
        Require(world.SelectGroundLayer(request,false),"missing deck under the body centre");
        const auto fit=world.CheckLevelPlacement(request);
        Require(fit.status==SpawnStatus::Created,"failed to straddle a flat road joint");
        if (z==-20.) Require(fit.surface!=joint,"reported a filler carrying no tyres");
        else Require(fit.surface==(z>-20. ? exit : approach),"deck selection depended on the first axle");
      }
    }
    const auto vehicle=world.Spawn(Request(car,{16,0,-32}));
    BodyState start;
    Require(vehicle.status==SpawnStatus::Created && world.Read(vehicle.body,start),"joint departure failed");
    VehiclePathPoint marker{{16,start.pose.position.y,-19.6},1.,.6,exit};
    marker.marker=VehicleRouteMarker{marker.center,{}};
    VehiclePathPoint finish{{16-2*side,start.pose.position.y,-6},1.,.6,exit};
    const auto lane=FitWheeledMarkerRegion(world,vehicle.body,car,start.pose,marker,finish.center);
    Require(lane && (marker.center.x-lane->center.x)*side>0 && lane->requiredSurface==exit,
        "joint did not leave room for the outside tyre");
    GroundVehicleFollower driver(world,vehicle.body,{*lane,marker,finish},4.);
    auto status=VehicleFollowStatus::Driving;
    for (unsigned i=0;i<1200 && status==VehicleFollowStatus::Driving;++i) {
      const auto before=driver.Next();
      status=driver.Update();
      if (!before && driver.Next()) {
        BodyState at;
        SurfaceId road=0;
        double height=0;
        Require(world.Read(vehicle.body,at) &&
            world.SampleDriveSurface(at.pose.position.x,at.pose.position.z,-.1,.1,height,&road) && road==exit,
            "joint marker accepted before the body centre reached the exit deck");
      }
      world.Tick();
    }
    Require(status==VehicleFollowStatus::Arrived && driver.AtDestination(),"vehicle stranded at a deck joint");
  }
}
void VehicleDeckLayers(bool lowerRoad) {
  auto scene=Scene("vehicle-deck-layers");
  Floor(*scene,0,32,-16,0,4);
  // Both roads are navigable. The upper structure also has a downward face
  // at street level. It owns a lower running face only in the second case.
  Quad(scene->scene.models[0].mesh,{0,0,-16},{32,0,-16},{32,0,0},{0,0,0});
  if (lowerRoad) Floor(*scene);
  else {
    scene->scene.models.resize(2);
    Quad(scene->scene.models[1].mesh,{0,0,-16},{0,0,0},{32,0,0},{32,0,-16});
    auto placement=Identity();
    placement.model=1;
    scene->scene.placements.push_back(placement);
  }
  const auto body=Chassis(MotionKind::Wheeled);
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
  PhysicsWorld world(scene);
  auto request=Request(body,{12,0,-8});
  request.requiredSurface=world.SurfaceForPlacement(0);
  auto resolve=[&]() { return ResolveGroundEndpoint(mesh,world,request,1,GroundEndpointUse::SurfaceTransit); };
  Require(resolve().reason==(lowerRoad ? GroundReason::None : GroundReason::NoPolygon),
      "vehicle transit confused a ceiling with a running face");
  request.supportMaximumY=4.5;
  const auto broad=resolve();
  if (lowerRoad) Require(broad.reason==GroundReason::AmbiguousLayer,"vehicle transit merged two drivable storeys");
  else {
    Require(broad.reason==GroundReason::None && std::abs(broad.point.y-4)<.2,
        "vehicle transit could not distinguish its deck from the street below");
    request.requiredSurface=world.SurfaceForPlacement(1);
    const auto street=resolve();
    Require(street.reason==GroundReason::None && std::abs(street.point.y)<.2,
        "vehicle transit lost the street beneath the deck");
  }
}
void VehicleDepartureJoint() {
  auto scene=Scene("vehicle-departure-joint");
  Floor(*scene,0,12-.0003);
  scene->scene.models.emplace_back();
  auto right=Identity();
  right.model=1;
  scene->scene.placements.push_back(right);
  const double edge=12+.0003;
  Quad(scene->scene.models.back().mesh,{edge,0,-16},{edge,0,0},{32,0,0},{32,0,-16});
  PhysicsWorld world(scene);
  auto request=Request(Chassis(MotionKind::Tracked),{12,0,-8});
  double floor=0;
  Require(!world.SampleDriveSurface(12,-8,-.2,.2,floor),"departure ray did not cross the gap");
  Require(SelectVehicleDeparture(world,request) && request.centerSupportY &&
      std::abs(*request.centerSupportY)<.001,"lost supported departure over a deck joint");
  request.pose.position.x=33;
  Require(!SelectVehicleDeparture(world,request),"departure continued outside the road");
}
void VehicleDepartureLayers(bool sharedMesh) {
  auto scene=Scene("vehicle-departure-layers");
  Floor(*scene);
  if (!sharedMesh) {
    scene->scene.models.emplace_back();
    auto deck=Identity();
    deck.model=1;
    scene->scene.placements.push_back(deck);
  }
  auto& slab=scene->scene.models.back().mesh;
  Quad(slab,{0,2.8,-16},{32,2.8,-16},{32,2.8,0},{0,2.8,0});
  Quad(slab,{0,3,-16},{0,3,0},{32,3,0},{32,3,-16});
  auto car=Chassis(MotionKind::Wheeled);
  car.chassis.slopeRadians=kPi/3;
  const auto mesh=BakeGroundNavigation(scene,car,{0,0,4,2},Settings(car));
  for (double road:{0.,3.}) {
    PhysicsWorld world(scene);
    auto request=Request(car,{12,road,-8},.5);
    request.maximumSlopeRadians=car.chassis.slopeRadians;
    const auto unit=world.Spawn(request);
    Require(unit.body.unit && unit.surface,"could not place vehicle on stacked road");
    for (unsigned i=0;i<40;++i) world.Tick();
    BodyState state;
    Require(world.Read(unit.body,state),"lost vehicle on stacked road");
    request.pose=state.pose;
    request.supportMinimumY=road-3.5;
    request.supportMaximumY=road+3.5;
    Require(SelectVehicleDeparture(world,request)==unit.surface,"vehicle departure picked the other deck");
    const auto start=ResolveGroundEndpoint(mesh,world,request,2.,GroundEndpointUse::SurfaceTransit);
    Require(start.reason==GroundReason::None && std::abs(start.point.y-road)<.2,
        "vehicle departure lost its floor inside a two-storey mesh");
  }
}
void ChassisWallDetour(MotionKind kind,bool parkedVehicle=false) {
  auto scene=Scene("chassis-wall-detour");
  scene->bounds={{0,-5,-48},{48,15,0}};
  Floor(*scene,0,48,-48,0);
  Bounds obstruction{{18,0,-25},{30,5,-23}};
  if (!parkedVehicle) Box(*scene,obstruction.minimum,obstruction.maximum);
  const auto body=Chassis(kind);
  auto settings=Settings(body); settings.cellSize=.25;
  PhysicsWorld world(scene);
  BodyHandle parked;
  BodyState parkedStart;
  GroundObstacle parkedShape;
  if (parkedVehicle) {
    auto truck=Chassis(MotionKind::Wheeled);
    truck.unit=22; truck.dimensions.z=5;
    truck.chassis.axles.front().attachment.z=-4;
    truck.chassis.axles.back().attachment.z=4;
    auto parking=Request(truck,{24,0,-24});
    parking.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
    const auto result=world.Spawn(parking);
    Require(result.status==SpawnStatus::Created,"parked truck setup rejected");
    parked=result.body;
    Require(world.Read(parked,parkedStart) && world.ReadObstacle(parked,parkedShape),"parked truck has no envelope");
    obstruction=parkedShape.Envelope();
  }
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,6,6},settings);
  const Point3 start{24,0,-41},goal{24,0,-7};
  auto request=Request(body,start);
  auto changed=request;
  changed.body.chassis.axles.back().attachment.x+=.3;
  auto differentGrid=settings;
  differentGrid.tileSize*=.5;
  Require(mesh.Covers(body,{1,1,2,3},settings) && !mesh.Covers(body,{5,5,2,2},settings) &&
      !mesh.Covers(body,{1,1,2,3},differentGrid) && !mesh.Covers(changed.body,{1,1,1,1},settings),
      "sector cache reused incompatible coverage");
  Require(ResolveGroundEndpoint(mesh,world,changed).reason==GroundReason::InvalidProfile,
      "mesh accepted a different steering footprint");
  changed=request;
  changed.body.chassis.slopeRadians*=.5;
  Require(ResolveGroundEndpoint(mesh,world,changed).reason==GroundReason::InvalidProfile,
      "mesh accepted a different chassis slope limit");
  const auto spawn=world.Spawn(request);
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"chassis spawn failed");
  const double y=state.pose.position.y;
  auto surfaceRequest=request;
  Require(ResolveGroundEndpoint(mesh,world,surfaceRequest,1,GroundEndpointUse::SurfaceTransit).reason==GroundReason::NoPolygon,
      "terrain transit jumped onto a static platform");
  surfaceRequest.requiredSurface=spawn.surface;
  Require(ResolveGroundEndpoint(mesh,world,surfaceRequest,1,GroundEndpointUse::SurfaceTransit).reason==GroundReason::None,
      "explicit platform transit lost the wheel support");
  double direct=0;
  Require(world.ChassisHullClearance(spawn.body,34,body.chassis.slopeRadians,direct) && direct<16,
      "wall did not obstruct the direct drive");
  GroundVehicleFollower directDrive(world,spawn.body,{{{goal.x,y,goal.z},.35,.25,spawn.surface}},4);
  VehicleFollowStatus directStatus;
  for (unsigned i=0;(directStatus=directDrive.Update())==VehicleFollowStatus::Driving && i<600;++i)
    world.Tick();
  Require(directStatus==VehicleFollowStatus::Stalled && world.Read(spawn.body,state),"missing physical wall stop");
  const Point3 stopped{state.pose.position.x,0,state.pose.position.z};
  std::optional<GroundNavMesh> detour;
  if (parkedVehicle) {
    UnitId blocker=0;
    Require(world.ChassisHullClearance(spawn.body,4,body.chassis.slopeRadians,direct,&blocker) && blocker==parked.unit,
        "failed to identify the parked vehicle ahead");
    const auto staticPath=Route(mesh,world,body,stopped,goal);
    // Detour may emit a collinear corner on a tile seam. Check whether the
    // uncarved path actually diverts around the truck on this flat floor.
    double length=0;
    for (std::size_t i=1;i<staticPath.corners.size();++i) {
      const auto a=staticPath.corners[i-1],b=staticPath.corners[i];
      length+=std::hypot(b.x-a.x,b.z-a.z);
    }
    Require(staticPath.status==GroundPathStatus::Full && staticPath.corners.size()>=2 &&
        std::abs(length-std::hypot(goal.x-stopped.x,goal.z-stopped.z))<.001,"static floor unexpectedly included parked vehicle");
    settings.obstacles={parkedShape};
    detour=BakeGroundNavigation(scene,body,{0,0,6,6},settings);
  }
  const auto path=Route(detour ? *detour : mesh,world,body,stopped,goal);
  Require(path.status==GroundPathStatus::Full && path.corners.size()>2,"missing chassis detour");
  std::vector<VehiclePathPoint> points;
  for (std::size_t i=1;i<path.corners.size();++i) {
    const auto p=path.corners[i];
    points.push_back({{p.x,y,p.z},.35,.25,spawn.surface,false,
        i+1==path.corners.size() ? VehiclePathUse::Destination : VehiclePathUse::Transit});
  }
  GroundVehicleFollower driver(world,spawn.body,points,4);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  unsigned tick=0;
  bool passedWall=false;
  while (tick<3000 && (status=driver.Update())==VehicleFollowStatus::Driving) {
    world.Tick(); ++tick;
    Require(world.Read(spawn.body,state),"chassis disappeared while driving");
    const auto p=state.pose.position;
    if (p.z>=obstruction.minimum.z && p.z<=obstruction.maximum.z) {
      Require(p.x<obstruction.minimum.x || p.x>obstruction.maximum.x,"chassis crossed the obstruction");
      passedWall=true;
    }
  }
  if (status!=VehicleFollowStatus::Arrived)
    std::cerr<<"chassis motion="<<int(kind)<<" status="<<int(status)<<" tick="<<tick
        <<" corner="<<driver.Next()<<" x="<<state.pose.position.x<<" z="<<state.pose.position.z<<'\n';
  Require(status==VehicleFollowStatus::Arrived && passedWall &&
      std::hypot(state.pose.position.x-goal.x,state.pose.position.z-goal.z)<=points.back().radius,
      "chassis did not physically reach the goal around the wall");
  if (parkedVehicle) {
    BodyState after;
    Require(world.Read(parked,after) && std::hypot(after.pose.position.x-parkedStart.pose.position.x,
        after.pose.position.z-parkedStart.pose.position.z)<.05,"parked truck was displaced by detouring vehicle");
  }
  std::cout<<"PASS chassis detour parked="<<parkedVehicle<<" motion="<<int(kind)<<" corners="<<path.corners.size()<<" ticks="<<tick<<'\n';
}

void ChassisRouteChoice(MotionKind kind) {
  auto scene=Scene("asymmetric-road-choice");
  scene->bounds={{0,-5,-80},{80,15,0}};
  Floor(*scene,0,80,-80,0);
  Box(*scene,{25,0,-42},{48,5,-37});
  const auto body=Chassis(kind);
  PhysicsWorld world(scene);
  const Point3 start{28,0,-70},goal{28,0,-8};
  const auto spawn=world.Spawn(Request(body,start));
  Require(spawn.status==SpawnStatus::Created,"route comparison spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  const auto departure=world.Capture();
  struct Drive { double distance=0; unsigned ticks=0,stops=0; };
  auto drive=[&](bool forceRight) {
    auto settings=Settings(body); settings.cellSize=.25; settings.tileSize=16;
    if (forceRight) {
      GroundObstacle closed;
      closed.base={Point3{0,0,-42},{0,0,-37},{26,0,-37},{26,0,-42}};
      closed.top=5;
      settings.obstacles.push_back(closed);
    }
    Require(world.Restore(departure),"route comparison restore failed");
    const auto mesh=BakeGroundNavigation(scene,body,{0,0,5,5},settings);
    const auto route=Route(mesh,world,body,start,goal);
    Require(route.status==GroundPathStatus::Full && route.corners.size()>2,"missing alternative corridor");
    const auto handle=world.Find(body.unit);
    BodyState state;
    Require(world.Read(handle,state),"route comparison body missing");
    std::vector<VehiclePathPoint> path;
    for (std::size_t i=1;i<route.corners.size();++i) {
      const auto p=route.corners[i];
      path.push_back({{p.x,state.pose.position.y,p.z},.50,.3,spawn.surface,false,
          i+1==route.corners.size() ? VehiclePathUse::Destination : VehiclePathUse::Transit});
    }
    GroundVehicleFollower driver(world,handle,path,4);
    Drive run;
    bool moving=false,stopped=false,crossed=false;
    auto status=driver.Update();
    while (run.ticks<4000 && status==VehicleFollowStatus::Driving) {
      const auto old=state.pose.position;
      world.Tick(); ++run.ticks;
      Require(world.Read(handle,state),"route comparison lost its body");
      const auto p=state.pose.position;
      run.distance+=std::hypot(p.x-old.x,p.z-old.z);
      const auto v=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
      if (moving && v<.1) { moving=false; stopped=true; }
      if (v>.3) { if (stopped) ++run.stops; moving=true; stopped=false; }
      if (p.z>=-42 && p.z<=-37) {
        Require(forceRight ? p.x>48 : p.x<25,"driver crossed the wrong side of the wall");
        crossed=true;
      }
      status=driver.Update();
    }
    std::cout<<"route-choice motion="<<int(kind)<<" corridor="<<(forceRight ? "right-only" : "free")
        <<" meters="<<run.distance<<" seconds="<<run.ticks*PhysicsWorld::TickSeconds<<" stops="<<run.stops
        <<" status="<<int(status)<<" x="<<state.pose.position.x<<" z="<<state.pose.position.z<<'\n';
    Require(crossed && status==VehicleFollowStatus::Arrived &&
        std::hypot(state.pose.position.x-goal.x,state.pose.position.z-goal.z)<=path.back().radius,
        "driver failed to finish its selected corridor");
    return run;
  };
  const auto chosen=drive(false),alternative=drive(true);
  Require(chosen.distance<alternative.distance && chosen.ticks<alternative.ticks,"more costly road chosen");
}

void WalkerChecksDeparture() {
  auto scene=Scene("walker-departure");
  Floor(*scene);
  Box(*scene,{8,0,-8},{14,5,-7});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  const auto spawn=world.Spawn(Request(body,{11,0,-14}));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"departure fixture spawn failed");
  VehiclePathPoint point{{11,state.pose.position.y,-3},.4,.3,spawn.surface};
  point.marker=VehicleRouteMarker{point.center,{}};
  const auto update=[&] {
    GroundVehicleFollower follower(world,spawn.body,{point},3);
    return follower.Update();
  };
  Require(update()==VehicleFollowStatus::Stalled,"walked into the eroded strip in front of a wall");
  point.use=VehiclePathUse::PlannedDestination;
  Require(update()==VehicleFollowStatus::Driving,"rejected the same planner-approved leg before attempting it");
  // Starting at the last marker skips the original detour. The return
  // leg now faces the wall and must stop before advancing into the gap.
  const VehiclePathPoint last{state.pose.position,.4,.3,spawn.surface};
  GroundVehicleFollower loop(world,spawn.body,{point,last},3.,VehiclePathTraversal{1,0});
  Require(loop.Update()==VehicleFollowStatus::Driving && loop.Next()==0,"walker failed to wrap its patrol");
  world.Tick();
  Require(loop.Update()==VehicleFollowStatus::Stalled && loop.Obstruction().surface,
      "walker reused a one-time approach on its next lap");
  point.use=VehiclePathUse::Destination;
  point.center.y+=2;
  Require(update()==VehicleFollowStatus::Driving,"used a horizontal cast to reject a grade change");
}
void WalkerWallStep(bool ledge) {
  auto scene=Scene("walker-wall-step");
  Floor(*scene,0,32,-16,ledge ? -9. : 0.);
  Box(*scene,{10,0,-16},{22,5,-8});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  const Point3 start{5,0,-14},goal{18,0,-5};
  auto request=Request(body,start);
  const double yaw=std::atan2(goal.x-start.x,goal.z-start.z);
  request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto spawn=world.Spawn(request);
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"wall-step spawn failed");
  const double y=state.pose.position.y;
  GroundVehicleFollower follower(world,spawn.body,{{{goal.x,y,goal.z},.5,.3,spawn.surface}},4);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1200 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state) && state.pose.position.y>y-.3,"walker lost its footing at wall");
    const auto p=state.pose.position;
    Require(p.x<10 || p.z>-8,"walker crossed the wall");
  }
  if (ledge) {
    Require(status==VehicleFollowStatus::Stalled && state.pose.position.x<10 && state.pose.position.z<-9,
        "walker failed to stop between the unsupported edge and the wall");
  } else {
    Require(status==VehicleFollowStatus::Arrived,"walker did not complete the grounded side step");
  }
  std::cout<<"PASS walker wall step ledge="<<ledge<<'\n';
}

void VehicleCrossing(MotionKind kind,bool bridge,bool amphibious=false,bool authored=false) {
  auto scene=Scene("vehicle-crossing");
  const double deck=amphibious ? 8. : 0.;
  if (amphibious) {
    scene->terrain.width=8; scene->terrain.height=4; scene->terrain.cellSize=4;
    scene->terrain.heightRatio=.25; scene->terrain.samples.resize(32);
    scene->scene.waterHeight=1.;
  }
  Floor(*scene,0,14,-16,0,deck);
  Floor(*scene,18,32,-16,0,deck);
  if (bridge) Floor(*scene,14,18,-10,-6,deck);
  PhysicsWorld world(scene);
  auto body=Chassis(kind);
  body.swim.enabled=amphibious;
  auto request=Request(body,{5,deck,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"crossing vehicle placement failed");
  const double height=state.pose.position.y;
  VehiclePathPoint goal{{26,height,-8},.4,.5};
  if (authored) goal.marker=VehicleRouteMarker{goal.center,{0,0,0}};
  GroundVehicleFollower route(world,unit.body,{goal},6.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned tick=0;tick<1000 && status==VehicleFollowStatus::Driving;++tick) {
    status=route.Update();
    world.Tick();
    Require(world.Read(unit.body,state) && state.pose.position.y>height-.3,"chassis drove off a broken crossing");
  }
  for (int i=0;i<40;++i) world.Tick();
  Require(world.Read(unit.body,state) && state.pose.position.y>height-.3,"chassis slid over the edge after braking");
  Require(bridge ? status==VehicleFollowStatus::Arrived : status==VehicleFollowStatus::Stalled && state.pose.position.x<14.,
      "crossing did not distinguish a supported road from the open channel");
  if (authored && !bridge) Require(state.pose.position.x<5.25,"car left the departure road before requesting a detour");
}

void ParkBesideWall(MotionKind kind,bool authored) {
  auto scene=Scene("parking-beside-wall");
  Floor(*scene);
  Box(*scene,{20,0,-16},{21,4,0});
  PhysicsWorld world(scene);
  auto request=Request(Chassis(kind),{10,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"parking setup failed");
  VehiclePathPoint goal{{18.43,state.pose.position.y,-8},.08,.2};
  if (authored) goal.marker=VehicleRouteMarker{goal.center,{0,0,0}};
  GroundVehicleFollower pilot(world,unit.body,{goal},3.);
  auto result=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<700 && result==VehicleFollowStatus::Driving;++i) {
    result=pilot.Update();
    world.Tick();
  }
  double gap=0;
  Require(result==VehicleFollowStatus::Arrived && world.ChassisHullClearance(unit.body,1.,.6,gap) && gap>.02 && gap<.25,
      "vehicle did not park with a measured bumper gap");
}

void AvoidSteepBankAtDeparture() {
  auto scene=Scene("road-across-bank");
  Floor(*scene,0,12);
  // The far half of the lane has a one-to-one cross slope. The centreline
  // remains level at z=-8, so longitudinal height samples alone cannot see it.
  Quad(scene->scene.models[0].mesh,{12,-8,-16},{12,8,0},{26,8,0},{26,-8,-16});
  Floor(*scene,26,32);
  PhysicsWorld world(scene);
  auto request=Request(Chassis(MotionKind::Wheeled),{5,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"bank setup failed");
  VehiclePathPoint goal{{29,state.pose.position.y,-8},.4,.5};
  goal.marker=VehicleRouteMarker{goal.center,{0,0,0}};
  GroundVehicleFollower pilot(world,unit.body,{goal},4.);
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<300 && status==VehicleFollowStatus::Driving;++i) {
    status=pilot.Update();
    world.Tick();
  }
  Require(status==VehicleFollowStatus::Stalled && world.Read(unit.body,state) && state.pose.position.x<5.25,
      "car committed to a bank steeper than its chassis limit");
}

BodyDefinition RoadVehicle(MotionKind motion) {
  auto body=Chassis(motion);
  if (motion==MotionKind::Drum) {
    std::vector<Point3> hull;
    for (double x:{-1.,1.}) for (double y:{-.4,1.}) for (double z:{-2.,2.}) hull.push_back({x,y,z});
    const std::array<SupportDrum,2> drums={{{.6,-3.35,1.5,2.},{0,3.7,.9,1.}}};
    body.shape=ShapeKind::VehicleHull;
    body.vehicleHull=PrepareVehicleHull({hull},drums);
    body.drum.speed=8;
    body.mass=4000;
  }
  return body;
}

void VehicleArrivalArea(MotionKind motion) {
  auto scene=Scene("vehicle-arrival-area");
  scene->bounds={{0,-10,-48},{48,20,0}};
  Floor(*scene,0,48,-48,0);
  Box(*scene,{0,-1,-16},{48,1,0});
  PhysicsWorld world(scene);
  const auto body=RoadVehicle(motion);
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,6,6},Settings(body));
  auto goal=Request(body,{24,0,-14});
  goal.requiredSurface=world.SurfaceForPlacement(0);
  const auto approach=[&](double radius) {
    return ResolveGroundEndpoint(mesh,world,goal,radius,GroundEndpointUse::ArrivalArea);
  };
  Require(ResolveGroundEndpoint(mesh,world,goal,8,GroundEndpointUse::SurfaceTransit).reason==GroundReason::InvalidInput &&
      approach(2).reason==GroundReason::NoPolygon,"vehicle exceeded the normal endpoint or order radius");
  const auto end=approach(8);
  auto departure=goal;
  departure.pose.position.z=-36;
  const auto start=ResolveGroundEndpoint(mesh,world,departure,2,GroundEndpointUse::SurfaceTransit);
  Require(start.reason==GroundReason::None,"vehicle departure missed the test floor");
  Require(end.reason==GroundReason::None && end.surface==goal.requiredSurface && end.point.z<-16 &&
      std::hypot(end.point.x-24,end.point.z+14)<=8,"vehicle missed the available part of the order");
  auto search=BeginGroundPath(mesh,start,end);
  Require(Run(search).status==GroundPathStatus::Full,"vehicle could not reach the approach");
  goal.supportMinimumY=2; goal.supportMaximumY=3;
  Require(approach(8).reason==GroundReason::NoPolygon,"arrival search changed the support height");
  goal=Request(body,{24,0,-14});
  goal.requiredSurface=world.SurfaceForPlacement(0)+1;
  Require(approach(8).reason==GroundReason::NoPolygon,"arrival search changed the requested surface");
  goal=departure;
  goal.pose.position.z=-4;
  Require(approach(48).reason==GroundReason::NoPolygon,"arrival search exceeded its local tile budget");
}

void DividedGroundOrder(MotionKind motion) {
  auto scene=Scene("divided-ground-order");
  scene->bounds={{0,-10,-48},{48,20,0}};
  Floor(*scene,0,48,-48,0);
  Box(*scene,{0,-1,-23},{48,1,-21});
  PhysicsWorld world(scene);
  const bool walking=motion==MotionKind::Character;
  const auto body=walking ? Soldier() : RoadVehicle(motion);
  const auto use=walking ? GroundEndpointUse::Placement : GroundEndpointUse::SurfaceTransit;
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,6,6},Settings(body));
  auto order=Request(body,{24,0,-18});
  order.requiredSurface=world.SurfaceForPlacement(0);
  auto departure=order;
  departure.pose.position.z=-38;
  const auto start=ResolveGroundEndpoint(mesh,world,departure,2,use);
  const auto end=ResolveGroundEndpoint(mesh,world,order,2,use);
  Require(start.reason==GroundReason::None && end.reason==GroundReason::None,
      "divided order needs two mapped endpoints");
  auto direct=BeginGroundPath(mesh,start,end);
  const auto baseline=Run(direct);
  Require(baseline.status==GroundPathStatus::Partial && baseline.reason==GroundReason::None,
      "divided order must have no route to the centre");
  GroundArrivalArea area{world,order,8};
  const auto attempt=[&](unsigned slice,GroundQueryLimits limits=GroundQueryLimits{}) {
    auto search=BeginGroundPath(mesh,start,end,limits);
    return Run(search,slice,&area);
  };
  const auto route=attempt(256);
  Require(route.status==GroundPathStatus::Full && route.alternateArrival &&
      route.expansions==baseline.expansions && route.goal.z<-23 && !route.corners.empty() &&
      std::hypot(route.corners.back().x-24,route.corners.back().z+18)<=area.radius,
      "unit missed the reachable side of the order");
  const auto sliced=attempt(1);
  Require(sliced.status==route.status && sliced.corridor==route.corridor &&
      sliced.goal.x==route.goal.x && sliced.goal.z==route.goal.z && sliced.expansions==route.expansions,
      "arrival depended on query slicing");
  GroundQueryLimits limited;
  limited.maximumExpansions=1;
  Require(attempt(1,limited).reason==GroundReason::WorkBudget,"work limit accepted as arrival");
  limited=GroundQueryLimits{};
  limited.nodes=4;
  Require(attempt(256,limited).reason==GroundReason::NodeCapacity,"node limit accepted as arrival");
  area.radius=4;
  Require(attempt(256).status==GroundPathStatus::Partial,"unit crossed a closed barrier");
  area.radius=8;
  area.request.requiredSurface++;
  Require(attempt(256).status==GroundPathStatus::Partial,"unit changed floors at a barrier");
  area.request=order;
  area.request.supportMinimumY=2;
  area.request.supportMaximumY=3;
  Require(attempt(256).status==GroundPathStatus::Partial,"unit left the specified height band");
  if (!walking) return;

  const auto walker=world.Spawn(departure);
  Require(walker.status==SpawnStatus::Created,"walking order lost its departure");
  world.Tick();
  GroundCharacterFollower follower(world,mesh,walker.body);
  GroundDestination goal{24,-18,-.15,.15,order.requiredSurface,8};
  Require(follower.Begin(1,goal),"walker refused the reachable side of a divided order");
  for (unsigned tick=0;tick<600 && follower.Status()!=FollowStatus::Arrived;++tick) {
    follower.Update();
    world.Tick();
    BodyState state;
    Require(world.Read(walker.body,state) && state.pose.position.z<-23,"walker crossed the solid wall");
  }
  BodyState stopped;
  CharacterSupport support;
  Require(follower.Status()==FollowStatus::Arrived && world.Read(walker.body,stopped) &&
      std::hypot(stopped.pose.position.x-goal.x,stopped.pose.position.z-goal.z)<=goal.radius &&
      world.ReadCharacterSupport(walker.body,support) && support.grounded && support.surface==goal.requiredSurface,
      "walker reported arrival without stopping inside the original disc on the requested floor");

  // A wall touches the capsule at the centre. A point order must still
  // fail there, even immediately after successfully following an area order.
  goal.z=-23.1;
  goal.radius=0;
  Require(!follower.Begin(2,goal) && follower.Reason()==GroundReason::Occupied,
      "exact walking order silently searched around a wall");
  goal.radius=.1;
  Require(!follower.Begin(3,goal),"a narrow walking disc crossed the wall");
  goal.radius=1;
  Require(follower.Begin(4,goal),"an occupied centre hid a valid walking stance");
  goal.requiredSurface=0;
  Require(!follower.Begin(5,goal),"area query lost the required floor");
}

void DriveOverRoadCrest(MotionKind motion) {
  auto scene=Scene("elevated-road-crest");
  scene->bounds.maximum.x=64;
  scene->terrain.width=16; scene->terrain.height=4; scene->terrain.cellSize=4;
  scene->terrain.heightRatio=.25; scene->terrain.samples.resize(64);
  auto& mesh=scene->scene.models[0].mesh;
  Quad(mesh,{24,0,-16},{24,0,0},{36,2.5,0},{36,2.5,-16});
  Floor(*scene,36,64,-16,0,2.5);
  PhysicsWorld world(scene);
  const auto body=RoadVehicle(motion);
  auto request=Request(body,{5,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"crest setup failed");
  VehiclePathPoint goal{{57,state.pose.position.y+2.5,-8},.4,.4,world.SurfaceForPlacement(0)};
  GroundVehicleFollower driver(world,unit.body,{goal},8.);
  double crossingSpeed=0;
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<1600 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update();
    world.Tick();
    Require(world.Read(unit.body,state),"lost vehicle on the road crest");
    if (state.pose.position.x>=34 && state.pose.position.x<=36)
      crossingSpeed=std::max(crossingSpeed,std::abs(state.linearVelocity.x));
  }
  std::cout<<"road crest speed_mps="<<crossingSpeed<<'\n';
  Require(status==VehicleFollowStatus::Arrived && crossingSpeed>0 && crossingSpeed<6.5,
      "driver did not brake for the crest of a mesh road above flat terrain");
}

enum class BendSpace { RearWall, FrontWall, OutsideEdge };
void LongCrossingTurn(double side,BendSpace space,bool authored) {
  auto scene=Scene("wheeled-crossing-turn");
  scene->bounds={{0,-10,-64},{80,10,0}};
  const bool forward=space==BendSpace::RearWall;
  const double nearX=40+2*side,farX=40+9*side;
  if (space==BendSpace::OutsideEdge) {
    Floor(*scene,0,80,-64,-30);
    Floor(*scene,38,42,-30,0);
  } else {
    Floor(*scene,0,80,-64,0);
    Box(*scene,{std::min(nearX,farX),0,forward ? -41. : -30.},
        {std::max(nearX,farX),4,forward ? -34. : -23.});
  }
  PhysicsWorld world(scene);
  const auto body=Chassis(MotionKind::Wheeled);
  const auto car=world.Spawn(Request(body,{40,0,-32}));
  Require(car.status==SpawnStatus::Created,"wheel turn spawn");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"wheel turn initial pose");
  // Both straight sweeps are clear. Only the turning footprint can
  // distinguish the blocked side of the intersection.
  const double reach=body.chassis.SteeringWheelbase();
  for (double gear:{-1.,1.}) {
    double clear=0;
    Require(world.ChassisHullClearance(car.body,gear*reach,body.chassis.slopeRadians,clear) && clear>=reach,
        "wheel turn fixture blocked a straight departure");
  }
  const double ride=state.pose.position.y;
  VehiclePathPoint goal{{40+24*side,ride,-33},.6,.5,car.surface};
  if (authored) goal.marker=VehicleRouteMarker{goal.center,{}};
  if (forward) {
    // A prescribed approach and a speed cap below reverse speed must
    // retain the ordinary gear choice, even with an open forward turn.
    for (bool planned:{false,true}) {
      auto target=goal;
      if (planned) target.use=VehiclePathUse::PlannedDestination;
      VehicleDriveDemand drive;
      GroundVehicleFollower check(world,car.body,{target},planned ? 7. : 3.,{},drive);
      Require(check.Update()==VehicleFollowStatus::Driving && drive.speed<0,
          "gear preview overrode a planned or low speed approach");
    }
  }
  GroundVehicleFollower driver(world,car.body,{goal},7.);
  auto status=VehicleFollowStatus::Driving;
  double lead=0;
  for (int tick=0;tick<900 && status==VehicleFollowStatus::Driving;++tick) {
    status=driver.Update();
    world.Tick();
    Require(world.Read(car.body,state) && std::abs(state.pose.position.y-ride)<.1,"car lost the road in a turn");
    if (tick==40) lead=state.pose.position.z+32;
  }
  Require(forward ? lead>.25 : lead<-.25,"long crossing chose the obstructed turn");
  Require(status==VehicleFollowStatus::Arrived,"long crossing missed its destination");
}
void TurnAwayFromRearDrop() {
  auto scene=Scene("shelf-turn");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-34,0);
  Floor(*scene,30,64,-64,-34);
  PhysicsWorld world(scene);
  auto request=Request(Chassis(MotionKind::Wheeled),{24,0,-32});
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"shelf departure failed");
  VehiclePathPoint corner{{36,state.pose.position.y,-38},.4,.4,0,false,VehiclePathUse::PlannedDestination};
  GroundVehicleFollower driver(world,unit.body,{corner},4.);
  auto status=VehicleFollowStatus::Driving;
  double furthestForward=state.pose.position.z;
  for (int i=0;i<1600 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update();
    world.Tick();
    Require(world.Read(unit.body,state) && state.pose.position.y>corner.center.y-.3,"car reversed off its turning space");
    furthestForward=std::max(furthestForward,state.pose.position.z);
  }
  Require(status==VehicleFollowStatus::Arrived && furthestForward>-31.,
      "car did not use the forward turning room to reach the corner behind it");
}
void DoubleSidedDeck() {
  for (bool topFirst:{false,true}) {
    auto scene=Scene("double-sided deck");
    auto& mesh=scene->scene.models[0].mesh;
    if (topFirst) Floor(*scene,4,20,-14,-2,2);
    // The underside continues over a different road, 0.25 m below it.
    Quad(mesh,{4,2,-14},{27,2,-14},{27,2,-2},{4,2,-2});
    if (!topFirst) Floor(*scene,4,20,-14,-2,2);
    Floor(*scene,20,30,-14,-2,1.75);
    PhysicsWorld world(scene);
    double y=0,up=0;
    SurfaceId surface=0;
    Point3 normal{};
    for (double x:{6.,11.,16.}) for (double z:{-11.,-7.}) {
      Require(world.SampleDriveSurface(x,z,1,3,y,&surface,0,false,.8,&up,&normal) &&
          surface==1 && std::abs(y-2)<.001 && up>.999 && normal.y>.999,
          "coplanar underside hid the deck");
    }
    Require(!world.SampleDriveSurface(24,-8,1,3,y,nullptr,1,false,.8),
        "underside admitted a different road below it");
    Require(world.SampleDriveSurface(24,-8,1,1.95,y,nullptr,1,false,.8) && std::abs(y-1.75)<.001,
        "lower road unavailable on its own layer");
  }
}
void TyreWidthOnBridge(bool supported,bool authored) {
  auto scene=Scene("tyre width at a bridge");
  Floor(*scene,0,10);
  const double halfDeck=supported ? .75 : .3;
  Floor(*scene,10,30,-8-halfDeck,-8+halfDeck);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Wheeled);
  for (auto& axle:body.chassis.axles) axle.width=.8;
  auto request=Request(body,{5,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"missing bridge test vehicle");
  VehiclePathPoint goal{{23,state.pose.position.y,-8},.45,.4,unit.surface};
  if (authored) goal.marker=VehicleRouteMarker{goal.center,{}};
  GroundVehicleFollower driver(world,unit.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned tick=0;tick<800 && status==VehicleFollowStatus::Driving;++tick) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state) && state.pose.position.y>=goal.center.y-.25,"chassis fell below its bridge");
  }
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(unit.body,wheels),"missing bridge wheel contacts");
  const auto loads=std::count_if(wheels.begin(),wheels.end(),[](const auto& wheel){return wheel.bearing;});
  std::cout<<"tyre bridge half_deck="<<halfDeck<<" authored="<<authored<<" status="<<int(status)
      <<" x="<<state.pose.position.x<<" loaded="<<loads<<'\n';
  if (supported) Require(status==VehicleFollowStatus::Arrived && loads==4 && driver.AtDestination(),
      "usable tread across both deck edges was rejected");
  else Require(status==VehicleFollowStatus::Stalled && state.pose.position.x<10.,
      "chassis entered a deck narrower than the gap between the tyres");
}

void TrackAtDeckEdge(bool corner) {
  auto scene=Scene("track support at a deck edge");
  Floor(*scene,0,12);
  if (corner) Floor(*scene,12,32,-8.2,0);
  auto track=Chassis(MotionKind::Tracked);
  track.dimensions.z=2.2;
  track.chassis.axles.clear();
  for (const double z:{-1.8,-.6,.6,1.8}) track.chassis.axles.push_back({{.9,-.25,z},.45,.2});
  auto request=Request(track,{5,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"missing tracked test vehicle");
  VehiclePathPoint goal{{corner ? 12.25 : 19.,state.pose.position.y,-8},.2,.45,unit.surface};
  GroundVehicleFollower driver(world,unit.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  double minimumUp=1.;
  for (unsigned i=0;i<720 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state),"lost track at deck edge");
    minimumUp=std::min(minimumUp,RotateVector(state.pose.rotation,{0,1,0}).y);
  }
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(unit.body,wheels),"missing roller contacts at rest");
  const auto bearing=std::count_if(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing && w.surface;});
  std::cout<<"track deck "<<(corner ? "notch" : "drop")<<" x="<<state.pose.position.x
      <<" bearing="<<bearing<<"/"<<wheels.size()<<" min_up="<<minimumUp<<'\n';
  Require(minimumUp>.94 && std::abs(state.pose.position.y-goal.center.y)<.35,"tank tipped or left the deck");
  if (corner) Require(status==VehicleFollowStatus::Arrived && driver.AtDestination() && bearing<8,
      "track stopped at an unloaded nose roller with stable support on both tracks");
  else Require(status==VehicleFollowStatus::Stalled && state.pose.position.x<12. && std::abs(state.linearVelocity.x)<.2,
      "track failed to brake before losing support under its mass centre");
}
void DriveAcrossBank(double side,double speed) {
  auto scene=Scene("three-axle-bank");
  scene->bounds={{-32,-10,-48},{32,24,32}};
  // The diagonal climb has grade 3/8 in both axes. At Z=0 the
  // longitudinal grade falls to 1/8 while the cross slope continues.
  auto& mesh=scene->scene.models.front().mesh;
  mesh.vertices={{-16,0,-40},{-16,0,0},{-4,0,0},{16,0,-20},{16,0,-40},
                 {16,7.5,0},{-16,3,24},{-4,3,24},{16,10.5,24}};
  mesh.triangles={{0,1,2},{0,2,3},{0,3,4},{2,5,3},{1,6,7},{1,7,2},{2,7,8},{2,8,5}};
  if (side<0) {
    for (auto& p:mesh.vertices) p.x=-p.x;
    for (auto& t:mesh.triangles) std::swap(t.b,t.c);
  }
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Wheeled);
  body.mass=750;
  body.dimensions={.75,.45,3.75};
  body.chassis.speed=9;
  body.chassis.axles={{{1.1,-.15,-3.8},.7,.2},{{.625,-.7,-.212},.15,.25},{{.625,-.7,3.4},.15,.25}};
  const double yaw=-side*.2;
  const double x=std::sin(yaw),z=std::cos(yaw);
  auto request=Request(body,{-24*x,0,-24*z});
  request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto unit=world.Spawn(request);
  Require(unit.status==SpawnStatus::Created,"bank approach spawn failed");
  for (int i=0;i<60;++i) world.Tick();
  const Point3 end{18*x,1.15+.375*(4+side*18*x)+.125*18*z,18*z};
  GroundVehicleFollower driver(world,unit.body,{{end,1.,.8}},speed);
  auto status=VehicleFollowStatus::Driving;
  BodyState state;
  std::vector<WheelState> wheels;
  unsigned held=0;
  for (unsigned tick=0;tick<900 && held<40;++tick) {
    if (status==VehicleFollowStatus::Driving) status=driver.Update();
    if (status==VehicleFollowStatus::Arrived) ++held;
    else Require(status==VehicleFollowStatus::Driving,"driver stalled on the bank");
    world.Tick();
    Require(world.Read(unit.body,state) && world.ReadWheels(unit.body,wheels),"lost bank chassis");
    Require(RotateVector(state.pose.rotation,{0,1,0}).y>=std::cos(body.chassis.slopeRadians),
        "chassis tipped beyond the allowed slope");
    Require(std::any_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing;}),
        "lost suspension support on the bank");
  }
  const auto p=state.pose.position;
  std::vector<Point3> supports;
  for (const auto& wheel:wheels) if (wheel.bearing) supports.push_back(wheel.forceArm);
  Require(held==40 && std::hypot(p.x-end.x,p.z-end.z)<=1. && std::abs(p.y-end.y)<=.8 &&
      SupportsProjectedCenter(supports),"chassis did not stay supported at the end of the bank");
}

void DriveAlongBevel(MotionKind kind,bool narrowSlopeLimit=false) {
  auto scene=Scene("deck-with-bevel");
  auto& mesh=scene->scene.models.front().mesh;
  // The deck edge gradually approaches the right-hand lane. One side of
  // the chassis rolls on the 45 degree bevel, with a 6.25% grade along it.
  Quad(mesh,{0,0,-16},{0,0,-6.5},{32,0,-8.5},{32,0,-16});
  Quad(mesh,{0,0,-6.5},{0,-2,-4.5},{32,-2,-6.5},{32,0,-8.5});
  PhysicsWorld world(scene);
  auto car=Chassis(kind);
  if (narrowSlopeLimit) car.chassis.slopeRadians=4*kPi/180;
  auto request=Request(car,{4,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"bevel road spawn failed");
  VehiclePathPoint goal{{21,state.pose.position.y,-8},.55,.65,unit.surface};
  if (!narrowSlopeLimit) goal.marker=VehicleRouteMarker{goal.center,{}};
  GroundVehicleFollower driver(world,unit.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  bool bevelContact=false;
  unsigned stopped=0;
  std::vector<WheelState> wheels;
  for (int i=0;i<900 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state) && world.ReadWheels(unit.body,wheels),"bevel road lost body");
    for (const auto& w:wheels) if (w.bearing && w.contactPoint.y<-.08) bevelContact=true;
    stopped=std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.1 ? stopped+1 : 0;
  }
  if (narrowSlopeLimit) {
    const auto blocker=driver.Obstruction();
    Require(status==VehicleFollowStatus::Stalled && state.pose.position.x>5 && state.pose.position.x<20 &&
        !blocker.unit && !blocker.surface,"driver exceeded the allowed bank across the axle");
    Require(stopped*PhysicsWorld::TickSeconds<=.5,
        "wheeled driver waited at an unsupported bank instead of requesting a new approach");
  } else Require(status==VehicleFollowStatus::Arrived && bevelContact,"driver failed to follow a road along its bevel");
}
void LeaveSteepContact() {
  auto scene=Scene("tyres-straddling-bank");
  Floor(*scene,0,12);
  Quad(scene->scene.models[0].mesh,{12,0,-16},{12,0,0},{16,1.2,0},{16,1.2,-16});
  Floor(*scene,16,32,-16,0,1.2);
  PhysicsWorld world(scene);
  auto car=Chassis(MotionKind::Wheeled);
  car.chassis.slopeRadians=10*kPi/180;
  auto request=Request(car,{19,1.2,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"bank recovery setup failed");
  const auto levelY=state.pose.position.y;
  for (int i=0;i<250 && state.pose.position.x>16.45;++i) {
    world.Drive(unit.body,-1.,0); world.Tick(); world.Read(unit.body,state);
  }
  world.Drive(unit.body,0,0);
  for (int i=0;i<40;++i) world.Tick();
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(unit.body,wheels) &&
      std::any_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing && w.contactPoint.x<15.9;}) &&
      std::any_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing && w.contactPoint.x>16.1;}),
      "expected one axle loaded on the bank and one on the level road");
  auto stopped=world.Capture();
  VehiclePathPoint goal{{24,levelY,-8},.4,.4,unit.surface};
  goal.marker=VehicleRouteMarker{goal.center,{}};
  GroundVehicleFollower driver(world,unit.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<900 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
  }
  Require(status==VehicleFollowStatus::Arrived,"a tyre already on a steep face could not return to level road");
  Require(world.Restore(stopped),"could not repeat the bank departure");
  // The other direction continues down the steep face beyond a wheelbase.
  VehiclePathPoint downhill{{5,levelY-1.2,-8},.4,.4,unit.surface,false,VehiclePathUse::PlannedDestination};
  const auto handle=world.Find(car.unit);
  GroundVehicleFollower descent(world,handle,{downhill},3.);
  status=VehicleFollowStatus::Driving;
  for (int i=0;i<900 && status==VehicleFollowStatus::Driving;++i) {
    status=descent.Update(); world.Tick();
    Require(world.Read(handle,state) && state.pose.position.x>15.5,"recovery drove farther onto the steep bank");
  }
  Require(status==VehicleFollowStatus::Stalled,"steep lane was accepted without returning to legal grade");
}
void CheckArrivalClearance(double direction) {
  auto scene=Scene("arrival-disc-clearance");
  Floor(*scene);
  Box(*scene,{20,0,-16},{21,4,0});
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto request=Request(car,{10,0,-8});
  request.pose.rotation={0,direction*std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"approach clearance setup failed");
  const auto check=[&](double x,double radius,std::optional<double> expected) {
    VehiclePathPoint goal{{x,state.pose.position.y,-8},radius,.3,unit.surface,false,VehiclePathUse::PlannedDestination};
    goal.marker=VehicleRouteMarker{goal.center,{}};
    WheeledApproachSearch search(world,unit.body,state,1);
    const auto path=search.Advance(world,unit.body,car,goal,false,1);
    if (!expected) {
      Require(!path,"a blocked prefix should require another manoeuvre");
      return;
    }
    Require(path && path->size()==1 && path->front().arc,"lost straight approach inside the arrival disc");
    const auto& end=path->front();
    const auto axle=car.chassis.axles.front().attachment.z;
    Require(end.use==(direction>0 ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc) &&
        std::abs(end.arc->axleEnd.x-(*expected+direction*axle))<1.e-4 &&
        end.marker && end.marker->position.x==x && end.radius==radius,"incorrect axle stop or changed mission marker");
  };
  check(15,1.25,15);             // Free all the way to the centre.
  check(19,2.5,17);              // Whole steps in both the estimate and the final fit.
  check(18.5,1.25,17.5);         // Whole half-metre steps only in the final fit.
  check(18.6,1.2,17.64);         // Requires a shorter last interval.
  check(19.5,.625,std::nullopt); // The wall also blocks the shorter attempt.
}

void FitArrivalBeforeWall() {
  auto scene=Scene("arrival-disc-at-wall");
  Floor(*scene);
  Box(*scene,{20,0,-16},{21,4,0});
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto request=Request(car,{10,0,-8});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"wall approach setup failed");
  VehiclePathPoint goal{{18.6,state.pose.position.y,-8},1.2,.3,unit.surface,false,VehiclePathUse::PlannedDestination};
  goal.marker=VehicleRouteMarker{goal.center,{}};
  WheeledApproachSearch search(world,unit.body,state,1);
  const auto path=search.Advance(world,unit.body,car,goal,false,1);
  Require(path && path->size()==1,"straight approach could not end inside the arrival disc before the wall");
  GroundVehicleFollower driver(world,unit.body,*path,3.);
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<800 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
  }
  double gap=0;
  Require(status==VehicleFollowStatus::Arrived && world.Read(unit.body,state) &&
      std::hypot(goal.center.x-state.pose.position.x,goal.center.z-state.pose.position.z)<=goal.radius &&
      world.ChassisHullClearance(unit.body,2.,car.chassis.slopeRadians,gap) && gap>.1,
      "fitted arrival lost the mission radius or touched the wall");
}

enum class DeckExit { Inward, Straight, Shallow };
void TurnOnDeck(double side,DeckExit exit,bool moving,double width) {
  auto scene=Scene("tyre-path-at-deck-edge");
  scene->bounds={{0,-10,-48},{48,20,0}};
  Floor(*scene,side>0 ? 0 : 24,side>0 ? 24 : 48,-48,0);
  Floor(*scene,side>0 ? 24 : 0,side>0 ? 48 : 24,-29,0);
  Floor(*scene,0,48,-48,0,-3);
  PhysicsWorld world(scene);
  auto car=Chassis(MotionKind::Wheeled);
  for (auto& axle:car.chassis.axles) axle.width=width;
  const auto& front=car.chassis.axles.back().attachment;
  const double yaw=.35*side;
  // The forward ray through the outside tyre leaves the deck within
  // the braking gap. Only the inward steering arc stays on the road.
  const double x=24-side*(front.x*std::cos(yaw)+.04)-front.z*std::sin(yaw);
  auto request=Request(car,{x,0,-34});
  request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto unit=world.Spawn(request);
  Require(unit.status==SpawnStatus::Created,"deck-edge turn spawn");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"deck-edge turn lost vehicle");
  const auto origin=state.pose.position;
  if (moving) {
    const double impulse=car.mass*.8;
    Require(world.ApplyImpulse(unit.body,{impulse*std::sin(yaw),0,impulse*std::cos(yaw)}) &&
        world.Read(unit.body,state) && std::abs(std::hypot(state.linearVelocity.x,state.linearVelocity.z)-.8)<.01,
        "deck-edge approach speed");
  }
  const double dx=exit==DeckExit::Inward ? -6*side : 12*std::tan(exit==DeckExit::Straight ? yaw : .2*side);
  VehiclePathPoint goal{{origin.x+dx,origin.y,origin.z+12},.65,.35,unit.surface,false,VehiclePathUse::PlannedDestination};
  goal.marker=VehicleRouteMarker{goal.center,{}};
  VehicleDriveDemand demand;
  GroundVehicleFollower driver(world,unit.body,{goal},3.,{},demand);
  auto status=VehicleFollowStatus::Driving;
  std::vector<WheelState> tyres;
  bool steered=false;
  unsigned held=0;
  for (unsigned i=0;i<1000 && held<40;++i) {
    if (status==VehicleFollowStatus::Driving) status=driver.Update();
    else ++held;
    if (demand.steering*side<-.01) steered=true;
    Require(world.Drive(unit.body,demand.speed,demand.steering),"lost deck-edge driver");
    world.Tick();
    Require(world.ReadWheels(unit.body,tyres) && tyres.size()==4,"lost wheel measurements");
    const auto& outer=tyres[side>0 ? 2 : 3];
    Require(outer.bearing && outer.surface==unit.surface && std::abs(outer.contactPoint.y)<.01 &&
        world.Read(unit.body,state) && std::abs(state.pose.position.y-origin.y)<.1,
        "steering let a wheel drop off the road");
  }
  const auto p=state.pose.position;
  std::cout<<"deck side="<<side<<" exit="<<int(exit)<<" moving="<<moving<<" tread="<<width<<" status="<<int(status)<<" steering="<<steered
      <<" travelled="<<std::hypot(p.x-origin.x,p.z-origin.z)<<std::endl;
  Require(exit==DeckExit::Straight || steered,"missing inward steering at the edge");
  Require(held==40 && std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.05,"driver did not stay stopped");
  if (exit==DeckExit::Inward) Require(status==VehicleFollowStatus::Arrived &&
      std::hypot(p.x-goal.center.x,p.z-goal.center.z)<=goal.radius,"inward turn stopped at false tyre limit");
  else Require(status==VehicleFollowStatus::Stalled && std::hypot(p.x-origin.x,p.z-origin.z)<.15,
      "unsupported straight departure advanced over the edge");
}

void DriveAroundBankCorner(bool mirrored) {
  auto scene=Scene("wheel-tread-at-convex-bank");
  scene->bounds={{0,-20,-80},{64,20,0}};
  const double edge=32,side=mirrored ? -1. : 1.,outer=edge+8*side;
  Floor(*scene,mirrored ? edge : 0,mirrored ? 64 : edge,-80,0);
  Floor(*scene,std::min(edge,outer),std::max(edge,outer),-36,0);
  // Beyond this corner the ground slopes away in both directions.
  const Point3 a{edge,0,-36},b{outer,0,-36},c{outer,-9,-44},d{edge,0,-44},e{edge,0,-80},f{outer,-9,-80};
  auto& mesh=scene->scene.models[0].mesh;
  if (mirrored) { Quad(mesh,a,d,c,b); Quad(mesh,d,e,f,c); }
  else { Quad(mesh,a,b,c,d); Quad(mesh,d,c,f,e); }
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto request=Request(car,{edge-2.5*side,0,-6});
  request.pose.rotation={0,1,0,0};
  const auto unit=world.Spawn(request);
  Require(unit.status==SpawnStatus::Created,"bank approach spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"bank approach lost its body");
  VehiclePathPoint corner{{edge-.5*side,state.pose.position.y,-37.25},1,.8,unit.surface};
  auto end=corner;
  end.center.x-=side*30*std::sin(35*kPi/180);
  end.center.z-=30*std::cos(35*kPi/180);
  corner.marker=VehicleRouteMarker{corner.center,{}};
  end.marker=VehicleRouteMarker{end.center,{}};
  GroundVehicleFollower driver(world,unit.body,{corner,end},7.);
  auto status=VehicleFollowStatus::Driving;
  double closest=std::numeric_limits<double>::infinity();
  for (unsigned i=0;i<2000 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state) && RotateVector(state.pose.rotation,{0,1,0}).y>=std::cos(car.chassis.slopeRadians),
        "car tipped at the bank corner");
    closest=std::min(closest,std::hypot(state.pose.position.x-corner.center.x,state.pose.position.z-corner.center.z));
  }
  Require(closest<=corner.radius && status==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "supported tyre could not drive through the marker and leave the bank");
}

void ReloadDetour(WheeledDetourSearch& search) {
  archive::Writer out;
  search.WriteState(out);
  const auto bytes=out.Seal();
  auto in=archive::Reader::Open(bytes);
  search=WheeledDetourSearch::ReadState(in);
  Require(in.pos==in.end,"detour search left trailing state");
  archive::Writer replay;
  search.WriteState(replay);
  Require(replay.Seal()==bytes,"detour checkpoint changed on load");
}

void FitThroughMarkerAtQuayEdge(bool mirrored) {
  const double side=mirrored ? -1. : 1.;
  auto scene=Scene("through-marker-at-quay-edge");
  scene->bounds={{0,-10,-64},{64,10,0}};
  Floor(*scene,mirrored ? 32 : 0,mirrored ? 64 : 32,-64,0);
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto request=Request(car,{32-7*side,0,-8});
  request.pose.rotation={0,1,0,0};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"quay through route did not spawn");
  VehiclePathPoint corner{{32+.2*side,state.pose.position.y,-30},3.,.6,unit.surface};
  corner.marker=VehicleRouteMarker{corner.center,{0,0,.3}};
  VehiclePathPoint end{{32-8*side,state.pose.position.y,-53},1.,.6,unit.surface};
  end.marker=VehicleRouteMarker{end.center,{}};
  const auto start=state.pose;
  const auto fit=FitWheeledMarkerRegion(world,unit.body,car,start,corner,end.center);
  Require(fit && fit->radius>0 && fit->requiredSurface==corner.requiredSurface,
      "wheel fit missed supported part of the through marker");
  // A save can fall between two headings of the same offset. Resume after
  // each probe to exercise all intermediate scores and the winning offset.
  auto staged=WheeledMarkerSearch::Begin(scene->terrain,start,corner,end.center,true);
  Require(bool(staged),"quay marker did not start a steering search");
  std::optional<VehiclePathPoint> chosen;
  unsigned probes=0;
  while (!staged->Finished()) {
    Require(++probes<=75,"through marker exceeded the heading budget");
    archive::Writer out;
    staged->WriteState(out);
    const auto bytes=out.Seal();
    auto in=archive::Reader::Open(bytes);
    staged=WheeledMarkerSearch::ReadState(in);
    Require(in.pos==in.end,"through marker checkpoint was not fully consumed");
    chosen=staged->Advance(world,unit.body,car,corner,0);
    Require(!chosen || staged->Finished(),"unfinished search replaced the steering point");
  }
  Require(probes>3,"unsupported approach did not yield between headings");
  Require(bool(chosen),"through marker search missed the quay after loading");
  auto batch=WheeledMarkerSearch::Begin(scene->terrain,start,corner,end.center,true);
  Require(batch && batch->Advance(world,unit.body,car,corner,1536) && batch->Finished(),
      "an easy turn could not finish within a single suspension budget");
  archive::Writer continuous,restored;
  WritePath(continuous,{*fit});
  WritePath(restored,{*chosen});
  Require(continuous.bytes==restored.bytes,"staged steering changed the quay approach");
  WheeledDetourSearch detour;
  unsigned slices=0;
  for (;;) {
    unsigned remaining=1;
    if (detour.FitRegion(world,unit.body,car,start,corner,end.center,remaining,chosen)) break;
    Require(!chosen && !remaining && ++slices<75,"detour advanced a partially fitted marker");
    ReloadDetour(detour);
  }
  Require(slices && chosen,"detour did not resume its marker search");
  // The region can finish just as the allowance runs out. After loading,
  // reuse the winning offset without spending a second suspension budget.
  ReloadDetour(detour);
  unsigned remaining=99;
  Require(detour.FitRegion(world,unit.body,car,start,corner,end.center,remaining,chosen) && chosen && remaining==99,
      "finished marker search ran again");
  archive::Writer region;
  WritePath(region,{*chosen});
  Require(continuous.bytes==region.bytes,"detour selected a different region on load");
  const double shift=std::hypot(corner.marker->position.x-fit->marker->position.x,corner.marker->position.z-fit->marker->position.z);
  Require(shift+fit->radius<=corner.radius+1.e-9,"steering region exceeds the authored radius");
  auto wrongDeck=corner;
  wrongDeck.center.y+=4;
  Require(!FitWheeledMarkerRegion(world,unit.body,car,start,wrongDeck,end.center),"wheel fit changed the requested deck");
  Require(!FitWheeledMarkerRegion(world,unit.body,car,start,end,corner.center),"flat road marker was displaced");
  auto clear=WheeledMarkerSearch::Begin(scene->terrain,start,end,corner.center,true);
  Require(clear && !clear->Advance(world,unit.body,car,end,0) && clear->Finished(),
      "supported approach did not finish on its first probe");
  SpawnRequest traffic;
  traffic.body.unit=2; traffic.body.profile=2; traffic.body.dimensions={4,.15,4};
  traffic.mode=SpawnMode::Airborne; traffic.pose.position=fit->center;
  const auto blocker=world.Spawn(traffic);
  Require(blocker.status==SpawnStatus::Created,"could not occupy the quay marker");
  const auto occupied=FitWheeledMarkerRegion(world,unit.body,car,start,corner,end.center);
  Require(occupied && occupied->center.x==fit->center.x && occupied->center.z==fit->center.z &&
      occupied->radius==fit->radius,"traffic changed the permanent steering point");
  Require(world.Remove(blocker.body),"could not clear quay traffic");
  GroundVehicleFollower driver(world,unit.body,{*fit,corner,end},4.);
  auto status=VehicleFollowStatus::Driving;
  bool crossed=false;
  for (unsigned i=0;i<2000 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state) && state.pose.position.y>0,"vehicle left the quay");
    const auto goal=corner.CenterAt(state.pose.rotation);
    if (!crossed && std::hypot(state.pose.position.x-goal.x,state.pose.position.z-goal.z)<=corner.radius) {
      Require(!FitWheeledMarkerRegion(world,unit.body,car,state.pose,corner,end.center),
          "a replan inside the original arrival volume displaced its goal");
      crossed=true;
    }
  }
  Require(crossed && status==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "vehicle missed the authored marker or could not drive out of it");
}

void TurnAlongQuay() {
  auto scene=Scene("lorry-turn-on-quay");
  scene->bounds={{0,-10,-60},{64,30,0}};
  Floor(*scene,0,64,-60,-10);
  PhysicsWorld world(scene);
  auto lorry=Chassis(MotionKind::Wheeled);
  lorry.dimensions={1.4,.5,4.};
  lorry.chassis.axles.front().attachment={1.25,-.25,-3.};
  lorry.chassis.axles.back().attachment={1.25,-.25,3.};
  auto request=Request(lorry,{31.46,0,-13.24});
  const double yaw=.708;
  request.pose.rotation={0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
  const auto unit=world.Spawn(request);
  BodyState state;
  Require(unit.status==SpawnStatus::Created,"quay approach setup failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(world.Read(unit.body,state),"quay approach lost its vehicle");
  const Point3 marker{32.713,0,-11.753};
  VehiclePathPoint goal{{marker.x,state.pose.position.y,marker.z+1.1},1.,.8,unit.surface,false,VehiclePathUse::PlannedDestination};
  goal.marker=VehicleRouteMarker{marker,{0,1,1.1}};
  WheeledApproachSearch search(world,unit.body,state,1);
  std::optional<std::vector<VehiclePathPoint>> path;
  for (unsigned tick=0;tick<600 && !path;++tick) path=search.Advance(world,unit.body,lorry,goal,false,3);
  Require(path && !path->empty(),"lorry could not fit a turn along the edge of the quay");
  GroundVehicleFollower driver(world,unit.body,*path,3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<2000 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state) && state.pose.position.y>0,"lorry fell off quay");
  }
  const auto target=goal.CenterAt(state.pose.rotation);
  Require(status==VehicleFollowStatus::Arrived &&
      std::hypot(target.x-state.pose.position.x,target.z-state.pose.position.z)<=goal.radius,"lorry missed quay marker");
  PhysicsWorld approachWorld(scene);
  const auto approaching=approachWorld.Spawn(Request(lorry,{32,0,-53}));
  Require(approaching.status==SpawnStatus::Created,"lorry entry approach did not spawn");
  for (unsigned i=0;i<40;++i) approachWorld.Tick();
  {
    auto headOn=goal;
    headOn.use=VehiclePathUse::Destination;
    GroundVehicleFollower direct(approachWorld,approaching.body,{headOn},4.);
    Require(direct.Update()==VehicleFollowStatus::Stalled,"lorry started towards a marker its front axle cannot reach head-on");
  }
  const auto arrival=FindWheeledArrival(approachWorld,approaching.body,lorry,{32,0,-53},goal,
      Point3{41,0,-12.5},false);
  Require(arrival && arrival->entry.center.z<-20,"lorry could not plan a supported arrival before the edge");
  WheeledDetourSearch staged;
  std::optional<WheeledArrival> resumed;
  unsigned slices=0;
  while (!staged.FitArrival(approachWorld,approaching.body,lorry,{32,0,-53},goal,Point3{41,0,-12.5},false,1,resumed)) {
    Require(!resumed && ++slices<37,"incomplete detour published an entry or lost progress");
    ReloadDetour(staged);
  }
  Require(slices && resumed,"lorry did not finish a staged entry");
  // A saved cursor can point to the last trial, never beyond it.
  archive::Writer invalid;
  invalid(37u,0u,0u,false);
  const auto bytes=invalid.Seal();
  auto input=archive::Reader::Open(bytes);
  bool rejected=false;
  try { WheeledDetourSearch::ReadState(input); }
  catch (const archive::BadArchive&) { rejected=true; }
  Require(rejected,"detour accepted an exhausted arrival cursor");
  archive::Writer prior;
  prior(1u,false); // DTR1, one arrival trial without a marker search.
  const auto oldBytes=prior.Seal();
  auto old=archive::Reader::Open(oldBytes);
  auto migrated=WheeledDetourSearch::ReadState(old,true);
  Require(old.pos==old.end && !migrated.ParkingExhausted(),"legacy entry inherited parking state");
  ReloadDetour(migrated);
  archive::Writer badRetry;
  badRetry(0u,1u,1u,std::uint8_t(1),Point3{},false);
  const auto badBytes=badRetry.Seal();
  auto future=archive::Reader::Open(badBytes);
  rejected=false;
  try { WheeledDetourSearch::ReadState(future); }
  catch (const archive::BadArchive&) { rejected=true; }
  Require(rejected,"parking accepted a retry for an untested heading");
  const auto pathFor=[](const WheeledArrival& a) {
    return std::vector<VehiclePathPoint>{a.entry,a.turnStart,a.turnEnd,a.arrival};
  };
  archive::Writer directPath,resumedPath;
  WritePath(directPath,pathFor(*arrival));
  WritePath(resumedPath,pathFor(*resumed));
  Require(directPath.bytes==resumedPath.bytes,"loading changed the turn into a quay");
  GroundVehicleFollower approach(approachWorld,approaching.body,pathFor(*resumed),4.);
  status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<3000 && status==VehicleFollowStatus::Driving;++i) {
    status=approach.Update(); approachWorld.Tick();
    Require(approachWorld.Read(approaching.body,state) && state.pose.position.y>0,"lorry arrival left the quay");
  }
  if (status!=VehicleFollowStatus::Arrived)
    std::cerr<<"quay status="<<int(status)<<" target="<<approach.Next()<<" at="<<state.pose.position.x<<','<<state.pose.position.z
        <<" join="<<arrival->entry.center.x<<','<<arrival->entry.center.z
        <<" turn="<<arrival->turnStart.center.x<<','<<arrival->turnStart.center.z
        <<" yaw="<<arrival->turnStart.arc->heading<<" end_yaw="<<arrival->arrival.arc->heading<<'\n';
  Require(status==VehicleFollowStatus::Arrived,"lorry could not follow its planned entry to the quay");
}

void WheeledReverseParking(bool mirrored) {
  auto scene=Scene("wheeled-reverse-parking");
  scene->bounds={{0,-10,-48},{48,20,0}};
  Floor(*scene,0,48,-48,0);
  const double sign=mirrored ? -1. : 1.,yaw=mirrored ? kPi : 0.;
  const double goalZ=-24-8*sign,nearZ=goalZ-2.5*sign,farZ=goalZ-5*sign;
  Box(*scene,{8,0,std::min(nearZ,farZ)},{36,5,std::max(nearZ,farZ)});
  PhysicsWorld world(scene);
  auto car=Chassis(MotionKind::Wheeled);
  car.dimensions.x=5.;
  for (auto& axle:car.chassis.axles) axle.attachment.x=4.;
  const Point3 start{24,0,goalZ+4*sign};
  auto initial=Request(car,start);
  initial.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  const auto unit=world.Spawn(initial);
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"parking car did not spawn");
  const auto mesh=BakeGroundNavigation(scene,car,{0,0,6,6},Settings(car));
  auto request=Request(car,start);
  request.requiredSurface=unit.surface;
  const auto from=ResolveGroundEndpoint(mesh,world,request,2.,GroundEndpointUse::SurfaceTransit);
  Require(from.reason==GroundReason::None,"parking departure has no road");
  const double ride=state.pose.position.y;
  VehiclePathPoint goal{{24,ride,goalZ},.5,.6,unit.surface};
  goal.marker=VehicleRouteMarker{{24,0,goalZ},{}};
  request.pose.position=goal.center;
  request.pose.rotation=initial.pose.rotation;
  Require(world.CheckPlacement(request).status==SpawnStatus::Created &&
      ResolveGroundEndpoint(mesh,world,request,2.,GroundEndpointUse::SurfaceTransit).reason==GroundReason::NoPolygon,
      "wide parking fixture must fit physically outside the eroded road");
  const auto plan=[&](const VehiclePathPoint& point) {
    return FindWheeledParkingLane(mesh,from,{},world,unit.body,car,point,yaw,ride,false);
  };
  auto blocked=goal;
  blocked.marker->position.z=blocked.center.z=(nearZ+farZ)/2;
  Require(plan(blocked).empty(),"parking route entered solid geometry");
  auto above=goal;
  above.center.y+=5;
  Require(plan(above).empty(),"parking route changed the requested floor");
  // A positive allowance always finishes the trial it starts.
  // A partial result must neither publish the approach nor restart the fan.
  auto bystander=Soldier();
  ++bystander.unit;
  const auto spectator=world.Spawn(Request(bystander,{5,0,goalZ}));
  Require(spectator.status==SpawnStatus::Created,"parking bystander did not spawn");
  WheeledDetourSearch pending;
  std::vector<VehiclePathPoint> trial;
  unsigned slices=0;
  unsigned remaining=0;
  const auto advance=[&](WheeledDetourSearch& s,const VehiclePathPoint& target,double angle) {
    return s.FitParking(mesh,from,{},world,unit.body,car,target,angle,ride,false,remaining,trial);
  };
  Require(!advance(pending,blocked,yaw) && trial.empty(),"parking borrowed a second work allowance");
  remaining=1;
  while (!advance(pending,blocked,yaw)) {
    remaining=1;
    Require(trial.empty() && ++slices<96,"pending parking path or repeated trial");
    ReloadDetour(pending);
  }
  Require(slices && trial.empty() && pending.ParkingExhausted(),"parking search lost the final trial");
  ReloadDetour(pending);
  Require(advance(pending,blocked,yaw) && trial.empty(),
      "finished parking search restarted");
  WheeledDetourSearch staged;
  unsigned parts=0;
  remaining=1;
  while (!advance(staged,goal,yaw+kPi/2)) {
    remaining=1;
    Require(trial.empty() && ++parts<96,"parking approach did not resume");
    ReloadDetour(staged);
  }
  const auto direct=FindWheeledParkingLane(mesh,from,{},world,unit.body,car,goal,yaw+kPi/2,ride,false);
  Require(parts && !trial.empty() && direct.size()==trial.size(),"lost resumed reverse entry");
  for (std::size_t i=0;i<trial.size();++i)
    Require(direct[i].center.x==trial[i].center.x && direct[i].center.y==trial[i].center.y &&
        direct[i].center.z==trial[i].center.z && direct[i].use==trial[i].use,"changed parking trial order");
  const auto path=plan(goal);
  Require(path.size()>=3 && path[path.size()-2].use==VehiclePathUse::ForwardArc &&
      path.back().use==VehiclePathUse::ReverseArc,"parking route lost its gear change");
  // This unit is absent from the baked mesh. It leaves between slices.
  const auto pedestrian=world.Spawn(Request(Soldier(),goal.marker->position));
  Require(pedestrian.status==SpawnStatus::Created,"parking occupant did not spawn");
  WheeledDetourSearch occupied;
  remaining=1;
  Require(!advance(occupied,goal,yaw) && !remaining && trial.empty(),"occupied entry bypassed checks");
  ReloadDetour(occupied);
  Require(world.Remove(pedestrian.body),"parking occupant did not leave");
  remaining=768;
  Require(advance(occupied,goal,yaw) && trial.size()==path.size() &&
      trial.back().arc->heading==path.back().arc->heading && trial.back().center.x==path.back().center.x &&
      trial.back().center.z==path.back().center.z,"released parking entry lost across a checkpoint");
  Require(world.Remove(spectator.body),"parking bystander did not leave");
  GroundVehicleFollower driver(world,unit.body,path,4.);
  auto status=VehicleFollowStatus::Driving;
  double pulledForward=0;
  for (int i=0;i<1500 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update(); world.Tick();
    Require(world.Read(unit.body,state),"lost parking car");
    pulledForward=std::max(pulledForward,sign*(state.pose.position.z-start.z));
  }
  Require(status==VehicleFollowStatus::Arrived && pulledForward>car.chassis.SteeringWheelbase() &&
      std::hypot(state.pose.position.x-goal.center.x,state.pose.position.z-goal.center.z)<=goal.radius,
      "car failed to back into the original marker");
}

void WalkerLeavesOccupiedTurningCircle(bool authored) {
  auto scene=Scene("walker-occupied-turning-circle");
  Floor(*scene);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  auto walker=world.Spawn(Request(body,{12,0,-10}));
  auto foot=Soldier();
  const auto neighbour=world.Spawn(Request(foot,{13.55,0,-10}));
  BodyState state,other;
  Require(walker.status==SpawnStatus::Created && neighbour.status==SpawnStatus::Created &&
      world.Read(walker.body,state) && world.Read(neighbour.body,other) && !world.CanPivotInTraffic(walker.body),
      "parked neighbour must occupy the pivot circle but leave room on the other side");
  const auto initial=other.pose.position;
  const Point3 goal{6,state.pose.position.y,-4};
  VehiclePathPoint point{goal,.4,.3,walker.surface};
  if (authored) point.marker=VehicleRouteMarker{goal,{}};
  GroundVehicleFollower follower(world,walker.body,{point},3);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<600 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(neighbour.body,other) && std::hypot(other.pose.position.x-initial.x,
        other.pose.position.z-initial.z)<.02,"turning walker displaced its neighbour");
  }
  Require(status==VehicleFollowStatus::Arrived,"walker waited forever for a stationary neighbour behind its shoulder");
}
void DepartAlongNarrowDeck(double yaw,bool authored,bool alignInReverse=false) {
  auto scene=Scene("track-departure-on-narrow-deck");
  Floor(*scene,14,18);
  PhysicsWorld world(scene);
  const auto body=Chassis(MotionKind::Tracked);
  auto spawn=Request(body,{16,0,-13});
  spawn.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  const auto unit=world.Spawn(spawn);
  Require(unit.status==SpawnStatus::Created,"tracked deck departure spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"missing tracked deck departure pose");
  VehiclePathPoint end{{16,state.pose.position.y,-3},.35,.4,unit.surface};
  if (authored) end.marker=VehicleRouteMarker{end.center,{}};
  GroundVehicleFollower driver(world,unit.body,{end},5.);
  auto status=driver.Update();
  Point3 command;
  Require(world.ReadChassisTravel(unit.body,command),"missing tracked departure command");
  if (std::cos(yaw)<0 && !authored && !alignInReverse)
    Require(command.z<0,"tracked vehicle turned instead of backing along the deck");
  else Require(command.z==0,"belts accelerated towards the edge before aligning with the deck");
  for (unsigned i=0;i<1200 && status==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    if (alignInReverse)
      Require(world.Read(unit.body,state) && RotateVector(state.pose.rotation,{0,0,1}).z<-.7,
          "tracked vehicle swung its nose around while aligning a reverse departure");
    status=driver.Update();
  }
  Require(status==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "tracked vehicle did not arrive on its original deck");
}
void FollowDeckBend(double side,bool narrow) {
  const double halfWidth=narrow ? 4.0 : 10.0;
  auto scene=Scene("tracked-deck-bend");
  scene->bounds={{-12,-10,-55},{45,50,4}};
  Floor(*scene,16-halfWidth,16+halfWidth,-52,-2);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.dimensions={1.1,.45,2.4};
  body.chassis.axles={{{1.,-.25,-2.},.45,.2},{{1.,-.25,0},.45,.2},{{1.,-.25,2.},.45,.2}};
  body.chassis.speed=12;
  auto start=Request(body,{16-side*2.5,0,-42});
  const double yaw=side*std::atan(.25);
  start.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto vehicle=world.Spawn(start);
  BodyState state;
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(vehicle.status==SpawnStatus::Created && world.Read(vehicle.body,state),"deck bend spawn failed");
  const auto height=state.pose.position.y;
  VehiclePathPoint corner{{16,height,-32},.5,.4,vehicle.surface};
  VehiclePathPoint end{{16,height,-6},.5,.4,vehicle.surface};
  GroundVehicleFollower driver(world,vehicle.body,{corner,end},10);
  bool movingAtBend=false,alignedOnApproach=false;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1600 && status==VehicleFollowStatus::Driving;++i) {
    const auto before=driver.Next();
    status=driver.Update();
    if (before==0 && driver.Next()==1) movingAtBend=state.linearVelocity.z>1.;
    if (driver.Next()==1 && state.pose.position.z<-29) alignedOnApproach|=driver.Shunting();
    world.Tick();
    Require(world.Read(vehicle.body,state),"tracked bend lost its vehicle");
    if (std::abs(state.pose.position.y-height)>=.3) {
      const auto p=state.pose.position;
      const auto up=RotateVector(state.pose.rotation,{0,1,0});
      std::cerr<<"bend side="<<side<<" half_width="<<halfWidth<<" tick="<<i<<" target="<<before
          <<" at="<<p.x<<','<<p.y<<','<<p.z<<" rest_y="<<height<<" up="<<up.y<<" shunt="<<alignedOnApproach<<'\n';
      throw std::runtime_error("tracked bend left its raised deck");
    }
  }
  std::cout<<"tracked bend side="<<side<<" half_width="<<halfWidth<<" moving="<<movingAtBend
      <<" shunt="<<alignedOnApproach<<" status="<<int(status)<<'\n';
  Require(movingAtBend && status==VehicleFollowStatus::Arrived,"tracked vehicle failed its moving deck bend");
  Require(alignedOnApproach==narrow,"tracked driver misjudged the straight braking lane at a bend");
}
void BackRoundPost(double side) {
  auto scene=Scene("tracked gear beside a post");
  Floor(*scene);
  const double x=16+side*1.45;
  Box(*scene,{x-.1,0,-7.35},{x+.1,3,-7.05});
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(Request(Chassis(MotionKind::Tracked),{16,0,-8}));
  Require(unit.status==SpawnStatus::Created,"tracked post fixture could not spawn");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"missing tracked departure at the post");
  const auto fits=[&](double yaw) {
    return world.ClearHullMotion(unit.body,state.pose,{state.pose.position,{0,std::sin(yaw/2),0,std::cos(yaw/2)}});
  };
  Require(!fits(side*.75*kPi) && fits(-side*.25*kPi),"post must block only the forward turn");
  VehiclePathPoint end{{16+side*4.5,state.pose.position.y,-12.5},.4,.5,unit.surface};
  GroundVehicleFollower driver(world,unit.body,{end},4.);
  bool reversed=false;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned tick=0;tick<800 && (status=driver.Update())==VehicleFollowStatus::Driving;++tick) {
    Point3 command;
    Require(world.ReadChassisTravel(unit.body,command),"missing drive demand at the post");
    reversed|=command.z<0;
    world.Tick();
  }
  Require(reversed && status==VehicleFollowStatus::Arrived && driver.AtDestination(),"tracked vehicle did not back round the post");
}
void TrackedTurnBesideNeighbour(bool facingOut,bool confined,double yaw=0) {
  auto scene=Scene("tracked turn on a shelf");
  scene->bounds={{-32,-10,-40},{64,50,32}};
  Floor(*scene,0,32,-9.7,confined ? -6.3 : 0.);
  const Quaternion orientation{0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto onShelf=[&](Point3 p) {
    const auto offset=RotateVector(orientation,{p.x-12,p.y,p.z+8});
    return Point3{12+offset.x,offset.y,-8+offset.z};
  };
  for (auto& vertex:scene->scene.models[0].mesh.vertices) vertex=onShelf(vertex);
  PhysicsWorld world(scene);
  auto request=Request(Chassis(MotionKind::Tracked),{12,0,-8});
  const double heading=yaw+(facingOut ? kPi : 0.);
  request.pose.rotation={0,std::sin(heading/2),0,std::cos(heading/2)};
  const auto vehicle=world.Spawn(request);
  const auto neighbour=world.Spawn(Request(Soldier(),onShelf({13.55,0,-8})));
  auto spectator=Soldier();
  ++spectator.unit;
  const auto distant=world.Spawn(Request(spectator,onShelf({24,0,-8})));
  Require(distant.status==SpawnStatus::Created && world.BlocksChassisPivot(neighbour.body,vehicle.body) &&
      !world.BlocksChassisPivot(distant.body,vehicle.body),"wrong neighbour identified as blocking the pivot");
  BodyState state,other;
  Require(vehicle.status==SpawnStatus::Created && neighbour.status==SpawnStatus::Created &&
      world.Read(vehicle.body,state) && world.Read(neighbour.body,other) && !world.CanPivotInTraffic(vehicle.body),
      "tracked turn fixture needs a neighbour inside the turning circle");
  const auto initial=other.pose.position;
  const auto height=state.pose.position.y;
  const VehiclePathPoint point{onShelf({5,height,confined ? -8. : -5.}),.35,.3,vehicle.surface};
  GroundVehicleFollower driver(world,vehicle.body,{point},3);
  WorldSnapshot departure;
  std::vector<std::uint8_t> savedDriver;
  bool shifted=false;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<800 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(vehicle.body,state) && state.pose.position.y>height-.3 &&
        world.Read(neighbour.body,other) && std::hypot(other.pose.position.x-initial.x,other.pose.position.z-initial.z)<.02,
        "tracked turn lost support or pushed its neighbour");
    const auto p=state.pose.position;
    if (driver.Shunting() && (p.x-12)*std::sin(yaw)+(p.z+8)*std::cos(yaw)>.4) shifted=true;
    if (yaw!=0 && shifted && savedDriver.empty()) {
      departure=world.Capture();
      archive::Writer out;
      driver.WriteState(out);
      savedDriver=out.Seal();
    }
  }
  if (confined) Require(status==VehicleFollowStatus::Stalled && !shifted,"driver left a shelf without turning room");
  else Require(shifted && status==VehicleFollowStatus::Arrived,"driver did not leave the occupied turning circle");
  if (yaw!=0) {
    PhysicsWorld replay(scene);
    Require(!savedDriver.empty() && replay.Restore(departure),"missing mid-departure checkpoint");
    auto in=archive::Reader::Open(savedDriver);
    auto loaded=GroundVehicleFollower::ReadState(in,replay,replay,vehicle.body.unit);
    Require(loaded->Shunting() && in.pos==in.end,"lost the turn order on load");
    while (replay.TickNumber()<world.TickNumber()) {
      Require(loaded->Update()==VehicleFollowStatus::Driving,"replayed turn ended early");
      replay.Tick();
    }
    Require(loaded->Update()==status && replay.SamePhysicalState(world.Capture()),
        "restoring a tracked departure changed the physical arrival");
  }
}
void WalkerCrossesNarrowPassage(VehiclePathUse use) {
  auto scene=Scene("walker-crosses-passage");
  Floor(*scene);
  Box(*scene,{4,0,-16},{28,4,-9.35});
  Box(*scene,{4,0,-6.65},{28,4,0});
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  body.dimensions={2.5,.45,.95};
  body.chassis.axles={{{2,-.25,-.55},.35,.2},{{2,-.25,.55},.35,.2}};
  PhysicsWorld world(scene);
  const auto spawn=world.Spawn(Request(body,{9,0,-8}));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"passage fixture spawn failed");
  const Point3 goal{24,state.pose.position.y,-8};
  VehiclePathPoint point{goal,.4,.3,spawn.surface,false,use};
  GroundVehicleFollower follower(world,spawn.body,{point},3);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<600 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state) && std::abs(state.pose.position.z-goal.z)<.3 &&
        std::abs(state.pose.position.y-goal.y)<.3,"walker lost its supported lane");
    Require(std::abs(RotateVector(state.pose.rotation,{0,0,1}).x)<.05,"walker twisted into a passage wall");
  }
  Require(status==VehicleFollowStatus::Arrived && std::abs(state.pose.position.x-goal.x)<=point.radius,
      "walker tried to pivot between walls instead of walking across the passage");
}
void WalkerSideStepAtEdge(bool connected) {
  auto scene=Scene("walker-side-step-at-edge");
  Floor(*scene,0,13.1);
  const double elevation=connected ? 0. : -3.;
  auto& adjacent=scene->scene.models.emplace_back();
  Quad(adjacent.mesh,{13.1,elevation,-16},{13.1,elevation,0},{32,elevation,0},{32,elevation,-16});
  auto tile=Identity();
  tile.model=1;
  scene->scene.placements.push_back(tile);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  const auto spawn=world.Spawn(Request(body,{11.8,0,-8}));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"side-step ledge spawn failed");
  const Point3 goal{13.5,state.pose.position.y,-8};
  SurfaceId destination;
  double floor;
  Require(world.SampleDriveSurface(goal.x,goal.z,elevation-.1,elevation+.1,floor,&destination) &&
      destination!=spawn.surface,"adjacent deck did not get a separate physical surface");
  VehiclePathPoint point{goal,.25,.3,destination};
  point.marker=VehicleRouteMarker{goal,{}};
  GroundVehicleFollower follower(world,spawn.body,{point},3);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<600 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state) && (connected || state.pose.position.x+.9<=13.1) &&
        state.pose.position.y>goal.y-.25,"walker stepped off the edge while tracking a nearby marker");
  }
  Require(status==(connected ? VehicleFollowStatus::Arrived : VehicleFollowStatus::Stalled),
      "walker did not distinguish a road joint from a drop");
  std::cout<<"PASS lateral step across two surfaces connected="<<connected<<'\n';
}

void WalkerTurnNearWall(bool sealed,bool lowMarker=false) {
  auto scene=Scene("walker-turn-at-wall");
  Floor(*scene);
  Box(*scene,{2,0,-16},{30,5,-12});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  body.dimensions={2.5,.45,.95};
  body.chassis.axles={{{2,-.25,-.55},.35,.2},{{2,-.25,.55},.35,.2}};
  auto request=Request(body,{14,0,-9.4});
  request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto spawn=world.Spawn(request);
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"confined marker spawn failed");
  const Point3 marker{14,state.pose.position.y-(lowMarker ? .55 : 0.),sealed ? -12.5 : -11.6};
  VehiclePathPoint point{marker,.95,lowMarker ? .8 : .3,spawn.surface};
  point.marker=VehicleRouteMarker{marker,{}};
  const auto direct=FindWalkerWallApproach(world,spawn.body,body,state,point);
  Require(bool(direct)!=sealed,"incorrect feasibility at confined marker");
  auto search=WalkerWallSearch::Begin(world,spawn.body,body,state,point);
  Require(bool(search),"wall was not detected");
  const auto saved=[](const WalkerWallSearch& cursor) {
    archive::Writer out;
    cursor.WriteState(out);
    return out.Seal();
  };
  const auto first=saved(*search);
  Require(!search->Advance(world,spawn.body,body,point,0) && saved(*search)==first,
      "search advanced without a sample");
  auto wrong=point;
  wrong.marker.reset();
  bool rejected=false;
  try {
    auto reader=archive::Reader::Open(first);
    WalkerWallSearch::ReadState(reader,body,wrong);
  } catch (const archive::BadArchive&) { rejected=true; }
  Require(rejected,"wall search accepted a waypoint without its marker");
  std::optional<WalkerWallApproach> approach;
  unsigned slices=0;
  // Resume at every boundary, including the last pose before an obstruction.
  while (!search->Finished() && slices<2000) {
    const auto bytes=saved(*search);
    auto reader=archive::Reader::Open(bytes);
    auto resumed=WalkerWallSearch::ReadState(reader,body,point);
    Require(reader.pos==reader.end && saved(resumed)==bytes,"wall checkpoint lost its search position");
    const auto live=search->Advance(world,spawn.body,body,point,1);
    approach=resumed.Advance(world,spawn.body,body,point,1);
    Require(bool(live)==bool(approach) && saved(*search)==saved(resumed),"wall search diverged after load");
    ++slices;
  }
  Require(search->Finished() && slices>1 && bool(approach)==bool(direct),"sliced wall search changed feasibility");
  std::cout<<"wall samples="<<slices<<" sealed="<<sealed<<'\n';
  if (sealed) return;
  const auto path=[](const WalkerWallApproach& result) {
    archive::Writer out;
    WritePath(out,{result.turnSite});
    out(result.arrival.center,result.arrival.heading);
    return out.Seal();
  };
  Require(path(*direct)==path(*approach),"slicing changed the selected walker turn");
  if (lowMarker) {
    // An estimated hull at the authored height clips the road. Support
    // fitting must still be allowed to lift it into the arrival volume.
    const auto yaw=approach->arrival.heading;
    const Quaternion q{0,std::sin(yaw/2),0,std::cos(yaw/2)};
    Require(!world.ClearHullMotion(spawn.body,{approach->turnSite.center,q},{approach->arrival.center,q}),
        "low marker did not exercise the exhaustive search");
  }
  point.step=approach->arrival;
  GroundVehicleFollower follower(world,spawn.body,{approach->turnSite,point},4);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1200 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state) && state.pose.position.z>-12 && state.pose.position.y>marker.y-.3,
        "walker left its support during confined approach");
  }
  const auto p=state.pose.position;
  Require(status==VehicleFollowStatus::Arrived && std::hypot(p.x-marker.x,p.z-marker.z)<=point.radius,
      "walker failed to reach the original confined marker");
  std::cout<<"PASS walker turned and reached confined marker\n";
}

void StandingMarkerOnGrade() {
  LegacyTerrain terrain{8,4,4,.25,{}};
  for (unsigned row=0;row<terrain.height;++row)
    for (unsigned x=0;x<terrain.width;++x) terrain.samples.push_back(static_cast<unsigned char>(4*x));
  // Terrain y=x. The 4 m walker leans downhill, placing its sole at (18.4,18.4).
  const Point3 up{-.6,.8,0},parked{16,21.6,-8};
  VehiclePathPoint point{{16,20,-8},1,.2,0,true};
  point.marker=VehicleRouteMarker{point.center,{}};
  Require(!point.FitsArrivalHeight(terrain,parked,20),"vertical stance admitted a floating sole");
  Require(point.FitsArrivalHeight(terrain,parked,20,up),"leaning stance rejected a sole on the terrain");
  Require(!point.FitsArrivalHeight(terrain,{16,22,-8},20,up),"leaning stance ignored the sole height tolerance");
  point.marker.reset();
  Require(!point.FitsArrivalHeight(terrain,parked,20,up),"stance moved a body-centre destination");
}
void StraddleTerrainHollow(MotionKind kind) {
  auto scene=Scene("axles spanning a hollow at a terrain marker");
  scene->scene.placements.clear();
  auto& t=scene->terrain;
  t.width=9; t.height=5; t.cellSize=4; t.heightRatio=.25;
  for (unsigned row=0;row<t.height;++row)
    t.samples.insert(t.samples.end(),t.width,static_cast<unsigned char>(row==2 ? 0 : 1));
  PhysicsWorld world(scene);
  auto body=Chassis(kind);
  body.dimensions.z=5.6;
  body.chassis.axles.front().attachment.z=-5;
  body.chassis.axles.back().attachment.z=5;
  auto request=Request(body,{16,0,-8},2.);
  request.terrainOnly=true;
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"could not straddle the terrain hollow");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state) && std::abs(state.pose.position.y-2.)<.01,"chassis lost the two banks");
  VehiclePathPoint point{{16,1,-8},.25,.2,0,true};
  point.marker=VehicleRouteMarker{{16,0,-8},{0,1,0}};
  const auto arrived=[&](VehiclePathPoint goal) {
    GroundVehicleFollower driver(world,spawn.body,{goal},3);
    return driver.Update()==VehicleFollowStatus::Arrived && driver.AtDestination();
  };
  auto raised=point;
  raised.center.y+=.5;
  Require(!arrived(raised),"footprint fitting changed an explicit height");
  raised.marker->localOffsetToCenter.y+=.5;
  Require(!arrived(raised),"footprint fitting accepted a different ride height");
  auto other=point;
  other.terrainOnly=false;
  Require(!arrived(other),"terrain fitting changed a road marker");
  auto absolute=point;
  absolute.marker.reset();
  Require(!arrived(absolute),"footprint fitting changed a centre destination");
  auto away=point;
  away.marker->position.x+=.4;
  Require(!arrived(away),"footprint fitting widened the arrival radius");
  Require(arrived(point),"a supported chassis spanning a hollow never reached the terrain marker");
}
void ReversedMarkerOnGrade() {
  auto scene=Scene("reversed-marker-on-grade");
  scene->scene.placements.clear();
  auto& t=scene->terrain;
  t.width=8; t.height=4; t.cellSize=4; t.heightRatio=.25;
  for (unsigned row=0;row<t.height;++row)
    t.samples.insert(t.samples.end(),t.width,static_cast<unsigned char>(row));
  PhysicsWorld world(scene);
  const auto spawn=world.Spawn(Request(Chassis(MotionKind::Wheeled),{16,1.75,-7},1.));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"inclined marker fixture spawn failed");
  const auto p=state.pose.position;
  const Point3 offset{0,0,2.5};
  const auto arm=RotateVector(state.pose.rotation,offset);
  const Point3 marker{p.x-arm.x,p.y-arm.y,p.z-arm.z};
  // The route was built for the opposite heading, with its mass centre
  // further uphill. The model origin is already on the intended marker.
  VehiclePathPoint point{{p.x,p.y+.5*arm.z,p.z-2*arm.z},.2,.15,0,true};
  point.marker=VehicleRouteMarker{marker,offset};
  GroundVehicleFollower arrived(world,spawn.body,{point},3);
  Require(arrived.Update()==VehicleFollowStatus::Arrived,"reverse arrival used the opposite side of the slope");
  point.center.y+=2;
  GroundVehicleFollower wrongHeight(world,spawn.body,{point},3);
  Require(wrongHeight.Update()==VehicleFollowStatus::Driving && !wrongHeight.Next(),"accepted a different arrival height");
  // The two edges of one terrain marker are at different world heights.
  double parkedFloor=0;
  Require(SampleTerrainHeight(t,p.x,p.z,parkedFloor),"missing ground at parked chassis");
  for (double dz:{-.75,.75}) {
    double centerFloor=0;
    Require(SampleTerrainHeight(t,p.x,p.z+dz,centerFloor),"missing ground at marker centre");
    VehiclePathPoint disc{{p.x,p.y+centerFloor-parkedFloor,p.z+dz},1.,.1,0,true};
    disc.marker=VehicleRouteMarker{disc.center,{}};
    GroundVehicleFollower parked(world,spawn.body,{disc},3);
    Require(parked.Update()==VehicleFollowStatus::Arrived && parked.AtDestination(),
        "supported chassis at the edge of a sloping terrain marker was refused");
    disc.center.y+=.3;
    GroundVehicleFollower raised(world,spawn.body,{disc},3);
    Require(raised.Update()==VehicleFollowStatus::Driving && !raised.AtDestination(),
        "a sloping marker accepted a chassis below its required height");
    disc.center.y=p.y;
    GroundVehicleFollower level(world,spawn.body,{disc},3);
    Require(level.Update()==VehicleFollowStatus::Arrived && level.AtDestination(),
        "terrain correction invalidated a supported pose inside the authored height window");
  }
}
void WheeledNoseMarker() {
  auto scene=Scene("wheel-steering-to-nose-marker");
  scene->bounds={{0,-10,-80},{80,50,0}};
  Floor(*scene,0,80,-80,0);
  auto body=Chassis(MotionKind::Wheeled);
  body.dimensions={3,.7,8};
  body.mass=4500;
  body.chassis.axles={{{2.9,-1.85,-7.1},.15,.77},
      {{3.05,-.79,2.74},1.21,.36},{{.49,-.935,8.64},1.065,.39,true}};
  body.chassis.trailingSupportAxles=1;
  PhysicsWorld world(scene);
  const auto spawn=world.Spawn(Request(body,{40,0,-40}));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"nose marker chassis spawn failed");
  const auto start=state.pose.position;
  const Point3 offset{0,2.3,-7.75};
  const auto arm=RotateVector(state.pose.rotation,offset);
  const Point3 target{start.x-arm.x+1.9,0,start.z-arm.z-4.05};
  VehiclePathPoint point{{target.x,start.y,target.z+7.75},1.,.8,spawn.surface};
  point.marker=VehicleRouteMarker{target,offset};
  GroundVehicleFollower follower(world,spawn.body,{point},6);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1600 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(status==VehicleFollowStatus::Arrived,"offset nose failed to reach the near reverse marker");
}
void WheelLaneKerb() {
  for (double height:{.025,.25,.8}) {
    auto scene=Scene("kerb-in-wheel-lane");
    Floor(*scene);
    Box(*scene,{16.86,0,-7},{18,height,-5});
    PhysicsWorld world(scene);
    auto truck=Chassis(MotionKind::Wheeled);
    const auto car=world.Spawn(Request(truck,{16,0,-12}));
    Require(car.status==SpawnStatus::Created,"kerb fixture failed to spawn");
    for (unsigned i=0;i<40;++i) world.Tick();
    double gap=0;
    SurfaceId obstacle=0;
    Require(world.ChassisHullClearance(car.body,7,truck.chassis.slopeRadians,gap,nullptr,&obstacle),
        "wheel lane sweep failed");
    Require(height<.1 ? gap==7 && !obstacle : gap>3 && gap<4.5 && obstacle,
        "wheel lane did not distinguish a low lip from a raised kerb");
  }
}
void DriveAcrossPavingCorner(bool joined) {
  auto scene=Scene("oblique-paving-corner");
  scene->bounds={{-28,-5,-28},{28,18,28}};
  Floor(*scene,-25,25,-25,25);
  auto& mesh=scene->scene.models.front().mesh;
  Quad(mesh,{.1,.16,.1},{0,0,0},{0,0,8},{.1,.16,7.9});
  Quad(mesh,{0,0,0},{.1,.16,.1},{11.9,.16,.1},{12,0,0});
  Floor(*scene,.1,11.9,.1,7.9,joined ? .16 : .23);
  PhysicsWorld world(scene);
  const auto body=Chassis(MotionKind::Wheeled);
  constexpr double angle=-.48,offset=.98;
  const auto dx=4*std::sin(angle),dz=4*std::cos(angle);
  auto request=Request(body,{offset-dx,0,-dz});
  request.pose.rotation={0,std::sin(angle/2),0,std::cos(angle/2)};
  const auto vehicle=world.Spawn(request);
  Require(vehicle.status==SpawnStatus::Created,"could not start beside the paving corner");
  for (unsigned i=0;i<28;++i) world.Tick();
  double gap=0;
  SurfaceId obstacle=0;
  Require(world.ChassisHullClearance(vehicle.body,7.,body.chassis.slopeRadians,gap,nullptr,&obstacle) &&
      (joined ? gap==7. && !obstacle : gap<4. && obstacle),
      "oblique tyre sweep did not distinguish a joined crest from a detached top");
  if (!joined) return;
  BodyState state;
  Require(world.Read(vehicle.body,state),"lost car at the paving corner");
  const VehiclePathPoint goal{{offset+dx,state.pose.position.y,dz},.6,.45};
  GroundVehicleFollower driver(world,vehicle.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<800 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(status==VehicleFollowStatus::Arrived && world.Read(vehicle.body,state) &&
      std::hypot(state.pose.position.x-goal.center.x,state.pose.position.z-goal.center.z)<=goal.radius,
      "driver braked while a tyre grazed the corner of a low slab");
}
enum class PavingCrossing { Climb,Descent,Joint,DiagonalJoint,UnsupportedJoint,FloodedJoint };
enum class PavingCheck { PhysicsOnly,Walk,Stop };
void WalkToPavedPatrolMarker() {
  auto scene=Scene("patrol-paving-above-terrain");
  scene->terrain={8,4,4.,.25,{}};
  scene->terrain.samples.resize(32);
  Floor(*scene,4,12,-12,-4,.16);
  Floor(*scene,14,18,-12,-4,.25);
  Floor(*scene,20,24,-12,-4,3.);
  Floor(*scene,26,30,-12,-4,.16);
  Box(*scene,{26,1.6,-12},{30,1.9,-4});
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const double height=person.dimensions.x+person.dimensions.y;
  const auto from=Point3{6,height+.16,-8};
  const VehiclePathPoint initial{{10,height,-8},.35,.8,0,true};
  auto point=initial;
  Require(!FitWalkingMarker(world,person,from,point) && point.terrainOnly &&
      point.center.y==height,"explicit foot order under paving changed its layer");
  Require(FitWalkingMarker(world,person,from,point,WalkingMarkerPolicy::ObjectPatrol) && !point.terrainOnly &&
      point.requiredSurface==world.SurfaceForPlacement(0) && std::abs(point.center.y-(height+.16))<.001 &&
      point.center.x==initial.center.x && point.center.z==initial.center.z && point.radius==initial.radius,
      "patrol did not fit the low pavement over the original marker");
  auto spawn=Request(person,{from.x,.16,from.z});
  spawn.requiredSurface=point.requiredSurface;
  const auto unit=world.Spawn(spawn);
  Require(unit.status==SpawnStatus::Created,"patrol spawn on paving failed");
  bool arrived=false;
  for (unsigned tick=0;tick<120;++tick) {
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(unit.body,state) && world.ReadCharacterSupport(unit.body,foot),"missing patrol support");
    if (std::hypot(state.pose.position.x-initial.center.x,state.pose.position.z-initial.center.z)<=initial.radius &&
        foot.grounded && foot.surface==point.requiredSurface) { arrived=true; break; }
    Require(world.MoveCharacter(unit.body,{person.character.speed,0,0}),"failed to drive patrol on paving");
  }
  Require(arrived,"patrol did not reach the original disc on the paving");
  // Keep a separate high deck, a step too high to descend and an
  // obstructed landing out of the patrol fallback.
  for (double x:{16.,22.,28.}) {
    auto other=initial;
    other.center.x=x;
    Require(!FitWalkingMarker(world,person,from,other,WalkingMarkerPolicy::ObjectPatrol) && other.terrainOnly && !other.requiredSurface &&
        other.center.y==height && other.center.x==x,"patrol switched to an unreachable layer");
  }
}
void WalkingMarkerOnBank(int side,bool flooded=false) {
  auto scene=Scene("walking-marker-on-bank");
  if (flooded) scene->scene.waterHeight=.2;
  scene->terrain={32,16,1.,.25,{}};
  for (int z=0;z<16;++z) for (int x=0;x<32;++x)
    scene->terrain.samples.push_back(static_cast<unsigned char>(4*std::clamp(side*(x-16),0,4)));
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const double height=person.dimensions.x+person.dimensions.y;
  const Point3 from{16.-3*side,height,-8};
  for (double offset:{.05,.8}) {
    const double x=16+side*offset;
    double floor=0;
    Require(!world.SampleWalkingFloor(x,-8,offset-.1,offset+.5,person.character.slopeRadians,floor),
        "steep centre unexpectedly accepted");
    for (double radius:{.1,.35}) {
      VehiclePathPoint point{{x,offset+height,-8},radius,.8,0,true};
      const auto original=point.center;
      const bool fit=SelectWalkingPatrolFloor(world,person,from,offset,offset+.2,point);
      if (flooded || offset>radius || radius==.1) {
        Require(!fit && !point.marker && point.center.x==x,"walking marker escaped a steep disc");
        continue;
      }
      Require(fit && point.marker && point.terrainOnly && !point.requiredSurface &&
          point.CenterAt({}).x==original.x && point.CenterAt({}).y==original.y &&
          point.radius==radius && point.verticalTolerance==.8 &&
          std::hypot(point.center.x-x,point.center.z+8)<=radius,
          "lost the original walking disc at a bank");
      Require(world.SampleWalkingFloor(point.center.x,point.center.z,-.1,.5,person.character.slopeRadians,floor)
          && std::abs(floor)<.001,"steering point remained on the steep face");
    }
  }
}
void WalkToFloodedPatrolMarker() {
  for (double depth:{0.,.04}) {
    auto scene=Scene("flooded-pavement-at-marker");
    scene->terrain={8,4,4.,.25,{}};
    scene->terrain.samples.resize(32);
    Floor(*scene,4,11.9,-12,-4,.16);
    Floor(*scene,12.1,20,-12,-4,.16);
    scene->scene.waterHeight=.16+depth;
    PhysicsWorld world(scene);
    const auto person=Soldier();
    const double height=person.dimensions.x+person.dimensions.y;
    const Point3 from{9,height+.16,-8};
    VehiclePathPoint goal{{12,height,-8},.35,.8,0,true};
    auto narrow=goal;
    narrow.verticalTolerance=.1;
    Require(!FitWalkingMarker(world,person,from,narrow,WalkingMarkerPolicy::ObjectPatrol) && narrow.terrainOnly && !narrow.marker,
        "paving exceeded the marker's vertical tolerance");
    if (depth>0) {
      Require(!FitWalkingMarker(world,person,from,goal,WalkingMarkerPolicy::ObjectPatrol) && goal.terrainOnly && !goal.requiredSurface &&
          !goal.marker && goal.center.x==12 && goal.center.y==height,"walking patrol accepted submerged paving");
    } else {
      Require(FitWalkingMarker(world,person,from,goal,WalkingMarkerPolicy::ObjectPatrol) && goal.marker && !goal.terrainOnly &&
          goal.requiredSurface==world.SurfaceForPlacement(0),"walking patrol rejected the dry waterline");
    }
  }
}
void WalkToRecessedPatrolMarker(double side) {
  auto scene=Scene("walking-marker-in-paving-joint");
  scene->terrain={8,4,4.,.25,{}};
  scene->terrain.samples.resize(32);
  Floor(*scene,4,11.9,-12,-4,.16);
  Floor(*scene,12.1,20,-12,-4,.16);
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const double height=person.dimensions.x+person.dimensions.y;
  const Point3 from{12+side*3,height+.16,-8};
  const VehiclePathPoint marker{{12,height,-8},.35,.8,0,true};
  double y=-1;
  SurfaceId floor=0;
  Require(world.SampleWalkingFloor(12,-8,-.1,.3,person.character.slopeRadians,y,&floor) &&
      world.IsTerrainSurface(floor),"expected a terrain ray between the paving slabs");
  auto strict=marker;
  Require(!FitWalkingMarker(world,person,from,strict) && strict.terrainOnly && !strict.requiredSurface,
      "explicit terrain order migrated onto a neighbouring slab");
  auto point=marker;
  Require(FitWalkingMarker(world,person,from,point,WalkingMarkerPolicy::ObjectPatrol) && point.marker &&
      point.requiredSurface==world.SurfaceForPlacement(0) && !point.terrainOnly &&
      point.CenterAt({}).x==marker.center.x && point.CenterAt({}).z==marker.center.z &&
      point.radius==marker.radius && (point.center.x-12)*side>.1 &&
      std::abs(point.center.x-12)<marker.radius,"paving joint lost the original patrol arrival disc");
  archive::Writer snapshot;
  WritePath(snapshot,{point});
  const auto bytes=snapshot.Seal();
  auto reader=archive::Reader::Open(bytes);
  auto restored=ReadPath(reader);
  Require(reader.pos==reader.end && restored.size()==1,"incomplete walking marker archive");
  auto& retry=restored.front();
  const Point3 back{12-side*3,height+.16,-8};
  Require(FitWalkingMarker(world,person,back,retry,WalkingMarkerPolicy::ObjectPatrol) && retry.marker &&
      retry.CenterAt({}).x==marker.center.x && retry.CenterAt({}).z==marker.center.z &&
      retry.center.y==point.center.y && retry.requiredSurface==point.requiredSurface &&
      !retry.terrainOnly && (retry.center.x-12)*side<-.1 && retry.radius==marker.radius,
      "revisiting a saved pavement marker shifted the disc or lost the standing layer");
  auto request=Request(person,{from.x,.16,from.z});
  request.requiredSurface=point.requiredSurface;
  const auto actor=world.Spawn(request);
  Require(actor.status==SpawnStatus::Created,"could not spawn on the incoming pavement");
  for (unsigned tick=0;tick<100;++tick) {
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot),"missing patrol at joint");
    if (foot.grounded && foot.surface==point.requiredSurface &&
        std::hypot(state.pose.position.x-12,state.pose.position.z+8)<=marker.radius) return;
    Require(world.MoveCharacter(actor.body,{-side*person.character.speed,0,0}),"paved approach failed");
  }
  Require(false,"patrol failed to reach marker between two slabs");
}
void WalkToSlabEdge() {
  auto scene=Scene("walking-marker-at-slab-edge");
  scene->terrain={8,4,4.,.25,{}};
  scene->terrain.samples.resize(32);
  Floor(*scene,8,16,-12,-4,.16);
  // A second pair of floors shares one mesh. A capsule fits below the
  // covered deck, but cannot stand beneath its low ceiling on the deck.
  Floor(*scene,18,26,-12,-4,0);
  Floor(*scene,18,26,-12,-4,4);
  Box(*scene,{18,5.5,-12},{26,6,-4});
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const double halfHeight=person.dimensions.x+person.dimensions.y;
  VehiclePathPoint marker{{16.05,halfHeight,-8},.35,.8,0,true};
  const auto authored=marker;
  const Point3 from{12,halfHeight+.16,-8};
  const auto unit=world.Spawn(Request(person,{from.x,.16,from.z}));
  Require(unit.status==SpawnStatus::Created,"could not spawn on approach slab");
  Require(FitWalkingMarker(world,person,from,marker),"walking marker did not fit a stance outside the slab");
  const double offset=std::hypot(marker.center.x-authored.center.x,marker.center.z-authored.center.z);
  const auto arrival=marker.CenterAt({});
  Require(marker.terrainOnly && marker.center.x>authored.center.x && offset<authored.radius &&
      marker.radius==authored.radius && arrival.x==authored.center.x && arrival.z==authored.center.z,
      "fitting a walking stance changed the original arrival disc");
  bool arrived=false;
  for (unsigned tick=0;tick<180;++tick) {
    world.Tick();
    BodyState body;
    CharacterSupport foot;
    Require(world.Read(unit.body,body) && world.ReadCharacterSupport(unit.body,foot),"lost slab-edge pedestrian");
    const double dx=marker.center.x-body.pose.position.x,dz=marker.center.z-body.pose.position.z;
    const double distance=std::hypot(dx,dz);
    if (std::hypot(arrival.x-body.pose.position.x,arrival.z-body.pose.position.z)<=marker.radius &&
        foot.grounded && world.IsTerrainSurface(foot.surface)) { arrived=true; break; }
    const double gain=std::min(person.character.speed/std::max(distance,1.e-6),1./PhysicsWorld::TickSeconds);
    Require(world.MoveCharacter(unit.body,{dx*gain,0,dz*gain}),"slab-edge drive refused");
  }
  Require(arrived,"fitted marker never reached with real terrain contact");
  auto lower=Request(person,{21,0,-8});
  lower.requiredSurface=world.SurfaceForPlacement(0);
  auto upper=Request(person,{21,4,-8});
  upper.requiredSurface=lower.requiredSurface;
  Require(world.CheckLevelPlacement(lower).status==SpawnStatus::Created &&
      world.CheckLevelPlacement(upper).status==SpawnStatus::Occupied,"invalid two-storey walking fixture");
  VehiclePathPoint covered{{21,4+halfHeight,-8},.6,.8,upper.requiredSurface,false};
  Require(!FitWalkingMarker(world,person,from,covered) && covered.center.y==4+halfHeight && covered.radius==.6,
      "blocked upper-storey marker moved to the road below");
}
void WalkOverPavingBevel(double height,PavingCrossing crossing,PavingCheck check,double lateral=0) {
  auto scene=Scene("pedestrian-on-a-bevelled-slab");
  if (crossing==PavingCrossing::FloodedJoint) {
    scene->terrain={8,4,4.,.25,{}};
    scene->terrain.samples.resize(32);
    scene->scene.waterHeight=height/2;
  } else if (crossing!=PavingCrossing::UnsupportedJoint) {
    Floor(*scene);
  }
  const double bottom=-9.,top=bottom+height/1.6;
  Quad(scene->scene.models.front().mesh,{0,0,bottom},{0,height,top},{32,height,top},{32,0,bottom});
  Floor(*scene,0,32,top,0,height);
  const bool joint=crossing!=PavingCrossing::Climb && crossing!=PavingCrossing::Descent;
  if (joint) {
    const double other=bottom-height/1.6;
    Quad(scene->scene.models.front().mesh,{0,height,other},{0,0,bottom},{32,0,bottom},{32,height,other});
    Floor(*scene,0,32,-16,other,height);
  }
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const bool descending=crossing!=PavingCrossing::Climb;
  const bool diagonal=crossing==PavingCrossing::DiagonalJoint;
  const double startX=diagonal ? 8. : 16.-lateral*.5;
  const auto unit=world.Spawn(Request(person,{startX,descending ? height : 0.,descending ? -6. : -12.}));
  Require(unit.status==SpawnStatus::Created,"could not place pedestrian beside paving");
  const double direction=descending ? -1. : 1.;
  const Point3 target{diagonal ? 23.6 : startX+lateral,0,descending ? -12. : -6.};
  const double dx=target.x-startX,dz=direction*6.;
  const double speed=person.character.speed/std::hypot(dx,dz);
  bool arrived=false,blocked=false;
  for (unsigned tick=0;tick<320;++tick) {
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(unit.body,state) && world.ReadCharacterSupport(unit.body,foot),"lost paving walker");
    if (direction*(target.z-state.pose.position.z)<.2 && foot.grounded) { arrived=true; break; }
    if (check!=PavingCheck::PhysicsOnly && foot.grounded && !HasWalkingApproach(world,unit.body,state,foot,target)) {
      blocked=true;
      if (check==PavingCheck::Stop)
        Require(descending ? state.pose.position.z>=top : state.pose.position.z<=bottom,
            "pedestrian crossed the edge before rejecting an excessive step");
      break;
    }
    Require(world.MoveCharacter(unit.body,{dx*speed,0,dz*speed}),"paving walker command failed");
  }
  const char* path=joint ? "joint" : (descending ? "descent" : "climb");
  const std::string detail=std::string("pedestrian paving ")+path+" height="+
      std::to_string(height)+" guarded="+std::to_string(check!=PavingCheck::PhysicsOnly)+" arrived="+std::to_string(arrived)+
      " blocked="+std::to_string(blocked);
  Require(check==PavingCheck::Stop ? blocked && !arrived : arrived,detail.c_str());
}
void PlanSideDescent(int sign,bool wall,bool sealed) {
  auto scene=Scene("walking-side-descent");
  Floor(*scene);
  const auto x=[&](double along) { return 12+sign*along; };
  const double height=wall ? 1.5 : 3.;
  Box(*scene,{9,-1,-15},{15,height,-9});
  if (wall) {
    // Descending to the side increases the distance to the goal. Prove
    // that there is a route around the wall before leaving this platform.
    Box(*scene,{std::min(x(3),x(3.5)),-1,-16},{std::max(x(3),x(3.5)),5,sealed ? 0. : -9.});
  } else {
    // Only one of the four edges has an intermediate landing.
    Box(*scene,{9,-1,-9},{15,1.5,-5});
  }
  const auto person=Soldier();
  PhysicsWorld world(scene);
  const auto actor=world.Spawn(Request(person,{x(wall ? 1.7 : -2),height,-12}));
  Require(actor.status==SpawnStatus::Created,"side descent start rejected");
  world.Tick();
  BodyState state;
  Require(world.Read(actor.body,state),"lost side descent walker");
  const auto before=world.Capture();
  const auto mesh=BakeGroundNavigation(scene,person,{0,0,4,2},Settings(person));
  const auto start=ResolveWalkingDeparture(mesh,world,actor.body,2.);
  const auto request=Request(person,{x(7),0,-12});
  const auto goal=ResolveGroundEndpoint(mesh,world,request,.5);
  auto search=BeginGroundPath(mesh,start,goal);
  auto path=Run(search);
  Require(path.status==GroundPathStatus::Partial && path.reason==GroundReason::None &&
      path.corridor.size()==1,"missing disconnected platform");
  const auto plan=[&] {
    return PlanWalkingDescent(world,actor.body,person,state.pose.position,request.pose.position,
        person.character.speed,mesh,path,goal);
  };
  const auto step=plan();
  Require(bool(step)==!sealed,"wrong exit decision from the platform");
  if (step) {
    Require(step->departure && step->support && step->departure->z<-9 && step->landing.z>-9 &&
        std::abs(step->landing.y+1.5-state.pose.position.y)<.01,"missed side landing");
  }
  path.reason=GroundReason::UnknownCoverage;
  Require(!plan(),"side exit attempted across unknown coverage");
  path.reason=GroundReason::None;
  path.status=GroundPathStatus::Full;
  Require(!plan(),"side exit replaced an ordinary path");
  Require(world.SamePhysicalState(before),"side descent planning moved a body");
}
enum class Descent { Terraces, Deep, Narrow, Flooded, Occupied, LevelGoal, NearGoal };
void WalkDownTerraces(int sign,Descent test) {
  auto scene=Scene("walking-descent");
  const auto x=[&](double along) { return 16+sign*along; };
  const auto slab=[&](double a,double b,double h) {
    Box(*scene,{std::min(x(a),x(b)),-4,-12},{std::max(x(a),x(b)),h,-4});
  };
  slab(-8,0,3);
  if (test!=Descent::Deep) slab(0,test==Descent::Narrow ? 1.5 : 2,1.5);
  slab(test==Descent::Deep ? 0 : 2,12,0);
  if (test==Descent::Flooded) {
    scene->terrain={8,4,4.,.25,{}};
    scene->terrain.samples.resize(32);
    scene->scene.waterHeight=1.6;
  }
  PhysicsWorld world(scene);
  auto person=Soldier();
  person.character.speed=4;
  const auto actor=world.Spawn(Request(person,{x(-4),3,-8}));
  Require(actor.status==SpawnStatus::Created,"terrace start rejected");
  if (test==Descent::Occupied) {
    auto other=person; ++other.unit;
    Require(world.Spawn(Request(other,{x(1.2),1.5,-8})).status==SpawnStatus::Created,"landing occupant rejected");
  }
  const double height=person.dimensions.x+person.dimensions.y;
  const Point3 goal{x(test==Descent::NearGoal ? .8 : 8),height+(test==Descent::LevelGoal ? 3 : 0),-8};
  bool stopped=false;
  unsigned drops=0;
  std::optional<WalkingDescent> preview;
  double lastFloor=3;
  unsigned inAir=0;
  for (unsigned tick=0;tick<260;++tick) {
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot),"lost terrace walker");
    const auto p=state.pose.position;
    if (!tick) {
      const auto before=world.Capture();
      const auto check=[&](Point3 edge) {
        return FindWalkingDescent(world,actor.body,person,p,goal,person.character.speed,
            GroundBoundary{edge,{double(sign),0,0}});
      };
      Require(!FindWalkingDescent(world,actor.body,person,p,goal,person.character.speed),
          "live descent exceeded its preview range");
      const auto landing=check({x(-.65),3.05,-8});
      Require(bool(landing)==(test==Descent::Terraces),"wrong descent decision from the end of the corridor");
      if (landing) {
        Require(std::abs(landing->landing.y-height-1.5)<.01,"future descent missed the first shelf");
        Require(!check({x(-.65),3.5,-8}),"approach began on an unsupported layer");
        Require(!FindWalkingDescent(world,actor.body,person,{x(-.75),height+3,-8},goal,
            person.character.speed,GroundBoundary{{x(-.65),3,-8},{double(sign),0,0}}),"repeated a corner without progress");
      }
      Require(world.SamePhysicalState(before),"future descent preview changed the live world");
    }
    if (!foot.grounded) {
      Require(test==Descent::Terraces,"stepped into unsafe descent");
      ++inAir;
    } else if (lastFloor-foot.point.y>1) {
      Require(inAir>10 && std::abs(lastFloor-foot.point.y-1.5)<.01,"skipped the fall or missed the landing");
      Require(preview && std::abs(preview->landing.y-p.y)<.01 &&
          sign*(preview->landing.x-p.x)>0 && sign*(preview->landing.x-p.x)<2*person.dimensions.x,
          "descent steering target is not on the first braking strip");
      preview.reset();
      lastFloor=foot.point.y;
      ++drops;
      inAir=0;
    }
    if (std::abs(goal.x-p.x)<.2 && foot.grounded) {
      Require(test==Descent::Terraces && drops==2,"reached goal without two landings");
      return;
    }
    const auto pace=WalkingRouteSpeed(world,actor.body,state,foot,goal,person.character.speed);
    if (foot.grounded && pace && *pace<person.character.speed && !preview) {
      preview=FindWalkingDescent(world,actor.body,person,p,goal,person.character.speed);
      Require(preview && preview->speed==*pace && std::abs(preview->landing.y-height-lastFloor+1.5)<.01,
          "preview skipped a terrace or disagrees with walking command");
      if (!drops) {
        Require(FindWalkingDescent(world,actor.body,person,p,preview->landing,person.character.speed).has_value(),
            "live takeoff check rejected the clear landing");
        auto other=person;
        ++other.unit;
        const auto late=world.Spawn(Request(other,{x(1.2),1.5,-8}));
        Require(late.status==SpawnStatus::Created,"late landing occupant rejected");
        Require(!FindWalkingDescent(world,actor.body,person,p,preview->landing,person.character.speed),
            "live takeoff check ignored late landing occupant");
        Require(world.Remove(late.body),"could not release landing");
      }
    }
    if (!pace) stopped=true;
    if (stopped && std::abs(state.linearVelocity.x)<.01) {
      Require(test!=Descent::Terraces && sign*(p.x-x(0))<0 && foot.grounded,"unexpected terrace stop");
      return;
    }
    Require(world.MoveCharacter(actor.body,{stopped ? 0 : sign*pace.value(),0,0}),"terrace command rejected");
  }
  Require(false,"terrace walk did not terminate");
}
void PreserveWalkingPaceInAir() {
  auto scene=Scene("walking-airborne-pace");
  Floor(*scene,0,8,-16,0,1);
  Floor(*scene,8,32,-16,0,0);
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const auto actor=world.Spawn(Request(person,{6,1,-8}));
  Require(actor.status==SpawnStatus::Created,"could not start pace check");
  // Leave the upper floor at a full run without requesting a descent.
  for (unsigned tick=0;tick<80;++tick) {
    Require(world.MoveCharacter(actor.body,{person.character.speed,0,0}),"run command rejected");
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot),"lost airborne runner");
    if (!foot.grounded && state.linearVelocity.y<0) {
      const auto speed=WalkingRouteSpeed(world,actor.body,state,foot,{16,1.05,-8},person.character.speed);
      Require(speed && *speed==person.character.speed,"ordinary run inherited the descent cap");
      return;
    }
  }
  Require(false,"pace check never left the upper floor");
}
void StopAtParallelBevels() {
  auto scene=Scene("pedestrian-parallel-bevels");
  // A strip narrower than the capsule ends over a drop. The two samples
  // hit opposite flanks. A diagonal sample would land on the strip itself.
  Floor(*scene,0,32,-16,-9.6);
  auto& mesh=scene->scene.models.front().mesh;
  Quad(mesh,{0,0,-9.7},{0,.16,-9.6},{32,.16,-9.6},{32,0,-9.7});
  Floor(*scene,0,32,-9.6,-9.35,.16);
  Quad(mesh,{0,.16,-9.35},{0,0,-9.25},{32,0,-9.25},{32,.16,-9.35});
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(Request(Soldier(),{16,0,-10}));
  Require(unit.status==SpawnStatus::Created,"could not spawn by narrow strip");
  for (int i=0;i<5;++i) world.Tick();
  BodyState state;
  CharacterSupport foot;
  Require(world.Read(unit.body,state) && world.ReadCharacterSupport(unit.body,foot) && foot.grounded,
      "pedestrian next to narrow strip lost support");
  Require(!HasWalkingApproach(world,unit.body,state,foot,{16,0,-6}),
      "opposite flanks of a strip were treated as intersecting seams");
}
void WalkAcrossPavingCorner(double side,bool withFloor) {
  auto scene=Scene("pedestrian-paving-corner");
  scene->bounds={{-15,-10,-15},{15,20,15}};
  Floor(*scene,-14,14,-14,withFloor ? 14. : -.1);
  // The path follows one recessed seam almost lengthwise, then crosses
  // another at the corner of four slabs. A tread is diagonally ahead.
  auto& mesh=scene->scene.models.front().mesh;
  constexpr double height=.16;
  for (double x:{-5.,0.}) for (double z:{-10.,0.}) {
    const Point3 a{x,0,z},b{x,0,z+10},c{x+5,0,z+10},d{x+5,0,z};
    const Point3 e{x+.1,height,z+.1},f{x+.1,height,z+9.9},g{x+4.9,height,z+9.9},h{x+4.9,height,z+.1};
    Quad(mesh,e,f,g,h); Quad(mesh,a,b,f,e); Quad(mesh,b,c,g,f); Quad(mesh,c,d,h,g); Quad(mesh,d,a,e,h);
  }
  PhysicsWorld world(scene);
  const auto person=Soldier();
  const auto unit=world.Spawn(Request(person,{-.35*side,height,-8}));
  Require(unit.status==SpawnStatus::Created,"could not place pedestrian near four slabs");
  const Point3 goal{.2*side,height,8};
  for (unsigned tick=0;tick<260;++tick) {
    world.Tick();
    BodyState state;
    CharacterSupport foot;
    Require(world.Read(unit.body,state) && world.ReadCharacterSupport(unit.body,foot),"lost corner walker");
    const auto p=state.pose.position;
    const double dx=goal.x-p.x,dz=goal.z-p.z,distance=std::hypot(dx,dz);
    if (distance<.15 && foot.grounded) {
      Require(withFloor,"crossed a corner with no support under the joint");
      return;
    }
    if (foot.grounded && !HasWalkingApproach(world,unit.body,state,foot,goal)) {
      Require(!withFloor && p.z>-2 && p.z<-.1,"rejected the supported paving corner or crossed a void");
      return;
    }
    const auto scale=person.character.speed/std::max(distance,.001);
    Require(world.MoveCharacter(unit.body,{dx*scale,0,dz*scale}),"corner walker command failed");
  }
  Require(false,"pedestrian timed out at the paving corner");
}
void DriveOverPavingBevel(double height,bool traversable) {
  auto scene=Scene("bevel-at-road-entry");
  Floor(*scene);
  const double lip=-9.,top=lip+height/1.6;
  auto& mesh=scene->scene.models.front().mesh;
  Quad(mesh,{0,0,lip},{0,height,top},{32,height,top},{32,0,lip});
  Floor(*scene,0,32,top,0,height);
  // Another storey shares the collision mesh with the lower road.
  Floor(*scene,0,32,-16,0,5.);
  PhysicsWorld world(scene);
  const auto body=Chassis(MotionKind::Wheeled);
  const auto car=world.Spawn(Request(body,{16,0,-13}));
  Require(car.status==SpawnStatus::Created,"bevel fixture did not spawn on the approach");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState at;
  Require(world.Read(car.body,at),"lost vehicle at the paving bevel");
  double gap=0;
  SurfaceId obstacle=0;
  Require(world.ChassisHullClearance(car.body,7.,body.chassis.slopeRadians,gap,nullptr,&obstacle) &&
      (traversable ? gap==7. && !obstacle : gap<4. && obstacle),
      "tyre sweep did not distinguish a bevel top from the face of a steep ramp");
  const VehiclePathPoint goal{{16,at.pose.position.y+height,-3},.4,.35};
  GroundVehicleFollower driver(world,car.body,{goal},3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<600 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(world.Read(car.body,at),"lost vehicle while crossing the paving bevel");
  if (traversable) {
    Require(status==VehicleFollowStatus::Arrived && std::abs(at.pose.position.z-goal.center.z)<=goal.radius,
        "driver stopped at the bevel of a reachable road slab");
  } else {
    Require(status==VehicleFollowStatus::Stalled && at.pose.position.z<lip,
        "driver accepted a ramp too tall and steep for the tyres");
  }
}
void RampOntoBridge() {
  auto scene=Scene("ramp-to-bridge-deck");
  scene->bounds={{0,-5,-60},{32,16,0}};
  Floor(*scene,0,32,-60,-40);
  scene->scene.models.resize(3);
  for (unsigned model:{1u,2u}) {
    auto piece=Identity();
    piece.model=model;
    scene->scene.placements.push_back(piece);
  }
  auto& ramp=scene->scene.models[1].mesh;
  Quad(ramp,{8,0,-40},{8,2.5,-31},{24,2.5,-31},{24,0,-40});
  Quad(ramp,{8,2.5,-31},{8,2.5,-30},{24,2.5,-30},{24,2.5,-31});
  Quad(ramp,{8,0,-30},{24,0,-30},{24,2.5,-30},{8,2.5,-30});
  Quad(scene->scene.models[2].mesh,{8,2.5,-30},{8,2.5,0},{24,2.5,0},{24,2.5,-30});
  PhysicsWorld world(scene);
  const auto truck=Chassis(MotionKind::Wheeled);
  const auto car=world.Spawn(Request(truck,{16,0,-48}));
  Require(car.status==SpawnStatus::Created,"bridge approach spawn failed");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"missing vehicle at foot of bridge");
  GroundVehicleFollower follow(world,car.body,{{{16,2.5+state.pose.position.y,-16},.5,.35}},4.);
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<1200 && (status=follow.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(world.Read(car.body,state),"lost vehicle on bridge");
  if (status!=VehicleFollowStatus::Arrived) {
    SurfaceId obstacle=0;
    double gap=0;
    world.ChassisHullClearance(car.body,5,truck.chassis.slopeRadians,gap,nullptr,&obstacle);
    std::cerr<<"bridge status="<<int(status)<<" y="<<state.pose.position.y<<" z="<<state.pose.position.z
        <<" forward_gap="<<gap<<" surface="<<obstacle<<'\n';
  }
  Require(status==VehicleFollowStatus::Arrived && state.pose.position.z>-17,
      "vehicle stopped at a flush ramp-to-deck joint");
}
void QueueAtTurnback(bool mirrored) {
  auto scene=Scene("queue-at-turnback");
  scene->bounds={{0,-5,-64},{64,10,0}};
  Floor(*scene,0,64,-64,0);
  PhysicsWorld world(scene);
  auto truck=Chassis(MotionKind::Wheeled);
  const auto car=[&](double x,double z) {
    ++truck.unit;
    const auto spawned=world.Spawn(Request(truck,{x,0,z}));
    Require(spawned.status==SpawnStatus::Created,"turnback staging failed");
    return spawned.body;
  };
  const auto lead=car(32,-32),waiting=car(32,-38),far=car(32,-50);
  const auto outbound=car(32,-26);
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(waiting,state),"turnback lost the waiting vehicle");
  const auto point=[&](double x,double z,bool marker) {
    VehiclePathPoint p{{x,state.pose.position.y,z},.4,.5};
    if (marker) p.marker=VehicleRouteMarker{p.center,{}};
    else p.use=VehiclePathUse::Transit;
    return p;
  };
  const auto corner=point(mirrored ? 30 : 34,-27,false);
  const auto gate=point(32,-32,true),exit=point(32,-15,true);
  GroundVehicleFollower follower(world,waiting,{corner,gate,exit},4.);
  {
    GroundVehicleFollower approaching(world,far,{corner,gate,exit},8.);
    const auto limit=approaching.TurnbackSpeedLimit(lead,gate.center,true);
    Require(limit && *limit>4. && *limit<8.,"fast approach missed the occupied turn");
  }
  GroundVehicleFollower distant(world,far,{corner,gate,exit},4.);
  GroundVehicleFollower past(world,outbound,{corner,gate,exit},4.);
  GroundVehicleFollower straight(world,waiting,{point(32,-36,false),gate,exit},4.);
  Require(follower.TurnbackSpeedLimit(lead,gate.center,false)==0. && follower.TurnbackSpeedLimit(lead,gate.center,true)==0.,
      "queue entered a turn occupied on arrival or departure");
  // A bypass can put the fitted turn beyond its original marker.
  // The car closest to that original marker must still go first.
  Require(!follower.TurnbackSpeedLimit(lead,{32,gate.center.y,-36},false),
      "turnback reordered a queue by its private approach");
  Require(!follower.TurnbackSpeedLimit(far,gate.center,false) && !follower.TurnbackSpeedLimit(far,gate.center,true) &&
      !distant.TurnbackSpeedLimit(lead,gate.center,true) && !straight.TurnbackSpeedLimit(lead,gate.center,true) &&
      !past.TurnbackSpeedLimit(lead,gate.center,false),"turnback held free or departing traffic");
  for (unsigned i=0;i<200;++i) {
    Require(follower.Hold()==VehicleFollowStatus::Driving,"turnback queue failed to brake");
    world.Tick();
  }
  Require(world.Remove(lead) && !follower.TurnbackSpeedLimit(lead,gate.center,true) &&
      follower.Update()==VehicleFollowStatus::Driving,"queue did not release after the turn cleared");
}
void OncomingWheeledTraffic() {
  auto scene=Scene("oncoming-wheeled-traffic");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  PhysicsWorld world(scene);
  auto truck=Chassis(MotionKind::Wheeled);
  auto yield=world.Spawn(Request(truck,{32,0,-32}));
  truck.unit++;
  auto approaching=Request(truck,{32,0,-26});
  approaching.pose.rotation={0,1,0,0};
  const auto driver=world.Spawn(approaching);
  GroundObstacle obstacle;
  Require(yield.status==SpawnStatus::Created && driver.status==SpawnStatus::Created &&
      world.ReadObstacle(driver.body,obstacle),"could not place the two approaching vehicles");
  for (unsigned i=0;i<40;++i) world.Tick();
  const std::vector<Point3> lane{{32,0,-26},{32,0,-50}};
  const auto shoulder=FindWheeledPassingPlace(world,yield.body,obstacle,lane,false,false);
  Require(shoulder.has_value(),"no parking arc beside an open lane");
  // A driver may stop anywhere in the axle's arrival disc. Check the
  // edge nearest the traffic lane, including offset oncoming courses.
  GroundObstacle own;
  BodyState origin;
  Require(world.ReadObstacle(yield.body,own) && world.Read(yield.body,origin),"lost yielding vehicle");
  for (double x:{31.6,31.8,32.,32.2,32.4}) {
    const std::vector<Point3> course{{x,0,-26},{x,0,-50}};
    const auto place=FindWheeledPassingPlace(world,yield.body,obstacle,course,false,false);
    Require(place && place->arc,"no parking turn for offset traffic");
    auto inside=place->center;
    inside.x+=std::copysign(place->radius,x-inside.x);
    Require(ClearPassingCourse(own,origin.pose.position,inside,obstacle,course,place->arc->heading),
        "parking tolerance left a corner in the approaching driver's lane");
  }
  auto finish=[&](GroundVehicleFollower& follower) {
    for (unsigned i=0;i<1200;++i) {
      const auto status=follower.Update();
      if (status!=VehicleFollowStatus::Driving) return status==VehicleFollowStatus::Arrived;
      world.Tick();
    }
    return false;
  };
  {
    VehiclePathPoint berth{{32,0,-33},.25,.5};
    berth.use=VehiclePathUse::Retreat;
    GroundVehicleFollower nudge(world,yield.body,{berth},2.);
    Require(!nudge.RetreatLane(2.,driver.body),"local adjustment reserved a traffic lane");
    berth.center.z=-39;
    GroundVehicleFollower retreat(world,yield.body,{berth},2.);
    const auto straight=retreat.RetreatLane(2.,driver.body);
    Require(straight && straight->radius==2.,"extended straight retreat did not reserve its path");
  }
  GroundVehicleFollower reversing(world,yield.body,{*shoulder},2.);
  const auto reservation=reversing.RetreatLane(2.,driver.body);
  Require(reservation && reservation->radius>2.,"single reverse turn did not reserve its sweep");
  ++truck.unit;
  const auto next=world.Spawn(Request(truck,{32,0,shoulder->center.z-4}));
  Require(next.status==SpawnStatus::Created,"could not stage the following vehicle");
  {
    GroundVehicleFollower follower(world,next.body,{{lane.front(),1.,.5}},3.);
    Require(follower.Approaches(*reservation,lane.front(),3.),"following car ignored the parking turn");
    Require(!follower.Approaches(*reservation,{32,0,-60},3.),"parking turn held departing traffic");
  }
  Require(world.Remove(next.body),"could not clear the following vehicle");
  Require(finish(reversing),"driver could not take the planned shoulder");
  Require(!reversing.RetreatLane(2.,driver.body),"parked car held the approach lane");
  BodyState initial,parked,passed;
  Require(world.Read(driver.body,initial) && world.Read(yield.body,parked),"lost either vehicle at the shoulder");
  Require(world.ReadObstacle(yield.body,own) &&
      ClearPassingCourse(own,parked.pose.position,parked.pose.position,obstacle,lane),
      "parked hull obstructed the priority driver");
  GroundVehicleFollower passing(world,driver.body,{{{32,initial.pose.position.y,-50},.4,.6}},2.);
  Require(finish(passing),"priority driver could not pass the parked vehicle");
  Require(world.Read(yield.body,passed) &&
      std::hypot(passed.pose.position.x-parked.pose.position.x,passed.pose.position.z-parked.pose.position.z)<.05,
      "passing driver pushed the parked vehicle");
}
VehicleFollowStatus DriveUntilStopped(PhysicsWorld& world,GroundVehicleFollower& driver) {
  for (unsigned i=0;i<1600;++i) {
    const auto status=driver.Update();
    if (status!=VehicleFollowStatus::Driving) return status;
    world.Tick();
  }
  return VehicleFollowStatus::Driving;
}
std::shared_ptr<WorldDefinition> ConstantGrade(double grade) {
  auto scene=Scene("wheeled manoeuvres on a grade");
  scene->bounds={{-32,-50,-32},{32,50,32}};
  const auto at=[&](double x,double z){return Point3{x,z*grade,z};};
  Quad(scene->scene.models.front().mesh,at(-32,-32),at(-32,32),at(32,32),at(32,-32));
  return scene;
}
void TrackInHollow() {
  auto scene=Scene("track-hollow");
  scene->terrain={32,16,1.,.5,{}};
  scene->terrain.samples.assign(32*16,3);
  // Both tracks run at 1.5 m. The right one rides a 45-degree bank.
  // Drive in manually so that only the arrival decision is under test.
  for (unsigned row=1;row<=9;++row) {
    auto* h=scene->terrain.samples.data()+row*32;
    h[16]=0; h[17]=2; h[18]=4;
  }
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  for (auto& axle:body.chassis.axles) axle.attachment.x=1.5;
  const auto spawn=world.Spawn(Request(body,{16,1.5,-13}));
  Require(spawn.status==SpawnStatus::Created,"track hollow spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"track hollow lost chassis");
  for (unsigned i=0;i<400 && state.pose.position.z<-5.5;++i) {
    Require(world.Drive(spawn.body,2,0),"track hollow drive failed");
    world.Tick();
    Require(world.Read(spawn.body,state),"track hollow lost driver");
  }
  Require(world.Drive(spawn.body,0,0),"track hollow brake failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  const double ride=1.;
  VehiclePathPoint point{{16,ride,-5},1.,.35,0,true};
  point.marker=VehicleRouteMarker{{16,0,-5},{0,ride,0}};
  GroundVehicleFollower driver(world,spawn.body,{point},2.);
  const auto result=DriveUntilStopped(world,driver);
  std::vector<WheelState> contacts;
  Require(world.ReadWheels(spawn.body,contacts) &&
      std::count_if(contacts.begin(),contacts.end(),[&](const WheelState& wheel) {
        return wheel.bearing && wheel.contactNormal.y<std::cos(body.chassis.slopeRadians);
      })==2,"missing the two contacts on the bank");
  Require(result==VehicleFollowStatus::Arrived && driver.AtDestination(),"track hollow failed to arrive");
  point.center.y+=.6;
  point.marker->localOffsetToCenter.y+=.6;
  GroundVehicleFollower high(world,spawn.body,{point},2.);
  Require(high.Update()!=VehicleFollowStatus::Arrived,"track hollow swallowed an explicit height");
}
void TrackThroughMarker(double side,double edge,bool closed) {
  auto scene=Scene("tracked through marker beside a post");
  scene->bounds={{0,-5,-52},{32,8,0}};
  Floor(*scene,10,22,-52,0);
  Box(*scene,{side>0 ? 16+edge : 12,0,-23},{side>0 ? 20 : 16-edge,4,-19});
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(Request(Chassis(MotionKind::Tracked),{16,0,-47}));
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(unit.body.unit && world.Read(unit.body,state),"track beside post spawn failed");
  const auto marker=[&](double x,double z) {
    VehiclePathPoint point{{x,state.pose.position.y,z+.25},1.,.4,unit.surface};
    point.marker=VehicleRouteMarker{{x,0,z},{0,0,.25}};
    return point;
  };
  const auto gate=marker(16+1.5*side,-21);
  GroundVehicleFollower driver(world,unit.body,{marker(16,-42),gate,marker(16,-6)},6.);
  auto status=VehicleFollowStatus::Driving;
  bool passed=false;
  WorldSnapshot approach;
  std::vector<std::uint8_t> saved;
  for (unsigned i=0;i<1000 && status==VehicleFollowStatus::Driving;++i) {
    const auto before=driver.Next();
    status=driver.Update();
    if (before==1 && driver.Next()==2) {
      const auto p=state.pose.position,target=gate.CenterAt(state.pose.rotation);
      Require(std::hypot(target.x-p.x,target.z-p.z)<=gate.radius,"tracked driver skipped the model marker");
      passed=true;
    }
    if (status!=VehicleFollowStatus::Driving) break;
    world.Tick();
    Require(world.Read(unit.body,state),"lost tracked body at post");
    if (!closed && saved.empty() && before==1 && state.pose.position.z>-35) {
      approach=world.Capture();
      archive::Writer out;
      driver.WriteState(out);
      saved=out.Seal();
    }
  }
  if (closed) {
    Require(!passed && status==VehicleFollowStatus::Stalled,"tracked driver accepted an inaccessible marker");
    return;
  }
  Require(passed && status==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "tracked driver could not pass the post and leave the marker");
  PhysicsWorld replay(scene);
  Require(!saved.empty() && replay.Restore(approach),"missing approach snapshot");
  auto in=archive::Reader::Open(saved);
  auto loaded=GroundVehicleFollower::ReadState(in,replay,replay,unit.body.unit);
  Require(in.pos==in.end && DriveUntilStopped(replay,*loaded)==status && replay.SamePhysicalState(world.Capture()),
      "restoring the through lane changed the physical arrival");
}
void TrackMarkerApproach(double lateral) {
  auto scene=Scene("track-marker-approach");
  scene->terrain={8,4,4.,.25,{}};
  scene->terrain.samples.resize(32);
  PhysicsWorld world(scene);
  const auto spawn=world.Spawn(Request(Chassis(MotionKind::Tracked),{16,0,-10}));
  Require(spawn.status==SpawnStatus::Created,"track marker spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"track marker lost vehicle");
  const auto p=state.pose.position;
  VehiclePathPoint point{{p.x+lateral,p.y,p.z+1.4},1.,.6,0,true};
  point.marker=VehicleRouteMarker{point.center,{}};
  VehicleDriveDemand demand;
  GroundVehicleFollower driver(world,spawn.body,{point},3.,{},demand);
  Require(driver.Update()==VehicleFollowStatus::Driving,"track marker rejected approach");
  Require(lateral<point.radius ? demand.speed>0 : demand.speed==0 && demand.steering>0,
      "track marker must roll into the disc or pivot when the approach misses");
}
void WalkerAlongJoint(double offset,bool withinSkin,bool patrol) {
  auto scene=Scene("walker standing astride a seam");
  Floor(*scene,0,16,-16,0);
  scene->scene.models.resize(2);
  auto deck=Identity();
  deck.model=1;
  scene->scene.placements.push_back(deck);
  Quad(scene->scene.models[1].mesh,{16,0,-16},{16,0,0},{32,0,0},{32,0,-16});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
  const auto walker=world.Spawn(Request(body,{16+offset,0,-8}));
  Require(walker.status==SpawnStatus::Created,"walker seam spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(walker.body,state),"walker lost support at a seam");
  const auto p=state.pose.position;
  const auto required=world.SurfaceForPlacement(offset<0 ? 1 : 0);
  SurfaceId surface=0;
  double floor=0;
  Require(world.SampleDriveSurface(p.x,p.z,-.1,.1,floor,&surface) && surface!=required,
      "walker must start on the opposite side of the seam");
  VehiclePathPoint goal{{16,p.y,-8},1.,.6,required};
  if (patrol) goal.marker=VehicleRouteMarker{goal.center,{}};
  GroundVehicleFollower driver(world,walker.body,{goal},2.);
  const auto status=driver.Update();
  Require(status==(withinSkin ? VehicleFollowStatus::Arrived : VehicleFollowStatus::Driving) &&
      driver.AtDestination()==withinSkin,"walker lost the requested side of a shared edge");
}

void TrackedDeckJoint(bool reachable,bool walker,bool direct=false) {
  auto scene=Scene("tracked-deck-joint");
  Floor(*scene,0,32,-16,-8);
  scene->scene.models.resize(2);
  auto deck=Identity();
  deck.model=1;
  scene->scene.placements.push_back(deck);
  Quad(scene->scene.models[1].mesh,{0,0,-8},{0,0,0},{32,0,0},{32,0,-8});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  if (walker) body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
  const auto spawn=world.Spawn(Request(body,{16,0,-13}));
  double height=0;
  SurfaceId exit=0;
  Require(spawn.status==SpawnStatus::Created && world.SampleDriveSurface(16,-7,-.1,.1,height,&exit) && exit,
      "missing tracked deck fixture");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"tracked deck lost body");
  // The model origin reaches the exit before its centre does.
  const double offset=direct ? 0. : (reachable ? -.25 : -1.25);
  VehiclePathPoint goal{{16,state.pose.position.y,-7.9+offset},direct ? 3. : 1.,.6,exit};
  if (!direct) goal.marker=VehicleRouteMarker{{16,0,-7.9},{0,goal.center.y,offset}};
  GroundVehicleFollower driver(world,spawn.body,{goal},2.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned t=0;t<500 && status==VehicleFollowStatus::Driving;++t) {
    status=driver.Update();
    world.Tick();
  }
  Require(world.Read(spawn.body,state),"lost chassis while crossing joint");
  if (reachable) {
    Require(status==VehicleFollowStatus::Arrived && driver.AtDestination() && state.pose.position.z>-8,
        "tracked marker did not cross the deck joint");
  } else {
    Require(status==VehicleFollowStatus::Stalled && !driver.AtDestination() && state.pose.position.z<-8,
        "tracked marker admitted on wrong surface");
  }
}
void TrackedShoulderOnBridge(double side,bool obstructed) {
  auto scene=Scene("tracked meeting on an elevated road with one wide end");
  scene->bounds={{0,-10,-48},{40,24,0}};
  Floor(*scene,0,40,-48,0);
  const double left=side>0 ? 14.7 : 13.7;
  Floor(*scene,left,left+3.6,-48,-16,8);
  Floor(*scene,8,24,-16,0,8);
  if (obstructed) Box(*scene,{8,8,-11},{24,12,-10});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  const auto first=world.Spawn(Request(body,{16,8,-23}));
  ++body.unit;
  auto facing=Request(body,{16+side,8,-17.75});
  facing.pose.rotation={0,1,0,0};
  const auto second=world.Spawn(facing);
  Require(first.body.unit && second.body.unit,"could not place both drivers on the bridge");
  for (unsigned i=0;i<40;++i) world.Tick();
  GroundObstacle own,peer;
  Require(world.ReadObstacle(first.body,own) && world.ReadObstacle(second.body,peer),"lost bridge traffic");
  const std::vector<Point3> north{{16,8,-23},{16,8,-1}},south{{16+side,8,-17.75},{16+side,8,-45}};
  Require(!HasTrackedShoulder(world,first.body,peer,south,false,false),"lower road was mistaken for a shoulder");
  Require(HasTrackedShoulder(world,second.body,own,north,false,false),"missed the wide end of the bridge");
  const auto berth=FindTrackedPassingPlace(world,second.body,own,north,false);
  if (obstructed) {
    Require(!berth,"a shoulder estimate authorized a retreat through the wall");
    return;
  }
  Require(berth && berth->center.y>8,"tracked retreat left the upper road");
  GroundVehicleFollower driver(world,second.body,{*berth},3.);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "driver failed to reach the supported shoulder");
}

void TrackShoulder(double side) {
  auto scene=Scene("tracked-shoulder");
  scene->bounds={{0,-5,-40},{32,10,0}};
  Floor(*scene,0,32,-40,0);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  const auto car=world.Spawn(Request(body,{16,0,-20}));
  body.unit++;
  auto other=Request(body,{16+side,0,-15});
  other.pose.rotation={0,1,0,0};
  const auto peer=world.Spawn(other);
  Require(car.status==SpawnStatus::Created && peer.status==SpawnStatus::Created,"tracked meeting setup");
  for (unsigned t=0;t<40;++t) world.Tick();
  GroundObstacle traffic,own;
  const std::vector<Point3> path{{16+side,0,-15},{16+side,0,-35}};
  Require(world.ReadObstacle(peer.body,traffic),"missing oncoming body");
  Require(!FindStraightPassingPlace(world,car.body,traffic,path,false,false),"straight lane already clear");
  const auto stop=FindTrackedPassingPlace(world,car.body,traffic,path,false);
  Require(stop && stop->center.z<-20 && (stop->center.x-16)*side<0,"tracked reverse did not find the shoulder");
  GroundVehicleFollower driver(world,car.body,{*stop},3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<700 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.Update();
    world.Tick();
  }
  BodyState state;
  Require(status==VehicleFollowStatus::Arrived && driver.AtDestination() && world.Read(car.body,state) &&
      world.ReadObstacle(car.body,own) && ClearPassingCourse(own,state.pose.position,state.pose.position,traffic,path),
      "tracked retreat did not clear opposing lane");
}
void TrackedRetreatOnDeck(double side,double width) {
  auto scene=Scene("long tracked retreat on a narrow deck");
  scene->bounds={{0,-5,-80},{48,10,0}};
  Floor(*scene,24-width/2,24+width/2,-80,0);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.dimensions={2,.5,4};
  body.mass=2000;
  body.chassis.speed=40; body.chassis.reverseSpeed=10; body.chassis.pivotTurnRate=5;
  body.chassis.acceleration=body.chassis.speed/3; body.chassis.brakeAcceleration=80;
  body.chassis.axles={{{1.8,-.45,-3.5},.25,.3},{{1.8,-.45,0},.25,.3},{{1.8,-.45,3.5},.25,.3}};
  body.chassis.suspensionMinimum=.1; body.chassis.suspensionMaximum=.5; body.chassis.restCompression=.2;
  const auto car=world.Spawn(Request(body,{24-1.5*side,0,-24}));
  ++body.unit;
  auto opposite=Request(body,{24+1.5*side,0,-15});
  opposite.pose.rotation={0,1,0,0};
  const auto peer=world.Spawn(opposite);
  Require(car.body.unit && peer.body.unit,"long retreat setup");
  for (unsigned i=0;i<40;++i) world.Tick();
  GroundObstacle traffic,own;
  const std::vector<Point3> path{{24+1.5*side,0,-15},{24+1.5*side,0,-72}};
  Require(world.ReadObstacle(peer.body,traffic),"missing opposing track");
  const auto berth=FindTrackedPassingPlace(world,car.body,traffic,path,false);
  Require(berth && berth->center.z<-30,"no supported retreat on the deck");
  GroundVehicleFollower driver(world,car.body,{*berth},3.);
  const auto result=DriveUntilStopped(world,driver);
  BodyState state;
  Require(result==VehicleFollowStatus::Arrived && driver.AtDestination() && world.Read(car.body,state) &&
      world.ReadObstacle(car.body,own),"tracked retreat missed its berth");
  const auto p=state.pose.position;
  Require(ClearPassingCourse(own,p,p,traffic,path),"tracked retreat left its nose in the opposing lane");
}
std::vector<VehiclePathPoint> PlanRampCrossing(const PhysicsWorld& world,const BodyDefinition& body,
    Point3 from,const VehiclePathPoint& goal) {
  GroundBakeSettings grid;
  grid.cellSize=.25; grid.cellHeight=.1; grid.tileSize=64.;
  grid.triangulateDenseContours=true;
  const auto nav=BakeGroundNavigation(world.Definition(),body,{0,0,2,2},grid);
  const auto resolve=[&](Point3 p) {
    auto end=Request(body,{p.x,0,p.z});
    end.requiredSurface=world.SurfaceForPlacement(0);
    return ResolveGroundEndpoint(nav,world,end,2.,GroundEndpointUse::SurfaceTransit);
  };
  const auto a=resolve(from),b=resolve(goal.center);
  Require(a.reason==GroundReason::None && b.reason==GroundReason::None,"missing ramp endpoints");
  auto search=BeginGroundPath(nav,a,b);
  const auto route=Run(search);
  Require(route.status==GroundPathStatus::Full && route.corners.size()>=2,"no route across the ramp");
  std::vector<VehiclePathPoint> path;
  for (std::size_t i=1;i+1<route.corners.size();++i) {
    auto p=route.corners[i];
    p.y+=from.y;
    path.push_back({p,.35,.8,0,false,VehiclePathUse::Transit});
  }
  path.push_back(goal);
  return path;
}

enum class RampRun { Direct, Wall, Planned };
void BipedRampEdge(double side,RampRun run) {
  const bool wall=run==RampRun::Wall;
  auto scene=Scene("upright walker crossing the toe of a ramp");
  scene->bounds={{-32,-12,-40},{48,20,40}};
  Floor(*scene,-32,48,-40,40);
  auto& mesh=scene->scene.models[0].mesh;
  Quad(mesh,{0,3.6,-20},{0,0,0},{24,0,0},{24,3.6,-20});
  // A shallow deck with vertical sides. A foot can hit a riser
  // horizontally while the other three are still carrying the body.
  const auto edge=static_cast<std::uint32_t>(mesh.vertices.size());
  mesh.vertices.insert(mesh.vertices.end(),{{0,3.6,-20},{0,0,-20},{0,0,0},
      {24,3.6,-20},{24,0,0},{24,0,-20}});
  mesh.triangles.push_back({edge,edge+1,edge+2});
  mesh.triangles.push_back({edge+3,edge+4,edge+5});
  if (wall) Box(*scene,{11,0,-12},{13,10,8});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.mass=5000; body.dimensions={2.5,2.,1.6};
  auto& c=body.chassis;
  c.articulatedPads=c.uprightOnFeet=c.holdStraightHeading=true;
  c.suspensionMinimum=.15; c.suspensionMaximum=2.15; c.restCompression=1.;
  c.axles={{{2.,-1.65,-.36},.2,.4},{{2.,-1.65,.36},.2,.4}};
  c.speed=c.reverseSpeed=15.;
  c.strafeSpeed=15.; c.pivotTurnRate=3.5; c.slopeRadians=35*kPi/180;
  auto request=Request(body,{12-24*side,0,-2},4.);
  request.pose.rotation={0,side*std::sin(kPi/4),0,std::cos(kPi/4)};
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"walker failed to spawn beside the ramp");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"lost walker beside the ramp");
  const auto y=state.pose.position.y;
  const VehiclePathPoint goal{{12+24*side,y,-2},.6,.8};
  // Slow steering through Recast corners tests changing the stride
  // direction while one sole is still loaded on the ramp edge.
  const bool planned=run==RampRun::Planned;
  const auto path=planned ? PlanRampCrossing(world,body,state.pose.position,goal) :
      std::vector<VehiclePathPoint>{
          {{12-11.5*side,y,-2},.35,.8,0,false,VehiclePathUse::Transit},
          {{12,y,-2},.35,.8,0,false,VehiclePathUse::Transit},goal};
  GroundVehicleFollower driver(world,spawn.body,path,planned ? 4. : 6.);
  // Jolt track pad on the static road. A passive contact must allow
  // the reaction to tilt uphill by the chassis drive angle.
  const double frictionAngle=std::atan(std::sqrt(4.*.8));
  const double driveAngle=std::atan(c.PadDriveAcceleration()/c.gravity);
  const double minimumUp=std::cos(std::max(c.slopeRadians,frictionAngle-driveAngle));
  bool touchedBank=false;
  std::vector<WheelState> feet;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1500 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state) && world.ReadWheels(spawn.body,feet),"lost walker on the ramp");
    Require(RotateVector(state.pose.rotation,{0,1,0}).y>.98,"walker tipped at the ramp edge");
    for (const auto& foot:feet) {
      if (!foot.contact) continue;
      Require(foot.contactNormal.y>=minimumUp-1e-6,"leg braced against a riser");
      if (foot.contactNormal.y<std::cos(c.slopeRadians)) touchedBank=true;
    }
    if (wall) Require(side*(state.pose.position.x-12)<-1,"walker crossed a solid wall");
  }
  if (!planned) Require(touchedBank,"walker discarded a passive foot on a bank with grip");
  if (wall) Require(status==VehicleFollowStatus::Stalled && !driver.AtDestination(),"walker ignored the wall");
  else Require(status==VehicleFollowStatus::Arrived && driver.AtDestination(),"walker stuck at the ramp edge");
}

void BipedReturn() {
  auto scene=Scene("biped out and back");
  scene->bounds={{0,-10,-160},{32,10,0}};
  Floor(*scene,0,32,-160,0);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.dimensions={2.5,2.8,1.6};
  auto& c=body.chassis;
  c.articulatedPads=c.uprightOnFeet=c.holdStraightHeading=true;
  c.suspensionMinimum=.02; c.suspensionMaximum=.28; c.restCompression=.13;
  c.axles={{{2.,-2.8,-.36},.05,.04},{{2.,-2.8,.36},.05,.04}};
  c.speed=c.reverseSpeed=15.;
  c.strafeSpeed=15.;
  c.pivotTurnRate=3.5;
  const auto spawn=world.Spawn(Request(body,{16,0,-120},4.));
  Require(spawn.status==SpawnStatus::Created,"return patrol spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"lost return patrol");
  const auto marker=[&](double z) {
    VehiclePathPoint goal{{16,state.pose.position.y,z},1.,.6,world.SurfaceForPlacement(0)};
    goal.marker=VehicleRouteMarker{goal.center,{}};
    return goal;
  };
  GroundVehicleFollower driver(world,spawn.body,{marker(-20),marker(-120)},15.);
  double yaw=0,rotation=0;
  for (unsigned i=0;i<3600 && driver.Update()==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state),"lost biped during patrol reversal");
    const auto p=state.pose.position;
    Require(std::abs(p.x-16)<.25 && p.z<=-19.75,"biped drifted out of its patrol lane");
    const auto forward=RotateVector(state.pose.rotation,{0,0,1});
    const double heading=std::atan2(forward.x,forward.z);
    rotation+=std::abs(std::remainder(heading-yaw,2*kPi));
    yaw=heading;
  }
  Require(driver.AtDestination() && rotation<1.2*kPi,"biped stalled or spun during patrol reversal");
}

void BipedBend(double side) {
  auto scene=Scene("narrow feet on a long bend");
  scene->bounds={{-80,-10,-80},{80,10,80}};
  Quad(scene->scene.models.front().mesh,{-80,0,-80},{-80,0,80},{80,0,80},{80,0,-80});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.dimensions={.35,.8,.3};
  auto& c=body.chassis;
  c.articulatedPads=c.uprightOnFeet=c.holdStraightHeading=true;
  c.suspensionMinimum=.02; c.suspensionMaximum=.28; c.restCompression=.13;
  c.axles={{{.27,-.8,-.09},.05,.04},{{.27,-.8,.09},.05,.04}};
  c.pivotTurnRate=1.6;
  const auto spawn=world.Spawn(Request(body,{0,0,0},2.));
  Require(spawn.status==SpawnStatus::Created,"biped bend spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"biped bend lost body");
  constexpr double radius=64.;
  std::vector<VehiclePathPoint> path;
  for (int i=1;i<=9;++i) {
    const double angle=i*kPi/18;
    VehiclePathPoint point{{side*radius*(1-std::cos(angle)),state.pose.position.y,radius*std::sin(angle)},1.,1.};
    if (i<9) point.use=VehiclePathUse::Transit;
    path.push_back(point);
  }
  // A single destination has no incoming or outgoing route segment.
  VehicleDriveDemand demand;
  auto destination=path.front();
  destination.use=VehiclePathUse::Destination;
  GroundVehicleFollower direct(world,spawn.body,{destination},4,{},demand);
  Require(direct.Update()==VehicleFollowStatus::Driving && demand.speed>0 &&
      side*demand.steering>0 && demand.lateralSpeed==0,"walker forced sideways on a point order");
  GroundVehicleFollower driver(world,spawn.body,path,4);
  double rotation=0,worst=0;
  for (unsigned i=0;i<2400 && driver.Update()==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawn.body,state),"biped bend lost chassis");
    const auto p=state.pose.position;
    worst=std::max(worst,std::abs(std::hypot(p.x-side*radius,p.z)-radius));
    rotation+=std::abs(state.angularVelocity.y)/PhysicsWorld::TicksPerSecond;
  }
  Require(driver.AtDestination() && worst<=1. && rotation<kPi,"walker oscillated or missed the bend");
  for (unsigned i=0;i<160;++i) {
    world.Tick();
    Require(driver.AtDestination(),"walker left the destination after braking");
  }
}
void WalkerStop(double grade) {
  PhysicsWorld world(ConstantGrade(grade));
  auto body=Chassis(MotionKind::Tracked);
  // A tall sprung body pitches under braking. It can be well inside
  // the disc when the driver stops and rebound across it a second later.
  body.dimensions={1.3,3.,2.6};
  body.mass=5000;
  auto& c=body.chassis;
  c.articulatedPads=true;
  c.suspensionMaximum=.7;
  c.axles={{{1.1,-3.,-2.5},.2,.15},{{1.1,-3.,2.5},.2,.15}};
  const auto actor=world.Spawn(Request(body,{0,-12*grade,-12},2.));
  Require(actor.status==SpawnStatus::Created,"walker brake test spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(actor.body,state),"walker brake test lost its chassis");
  const VehiclePathPoint goal{{0,state.pose.position.y+24*grade,12},1.,1.};
  GroundVehicleFollower driver(world,actor.body,{goal},4);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"walker missed the stop");
  for (unsigned i=0;i<160;++i) {
    world.Tick();
    Require(driver.AtDestination(),"walker pitched back out of the arrival disc");
  }
}
void TrackBend(double side,double grade,double halfTrack) {
  // Synthetic four-station belts, with the same command on long and wide hulls.
  PhysicsWorld world(ConstantGrade(grade));
  auto body=Chassis(MotionKind::Tracked);
  body.mass=6400;
  body.dimensions={halfTrack,1,4};
  body.chassis.axles.clear();
  for (double z:{-3.,-1.,1.,3.}) body.chassis.axles.push_back({{halfTrack,-1.,z},.6,.35});
  const auto spawn=world.Spawn(Request(body,{0,-12*grade,-12},2.));
  Require(spawn.status==SpawnStatus::Created,"tracked bend spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"tracked bend lost hull");
  const double ride=state.pose.position.y+12*grade;
  constexpr double radius=24.;
  std::vector<VehiclePathPoint> path;
  for (int i=1;i<=8;++i) {
    const double angle=i*kPi/16;
    const double z=radius*std::sin(angle)-12;
    VehiclePathPoint point{{side*radius*(1-std::cos(angle)),ride+z*grade,z},1.,1.};
    if (i<8) point.use=VehiclePathUse::Transit;
    path.push_back(point);
  }
  GroundVehicleFollower driver(world,spawn.body,path,4);
  double worst=0;
  unsigned ticks=0;
  while (ticks<1000 && driver.Update()==VehicleFollowStatus::Driving) {
    world.Tick();
    ++ticks;
    Require(world.Read(spawn.body,state),"tracked bend lost chassis");
    const auto p=state.pose.position;
    worst=std::max(worst,std::abs(std::hypot(p.x-side*radius,p.z+12)-radius));
  }
  Require(ticks<1000 && driver.Update()==VehicleFollowStatus::Arrived && worst<=2.,
      "tracked chassis missed or left the arc");
  for (unsigned i=0;i<160;++i) {
    world.Tick();
    Require(driver.AtDestination(),"tracked chassis rolled out of the goal after braking");
  }
}
void HillStart(double gear,double steering) {
  PhysicsWorld world(ConstantGrade(.68*gear));
  const auto car=world.Spawn(Request(Chassis(MotionKind::Wheeled),{0,0,0},4.));
  Require(car.status==SpawnStatus::Created,"failed to place car for hill start");
  for (unsigned i=0;i<40;++i) world.Tick();
  const auto drive=[&](unsigned ticks,double speed,double turn) {
    for (unsigned i=0;i<ticks;++i) {
      Require(world.Drive(car.body,speed,turn),"lost hill start controls");
      world.Tick();
    }
    BodyState state;
    Require(world.Read(car.body,state),"lost hill start vehicle");
    return state;
  };
  drive(28,3.*gear,steering);
  const auto stopped=drive(17,0,0);
  Require(std::hypot(stopped.linearVelocity.x,stopped.linearVelocity.z)<.15,"car failed to brake on hill");
  const auto moving=drive(60,3.*gear,steering);
  Require((moving.pose.position.z-stopped.pose.position.z)*gear>.75 &&
      moving.pose.position.y>stopped.pose.position.y,"brakes stayed engaged during hill start");
}
void WheeledReentry() {
  for (double scale:{.5,1.,3.5}) for (double yaw:{0.,1.4,-2.9}) for (double side:{-1.,1.}) {
    auto chassis=Chassis(MotionKind::Wheeled).chassis;
    for (auto& axle:chassis.axles) axle.attachment.z*=scale;
    const Pose start{{30,7,-18},{0,std::sin(yaw/2),0,std::cos(yaw/2)}};
    const auto corner=[&](double x,double z) {
      const auto d=RotateVector(start.rotation,{x*scale,0,z*scale});
      return VehiclePathPoint{{30+d.x,7,-18+d.z},.2,.8,0,false,VehiclePathUse::Transit};
    };
    std::vector<VehiclePathPoint> path{corner(0,0),corner(side,-.25),corner(0,-4),corner(0,-5)};
    const auto target=[&] { return WheeledApproachTarget(chassis,start,path,1,2); };
    Require(target()==2u,"corner beside chassis hid the exit or skipped a marker");
    path[1]=corner(side,-2);
    Require(target()==1u,"reverse entry skipped the first turn behind the axle");
    path[1]=corner(side,-.25);
    path[2].arc=SteeringArc{};
    Require(target()==1u,"shortcut crossed the start of a fitted arc");
    path[1].use=VehiclePathUse::Retreat;
    Require(!target(),"planned steering before completing the retreat");
    path[1]=corner(0,12);
    Require(!target(),"steering search exceeded its local horizon");
  }
}
void StraightArcOnGrade(double grade,double travel) {
  PhysicsWorld world(ConstantGrade(grade));
  auto car=Chassis(MotionKind::Wheeled);
  // In reverse the two centre positions are equidistant from the
  // starting rear axle. There is still a valid straight solution.
  car.dimensions.z*=3;
  for (auto& axle:car.chassis.axles) axle.attachment.z*=3;
  const auto unit=world.Spawn(Request(car,{0,0,0},4.));
  Require(unit.status==SpawnStatus::Created,"failed to place long chassis on grade");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost chassis on grade");
  const auto p=state.pose.position;
  VehiclePathPoint goal{{p.x,p.y+grade*travel,p.z+travel},.3,.45,0,false,VehiclePathUse::Transit};
  WheeledApproachSearch search(world,unit.body,state,1);
  const auto steps=search.Advance(world,unit.body,car,goal,false,1);
  Require(steps && steps->size()==1 && steps->front().arc && steps->front().arc->curvature==0 &&
      steps->front().use==(travel>0 ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc),
      "straight grade required an unnecessary turn");
  GroundVehicleFollower driver(world,unit.body,*steps,2.);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"failed to brake inside grade target");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(world.Read(unit.body,state),"lost parked chassis on grade");
  const auto q=state.pose.position;
  Require(std::hypot(q.x-goal.center.x,q.z-goal.center.z)<=goal.radius &&
      std::abs(q.y-goal.center.y)<=goal.verticalTolerance,"chassis rolled out of grade target");
}
BodyDefinition LongWheeledChassis(double mass) {
  auto car=Chassis(MotionKind::Wheeled);
  car.mass=mass;
  car.dimensions={.75,.45,3.75};
  car.chassis.axles={{{1.1,-.1,-3.8},.75,.2},{{.625,-.70,-.212},.15,.25},{{.625,-.70,3.4},.15,.25}};
  return car;
}
BodyDefinition WideWheeledChassis() {
  auto car=Chassis(MotionKind::Wheeled);
  car.mass=2000;
  car.dimensions={2.2,1.,2.6};
  car.chassis.axles={{{2.5,-.5,-2.15},1.,.225},{{2.5,-.5,2.15},1.,.225}};
  return car;
}
void WheeledBankArrival(double side) {
  auto scene=Scene("loaded tyres on opposite sides of a terrain crease");
  scene->bounds={{0,-10,-40},{40,40,0}};
  scene->scene.placements.clear();
  auto& terrain=scene->terrain;
  terrain.width=10; terrain.height=10; terrain.cellSize=4; terrain.heightRatio=.125;
  // Flat approach, then a bank with a gentle grade along the road.
  for (int row=0;row<10;++row) for (int column=0;column<10;++column) {
    const int across=int(side*(column-5));
    const int height=std::max(0,std::min(9*across,2*(7-row)));
    terrain.samples.push_back(static_cast<unsigned char>(height));
  }
  PhysicsWorld world(scene);
  const auto car=WideWheeledChassis();
  auto request=Request(car,{20-side,0,-33});
  request.terrainOnly=true;
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"flat departure before terrain crease failed");
  const auto h=spawn.body;
  BodyState state;
  for (int i=0;i<600;++i) {
    Require(world.Read(h,state),"lost chassis on approach to bank");
    Require(world.Drive(h,state.pose.position.z< -9 ? 3.:0.,0.),"bank drive failed");
    world.Tick();
  }
  Require(world.Read(h,state),"lost parked chassis");
  const auto p=state.pose.position,up=RotateVector(state.pose.rotation,{0,1,0});
  const auto v=state.linearVelocity;
  Require(p.z>=-9 && std::hypot(v.x,v.z)<.15 && up.y>=std::cos(car.chassis.slopeRadians),
      "chassis did not settle across the bank");
  double floor=0;
  Require(SampleTerrainHeight(terrain,p.x,p.z,floor),"bank exit outside terrain");
  constexpr double ride=1.8;
  VehiclePathPoint point{{p.x,floor+ride,p.z},.25,.35,0,true};
  point.marker=VehicleRouteMarker{{p.x-ride*up.x,floor,p.z-ride*up.z},{0,ride,0}};
  Require(!point.FitsArrivalHeight(terrain,p,point.center.y),"bank did not exercise the rolling footprint");
  const auto arrived=[&](VehiclePathPoint goal) {
    GroundVehicleFollower driver(world,h,{goal},3.);
    return driver.Update()==VehicleFollowStatus::Arrived && driver.AtDestination();
  };
  auto other=point;
  other.marker.reset();
  Require(!arrived(other),"absolute height replaced by the wheel footprint");
  other=point;
  other.verticalTolerance=.001;
  Require(!arrived(other),"bank ignored vertical tolerance");
  other=point;
  other.marker->position.x+=1.;
  Require(!arrived(other),"bank widened marker radius");
  other=point;
  other.center.y+=4.;
  Require(!arrived(other),"bank accepted explicit height");
  Require(arrived(point),"bank rejected supported terrain marker");
  point.use=VehiclePathUse::PlannedDestination;
  Require(arrived(point),"bank rejected planned terrain marker");
}

void CloseTransitTurns(double side,bool reverse,double speed) {
  auto scene=Scene("adjacent transit corners");
  scene->bounds={{0,-10,-96},{96,20,0}};
  Floor(*scene,0,96,-96,0);
  PhysicsWorld world(scene);
  const auto car=reverse ? WideWheeledChassis() : LongWheeledChassis(750);
  const auto unit=world.Spawn(Request(car,{32,0,-64},4.)).body;
  Require(unit.unit,"could not place turning chassis");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit,state),"lost turning chassis");
  const auto p=state.pose.position;
  std::vector<VehiclePathPoint> path;
  const auto waypoint=[&](double x,double z) {
    path.push_back({{p.x+side*x,p.y,p.z+z},.35,.8,0,false,VehiclePathUse::Transit});
  };
  if (reverse) {
    // The centre already passes inside both discs in a straight reverse.
    waypoint(.30,-2.);
    waypoint(.30,-4.);
    waypoint(.30,-18.);
  } else {
    // Two turns over less than half a wheelbase before the long exit.
    waypoint(0.,16.);
    waypoint(1.5,18.6);
    waypoint(22.5,32.1);
  }
  auto& end=path.back();
  end.use=VehiclePathUse::PlannedDestination;
  end.marker=VehicleRouteMarker{end.center,{}};
  end.radius=1.;
  GroundVehicleFollower driver(world,unit,path,speed);
  for (unsigned i=0;i<1200;++i) {
    const auto status=driver.Update();
    if (status!=VehicleFollowStatus::Driving) break;
    Require(!driver.Shunting(),"driver changed direction at a reachable transit corner");
    world.Tick();
  }
  Require(world.Read(unit,state),"lost chassis after close turns");
  const auto stop=state.pose.position;
  const auto error=std::hypot(stop.x-end.center.x,stop.z-end.center.z);
  Require(driver.AtDestination() && error<=end.radius,"driver missed marker after close turns");
}
void SideEntryTurns(const BodyDefinition& car,double side,double grade,double yaw) {
  PhysicsWorld world(ConstantGrade(grade));
  auto start=Request(car,{0,0,0},6.);
  start.pose.rotation={0,-side*std::sin(yaw/2),0,std::cos(yaw/2)};
  const auto unit=world.Spawn(start).body;
  Require(unit.unit,"could not place car beside a turn");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit,state),"lost car before side entry");
  // The first corner is behind the driver and outside the steering
  // circle's usable arc. The following corners are less than a car apart.
  const auto p=state.pose.position;
  std::vector<VehiclePathPoint> path;
  double length=0;
  const auto add=[&](double x,double z) {
    const auto from=path.empty() ? p : path.back().center;
    const Point3 to{p.x+side*x,p.y+grade*z,p.z+z};
    length+=std::hypot(to.x-from.x,to.z-from.z);
    path.push_back({to,.35,.8,0,false,VehiclePathUse::Transit});
  };
  add(5.5,0); add(6.5,1); add(8.5,4); add(9.5,6); add(9.5,9); add(7,14);
  add(-1,25);
  auto& end=path.back();
  end.use=VehiclePathUse::PlannedDestination;
  end.marker=VehicleRouteMarker{end.center,{}};
  end.radius=1.;
  GroundVehicleFollower driver(world,unit,path,9.);
  bool shunting=false;
  unsigned manoeuvres=0;
  double travel=0;
  for (unsigned i=0;i<1600;++i) {
    if (driver.Update()!=VehicleFollowStatus::Driving) break;
    if (driver.Shunting() && !shunting) ++manoeuvres;
    shunting=driver.Shunting();
    const auto from=state.pose.position;
    world.Tick();
    Require(world.Read(unit,state),"lost car in side entry");
    const auto to=state.pose.position;
    travel+=std::hypot(to.x-from.x,to.z-from.z);
  }
  Require(driver.AtDestination(),"side entry failed to reach the supported destination");
  Require(travel<=2*length && manoeuvres<=path.size(),"side entry took repeated unnecessary shunts");
}
void CrossingBank(double side,bool steep) {
  auto scene=Scene("wide chassis crossing the foot of a bank");
  scene->bounds={{-40,-10,-40},{40,40,40}};
  auto& mesh=scene->scene.models.front().mesh;
  // One side of the front axle runs up a bank while the other
  // briefly loses load over the flat lane.
  const double grade=steep ? .3 : .18,bank=steep ? 1.25 : .9;
  const double a=2.5+grade*24,b=2.5-grade*20;
  Quad(mesh,{-28,0,-24},{-28,0,20},{b,0,20},{a,0,-24});
  Quad(mesh,{a,0,-24},{b,0,20},{b+12,bank*12,20},{a+12,bank*12,-24});
  if (side<0) {
    for (auto& p:mesh.vertices) p.x=-p.x;
    for (auto& t:mesh.triangles) std::swap(t.b,t.c);
  }
  PhysicsWorld world(scene);
  const auto car=WideWheeledChassis();
  const auto h=world.Spawn(Request(car,{0,0,-13}));
  Require(h.status==SpawnStatus::Created,"bank approach spawn");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(h.body,state),"bank approach pose");
  const Point3 end{0,state.pose.position.y+4*grade*bank,8};
  GroundVehicleFollower driver(world,h.body,{{end,1.,.8}},1.5);
  const double up=std::cos(car.chassis.slopeRadians);
  std::vector<WheelState> wheels;
  bool unloaded=false;
  for (int tick=0;tick<1800;++tick) {
    const auto status=driver.Update();
    world.Tick();
    Require(world.Read(h.body,state) && world.ReadWheels(h.body,wheels) && wheels.size()==4,
        "lost chassis crossing a bank");
    Require(RotateVector(state.pose.rotation,{0,1,0}).y>=up,"excessive tilt on bank");
    if (wheels[2].bearing!=wheels[3].bearing &&
        wheels[wheels[2].bearing ? 2 : 3].contactNormal.y<up) unloaded=true;
    Require(status!=VehicleFollowStatus::Invalid,"invalid bank manoeuvre");
    if (status!=VehicleFollowStatus::Driving) break;
  }
  Require(unloaded,"bank did not unload the opposite front tyre");
  if (steep) Require(!driver.AtDestination() && state.pose.position.z<5,"drove through an excessive bank");
  else Require(driver.AtDestination(),"stopped despite road beneath the unloaded tyre");
}
void CrossingBesideTruck(double side,double offset,double yaw,bool clear) {
  auto scene=Scene("oblique exit beside a truck");
  scene->bounds={{0,-10,-80},{64,20,0}};
  Floor(*scene,0,64,-80,0);
  PhysicsWorld world(scene);
  const auto car=LongWheeledChassis(1450);
  const auto lead=world.Spawn(Request(car,{32,0,-60}));
  auto truck=WideWheeledChassis();
  ++truck.unit;
  auto bay=Request(truck,{32+side*offset,0,-40});
  bay.pose.rotation={0,std::sin(.5*side*yaw),0,std::cos(.5*side*yaw)};
  const auto peer=world.Spawn(bay);
  Require(lead.body.unit && peer.body.unit,"cannot set up parked truck");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(lead.body,state),"lost the driver beside the truck");
  const Point3 target{32-side*6.,state.pose.position.y,-20};
  VehiclePathPoint goal{target,1.,.8,0,false,VehiclePathUse::Destination,VehicleRouteMarker{target,{}}};
  GroundVehicleFollower driver(world,lead.body,{goal},8.);
  Require(driver.HasClearApproach(goal)==clear,"incorrect lane beside the parked truck");
  if (!clear) return;
  BodyContacts contacts;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned tick=0;tick<900 && status==VehicleFollowStatus::Driving;++tick) {
    status=driver.Update();
    world.Tick();
    Require(world.ReadContacts(lead.body,contacts,false) && contacts.units.empty(),
        "contact while passing the parked truck");
  }
  Require(driver.AtDestination(),"mistook the parked truck for a queue in the same lane");
}
void TurningBetweenPosts(double side,bool second) {
  auto scene=Scene("turn between posts");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  // There is room for a straight exit. Turning at full lock instead
  // swings the side of the chassis into the second post.
  scene->boxSurfaces.push_back({{{32,1,-34.3},{}},{.45,1,.5}});
  if (second) scene->boxSurfaces.push_back({{{32+side*1.75,1,-31},{}},{.5,1,.5}});
  const auto car=Chassis(MotionKind::Wheeled);
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(Request(car,{32,0,-32},3.));
  Require(unit.status==SpawnStatus::Created,"failed to place car between posts");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost car between posts");
  const Point3 end{32+side*(second ? 4.5 : 1.5),state.pose.position.y,-36};
  VehiclePathPoint goal{end,.5,.8,unit.surface,false,VehiclePathUse::PlannedDestination,VehicleRouteMarker{end,{}}};
  GroundVehicleFollower driver(world,unit.body,{goal},6.);
  if (!second) {
    Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived && driver.AtDestination(),
        "a single rear post stopped an ordinary turn");
    return;
  }
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Stalled && world.Read(unit.body,state),
      "blocked turn did not return control to the planner");
  const auto hit=driver.Obstruction();
  const auto exit=FindVehicleRetreat(world,unit.body,car,state,hit);
  Require(hit.behind && hit.surface && exit && exit->use==VehiclePathUse::PullForward,
      "steering between posts closed the only straight exit");
  GroundVehicleFollower leave(world,unit.body,{*exit},2.);
  Require(DriveUntilStopped(world,leave)==VehicleFollowStatus::Arrived && leave.AtDestination() &&
      world.Read(unit.body,state) && state.pose.position.z>-32+car.chassis.SteeringWheelbase(),
      "driver could not pull forward past the post");
  WheeledApproachSearch plan(world,unit.body,state,1);
  const auto path=plan.Advance(world,unit.body,car,goal,false,2048);
  Require(path && !path->empty(),"could not plan beyond the second post");
  GroundVehicleFollower finish(world,unit.body,*path,3.);
  Require(DriveUntilStopped(world,finish)==VehicleFollowStatus::Arrived &&
      world.Read(unit.body,state) && std::hypot(state.pose.position.x-end.x,state.pose.position.z-end.z)<=goal.radius,
      "failed to reach the original marker beyond the second post");
}
void PassingOnStackedRoads(double grade,bool upper) {
  auto scene=Scene("two independent roads after passing");
  scene->bounds={{0,-32,-64},{64,50,0}};
  scene->scene.models.emplace_back();
  auto bridge=Identity();
  bridge.model=1;
  scene->scene.placements.push_back(bridge);
  for (unsigned layer:{0u,1u}) {
    const auto at=[&](double x,double z) { return Point3{x,10.*layer+(z+48)*grade,z}; };
    Quad(scene->scene.models[layer].mesh,at(0,-64),at(0,0),at(64,0),at(64,-64));
  }
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto start=Request(car,{32,upper ? 10. : 0.,-48},2.);
  start.maximumSlopeRadians=car.chassis.slopeRadians;
  const auto unit=world.Spawn(start);
  Require(unit.body.unit && unit.surface,"failed to place car on requested deck");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost car on deck");
  const auto p=state.pose.position;
  const Point3 end{p.x,p.y+28*grade,p.z+28};
  VehiclePathPoint goal{end,.85,.8,unit.surface,false,VehiclePathUse::PlannedDestination,VehicleRouteMarker{end,{}}};
  GroundVehicleFollower driver(world,unit.body,{goal},7.);
  Require(driver.HasClearApproach(goal),"driver missed the clear lane on its own deck");
  auto other=goal;
  other.requiredSurface=0;
  other.center.y+=upper ? -10. : 10.;
  other.marker->position=other.center;
  Require(!driver.HasClearApproach(other),"shortcut between stacked roads ignored marker height");
  // A large height band must still respect the requested surface.
  other=goal;
  other.verticalTolerance=12.;
  double floor=0;
  const double otherY=(upper ? 0. : 10.)+(end.z+48)*grade;
  Require(world.SampleDriveSurface(end.x,end.z,otherY-.5,otherY+.5,floor,&other.requiredSurface) &&
      other.requiredSurface!=unit.surface,"missing other deck");
  Require(!driver.HasClearApproach(other),"shortcut between stacked roads ignored marker surface");
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"could not reach same-deck marker");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(driver.AtDestination(),"vehicle did not stay on its own deck");
}
enum class WallSpace { Reachable, Blocked, Occupied };
void StopAtWall(MotionKind kind,VehiclePathUse use,WallSpace space) {
  const bool traffic=space==WallSpace::Occupied;
  auto scene=Scene("last part of the arrival circle before a wall");
  scene->bounds={{0,-10,-64},{64,20,0}};
  Floor(*scene,0,64,-64,0);
  // The hull extends 1.5 m beyond its centre. The wall leaves either
  // 20 cm inside the arrival circle or no room to enter the circle.
  const double face=space==WallSpace::Blocked ? -23.65 : -23.30;
  if (!traffic) Box(*scene,{20,0,face},{44,4,face+.5});
  PhysicsWorld world(scene);
  auto body=Chassis(kind);
  const auto unit=world.Spawn(Request(body,{32,0,-36}));
  Require(unit.body.unit && unit.surface,"missing vehicle approaching wall");
  if (traffic) {
    ++body.unit;
    Require(world.Spawn(Request(body,{32,0,face+1.5})).body.unit,"missing vehicle at stop");
  }
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost chassis approaching wall");
  const VehiclePathPoint goal{{32,state.pose.position.y,-24},1.,.8,unit.surface,false,use};
  const auto before=world.Capture();
  const bool direct=space==WallSpace::Reachable && kind==MotionKind::Tracked;
  Require(GroundVehicleFollower::CanApproachOffMesh(world,unit.body,goal)==direct &&
      world.SamePhysicalState(before),"wrong direct lane into a constrained arrival");
  GroundVehicleFollower driver(world,unit.body,{goal},4.);
  const auto status=DriveUntilStopped(world,driver);
  Require(world.Read(unit.body,state),"lost chassis at wall");
  if (space==WallSpace::Reachable) {
    Require(status==VehicleFollowStatus::Arrived && driver.AtDestination(),"stopped short of a reachable circle");
    for (unsigned i=0;i<80;++i) world.Tick();
    Require(driver.AtDestination(),"drifted out of the arrival circle at a wall");
  } else {
    Require(status==VehicleFollowStatus::Stalled && !driver.AtDestination(),"closed arrival or traffic admitted");
  }
  double clearance=0;
  Require(world.ChassisHullClearance(unit.body,2.,body.chassis.slopeRadians,clearance) &&
      clearance>0 && clearance<1. && (!traffic || clearance>.2),"hull did not stop clear of obstacle");
}
void SplitDeckStop(MotionKind kind,double rise) {
  auto scene=Scene("two longitudinal slabs under one chassis");
  scene->bounds={{0,-5,-40},{32,10,0}};
  scene->scene.models.resize(2);
  auto right=Identity();
  right.model=1;
  scene->scene.placements.push_back(right);
  // The longitudinal joint continues across the ramp. Only the right
  // slab lies under the centre, each slab carries one side of the body.
  for (unsigned i=0;i<2;++i) {
    auto& mesh=scene->scene.models[i].mesh;
    const double l=i ? 15.7 : 0.,r=i ? 32. : 15.7;
    if (rise==0) {
      Quad(mesh,{l,0,-40},{l,0,0},{r,0,0},{r,0,-40});
      continue;
    }
    Quad(mesh,{l,0,-40},{l,0,-24},{r,0,-24},{r,0,-40});
    Quad(mesh,{l,0,-24},{l,rise,-16},{r,rise,-16},{r,0,-24});
    Quad(mesh,{l,rise,-16},{l,rise,0},{r,rise,0},{r,rise,-16});
  }
  PhysicsWorld world(scene);
  const auto unit=world.Spawn(Request(Chassis(kind),{16,0,-32}));
  Require(unit.body.unit,"missing chassis on deck joint");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"missing chassis before joint approach");
  VehiclePathPoint stop{{16,state.pose.position.y+rise,-12},1.,.8,world.SurfaceForPlacement(1),false,
      VehiclePathUse::PlannedDestination};
  auto wrong=stop;
  wrong.requiredSurface=world.SurfaceForPlacement(0);
  Require(!GroundVehicleFollower::CanApproachOffMesh(world,unit.body,wrong),"side contact selected another deck");
  wrong=stop;
  wrong.center.y+=5.;
  Require(!GroundVehicleFollower::CanApproachOffMesh(world,unit.body,wrong),"joint reached the wrong storey");
  Require(GroundVehicleFollower::CanApproachOffMesh(world,unit.body,stop),"adjacent slab rejected");
  GroundVehicleFollower driver(world,unit.body,{stop},4.);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "chassis failed to stop across two slabs");
}
void TrackCrossfallStop(double sign) {
  auto scene=Scene("tracked stop on a crossfall");
  scene->bounds={{0,-5,-40},{32,10,0}};
  Floor(*scene,0,32,-40,-24);
  auto& mesh=scene->scene.models[0].mesh;
  // The flat approach blends into a crossfall. At the stop each belt
  // differs from the centre by more than the 15 cm vertical tolerance.
  const auto edge=[&](double x,double z) { return Point3{x,sign*.25*(x-16),z}; };
  for (double x:{0.,16.}) Quad(mesh,{x,0,-24},edge(x,-16),edge(x+16,-16),{x+16,0,-24});
  Quad(mesh,edge(0,-16),edge(0,0),edge(32,0),edge(32,-16));
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.axles.insert(body.chassis.axles.begin()+1,{{.9,-.25,0},.45,.2});
  const auto unit=world.Spawn(Request(body,{16,0,-32}));
  Require(unit.body.unit,"missing chassis before crossfall");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost chassis before crossfall");
  VehiclePathPoint stop{{16,state.pose.position.y,-8},1.,.15,unit.surface,false,VehiclePathUse::PlannedDestination};
  Require(GroundVehicleFollower::CanApproachOffMesh(world,unit.body,stop),"belt height used as centre height");
  auto high=stop;
  high.center.y+=.22;
  Require(!GroundVehicleFollower::CanApproachOffMesh(world,unit.body,high),"accepted high belt as centre");
  GroundVehicleFollower driver(world,unit.body,{stop},3.);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "failed to stop on crossfall");
  for (unsigned i=0;i<80;++i) world.Tick();
  Require(driver.AtDestination(),"tracked vehicle drifted off its stop");
}
enum class Approach { Clear, Rolling, Reversing, Post, Gap, Traffic };
void AlignedRoute(MotionKind kind,Approach obstruction) {
  auto scene=Scene("aligned vehicle order");
  scene->bounds={{0,-10,-64},{64,20,0}};
  if (obstruction==Approach::Gap) {
    Floor(*scene,0,64,-64,-38);
    Floor(*scene,0,64,-34,0);
  } else Floor(*scene,0,64,-64,0);
  if (obstruction==Approach::Post) Box(*scene,{31.9,0,-36.1},{32.1,3,-35.9});
  PhysicsWorld world(scene);
  auto body=Chassis(kind);
  const auto vehicle=world.Spawn(Request(body,{32,0,-48})).body;
  Require(vehicle.unit,"failed to place driver facing the goal");
  if (obstruction==Approach::Traffic) {
    ++body.unit;
    Require(world.Spawn(Request(body,{32,0,-36})).body.unit,"could not park on direct approach");
  }
  for (unsigned tick=0;tick<40;++tick) world.Tick();
  BodyState state;
  Require(world.Read(vehicle,state),"lost vehicle facing goal");
  const bool rolling=obstruction==Approach::Rolling;
  if (rolling || obstruction==Approach::Reversing) {
    const double sign=rolling ? 1. : -1.;
    // Let the suspension settle after acceleration, keeping the chassis in motion.
    bool pitched=false;
    for (unsigned i=0;i<80;++i) {
      world.Drive(vehicle,sign*3.,0.);
      world.Tick();
      Require(world.Read(vehicle,state),"lost vehicle before receiving order");
      if (rolling && !pitched && kind==MotionKind::Wheeled && state.linearVelocity.z>=2.) {
        const double h=state.pose.position.y;
        VehicleDriveDemand demand;
        GroundVehicleFollower early(world,vehicle,{
            {{38,h,-36},.35,.8,0,false,VehiclePathUse::Transit},
            {{32,h,-24},1.,.8,0,false,VehiclePathUse::PlannedDestination}},4.,{},demand);
        Require(early.Next()==0,"pitched hull certified a lane outside its height band");
        pitched=true;
      }
    }
    Require(sign*state.linearVelocity.z>=2.,"vehicle must be moving at order time");
  }
  const auto y=state.pose.position.y;
  const VehiclePathPoint via{{38,y,-36},.35,.8,0,false,VehiclePathUse::Transit};
  const VehiclePathPoint end{{32,y,-24},1.,.8,0,false,VehiclePathUse::PlannedDestination};
  const auto before=world.Capture();
  auto fixed=end;
  fixed.requiredSurface=world.SurfaceForPlacement(0);
  Require(GroundVehicleFollower::CanApproachOffMesh(world,vehicle,fixed)==(obstruction==Approach::Clear),
      "unmapped lane ignored traffic, momentum or ground support");
  Require(!GroundVehicleFollower::CanApproachOffMesh(world,vehicle,end),"unmapped lane had no chosen layer");
  GroundVehicleFollower driver(world,vehicle,{via,end},4.);
  const bool straight=obstruction==Approach::Clear || rolling;
  Require(driver.Next()==(straight ? 1u : 0u),"wrong approach past optional corner");
  if (!straight) return;
  const auto keep=[&](VehiclePathPoint corner,VehiclePathPoint stop) {
    VehicleDriveDemand demand;
    GroundVehicleFollower checked(world,vehicle,{corner,stop},4.,{},demand);
    Require(checked.Next()==0,"discarded a required corner or changed destination layer");
  };
  auto corner=via;
  corner.marker=VehicleRouteMarker{via.center,{}};
  keep(corner,end);
  corner=via;
  corner.use=VehiclePathUse::Destination;
  keep(corner,end);
  corner=via;
  corner.terrainOnly=true;
  keep(corner,end);
  corner=via;
  corner.use=VehiclePathUse::PullForward;
  keep(corner,end);
  auto other=end;
  if (rolling) {
    other.center.z=state.pose.position.z+1.1;
    keep(via,other); // A stop just outside the radius has insufficient braking room.
    other=end;
  }
  other.center.y+=5.;
  keep(via,other);
  other=end;
  other.center.x+=5.;
  keep(via,other);
  other=end;
  other.marker=VehicleRouteMarker{end.center,{5,0,0}};
  keep(via,other);
  other.marker=VehicleRouteMarker{end.center,{}};
  GroundVehicleFollower marked(world,vehicle,{via,other},4.);
  Require(marked.Next()==1,"zero-offset point order lost its straight approach");
  GroundVehicleFollower loop(world,vehicle,{via,end},4.,VehiclePathTraversal{0,0});
  Require(loop.Next()==0,"discarded a corner on a repeating route");
  Require(world.SamePhysicalState(before),"straight approach probe moved a vehicle");
  archive::Writer out;
  driver.WriteState(out);
  const auto snapshot=out.Seal();
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived && driver.AtDestination(),
      "failed to stop at the original point after clearing an approach");
  PhysicsWorld replay(scene);
  Require(replay.Restore(before),"lost vehicle at the start of a straight approach");
  auto in=archive::Reader::Open(snapshot);
  auto loaded=GroundVehicleFollower::ReadState(in,replay,replay,vehicle.unit);
  Require(in.pos==in.end && loaded->Next()==1 && DriveUntilStopped(replay,*loaded)==VehicleFollowStatus::Arrived &&
      replay.SamePhysicalState(world.Capture()),"reloaded vehicle took a different approach");
}
void BankedRoute(MotionKind kind,Approach obstruction,double sign) {
  auto scene=Scene("straight order across a banked grade change");
  scene->bounds={{0,-16,-64},{64,24,0}};
  const auto road=[&](double x,double z) {
    return Point3{x,sign*(.16*(x-32)+.12*std::min(z+48.,12.)),z};
  };
  auto& mesh=scene->scene.models[0].mesh;
  const double left=obstruction==Approach::Gap ? -38. : -36.;
  const double right=obstruction==Approach::Gap ? -34. : -36.;
  Quad(mesh,road(0,-64),road(0,left),road(64,left),road(64,-64));
  Quad(mesh,road(0,right),road(0,0),road(64,0),road(64,right));
  if (obstruction==Approach::Post) Box(*scene,{31.95,-3,-29.2},{32.05,6,-29.1});
  PhysicsWorld world(scene);
  auto body=Chassis(kind);
  const auto unit=world.Spawn(Request(body,road(32,-48),2.));
  Require(unit.body.unit && unit.surface,"driver failed to spawn on bank");
  if (obstruction==Approach::Traffic) {
    ++body.unit;
    Require(world.Spawn(Request(body,road(32,-29),2.)).body.unit,"traffic failed to spawn on bank");
  }
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost chassis on bank");
  auto end=road(32,-24);
  end.y+=state.pose.position.y;
  const auto q=state.pose.rotation;
  const auto a=state.pose.position;
  const auto local=RotateVector({-q.x,-q.y,-q.z,q.w},{end.x-a.x,end.y-a.y,end.z-a.z});
  Require(std::abs(local.y)>.25,"test must cross a change in grade");
  const VehiclePathPoint stop{end,1.,.8,unit.surface,false,VehiclePathUse::PlannedDestination};
  const VehiclePathPoint via{{38,end.y,-36},.35,.8,0,false,VehiclePathUse::Transit};
  const auto before=world.Capture();
  GroundVehicleFollower driver(world,unit.body,{via,stop},4.);
  const bool straight=obstruction==Approach::Clear;
  Require(driver.Next()==(straight ? 1u : 0u),"wrong approach on a banked grade change");
  Require(world.SamePhysicalState(before),"driver moved the body during a grade probe");
  if (!straight) return;
  VehicleDriveDemand demand;
  auto other=stop;
  other.center.y+=5.;
  GroundVehicleFollower wrongHeight(world,unit.body,{via,other},4.,{},demand);
  Require(wrongHeight.Next()==0,"banked approach ignored the requested height");
  other=stop;
  other.requiredSurface=0;
  other.terrainOnly=true;
  GroundVehicleFollower wrongLayer(world,unit.body,{via,other},4.,{},demand);
  Require(wrongLayer.Next()==0,"banked approach treated the bridge as terrain");
  auto pinned=via;
  pinned.marker=VehicleRouteMarker{via.center,{}};
  GroundVehicleFollower scripted(world,unit.body,{pinned,stop},4.,{},demand);
  Require(scripted.Next()==0,"banked approach discarded a marker");
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"failed to reach stop on bank");
  for (unsigned i=0;i<80;++i) world.Tick();
  Require(driver.AtDestination(),"chassis left its stop on bank");
}
void RearAxleAtExit(double side,bool narrow) {
  auto scene=Scene("rear axle at the exit of a turn");
  scene->bounds={{0,-10,-64},{64,20,0}};
  Floor(*scene,0,64,-64,0);
  // At the post the course is 5 m away from the starting centreline.
  const double post=32+side*((narrow ? 2. : 2.5)-5);
  Box(*scene,{post-.1,0,-31.1},{post+.1,3,-30.9});
  PhysicsWorld world(scene);
  auto car=Chassis(MotionKind::Wheeled);
  car.chassis.axles.front().attachment={1.65,-.25,-1.8};
  const auto lead=world.Spawn(Request(car,{32,0,-46})).body;
  Require(lead.unit,"could not place wide rear axle");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(lead,state),"lost wide rear axle");
  const Point3 target{32-side*10,state.pose.position.y,-16};
  VehiclePathPoint goal{target,1.,.8,0,false,VehiclePathUse::Destination,VehicleRouteMarker{target,{}}};
  GroundVehicleFollower driver(world,lead,{goal},6.);
  Require(driver.HasClearApproach(goal)==!narrow,"rear axle clearance after aligning with the road");
}
void RejoinAfterRetreat(double side,bool oncoming,bool roadGap=false) {
  auto scene=Scene("passing a wide parked vehicle");
  scene->bounds={{0,-10,-80},{64,20,0}};
  Floor(*scene,0,64,-80,roadGap ? -28 : 0);
  if (roadGap) Floor(*scene,0,64,-22,0);
  PhysicsWorld world(scene);
  const auto car=LongWheeledChassis(1450);
  const auto lead=world.Spawn(Request(car,{32,0,-46}));
  auto parked=Chassis(MotionKind::Wheeled);
  ++parked.unit;
  parked.dimensions={2.8,.45,4};
  auto shoulder=Request(parked,{32+side*1.1,0,-35});
  if (oncoming) shoulder.pose.rotation={0,1,0,0};
  const auto peer=world.Spawn(shoulder);
  ++parked.unit;
  const auto rear=world.Spawn(Request(parked,{32,0,-69}));
  Require(lead.body.unit && peer.body.unit && rear.body.unit,"could not place passing queue");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(lead.body,state),"lost priority driver");
  const Point3 target{32-side*10,state.pose.position.y,-16};
  VehiclePathPoint goal{target,1.,.8,0,false,VehiclePathUse::Destination,VehicleRouteMarker{target,{}}};
  VehiclePathPoint back{{32,target.y,-56},.25,.6,0,false,VehiclePathUse::Retreat};
  GroundVehicleFollower driver(world,lead.body,{back},2.);
  Require(!driver.HasClearApproach(goal),"parked vehicle still blocks the direct departure");
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"could not retreat past the corner");
  if (roadGap) {
    Require(!driver.HasClearApproach(goal),"free space above a gap replaced a supported detour");
    return;
  }
  Require(driver.HasClearApproach(goal),"driver failed to notice the freed lane");
  GroundVehicleFollower through(world,lead.body,{goal},6.);
  BodyContacts contacts;
  auto status=VehicleFollowStatus::Driving;
  for (unsigned tick=0;tick<1600 && status==VehicleFollowStatus::Driving;++tick) {
    status=through.Update();
    world.Tick();
    Require(world.ReadContacts(lead.body,contacts,false) && contacts.units.empty(),"driver clipped a neighbour after retreat");
  }
  Require(status==VehicleFollowStatus::Arrived,"driver could not pass after retreat");
}
void QueueOnBend(double offset,bool split,bool toward) {
  auto scene=Scene("bend beside a parked car");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  PhysicsWorld world(scene);
  auto car=Chassis(MotionKind::Wheeled);
  const auto lead=world.Spawn(Request(car,{32-offset,0,-30}));
  ++car.unit;
  const auto rear=world.Spawn(Request(car,{32,0,toward ? -44. : -36.3}));
  Require(lead.status==SpawnStatus::Created && rear.status==SpawnStatus::Created,"could not place vehicles before a bend");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state,parked;
  UnitId obstacle=0;
  double gap=0;
  Require(world.Read(rear.body,state) && world.Read(lead.body,parked) &&
      world.ChassisHullClearance(rear.body,20.,car.chassis.slopeRadians,gap,&obstacle) &&
      obstacle==lead.body.unit,"parked car did not overlap the incoming lane");
  // Aim at the parked car or turn 45 degrees away from it. A short
  // intermediate segment should not change which driver needs room.
  const auto p=state.pose.position;
  const Point3 bend{p.x,p.y,p.z+gap-.15};
  const auto end=toward ? parked.pose.position : Point3{p.x+std::copysign(5.,offset),p.y,bend.z+5.};
  const auto point=[&](double t) {
    const Point3 at{bend.x+t*(end.x-bend.x),p.y,bend.z+t*(end.z-bend.z)};
    return VehiclePathPoint{at,.25,.6,0,false,VehiclePathUse::Transit};
  };
  std::vector<VehiclePathPoint> path{point(0)};
  if (split) path.push_back(point(.04));
  path.push_back(point(1.));
  GroundVehicleFollower driver(world,rear.body,path,3.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<800 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    BodyContacts contacts;
    Require(world.ReadContacts(rear.body,contacts,false) && contacts.units.empty(),"bend struck the parked car");
  }
  if (toward) {
    Require(status==VehicleFollowStatus::Stalled &&
        world.ChassisHullClearance(rear.body,20.,car.chassis.slopeRadians,gap,&obstacle) &&
        obstacle==lead.body.unit && gap>=car.chassis.MinimumTurnRadius(),"bend into the queue took the leader's turning room");
  } else Require(status==VehicleFollowStatus::Arrived,"queue hold prevented a turn out of the lane");
}

void QueueBeforeTurn(bool park,double side,unsigned vertices) {
  auto scene=Scene("wheeled traffic on a narrow approach to a T junction");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,30.4,33.6,-64,-32);
  Floor(*scene,0,64,-32,-24.4);
  Box(*scene,{0,0,-27.9},{64,6,-24.4});
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  auto second=car;
  ++second.unit;
  const auto lead=world.Spawn(Request(car,{32,0,-30}));
  const auto rear=world.Spawn(Request(second,{32,0,-51}));
  Require(lead.status==SpawnStatus::Created && rear.status==SpawnStatus::Created,"could not place queue");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(lead.body,state),"lost first driver");
  auto above=state.pose;
  above.position.y+=4.;
  Require(world.ChassisTrafficAt(rear.body,state.pose)==car.unit && !world.ChassisTrafficAt(rear.body,above) &&
      !world.ChassisTrafficAt(lead.body,state.pose),"traffic check confused height or own body");
  const auto p=state.pose.position;
  const Point3 target{p.x,p.y,p.z-(park ? 3.85 : 1.6)};
  VehiclePathPoint goal{target,.35,.6,0,false,VehiclePathUse::Destination,VehicleRouteMarker{target,{}}};
  // The same approach can be split into short segments by the funnel.
  std::vector<VehiclePathPoint> path;
  for (unsigned i=vertices;i>0;--i)
    path.push_back({{p.x,p.y,p.z-4.-i},.25,.6,0,false,VehiclePathUse::Transit});
  path.push_back(goal);
  GroundVehicleFollower follower(world,rear.body,path,6.);
  const auto status=DriveUntilStopped(world,follower);
  if (park) {
    Require(status==VehicleFollowStatus::Arrived,"room for a turn prevented parking in a free spot");
    return;
  }
  Require(status==VehicleFollowStatus::Stalled && world.Read(lead.body,state),"rear driver ignored occupied target");
  UnitId obstacle=0;
  double gap=0;
  Require(world.ChassisHullClearance(rear.body,12.,car.chassis.slopeRadians,gap,&obstacle) &&
      obstacle==lead.body.unit && gap>=car.chassis.MinimumTurnRadius(),"rear driver took the leader's turning room");
  VehiclePathPoint turn{{p.x+side,p.y,p.z},.35,.6,0,false,VehiclePathUse::Transit};
  WheeledApproachSearch search(world,lead.body,state,1);
  const auto steps=search.Advance(world,lead.body,car,turn,false,2000);
  Require(steps && !steps->empty(),"traffic boxed in the driver at the junction");
  GroundVehicleFollower driver(world,lead.body,*steps,2.);
  Require(DriveUntilStopped(world,driver)==VehicleFollowStatus::Arrived,"lead driver could not clear the queue");
}
void BackOutOfNarrowDeck(bool westShoulder) {
  auto scene=Scene("narrow deck with a passing place behind the driver");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,30.4,33.6,-40,0,4);
  Floor(*scene,westShoulder ? 16 : 30.4,westShoulder ? 33.6 : 48,-64,-40,4);
  Floor(*scene,0,64,-64,0,0);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Wheeled);
  const auto yielding=world.Spawn(Request(body,{32,4,-32}));
  ++body.unit;
  auto opposite=Request(body,{32,4,-26});
  opposite.pose.rotation={0,1,0,0};
  const auto priority=world.Spawn(opposite);
  Require(yielding.status==SpawnStatus::Created && priority.status==SpawnStatus::Created,"could not stage a deck meeting");
  for (unsigned i=0;i<40;++i) world.Tick();
  GroundObstacle traffic;
  Require(world.ReadObstacle(priority.body,traffic),"lost priority vehicle");
  const std::vector<Point3> course{{32,4,-26},{32,4,-62}};
  Require(!FindWheeledPassingPlace(world,yielding.body,traffic,course,false,false),"short turn left the narrow deck");
  const auto retreat=FindWheeledPassingRetreat(world,yielding.body,traffic,course,false);
  Require(retreat.size()==2,"driver did not find the wide end of the deck");
  GroundVehicleFollower driver(world,yielding.body,retreat,2.);
  const auto lane=driver.RetreatLane(2.,priority.body);
  Require(lane.has_value(),"reverse manoeuvre did not reserve its lane");
  const auto berth=retreat.back().center;
  for (double floor:{0.,4.}) {
    ++body.unit;
    const auto third=world.Spawn(Request(body,{berth.x,floor,berth.z-4}));
    Require(third.status==SpawnStatus::Created,"could not stage the approaching car");
    {
      GroundVehicleFollower arriving(world,third.body,{{berth,1.,.5}},3.);
      Require(arriving.Approaches(*lane,berth,3.)==(floor==4.),"lane reservation confused stacked roads");
      Require(!arriving.Approaches(*lane,{berth.x,floor,berth.z-12},3.),"lane reservation held a departing car");
    }
    Require(world.Remove(third.body),"could not clear the approach probe");
  }
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1800 && status==VehicleFollowStatus::Driving;++i) {
    status=driver.OnRetreatTurn() ? driver.ParkOutside(traffic,course) : driver.Update();
    world.Tick();
  }
  BodyState parked;
  GroundObstacle own;
  Require(status==VehicleFollowStatus::Arrived && world.Read(yielding.body,parked) && world.ReadObstacle(yielding.body,own) &&
      parked.pose.position.y>4 && (parked.pose.position.x<32)==westShoulder &&
      ClearPassingCourse(own,parked.pose.position,parked.pose.position,traffic,course),
      "yielding car did not stop clear of the priority lane on the upper deck");
  Require(driver.RetreatLane(2.,priority.body).has_value(),"long retreat released the bottleneck before traffic passed");
}
void ClearOncomingLane(bool deckEnds,bool pullForward=false) {
  auto scene=Scene("passing-before-a-turn");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,deckEnds ? -33 : -64,0,4);
  Floor(*scene,0,64,-64,0,0);
  PhysicsWorld world(scene);
  auto track=Chassis(MotionKind::Tracked);
  auto parked=Request(track,{32,4,-27});
  if (pullForward) parked.pose.rotation={0,1,0,0};
  const auto yielding=world.Spawn(parked);
  auto car=Chassis(MotionKind::Wheeled);
  ++car.unit;
  auto approaching=Request(car,{32,4,-21});
  approaching.pose.rotation={0,1,0,0};
  const auto driver=world.Spawn(approaching);
  Require(yielding.status==SpawnStatus::Created && driver.status==SpawnStatus::Created,
      "could not spawn traffic on the upper deck");
  for (unsigned i=0;i<40;++i) world.Tick();
  GroundObstacle obstacle;
  Require(world.ReadObstacle(driver.body,obstacle),"lost oncoming vehicle");
  const std::vector<Point3> straight{{32,4,-21},{32,4,-62}};
  Require(!FindStraightPassingPlace(world,yielding.body,obstacle,straight,pullForward,false),
      "stopping farther down the oncoming lane was reported as giving way");
  const std::vector<Point3> bend{{32,4,-21},{32,4,-33},{48,4,-33}};
  const auto berth=FindStraightPassingPlace(world,yielding.body,obstacle,bend,pullForward,false);
  Require(berth.has_value()!=deckEnds,"passing manoeuvre ignored the end of its deck");
  if (!berth) return;
  Require(berth->use==(pullForward ? VehiclePathUse::PullForward : VehiclePathUse::Retreat),
      "passing chassis selected the wrong gear");
  GroundVehicleFollower follower(world,yielding.body,{*berth},2.);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<600 && (status=follower.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  GroundObstacle stopped;
  Require(status==VehicleFollowStatus::Arrived && world.ReadObstacle(yielding.body,stopped) &&
      ClearPassingCourse(stopped,berth->center,berth->center,obstacle,bend),
      "tracked chassis failed to give the priority vehicle room for its turn");
}
enum class TurnSpace { Open, Narrow, FullLock, WallAhead, Grade, Bend };
void WheeledTurn(double scale,double yaw,double side,TurnSpace space) {
  auto scene=Scene("wheeled-turnaround");
  scene->bounds={{0,-25,-192},{192,50,0}};
  const bool bend=space==TurnSpace::Bend;
  const double slope=bend ? side*.20 : space==TurnSpace::Grade ? side*.08 : 0.;
  const double rise=96*slope;
  Quad(scene->scene.models[0].mesh,{0,-rise,-192},{0,rise,0},{192,rise,0},{192,-rise,-192});
  if (space==TurnSpace::Narrow || space==TurnSpace::FullLock) {
    const double wall=space==TurnSpace::Narrow ? 2. : 5.38;
    for (double x:{96.-wall,96.+wall})
      scene->boxSurfaces.push_back({{{x,1,-96},{}},{.5,1,94}});
  }
  if (space==TurnSpace::WallAhead) scene->boxSurfaces.push_back({{{96,1,-93},{}},{12,1,.3}});
  auto truck=Chassis(MotionKind::Wheeled);
  for (auto& axle:truck.chassis.axles) axle.attachment.z*=scale;
  truck.dimensions.z*=scale;
  PhysicsWorld world(scene);
  auto request=Request(truck,{96,0,-96},bend ? 1. : .15);
  request.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"could not spawn at the end of the lane");
  for (int i=0;i<40;++i) world.Tick();
  BodyState start;
  Require(world.Read(car.body,start),"lost turning chassis");
  const auto p=start.pose.position;
  const auto radius=truck.chassis.MinimumTurnRadius();
  const auto mark=[&](double x,double z) {
    const auto d=RotateVector(request.pose.rotation,{x*radius,0,z*radius});
    return Point3{p.x+d.x,p.y+d.z*slope,p.z+d.z};
  };
  const auto previous=bend ? mark(-3*side,-2) : mark(0,-4);
  const auto next=bend ? mark(side*4,-20) : mark(side*.25,-5);
  const auto begin=[&](Point3 prior,Point3 goal) {return WheeledTurnaround::Begin(truck.chassis,start.pose,prior,p,goal);};
  Require(!begin(previous,mark(0,-1)) && !begin(previous,mark(0,5)) && !begin(mark(-3,0),mark(side*.25,-5)) &&
      !begin(mark(0,-4),mark(12,-20)) && !begin(mark(0,-1),next),
      "short reverse, through road or cross street became a turnaround");
  auto search=begin(previous,next);
  Require(bool(search),"missed a long return down the lane");
  const auto initial=world.Capture();
  auto replaySearch=*search;
  for (unsigned slice=0;;++slice) {
    Require(slice<=64,"turnaround exceeded planning budget");
    archive::Writer out;
    replaySearch.WriteState(out);
    const auto bytes=out.Seal();
    auto in=archive::Reader::Open(bytes);
    replaySearch=WheeledTurnaround::ReadState(in);
    Require(in.pos==in.end,"turnaround checkpoint has trailing data");
    const auto advance=[&](WheeledTurnaround& t) {return t.Advance(world,car.body,truck,next,0,false);};
    const bool done=advance(*search);
    Require(done==advance(replaySearch),"loaded turn finished on another slice");
    if (done) break;
  }
  Require(world.SamePhysicalState(initial),"turn fitting changed the world");
  auto path=search->Path();
  archive::Writer a,b;
  WritePath(a,path); WritePath(b,replaySearch.Path());
  Require(a.bytes==b.bytes,"loaded turn chose different arcs");
  if (space==TurnSpace::Narrow) {
    Require(path.empty(),"accepted a turn through the corridor walls");
    return;
  }
  const auto first=space==TurnSpace::WallAhead ? VehiclePathUse::ReverseArc : VehiclePathUse::ForwardArc;
  Require(path.size()==3 && path[0].use==first && path[2].use==first && path[1].use!=first,
      "expected a three point turn with a clear entry");
  const bool tight=space==TurnSpace::FullLock;
  for (const auto& point:path) {
    Require(bool(point.arc),"missing turn arc");
    const double planned=1/std::abs(point.arc->curvature);
    Require(std::abs(planned-radius-(tight ? 0. : point.radius))<1.e-8,"unexpected steering reserve");
  }
  if (space==TurnSpace::Open && scale==1. && yaw==0.) {
    // TRN1 stored no choice of radius. A search resumed from its original
    // pose must already be on the tight pass.
    archive::Writer old;
    old(1u,true,p,start.pose.rotation,p,start.pose.rotation,0.,false);
    WritePath(old,{});
    const auto bytes=old.Seal();
    auto in=archive::Reader::Open(bytes);
    auto legacy=WheeledTurnaround::ReadState(in,true);
    Require(in.pos==in.end,"legacy turn left trailing data");
    while (!legacy.Advance(world,car.body,truck,next,0,false)) {}
    Require(legacy.Path().size()==3,"legacy turn did not finish");
    for (const auto& point:legacy.Path())
      Require(point.arc && std::abs(std::abs(point.arc->curvature)*radius-1.)<1.e-8,
          "legacy minimum-radius turn changed on restore");
  }
  path.push_back({next,.65,.8,car.surface,false,VehiclePathUse::Destination,VehicleRouteMarker{next,{}}});
  GroundVehicleFollower follower(world,car.body,path,6.);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  WorldSnapshot saved;
  std::vector<std::uint8_t> bytes;
  bool forward=false;
  BodyState state;
  for (int tick=0;tick<2600 && (status=follower.Update())==VehicleFollowStatus::Driving;++tick) {
    world.Tick();
    Require(world.Read(car.body,state),"lost vehicle in turn");
    if (space==TurnSpace::WallAhead || tight) {
      BodyContacts contacts;
      Require(world.ReadContacts(car.body,contacts),"missing turn contacts");
      for (std::size_t i=0;i<scene->boxSurfaces.size();++i)
        Require(std::find(contacts.surfaces.begin(),contacts.surfaces.end(),world.SurfaceForBox(i))==contacts.surfaces.end(),
            "vehicle hit the wall during reversal");
    }
    if (follower.Next()==1 && bytes.empty()) {
      saved=world.Capture();
      archive::Writer out;
      follower.WriteState(out);
      bytes=out.Seal();
    }
    if (follower.Next()==3) {
      const auto axis=RotateVector(state.pose.rotation,{0,0,1});
      if (state.linearVelocity.x*axis.x+state.linearVelocity.z*axis.z>3.) forward=true;
    }
  }
  Require(status==VehicleFollowStatus::Arrived && forward &&
      std::hypot(state.pose.position.x-next.x,state.pose.position.z-next.z)<=path.back().radius,
      "failed to depart nose first and reach the marker");
  PhysicsWorld replay(scene);
  Require(!bytes.empty() && replay.Restore(saved),"missing middle arc checkpoint");
  auto in=archive::Reader::Open(bytes);
  auto loaded=GroundVehicleFollower::ReadState(in,replay,replay,car.body.unit);
  Require(loaded && loaded->Next()==1 && in.pos==in.end,"failed to load the middle arc");
  while (replay.TickNumber()<world.TickNumber()) {
    Require(loaded->Update()==VehicleFollowStatus::Driving,"restored turn ended early");
    replay.Tick();
  }
  Require(loaded->Update()==status && replay.SamePhysicalState(world.Capture()),"loaded turn changed physical arrival");
}

void GradeSearchCheckpoint() {
  PhysicsWorld world(ConstantGrade(.18));
  const auto car=Chassis(MotionKind::Wheeled);
  const auto unit=world.Spawn(Request(car,{0,0,0},4.));
  Require(unit.status==SpawnStatus::Created,"grade checkpoint spawn failed");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(unit.body,state),"lost car before checkpoint");
  const auto p=state.pose.position;
  VehiclePathPoint goal{{p.x+4,p.y+.36,p.z+2},.6,.6,unit.surface,false,VehiclePathUse::PlannedDestination};
  goal.marker=VehicleRouteMarker{goal.center,{}};
  const auto before=world.Capture();
  WheeledApproachSearch search(world,unit.body,state,1);
  const auto advance=[&](WheeledApproachSearch& plan) {
    return plan.Advance(world,unit.body,car,goal,false,3);
  };
  Require(!search.Advance(world,unit.body,car,goal,false,1),"grade test did not start a multi-turn search");
  archive::Writer saved;
  search.WriteState(saved);
  const auto bytes=saved.Seal();
  auto reader=archive::Reader::Open(bytes);
  auto restored=WheeledApproachSearch::ReadState(reader,2);
  Require(reader.pos==reader.end,"unread grade checkpoint data");
  for (int tick=0;tick<1200;++tick) {
    const auto live=advance(search),replay=advance(restored);
    Require(bool(live)==bool(replay),"grade checkpoint changed the completion tick");
    if (!live) {
      archive::Writer a,b;
      search.WriteState(a); restored.WriteState(b);
      Require(a.bytes==b.bytes,"grade checkpoint changed the frontier");
      const auto checkpoint=b.Seal();
      auto input=archive::Reader::Open(checkpoint);
      restored=WheeledApproachSearch::ReadState(input,2);
      Require(input.pos==input.end,"unread grade search state");
      continue;
    }
    archive::Writer a,b;
    WritePath(a,*live); WritePath(b,*replay);
    Require(!live->empty() && a.bytes==b.bytes && world.SamePhysicalState(before),
        "grade checkpoint changed the path or moved the chassis");
    return;
  }
  Require(false,"grade search never completed");
}

void ReadOnlyBatch() {
  auto scene=Scene("query-batch");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  PhysicsWorld world(scene);
  world.Tick();
  const auto before=world.Capture();
  bool failed=false;
  try {
    world.ReadBatch(6,[](unsigned i) { if (i==0 || i==3) throw i; });
  } catch (unsigned index) { failed=index==0; }
  Require(failed,"query errors did not follow action order");
  unsigned hits[6]{};
  world.ReadBatch(6,[&](unsigned i) {
    double y=1;
    if (world.SampleDriveSurface(4.+i,-4,-1.,1.,y) && std::abs(y)<.01) ++hits[i];
  });
  for (auto n:hits) Require(n==1,"query did not run once after a failed batch");
  Require(world.SamePhysicalState(before),"query changed the simulation");
  failed=false;
  try { world.ReadBatch(9,[](unsigned){}); }
  catch (const std::invalid_argument&) { failed=true; }
  Require(failed,"oversized batch accepted");
}

void WheeledBypass(double side,double offset) {
  auto scene=Scene("funnel-around-wall");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  scene->boxSurfaces.push_back({{{32,1,-32},{}},{4,1,.5}});
  PhysicsWorld world(scene);
  const auto body=Chassis(MotionKind::Wheeled);
  const auto car=world.Spawn(Request(body,{32+offset,0,-39}));
  Require(car.status==SpawnStatus::Created,"bypass spawn failed");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"lost bypass car");
  const double y=state.pose.position.y,x=32+side*7;
  const VehiclePathPoint goal{{32,y,-25},.8,.6,car.surface,false,VehiclePathUse::PlannedDestination};
  std::vector<VehiclePathPoint> path{{{x,y,-35},.35,.6,0,false,VehiclePathUse::Transit},
      {{x,y,-29},.35,.6,0,false,VehiclePathUse::Transit},goal};
  const WheeledCorridor leg{path,0,2};
  Require(leg.NeedsSteering(body,state),"ignored the obstructed leg");
  path.front().requiredSurface=car.surface;
  Require(!leg.NeedsSteering(body,state),"bypass crossed a pinned layer");
  path.front().requiredSurface=0;
  path[1].marker=VehicleRouteMarker{path[1].center,{}};
  Require(!leg.NeedsSteering(body,state),"bypass discarded a mission marker");
  path[1].marker.reset();
  WheeledApproachSearch search(world,car.body,state,leg.last);
  const auto advance=[&](WheeledApproachSearch& current) {
    return current.Advance(world,car.body,body,path.back(),false,3,&leg);
  };
  Require(!advance(search),"bypass ignored tick budget");
  archive::Writer out;
  search.WriteState(out);
  const auto bytes=out.Seal();
  auto reader=archive::Reader::Open(bytes);
  auto restored=WheeledApproachSearch::ReadState(reader,path.size());
  std::vector<VehiclePathPoint> arcs;
  for (int tick=0;tick<600;++tick) {
    auto live=advance(search),replay=advance(restored);
    Require(bool(live)==bool(replay),"bypass replay changed the completion tick");
    if (!live) continue;
    archive::Writer a,b;
    WritePath(a,*live); WritePath(b,*replay);
    Require(a.bytes==b.bytes,"bypass replay changed the trajectory");
    arcs=std::move(*live);
    break;
  }
  Require(arcs.size()>1,"could not steer around the wall");
  arcs.push_back(goal);
  GroundVehicleFollower driver(world,car.body,std::move(arcs),4);
  auto status=VehicleFollowStatus::Driving;
  for (int tick=0;tick<1800 && (status=driver.Update())==VehicleFollowStatus::Driving;++tick) {
    world.Tick();
    BodyContacts contacts;
    Require(world.ReadContacts(car.body,contacts) && world.Read(car.body,state) &&
        RotateVector(state.pose.rotation,{0,1,0}).y>.99 &&
        std::find(contacts.surfaces.begin(),contacts.surfaces.end(),world.SurfaceForBox(0))==contacts.surfaces.end(),
        "bypass hit the wall or tipped over");
  }
  Require(status==VehicleFollowStatus::Arrived &&
      std::hypot(state.pose.position.x-goal.center.x,state.pose.position.z-goal.center.z)<=goal.radius &&
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)<=.15,"bypass missed the original stop");
}

void WheeledApproachPastWall() {
  auto scene=Scene("reverse-past-a-wall");
  scene->bounds={{0,-10,-64},{64,50,0}};
  Floor(*scene,0,64,-64,0);
  scene->boxSurfaces.push_back({{{32,1,-34.7},{}},{1.,1.,.35}});
  const auto truck=Chassis(MotionKind::Wheeled);
  PhysicsWorld world(scene);
  const auto car=world.Spawn(Request(truck,{32,0,-32}));
  BodyState state;
  Require(car.status==SpawnStatus::Created,"blocked reverse fixture failed to spawn");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(world.Read(car.body,state),"lost reversing chassis");
  VehiclePathPoint goal{{27,state.pose.position.y,-38},.45,.6,car.surface};
  WheeledApproachSearch search(world,car.body,state,1);
  Require(!search.Advance(world,car.body,truck,goal,false,5),"fixture did not leave an unfinished steering search");
  archive::Writer snapshot;
  search.WriteState(snapshot);
  const auto bytes=snapshot.Seal();
  auto reader=archive::Reader::Open(bytes);
  auto restored=WheeledApproachSearch::ReadState(reader,2);
  Require(reader.pos==reader.end,"steering checkpoint was not fully consumed");
  std::vector<VehiclePathPoint> path;
  for (unsigned tick=0;tick<200;++tick) {
    world.Tick();
    auto live=search.Advance(world,car.body,truck,goal,false,3);
    auto loaded=restored.Advance(world,car.body,truck,goal,false,3);
    Require(bool(live)==bool(loaded),"restored search finished on a different tick");
    if (!live) continue;
    archive::Writer a,b;
    WritePath(a,*live); WritePath(b,*loaded);
    Require(a.bytes==b.bytes,"restored steering search chose a different path");
    path=std::move(*live);
    break;
  }
  Require(path.size()>=2,"failed to plan the approach around a rear obstacle");
  GroundVehicleFollower driver(world,car.body,path,3);
  auto status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1200 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    BodyContacts contacts;
    Require(world.ReadContacts(car.body,contacts) &&
        std::find(contacts.surfaces.begin(),contacts.surfaces.end(),world.SurfaceForBox(0))==contacts.surfaces.end(),
        "the fitted manoeuvre struck the wall");
  }
  Require(status==VehicleFollowStatus::Arrived && world.Read(car.body,state) &&
      std::hypot(state.pose.position.x-goal.center.x,state.pose.position.z-goal.center.z)<=goal.radius,
      "driver did not execute the fitted approach");
  goal.center.y+=4;
  goal.center.z+=2;
  WheeledApproachSearch aboveRoad(world,car.body,state,1);
  const auto unreachable=aboveRoad.Advance(world,car.body,truck,goal,false,512);
  Require(unreachable && unreachable->empty(),
      "accepted a marker four metres above the drive surface");
  std::cout<<"PASS wheeled approach around rear wall in "<<path.size()<<" arcs\n";
}
void WalkerTurnPastPost() {
  auto scene=Scene("walker-turn-past-post");
  Floor(*scene);
  const Point3 start{15,0,-8};
  const double angle=kPi/24;
  const Point3 post{start.x+3.6*std::sin(angle),0,start.z+3.6*std::cos(angle)};
  Box(*scene,{post.x-.03,0,post.z-.03},{post.x+.03,3,post.z+.03});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  body.dimensions={.10,.45,4.0};
  const auto spawn=world.Spawn(Request(body,start));
  BodyState state;
  Require(spawn.status==SpawnStatus::Created && world.Read(spawn.body,state),"thin post fixture spawn failed");
  const auto at=[&](double yaw) { return Pose{state.pose.position,{0,std::sin(yaw/2),0,std::cos(yaw/2)}}; };
  Require(world.ClearHullMotion(spawn.body,at(0),at(0)) &&
      world.ClearHullMotion(spawn.body,at(2*angle),at(2*angle)),"endpoint of thin post turn was obstructed");
  Require(!world.ClearHullMotion(spawn.body,at(0),at(2*angle)),"walker swept a thin post between clear headings");
  Require(world.ClearHullMotion(spawn.body,at(0),at(-2*angle)),"walker refused the free opposite turn");
  std::cout<<"PASS walker turn catches a thin post between clear headings\n";
}

// A long parked body has a transverse beam across the walking line. The
// target is inside its rectangular navigation footprint but clear of both
// solids. Reflect the assembly to require both left and right departures.
enum class BypassTest { Ground, Deck, Water, Moving, Edge, Narrow };
void WalkingAroundParkedBody(int side,BypassTest test) {
  auto scene=Scene("parked-elbow");
  const bool deck=test==BypassTest::Deck || test==BypassTest::Edge;
  if (deck) Floor(*scene,0,test==BypassTest::Edge ? 17.6 : 32.);
  else {
    scene->terrain={32,16,1.,.25,{}};
    scene->terrain.samples.resize(32*16);
    if (test==BypassTest::Water) scene->scene.waterHeight=.25;
    if (test==BypassTest::Narrow) Box(*scene,{17.6,0,-14},{18,3,-3});
  }
  const auto part=[&](double x0,double x1,double z0,double z1) {
    std::vector<Point3> vertices;
    for (double x:{x0,x1}) for (double y:{-.5,.5}) for (double z:{z0,z1})
      vertices.push_back({side*x,y,z});
    return vertices;
  };
  PhysicsWorld world(scene);
  BodyDefinition parked;
  parked.unit=2; parked.profile=2; parked.mass=1000;
  parked.shape=ShapeKind::VehicleHull;
  parked.vehicleHull=PrepareLandingHull({part(-1.8,1.2,-.2,.2),part(-2.2,-1.8,-2.,4.)});
  const auto obstacle=world.Spawn(Request(parked,{16,0,-9}));
  const auto person=Soldier();
  const auto walker=world.Spawn(Request(person,{16,0,-9.65}));
  Require(obstacle.status==SpawnStatus::Created && walker.status==SpawnStatus::Created,
      "failed to place the parked body and pedestrian");
  for (unsigned i=0;i<12;++i) world.Tick();
  const VehiclePathPoint goal{{16,1.05,-5.8},.35,.8,deck ? world.SurfaceForPlacement(0) : 0,!deck};
  BodyState state;
  GroundObstacle footprint;
  Require(world.Read(walker.body,state) && world.ReadObstacle(obstacle.body,footprint) &&
      footprint.Envelope().maximum.z>goal.center.z &&
      !world.ClearCharacterSweep(walker.body,state.pose.position,goal.center),
      "the parked body must block the direct walk and cover the goal in the coarse footprint");
  const auto via=FindWalkingBypass(world,walker.body,obstacle.body,goal);
  if (test==BypassTest::Water || test==BypassTest::Narrow || test==BypassTest::Edge) {
    Require(!via,"pedestrian planned through water, a narrow gap or past a deck edge");
    return;
  }
  Require(via && (via->x-16)*side>0,"no walking bypass on the open side of a parked body");
  if (test==BypassTest::Moving) {
    Require(world.ApplyImpulse(obstacle.body,{2000,0,0}) &&
        !FindWalkingBypass(world,walker.body,obstacle.body,goal),"planned against a moving obstacle");
    return;
  }
  const auto rejects=[&](VehiclePathPoint point) {
    return !FindWalkingBypass(world,walker.body,obstacle.body,point);
  };
  auto occupied=goal;
  occupied.center.z=-9;
  Require(rejects(occupied),"walk bypass accepted a goal inside the beam");
  auto otherLayer=goal;
  otherLayer.center.y+=3;
  Require(rejects(otherLayer),"walk bypass changed the destination floor");

  for (const auto target:{*via,goal.center}) {
    for (unsigned tick=0;tick<160;++tick) {
      Require(world.Read(walker.body,state),"lost pedestrian in bypass");
      const auto p=state.pose.position;
      const double dx=target.x-p.x,dz=target.z-p.z,d=std::hypot(dx,dz);
      if (d<person.dimensions.x*.5) break;
      Require(world.MoveCharacter(walker.body,{2*dx/d,0,2*dz/d}),"walking command refused");
      world.Tick();
    }
    CharacterSupport foot;
    Require(world.ReadCharacterSupport(walker.body,foot) && foot.grounded &&
        std::hypot(state.pose.position.x-target.x,state.pose.position.z-target.z)<person.dimensions.x*.5,
        "pedestrian did not physically walk the fitted legs");
  }
}

void PedestrianPassingPlace() {
  const auto person=Soldier();
  for (bool shoulder:{false,true}) {
    auto scene=Scene("passing-on-a-deck");
    Floor(*scene,shoulder ? 5 : 9,11,-16,0);
    PhysicsWorld world(scene);
    const auto truck=world.Spawn(Request(Chassis(MotionKind::Tracked),{10,0,-10}));
    const auto walker=world.Spawn(Request(person,{10,0,-7}));
    Require(truck.status==SpawnStatus::Created && walker.status==SpawnStatus::Created,
        "passing place fixture spawn failed");
    for (unsigned i=0;i<4;++i) world.Tick();
    GroundObstacle obstacle;
    Require(world.ReadObstacle(truck.body,obstacle),"passing vehicle lost its footprint");
    const auto place=FindCharacterPassingPlace(world,walker.body,obstacle,{0,0,1});
    Require(bool(place)==shoulder,"passing place must fit a grounded pedestrian outside the vehicle lane");
    if (!place) continue;
    BodyState state;
    for (unsigned i=0;i<100;++i) {
      world.Read(walker.body,state);
      const auto p=state.pose.position,t=place->destination;
      Require(world.MoveCharacter(walker.body,{2*(t.x-p.x),0,2*(t.z-p.z)}),"passing command refused");
      world.Tick();
    }
    CharacterSupport ground;
    Require(world.Read(walker.body,state) && world.ReadCharacterSupport(walker.body,ground) && ground.grounded &&
        state.pose.position.x+person.dimensions.x<obstacle.Envelope().minimum.x,
        "pedestrian did not reach the grounded shoulder clear of traffic");
  }
  std::cout<<"PASS pedestrian yields on a shoulder and declines an unsupported step\n";
}

void ChassisPassage(MotionKind kind) {
  auto body=Chassis(kind);
  body.chassis.slopeRadians=0;
  const auto envelope=GroundVehicleBounds(body).value();
  const double width=envelope.maximum.x-envelope.minimum.x;
  for (const bool fits:{false,true}) {
    auto scene=Scene("straight-chassis-passage");
    Corridor(*scene,width+(fits ? 1. : -.15));
    ExpectPath(scene,body,{5,0,-8},{27,0,-8},fits ? GroundPathStatus::Full : GroundPathStatus::Partial,
        fits ? "straight chassis passage within turning radius" : "passage narrower than the steering footprint");
  }
}

void ChassisGate(MotionKind kind,double halfWidth) {
  auto body=Chassis(kind);
  body.dimensions.x=halfWidth;
  const auto envelope=GroundVehicleBounds(body).value();
  for (bool fits:{false,true}) {
    auto scene=Scene("gate across a tile boundary");
    scene->bounds={{0,-5,-64},{32,12,0}};
    const double width=2*halfWidth+(fits ? .60 : -.02);
    Floor(*scene,0,32,-64,0);
    Box(*scene,{0,0,-36},{16-.5*width,7,-28});
    Box(*scene,{16+.5*width,0,-36},{32,7,-28});
    PhysicsWorld world(scene);
    GroundBakeSettings grid;
    grid.tileSize=32; grid.cellSize=.25; grid.cellHeight=.1;
    const auto check=[&](bool through) {
      const auto mesh=BakeGroundNavigation(scene,body,{0,0,1,2},grid);
      const double clearance=mesh.Report().radiusCells*grid.cellSize;
      Require(clearance>=halfWidth && clearance<halfWidth+grid.cellSize,"gate changed the physical width");
      const auto result=Route(mesh,world,body,{16,0,-58},{16,0,-6});
      Require(result.status==(through ? GroundPathStatus::Full : GroundPathStatus::Partial),
          "grid lost a usable gate or admitted a narrow one");
    };
    check(false);
    RefineChassisGrid(grid,envelope);
    check(fits);
  }
}

void WheelGuardClearance(double side) {
  const auto car=Chassis(MotionKind::Wheeled);
  const auto width=GroundVehicleBounds(car)->maximum.x;
  auto parked=Chassis(MotionKind::Tracked);
  ++parked.unit;
  for (const bool clear:{false,true}) {
    auto scene=Scene("turning tyre beside parked traffic");
    Floor(*scene);
    PhysicsWorld world(scene);
    const auto unit=world.Spawn(Request(car,{16,0,-11}));
    // The straight tyre clears both positions. Only the steering guard
    // approaches the rear corner of the parked vehicle.
    const double offset=width+GroundVehicleBounds(parked)->maximum.x+(clear ? .2 : -.1);
    const auto neighbour=world.Spawn(Request(parked,{16+side*offset,0,-7.9}));
    Require(unit.status==SpawnStatus::Created && neighbour.status==SpawnStatus::Created,"traffic corner spawn failed");
    for (unsigned i=0;i<20;++i) world.Tick();
    UnitId other=0;
    double gap=0;
    Require(world.ChassisHullClearance(unit.body,1.,car.chassis.slopeRadians,gap,&other) &&
        (clear ? !other && gap==1. : other==parked.unit && gap<.4) &&
        world.CanStartChassisTravel(unit.body,{0,0,1})==clear &&
        world.CanStartChassisTravel(unit.body,{0,0,-1}),"driver and motor disagree on wheel guard clearance");
    const Point3 probe{16,0,-10};
    Require((world.CheckPlacement(Request(car,probe)).status==SpawnStatus::Created)==clear,
        "placement probe disagrees with the live steering guard");
    if (clear) {
      auto wide=car;
      for (auto& axle:wide.chassis.axles) axle.attachment.x+=.35;
      Require(world.CheckPlacement(Request(wide,probe)).status==SpawnStatus::Occupied,
          "same unit id reused the wrong wheel envelope");
    }
  }
}

void WalkerSpurQueue() {
  auto scene=Scene("walker patrol returning down its entry lane");
  Floor(*scene);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  const auto leader=world.Spawn(Request(body,{16,0,-6}));
  ++body.unit;
  const auto first=world.Spawn(Request(body,{12.5,0,-12}));
  ++body.unit;
  const auto second=world.Spawn(Request(body,{9,0,-12}));
  Require(leader.status==SpawnStatus::Created && first.status==SpawnStatus::Created &&
      second.status==SpawnStatus::Created,"walker queue could not spawn");
  for (unsigned i=0;i<8;++i) world.Tick();
  const Point3 gate{16,0,-12};
  const std::vector<VehiclePathPoint> path{{gate,.2,.6}};
  GroundVehicleFollower inside(world,leader.body,path,3.),front(world,first.body,path,3.),back(world,second.body,path,8.);
  // The turnaround crosses the repeat boundary, with one marker on
  // either side between the mouth of the lane and the turning point.
  std::vector<Point3> course{{16,0,-3},{16.25,0,-7},{16.25,0,-12},{24,0,-12},{8,0,-12},gate,{16,0,-8}};
  Require(front.WalkerSpurExit(course,4,5,0)==2u && !front.WalkerSpurExit(course,4,5,std::nullopt) &&
      !front.WalkerSpurExit(course,5,6,0),"walker failed to identify the fork on a repeating patrol");
  Require(front.WaitAtSpur(gate,inside,true) && !back.WaitAtSpur(gate,inside,true) &&
      back.WaitAtSpur(gate,front,false) && !front.WaitAtSpur(gate,back,false),
      "walker queue failed to keep the gate open or held its own leader");
  const std::vector<Point3> bend{{8,0,-12},gate,{16,0,-3},gate};
  Require(!front.WalkerSpurExit(bend,0,1,0) && !front.WalkerSpurExit(bend,2,3,0),
      "an out-and-back bend would leave both walkers waiting for each other");
  const std::vector<Point3> mirror{{24,0,-12},gate,{16,0,-3},gate,{8,0,-12}};
  Require(front.WalkerSpurExit(mirror,0,1,std::nullopt)==3u,
      "mirrored fork on an open patrol was missed");
  course[2].y=5;
  Require(!front.WalkerSpurExit(course,4,5,0),"walker waited for a return on a different deck");
  course[2]={22,0,-12};
  Require(!front.WalkerSpurExit(course,4,5,0),"walker waited for a separate return lane");
}

void WalkerShoulderClearance(double side) {
  auto scene=Scene("walker passing near a parked corner");
  Floor(*scene,3,17,-16,0);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  const auto priority=world.Spawn(Request(body,{10-.2*side,0,-12}));
  ++body.unit;
  const auto walker=world.Spawn(Request(body,{10,0,-7}));
  ++body.unit;
  // A lateral step would skim this hull by 25 mm. The drive needs 50 mm.
  const auto parked=world.Spawn(Request(body,{10+2*side,0,-3.975}));
  Require(priority.status==SpawnStatus::Created && walker.status==SpawnStatus::Created &&
      parked.status==SpawnStatus::Created,"walker passing corner spawn failed");
  for (unsigned i=0;i<8;++i) world.Tick();
  GroundObstacle traffic;
  Require(world.ReadObstacle(priority.body,traffic),"missing priority chassis at passing corner");
  Require(!world.CanStartChassisTravel(walker.body,{side,0,0}) &&
      world.CanStartChassisTravel(walker.body,{-side,0,0}),"walker drive ignored its traffic margin");
  const auto plan=FindWalkerPassingPlace(world,walker.body,traffic,{0,0,1});
  Require(plan && side*(plan->destination.x-10)<0,"walker selected a shoulder it cannot enter");
  VehiclePathPoint target{plan->destination,.2,.6};
  target.step=WalkerStep{target.center,0};
  GroundVehicleFollower driver(world,walker.body,{target},3.);
  for (unsigned i=0;i<500 && driver.Update()==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(driver.AtDestination(),"walker failed to reach the alternate shoulder");
}

void WalkerStepHeight() {
  auto scene=Scene("upright walker crossing a level deck");
  Floor(*scene,2,20);
  Floor(*scene,20,32,-16,0,.5);
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
  const auto fit=[&](double x,double height,bool hint) {
    auto request=Request(body,{x,0,-8});
    request.pose.position.y=request.supportMaximumY=height;
    if (hint) request.previousWalkerUp=Point3{0,1,0};
    Require(world.SelectGroundLayer(request,false),"walker lost the centre of the deck");
    return world.CheckPlacement(request);
  };
  const auto first=fit(4,2,false);
  Require(first.status==SpawnStatus::Created,"missing initial walker stance");
  const double y=first.pose.position.y;
  const auto step=fit(5,y,true),cold=fit(5,y,false);
  Require(step.status==SpawnStatus::Created && cold.status==step.status && step.surface==cold.surface &&
      std::abs(step.pose.position.y-cold.pose.position.y)<.0001 && step.wheelCasts<cold.wheelCasts,
      "a supported walker step did not avoid the height search");
  const auto wrong=fit(5,y+.00008,true);
  const auto reference=fit(5,y+.00008,false);
  Require(reference.status==SpawnStatus::Created && wrong.status==reference.status &&
      wrong.pose.position.y==reference.pose.position.y &&
      std::abs(wrong.pose.position.y-y)<.00001 && wrong.wheelCasts>step.wheelCasts,
      "walker accepted an unbalanced height on flat ground");
  Require(fit(2.3,y,true).status==SpawnStatus::NoSupport,
      "walker relied on its centre over the edge of the deck");
  const auto raised=fit(24,y,true);
  Require(raised.status==SpawnStatus::Created && std::abs(raised.pose.position.y-y-.5)<.0001,
      "walker kept its old height after the deck changed");
  auto parked=body;
  parked.unit++;
  Require(world.Spawn(Request(parked,{5,0,-8})).status==SpawnStatus::Created &&
      fit(5,y,true).status==SpawnStatus::Occupied,"walker reused a stance occupied by another body");
}

void WalkerStepBalance() {
  auto scene=Scene("passive walker on a deck and a cross slope");
  Floor(*scene,0,14);
  Quad(scene->scene.models[0].mesh,{14,0,-16},{14,0,0},{32,1.8,0},{32,1.8,-16});
  PhysicsWorld world(scene);
  auto body=Chassis(MotionKind::Tracked);
  body.chassis.articulatedPads=true;
  // With the mass off centre the unpitched stance carries the full
  // weight, but the moments of the front and rear springs do not cancel.
  body.chassis.axles.back().attachment.z=1.1;
  const auto fit=[&](double x,double y,double yaw,std::optional<Point3> up) {
    auto request=Request(body,{x,0,-8});
    request.pose={{x,y,-8},{0,std::sin(yaw/2),0,std::cos(yaw/2)}};
    request.supportMaximumY=y;
    request.previousWalkerUp=up;
    Require(world.SelectGroundLayer(request,false),"missing deck for passive walker");
    const auto result=world.CheckPlacement(request);
    Require(result.status==SpawnStatus::Created,"passive walker failed to fit the deck");
    return result;
  };
  const auto axis=[](const PlacementResult& result) { return RotateVector(result.pose.rotation,{0,1,0}); };
  const auto same=[](const PlacementResult& a,const PlacementResult& b) {
    const auto p=a.pose.rotation,q=b.pose.rotation;
    return a.surface==b.surface && a.pose.position.y==b.pose.position.y &&
        p.x==q.x && p.y==q.y && p.z==q.z && p.w==q.w;
  };
  for (double yaw:{-.8,.8}) {
    const auto first=fit(5,1,yaw,{});
    const auto up=axis(first);
    Require(std::abs(up.x)>.001 && std::abs(up.z)>.001,"expected a pitched walker under load");
    const auto y=first.pose.position.y;
    const auto step=fit(5.5,y,yaw,up),cold=fit(5.5,y,yaw,{});
    const auto actual=axis(step),expected=axis(cold);
    Require(step.wheelCasts<cold.wheelCasts && std::abs(step.pose.position.y-cold.pose.position.y)<.0001 &&
        std::hypot(actual.x-expected.x,actual.z-expected.z)<.0001,
        "passive step lost its equilibrium or repeated the full search");
    Require(same(fit(5.5,1,yaw,Point3{0,1,0}),fit(5.5,1,yaw,{})),
        "walker accepted balanced weight without balanced moments");
    Require(same(fit(5.5,y,-yaw,up),fit(5.5,y,-yaw,{})),
        "stale tilt overrode the requested heading");
    const auto slope=fit(19,y,yaw,up),reference=fit(19,y,yaw,{});
    Require(same(slope,reference) && axis(slope).x<-.05 && slope.wheelCasts==reference.wheelCasts,
        "walker carried a level stance onto the cross slope");
  }
}

void WalkToRefuge(PhysicsWorld& world,BodyHandle walker,const GroundPassingPlace& place) {
  std::vector<VehiclePathPoint> steps;
  for (const auto p:{place.via,place.destination}) {
    steps.push_back({p,.2,.6});
    steps.back().step=WalkerStep{p,0};
  }
  GroundVehicleFollower driver(world,walker,std::move(steps),3.);
  for (unsigned i=0;i<600 && driver.Update()==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(driver.AtDestination(),"walker failed to clear the intersection");
}

void WalkerPassingBend() {
  for (double side:{-1.,1.}) for (bool deck:{true,false}) {
    auto scene=Scene("passing beyond a turn at the exit of a narrow street");
    scene->bounds.minimum.z=-20;
    Floor(*scene,0,32,-20,deck ? 0 : -7);
    Box(*scene,{4,0,-20},{8.85,4,-12});
    Box(*scene,{11.15,0,-20},{16,4,-12});
    PhysicsWorld world(scene);
    auto body=Chassis(MotionKind::Tracked);
    body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
    const auto priority=world.Spawn(Request(body,{10,0,-18}));
    ++body.unit;
    const auto walker=world.Spawn(Request(body,{10,0,-14}));
    Require(priority.status==SpawnStatus::Created && walker.status==SpawnStatus::Created,
        "walkers failed to spawn in the street");
    for (unsigned i=0;i<8;++i) world.Tick();
    GroundObstacle traffic;
    Require(world.ReadObstacle(priority.body,traffic),"missing priority walker at the bend");
    // The incoming hull sweeps both shoulders at the junction. There
    // is room to wait beyond it only when the deck continues.
    const std::vector<Point3> lane{{10,0,-18},{10,0,-10},{10+side*4,0,-10}};
    const auto plan=FindWalkerPassingPlace(world,walker.body,traffic,{0,0,1},false,lane);
    Require(bool(plan)==deck,"walker did not distinguish a supported refuge beyond the bend from a drop");
    if (!plan) continue;
    Require(plan->destination.z>-7 && std::abs(plan->destination.x-10)>2,
        "walker parked in the path of the turning hull");
    WalkToRefuge(world,walker.body,*plan);
  }
}

void WalkerPassingOneShoulder() {
  for (double side:{-1.,1.}) for (bool deck:{true,false}) {
    auto scene=Scene("wide walker passing between a wall and an oncoming turn");
    scene->bounds.minimum.z=-25;
    Floor(*scene,0,32,-25,deck ? 0 : -8);
    Box(*scene,{5,0,-25},{11.7,4,side<0 ? -14. : 0.});
    Box(*scene,{16.3,0,-25},{23,4,side>0 ? -14. : 0.});
    PhysicsWorld world(scene);
    auto body=Chassis(MotionKind::Tracked);
    body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
    const auto priority=world.Spawn(Request(body,{14,0,-22}));
    ++body.unit;
    body.dimensions.x=2;
    const auto walker=world.Spawn(Request(body,{14,0,-18}));
    Require(priority.status==SpawnStatus::Created && walker.status==SpawnStatus::Created,
        "walkers failed to spawn at the one-sided opening");
    for (unsigned i=0;i<8;++i) world.Tick();
    GroundObstacle traffic;
    Require(world.ReadObstacle(priority.body,traffic),"missing priority walker beside the wall");
    Require(!FindWalkerPassingPlace(world,walker.body,traffic,{0,0,1}),
        "a wall alone should not extend the shoulder search");
    // One side is closed by a wall. On the other, the incoming vehicle
    // turns across two consecutive places that could hold the wide walker.
    const std::vector<Point3> lane{{14,0,-22},{14,0,-12},{14+side*6,0,-12}};
    const auto plan=FindWalkerPassingPlace(world,walker.body,traffic,{0,0,1},false,lane);
    Require(bool(plan)==deck,"walker failed to check the exit beyond a one-sided turn");
    if (!plan) continue;
    Require(plan->destination.z>-8 && side*(plan->destination.x-14)>3,
        "wide walker parked across the incoming turn");
    WalkToRefuge(world,walker.body,*plan);
  }
}

void WalkerPassingCorner() {
  for (double side:{-1.,1.}) {
    auto scene=Scene("walker steps around the end of a wall");
    Floor(*scene);
    // Only one side of the approach opens up ahead. A diagonal from the
    // current position hits the wall even when its endpoint is clear.
    Box(*scene,{4,0,-16},{8.85,4,side<0 ? -7. : 0.});
    Box(*scene,{11.15,0,-16},{16,4,side>0 ? -7. : 0.});
    PhysicsWorld world(scene);
    auto body=Chassis(MotionKind::Tracked);
    body.chassis.articulatedPads=body.chassis.uprightOnFeet=true;
    const auto priority=world.Spawn(Request(body,{10,0,-12}));
    body.unit++;
    const auto walker=world.Spawn(Request(body,{10,0,-8}));
    Require(priority.status==SpawnStatus::Created && walker.status==SpawnStatus::Created,
        "two walkers failed to spawn in the narrow approach");
    for (unsigned i=0;i<8;++i) world.Tick();
    GroundObstacle traffic;
    Require(world.ReadObstacle(priority.body,traffic),"missing incoming walker at the corner");
    const auto plan=FindWalkerPassingPlace(world,walker.body,traffic,{0,0,1});
    Require(plan && std::abs(plan->via.x-10)<.01 && plan->via.z>-5.5 &&
        std::abs(plan->destination.z-plan->via.z)<.01 && side*(plan->destination.x-10)>2,
        "walker lost the two-leg path around the wall");
  }
}

void WalkerPassingPlace() {
  for (bool shoulder:{false,true}) {
    auto scene=Scene("passing-with-articulated-feet");
    Floor(*scene,shoulder ? 3 : 8.8,11.2,-16,0);
    PhysicsWorld world(scene);
    auto body=Chassis(MotionKind::Tracked);
    body.chassis.articulatedPads=true;
    const auto first=world.Spawn(Request(body,{10,0,-12}));
    body.unit++;
    const auto second=world.Spawn(Request(body,{10,0,-7}));
    Require(first.status==SpawnStatus::Created && second.status==SpawnStatus::Created,"two walkers failed to spawn");
    for (unsigned i=0;i<8;++i) world.Tick();
    GroundObstacle traffic;
    Require(world.ReadObstacle(first.body,traffic),"missing priority walker's footprint");
    const auto plan=FindWalkerPassingPlace(world,second.body,traffic,{0,0,1});
    Require(bool(plan)==shoulder,"walker passing place ignored the supported width of the deck");
    if (!plan) continue;
    const auto bend=plan->destination;
    const auto alternate=FindWalkerPassingPlace(world,second.body,traffic,{0,0,1},false,
        {{10,bend.y,-12},{10,bend.y,bend.z},bend});
    Require(!alternate || std::hypot(alternate->destination.x-bend.x,alternate->destination.z-bend.z)>2,
        "walker parked on the priority vehicle's next turn");
    VehiclePathPoint target{plan->destination,.2,.6};
    target.step=WalkerStep{plan->destination,0};
    GroundVehicleFollower yield(world,second.body,{target},3.);
    auto status=yield.Update();
    for (unsigned i=0;i<500 && status==VehicleFollowStatus::Driving;++i) {
      world.Tick();
      status=yield.Update();
    }
    GroundObstacle parked;
    Require(status==VehicleFollowStatus::Arrived && world.ReadObstacle(second.body,parked) &&
        parked.Envelope().maximum.x<traffic.Envelope().minimum.x,"yielding walker still occupied the lane");
  }
}

void DisconnectedSector(bool openEnd) {
  auto scene=Scene("disconnected-sector");
  Floor(*scene,1,openEnd ? 32 : 18,-15,-10);
  Floor(*scene,1,32,-6,-1);
  Floor(*scene,27,32,-10,-6);
  const auto body=Soldier();
  const Point3 start{4,0,-12},goal{6,0,-3};
  PhysicsWorld world(scene);
  const auto sector=BakeGroundNavigation(scene,body,{0,0,3,2},Settings(body));
  const auto partial=Route(sector,world,body,start,goal);
  Require(partial.status==GroundPathStatus::Partial &&
      partial.reason==(openEnd ? GroundReason::UnknownCoverage : GroundReason::None),
      "sector did not distinguish a sealed island from an unloaded exit");
  const auto fullWorld=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
  const auto result=Route(fullWorld,world,body,start,goal);
  Require(result.status==(openEnd ? GroundPathStatus::Full : GroundPathStatus::Partial),
      "complete mesh did not match the physical corridor");
}

void SubmergedRoad(const std::filesystem::path& root,bool gap,double waterDepth=4.) {
  auto scene=Scene(gap ? "submerged broken road" : "submerged road");
  scene->terrain.width=8; scene->terrain.height=4; scene->terrain.cellSize=4;
  scene->terrain.heightRatio=.25; scene->terrain.samples.resize(32);
  constexpr double deck=4.;
  scene->scene.waterHeight=deck+waterDepth;
  Floor(*scene,0,14,-16,0,deck);
  Floor(*scene,gap ? 20 : 14,32,-16,0,deck);
  GroundTileArchive archive(scene,root);
  for (bool submerged:{false,true}) {
    PhysicsWorld world(scene);
    auto body=Chassis(MotionKind::Tracked);
    body.chassis.canDriveSubmerged=submerged;
    const Point3 start{5,deck,-8},end{26,deck,-8};
    const auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body),{},&archive);
    Require(mesh.Report().loadedTiles==0,"different submerged capability reused the same tiles");
    const bool passable=submerged || waterDepth==0;
    if (passable) {
      const auto path=Route(mesh,world,body,start,end);
      Require(path.status==(gap ? GroundPathStatus::Partial : GroundPathStatus::Full),
          "submerged planner failed to distinguish the road from a drop");
    } else {
      Require(ResolveGroundEndpoint(mesh,world,Request(body,start)).reason==GroundReason::NoPolygon,
          "ordinary chassis acquired a submerged navigation polygon");
    }
    auto request=Request(body,start);
    request.pose.rotation={0,std::sin(kPi/4),0,std::cos(kPi/4)};
    const auto unit=world.Spawn(request);
    BodyState state;
    Require(unit.status==SpawnStatus::Created && world.Read(unit.body,state),"submerged test chassis failed to spawn");
    const double height=state.pose.position.y;
    GroundVehicleFollower driver(world,unit.body,{{{end.x,height,end.z},.4,.5}},6.);
    auto status=VehicleFollowStatus::Driving;
    for (unsigned tick=0;tick<1000 && status==VehicleFollowStatus::Driving;++tick) {
      status=driver.Update();
      world.Tick();
      Require(world.Read(unit.body,state) && std::abs(state.pose.position.y-height)<.3,
          "submerged chassis lost the deck or floated off it");
    }
    Require(passable && !gap ? status==VehicleFollowStatus::Arrived :
        status==VehicleFollowStatus::Stalled && state.pose.position.x<14.,
        "submerged road following disagreed with the chassis capability or physical support");
  }
}

void TrafficOnTwoDecks(const std::filesystem::path& root) {
  auto scene=Scene("traffic on two decks");
  Floor(*scene);
  Floor(*scene,0,32,-16,0,6);
  const auto body=Soldier();
  auto settings=Settings(body);
  PhysicsWorld world(scene);
  GroundTileArchive archive(scene,root);
  const GroundTileRect area{0,0,4,2};
  const auto crossing=[&](const GroundNavMesh& mesh,double y) {
    return Route(mesh,world,body,{4,y,-8},{24,y,-8});
  };
  const auto barrier=[&](double x,double y) {
    GroundObstacle box;
    box.base={Point3{x,y,-16},Point3{x,y,0},Point3{x+2,y,0},Point3{x+2,y,-16}};
    box.top=y+2;
    settings.obstacles={box};
  };
  const auto check=[&](double y,bool repeat) {
    auto mesh=BakeGroundNavigation(scene,body,area,settings,{},&archive);
    const auto full=BakeGroundNavigation(scene,body,area,settings);
    Require(mesh.Report().contentHash==full.Report().contentHash &&
        mesh.Report().polygons==full.Report().polygons,"traffic cache changed the tile bytes");
    Require((mesh.Report().reusedTrafficTiles>0)==repeat,"unexpected traffic tile reuse");
    for (double deck:{0.,6.}) {
      const auto a=crossing(mesh,deck),b=crossing(full,deck);
      Require(a.status==(deck==y ? GroundPathStatus::Partial : GroundPathStatus::Full) &&
          a.status==b.status && a.corridor==b.corridor && a.corners.size()==b.corners.size(),
          "traffic leaked between stacked roads");
      for (std::size_t i=0;i<a.corners.size();++i) {
        const auto p=a.corners[i],q=b.corners[i];
        Require(p.x==q.x && p.y==q.y && p.z==q.z,"traffic cache changed a turn");
      }
    }
    return mesh;
  };
  barrier(15.01,0);
  const auto original=check(0,false);
  barrier(15.011,0);
  check(0,true); // same occupied spans
  barrier(15.011,6);
  check(6,false);
  check(6,true);
  // A change of less than one cell can still change the raster.
  barrier(15.13,6);
  check(6,false);
  settings.obstacles.clear();
  check(-1,false);
  Require(crossing(original,0).status==GroundPathStatus::Partial,"later bakes changed a live corridor");
}

struct TileTestDirectory {
  const std::filesystem::path path=std::filesystem::temp_directory_path()/("rr2nw-ground-admission-"+
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  TileTestDirectory() { Require(std::filesystem::create_directory(path),"cache fixture directory already exists"); }
  TileTestDirectory(const TileTestDirectory&)=delete;
  ~TileTestDirectory() { std::error_code ec; std::filesystem::remove_all(path,ec); }
};

// Exercise each raster profile against the same terrain without loading
// the campaign or constructing game objects. Compare every bake with a
// fresh one, including the return to the first site after cache churn.
void TrafficTerrain(const std::filesystem::path& levels) {
  const TileTestDirectory root;
  unsigned compared=0,reused=0,changed=0;
  for (const char* name:{"01D","01N","02D","02N","03N","04D","05D","06N","07N"}) {
    auto scene=Scene(name);
    const auto directory=levels/(std::string("Level.")+name);
    auto& terrain=scene->terrain;
    terrain=LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    const double width=terrain.width*terrain.cellSize,depth=terrain.height*terrain.cellSize;
    scene->bounds={{0,-4096,-depth},{width,4096,0}};
    GroundTileArchive archive(scene,root.path);
    for (const auto kind:{MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked}) {
      const unsigned mode=kind==MotionKind::Character ? 0 : kind==MotionKind::Wheeled ? 1 : 2;
      auto body=mode ? Chassis(kind) : Soldier();
      if (mode) {
        body.dimensions={1.1,.65,2.};
        body.chassis.axles={{{1.,-.4,-1.5},.55,.4},{{1.,-.4,1.5},.55,.4}};
      }
      auto grid=Settings(body);
      grid.cellSize=mode==0 ? .125 : mode==1 ? .25 : .5;
      grid.cellHeight=.1;
      grid.tileSize=16;
      const unsigned nx=unsigned(width/grid.tileSize),nz=unsigned(depth/grid.tileSize);
      Require(nx>2 && nz>2,"terrain too small for traffic samples");
      for (unsigned site:{1,2,3,4,5,6,1}) {
        // Spread the samples over each map and straddle a four-tile corner.
        const unsigned tx=1+(nx-2)*(site*37%97)/97,tz=1+(nz-2)*(site*23%67)/67;
        const double x=tx*grid.tileSize,z=tz*grid.tileSize-depth;
        const GroundTileRect area{tx-1,tz-1,2,2};
        double y=0;
        Require(SampleTerrainHeight(terrain,x,z,y),"missing terrain under traffic sample");
        std::uint64_t first=0;
        for (unsigned step=0;step<6;++step) {
          // Original footprint, repeat, sub-cell shift, rotation, raised body, removal.
          const double heading=(site+mode)*.23+(step==3 ? .16 : 0.);
          const double c=std::cos(heading),s=std::sin(heading);
          const double floor=y-1+(step==4 ? 15. : 0.);
          GroundObstacle obstacle;
          obstacle.top=floor+4;
          const auto corner=[&](double dx,double dz) {
            return Point3{x+c*dx+s*dz+(step==2 ? .0001 : 0),floor,z-s*dx+c*dz};
          };
          obstacle.base={corner(-2,-3),corner(-2,3),corner(2,3),corner(2,-3)};
          grid.obstacles.clear();
          if (step!=5) grid.obstacles.push_back(obstacle);
          const auto full=BakeGroundNavigation(scene,body,area,grid);
          const auto cached=BakeGroundNavigation(scene,body,area,grid,{},&archive);
          const auto& a=full.Report();
          const auto& b=cached.Report();
          Require(a.contentHash==b.contentHash && a.polygons==b.polygons && a.tiles==b.tiles &&
              a.emptyTiles==b.emptyTiles && a.maximumTilePolygons==b.maximumTilePolygons,"traffic tile mismatch");
          if (!step) first=b.contentHash;
          if (step==5) Require(!b.reusedTrafficTiles,"traffic data survived obstacle removal");
          if (first!=b.contentHash) ++changed;
          if (b.reusedTrafficTiles) ++reused;
          ++compared;
          std::cout<<"traffic-terrain level="<<name<<" profile="<<mode<<" site="<<site<<" step="<<step
                   <<" hash="<<b.contentHash<<" reused="<<b.reusedTrafficTiles
                   <<" full_ms="<<a.milliseconds<<" cached_ms="<<b.milliseconds<<'\n';
        }
      }
    }
    EmptyMemory();
  }
  Require(compared==9*3*7*6 && reused && changed,"missing traffic terrain coverage");
  std::cout<<"traffic-terrain PASS compared="<<compared<<" with_reuse="<<reused<<" changed="<<changed<<'\n';
}

void PatrolFoldedGate() {
  auto scene=Scene("folded gate");
  scene->bounds={{0,-10,-64},{64,20,0}};
  Floor(*scene,0,64,-64,0);
  // The centre is out of reach even at 4 m/s. The near edge is not.
  scene->boxSurfaces.push_back({{{55,1,-46},{}},{9.,1.,0.},9.});
  PhysicsWorld world(scene);
  const auto vehicle=world.Spawn(Request(Chassis(MotionKind::Wheeled),{32,0,-48})).body;
  const auto gate=world.SurfaceForBox(0);
  Require(vehicle.unit && gate && world.ClearRecordedRoad(vehicle,1.,3.) &&
      !world.ClearRecordedRoad(vehicle,4.,3.),"folded gate lost its width");
  Require(world.MoveSurface(gate,{{54.8,1,-46},{}}) && !world.ClearRecordedRoad(vehicle,4.,3.),
      "pending rigid motion lost its braking horizon");
}
enum class PatrolRoad { Free, Crossing, Wall };
void PatrolInputOnRoad(PatrolRoad road) {
  using Decision=RecordedLeg::Decision;
  const bool crossing=road==PatrolRoad::Crossing;
  auto scene=Scene("recorded patrol");
  scene->bounds={{0,-10,-64},{64,20,0}};
  Floor(*scene,0,64,-64,0);
  scene->boxSurfaces.push_back({{{crossing ? 39. : 60.,1.,-36.},{}},{.5,1.,.25},9.});
  if (road==PatrolRoad::Wall) Box(*scene,{30,0,-38.5},{34,2,-38.25});
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  const auto vehicle=world.Spawn(Request(car,{32,0,-48})).body;
  Require(vehicle.unit,"patrol input car");
  for (unsigned i=0;i<120;++i) {
    if (i>=40) world.Drive(vehicle,3.,0.);
    world.Tick();
  }
  if (road==PatrolRoad::Wall) {
    double gap=0;
    for (unsigned i=0;i<80;++i) {
      Require(world.ChassisHullClearance(vehicle,8.,car.chassis.slopeRadians,gap),"missing wall clearance");
      if (gap<1.4) break;
      world.Drive(vehicle,3.,0.);
      world.Tick();
    }
    Require(gap>1. && gap<1.4,"wall outside braking range");
  }
  BodyState state;
  std::vector<WheelState> tyres;
  Require(world.Read(vehicle,state) && state.linearVelocity.z>2 &&
      world.ReadWheels(vehicle,tyres) && tyres.size()==4,"patrol input rolling state");
  const auto before=world.Capture();
  const auto p=state.pose.position;
  const TileTestDirectory tmp;
  const auto file=tmp.path/"patrol.motion";
  const auto encode=[&](bool wrongLayer,bool brokenCycle) {
    archive::Writer out;
    out(std::uint32_t{0x31565244},std::uint64_t{17},std::uint64_t{23},unsigned(PhysicsWorld::TicksPerSecond),
        2u,0u,1u,2u);
    const auto q=state.pose.rotation;
    const auto vec=[&](Point3 v) { out(float(v.x),float(v.y),float(v.z)); };
    for (unsigned i=0;i<2;++i) {
      out(i,brokenCycle ? 1u : 1u-i);
      vec(p); out(float(q.x),float(q.y),float(q.z),float(q.w));
      vec(state.linearVelocity); vec(state.angularVelocity);
      out(i ? 0. : 3.,0.);
      for (const auto& w:tyres)
        out(w.surface+unsigned(wrongLayer),float(w.angularVelocity),float(w.steering),float(w.suspensionLength));
    }
    const auto bytes=out.Seal();
    std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    return PatrolRecording::Load(file,17);
  };
  Require(!PatrolRecording::Load(file,17) && !encode(false,true),"missing or broken patrol cycle");
  const auto wrong=encode(true,false);
  Require(wrong && !wrong->Find(world,vehicle,state,0,1,tyres),"accepted another support layer");
  const auto lap=encode(false,false);
  Require(lap && !PatrolRecording::Load(file,18) && lap->Key()==23,"patrol road identity");
  std::filesystem::resize_file(file,52);
  Require(!PatrolRecording::Load(file,17),"truncated patrol recording");
  const auto demand=lap->Find(world,vehicle,state,0,1,tyres);
  Require(demand && demand->phase==0 && demand->speed==3. && !lap->Find(world,vehicle,state,1,0,tyres) &&
      world.ClearRecordedRoad(vehicle,4.,3.)==!crossing && world.SamePhysicalState(before),"patrol mechanism horizon");
  VehiclePathPoint target{{p.x,p.y,-10},.5,.8,tyres.front().surface};
  target.marker=VehicleRouteMarker{target.center,{}};
  GroundVehicleFollower driver(world,vehicle,{target},3.);
  const auto approach=driver.Capture();
  RecordedLeg leg{&*lap,0,1};
  Require(driver.Update({}, {}, &leg)==VehicleFollowStatus::Driving && leg.phase==0,
      "expected a driving decision at patrol phase zero");
  if (road==PatrolRoad::Wall) {
    Require(leg.decision==Decision::Limited,"live braking did not limit recorded input at a wall");
    driver.Update({},0.,&leg);
    Require(leg.decision==Decision::NoMatch,"stale recorded command during hold");
    return;
  }
  Require(leg.decision==(crossing ? Decision::Fallback : Decision::Applied),
      "patrol did not hand off before the gate moved");
  if (crossing) {
    // The gate starts seven metres to the side. It enters the lane well
    // after one input interval, but before the end of the braking horizon.
    const auto gate=world.SurfaceForBox(0);
    for (unsigned i=1;i<=130;++i) {
      if (i<=35) Require(world.TryResizeSurfaces({{gate,{{39.-.2*i,1.,-36.},{}},{.5,1.,.25}}}),
          "crossing gate could not close");
      if (i>1) driver.Update({}, {}, &leg);
      Require(leg.decision!=Decision::Applied && leg.decision!=Decision::Limited,
          "recorded drive at a closing gate");
      world.Tick();
    }
    double gap=0;
    SurfaceId obstacle=0;
    Require(world.Read(vehicle,state) && std::abs(state.linearVelocity.z)<.15 &&
        world.ChassisHullClearance(vehicle,8.,car.chassis.slopeRadians,gap,nullptr,&obstacle) &&
        obstacle==gate && gap>0,"live patrol did not stop clear of the gate");
    return;
  }
  const auto visitor=world.Spawn(Request(Soldier(),{p.x+3.,0,p.z})).body;
  // The driver issues only one command per tick. Replay this tick from
  // the same cursor with and without the visitor, keeping the pose fixed.
  Require(visitor.unit && !world.ClearRecordedRoad(vehicle,4.,3.) && driver.Restore(approach) &&
      driver.Update({}, {}, &leg)==VehicleFollowStatus::Driving && leg.decision==Decision::Fallback,
      "recorded input did not yield to the visitor");
  Require(world.Remove(visitor) && world.ClearRecordedRoad(vehicle,4.,3.) && driver.Restore(approach) &&
      driver.Update({}, {}, &leg)==VehicleFollowStatus::Driving && leg.decision==Decision::Applied,
      "recorded input did not resume at the same pose");
  Require(world.ApplyImpulse(vehicle,{car.mass,0,0}) && world.Read(vehicle,state) &&
      !lap->Find(world,vehicle,state,0,1,tyres),"recorded input overrode a sideways impulse");
}

void PreparedPatrolTurn() {
  auto scene=Scene("prepared turn");
  scene->terrain={32,16,1.,.25,{}};
  scene->terrain.samples.resize(32*16);
  PhysicsWorld world(scene);
  const auto car=Chassis(MotionKind::Wheeled);
  const auto spawn=world.Spawn(Request(car,{16,0,-8}));
  Require(spawn.status==SpawnStatus::Created,"prepared turn spawn");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawn.body,state),"prepared turn missing car");
  PatrolWindow lane{};
  for (unsigned i=0;i<lane.size();++i) {
    auto& gate=lane[i];
    gate={{16,state.pose.position.y,-12.+2*i},1.,.8,0,true};
    gate.marker=VehicleRouteMarker{gate.center,{}};
  }
  const auto key=PatrolTurnKey(17,car,5,lane);
  auto peer=car;
  ++peer.unit;
  Require(key==PatrolTurnKey(17,peer,5,lane) && key!=PatrolTurnKey(18,car,5,lane) &&
      key!=PatrolTurnKey(17,peer,6,lane),"turn key ignored the road or included the vehicle id");
  peer.chassis.axles.back().attachment.z+=.1;
  Require(key!=PatrolTurnKey(17,peer,5,lane),"turn reused after a wheelbase change");
  lane.back().marker->position.x+=1.;
  Require(key!=PatrolTurnKey(17,car,5,lane),"turn reused after a different exit");
  const auto& gate=lane[3];
  PatrolTurn plan{state.pose,{{0,-1.25}},0,0};
  TileTestDirectory directory;
  const auto file=directory.path/PatrolTurnFile(key);
  const auto bytes=plan.Encode(key);
  std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
  const auto loaded=PatrolTurn::Load(file,key,car.chassis,gate.radius);
  Require(loaded && !PatrolTurn::Load(file,key+1,car.chassis,gate.radius),"turn file key");
  std::filesystem::resize_file(file,bytes.size()-1);
  Require(!PatrolTurn::Load(file,key,car.chassis,gate.radius),"truncated turn escaped");
  PatrolTurnCheck check;
  check.plan=*loaded;
  const auto saved=world.Capture();
  Require(!check.Advance(world,spawn.body,gate) && check.fitted.size()==1,"turn exceeded one leg or failed the entry");
  archive::Writer out;
  check.Write(out);
  const auto packet=out.Seal();
  auto reader=archive::Reader::Open(packet);
  auto replay=PatrolTurnCheck::Read(reader,car.chassis,gate.radius);
  auto occupied=replay;
  const auto first=check.Advance(world,spawn.body,gate),second=replay.Advance(world,spawn.body,gate);
  Require(reader.pos==reader.end && first && first->size()==2 && second && world.SamePhysicalState(saved),
      "turn readback changed the completion step or moved the car");
  archive::Writer a,b;
  WritePath(a,*first); WritePath(b,*second);
  Require(a.bytes==b.bytes,"replayed turn changed the approach");
  const auto visitor=world.Spawn(Request(Soldier(),{16,0,-11}));
  Require(visitor.status==SpawnStatus::Created,"turn traffic spawn");
  const auto blocked=occupied.Advance(world,spawn.body,gate);
  Require(blocked && blocked->empty(),"vehicle accepted a newly occupied reverse lane");
}

void CookedTileCases() {
  constexpr std::uint64_t mib=1024*1024;
  const auto budget=GroundTileArchive::PayloadBudget;
  Require(budget(8192*mib,8192*mib,true,1)>256*mib &&
      budget(8192*mib,8192*mib,true,1)<budget(16384*mib,16384*mib,true,1) &&
      budget(2048*mib,8192*mib,true,1)==0 &&
      budget(8192*mib,500*mib,false,1)==0 &&
      budget(8192*mib,530*mib,false,1)==9*mib &&
      budget(8192*mib,2048*mib,false,1)==32*mib &&
      budget(16384*mib,8192*mib,true,12)==0 &&
      12*budget(32768*mib,32768*mib,true,12)<=8192*mib,
      "navigation payload did not reserve desktop and concurrent simulation memory");
  const TileTestDirectory directory;
  const auto& root=directory.path;
  auto scene=Scene("cooked-wall");
  Floor(*scene,0,24); Box(*scene,{9,0,-11},{11,5,-5});
  const auto body=Soldier(); const auto settings=Settings(body);
  PhysicsWorld world(scene);
  struct Evidence { GroundBakeReport report; std::vector<Point3> corners; };
  const auto run=[&](const std::shared_ptr<WorldDefinition>& source,GroundTileRect area) {
    GroundTileArchive archive(source,root);
    const auto mesh=BakeGroundNavigation(source,body,area,settings,{},&archive);
    auto corners=source==scene ? Route(mesh,world,body,{4,0,-8},{20,0,-8}).corners : std::vector<Point3>{};
    return Evidence{mesh.Report(),std::move(corners)};
  };
  const GroundTileRect all{0,0,4,2};
  const auto cold=run(scene,all),warm=run(scene,all),subset=run(scene,{0,0,3,2});
  // A mounted level is read-only. It remains usable when the user cache is disabled.
  const auto files=[dir=GroundTileArchive(scene,root).Directory()](const std::filesystem::path& name) {
    return dir/name;
  };
  GroundTileArchive bundled(scene,{},files);
  const auto fromPack=BakeGroundNavigation(scene,body,all,settings,{},&bundled).Report();
  Require(fromPack.packagedTiles==8 && fromPack.loadedTiles==8 && fromPack.contentHash==cold.report.contentHash &&
      fromPack.triangleVisits==0 && bundled.Directory().empty(),"read-only packaged sector failed");
  {
    const auto name="ground-0000.navpack";
    const auto path=files(name);
    std::vector<std::filesystem::path> tiles;
    for (const auto& file:std::filesystem::directory_iterator(path.parent_path()))
      if (file.path().extension()==".nav") tiles.push_back(file.path());
    Require(tiles.size()==8,"tile fixture has unexpected coverage");
    const auto pack=[&](bool omitFirst) {
      std::ofstream out(path,std::ios::binary);
      const auto geometry=bundled.Geometry();
      const std::uint32_t count=unsigned(tiles.size())-unsigned(omitFirst);
      out.write("NWP1",4).write(reinterpret_cast<const char*>(&count),4)
          .write(reinterpret_cast<const char*>(&geometry),8);
      std::uint64_t hash=14695981039346656037ull;
      out.write(reinterpret_cast<const char*>(&hash),8);
      for (const auto& tile:tiles) {
        if (omitFirst && tile.stem().string().find("-0-0")!=std::string::npos) continue;
        std::ifstream in(tile,std::ios::binary);
        unsigned char header[48];
        in.read(reinterpret_cast<char*>(header),sizeof(header));
        Require(bool(in),"missing cooked header");
        for (auto c:header) { hash^=c; hash*=1099511628211ull; }
        in.seekg(0);
        out<<in.rdbuf();
      }
      out.seekp(16).write(reinterpret_cast<const char*>(&hash),8);
      Require(bool(out),"could not write the cooked test pack");
    };
    pack(false);
    GroundTileArchive resident(scene,{},files),privateCache(scene,root);
    resident.Preload({name},1024*1024);
    privateCache.Preload({},1024*1024);
    GroundBake hot(scene,body,all,settings,&resident),
        local(scene,body,all,settings,&privateCache);
    Require(!local.AdvanceQueued() && local.Report().tiles==1 && privateCache.Stats().memoryReads==1,
        "private cache changed the queue schedule");
    {
      GroundTileArchive limited(scene,{},files);
      limited.Preload({name},0);
      GroundBake spilled(scene,body,all,settings,&limited);
      Require(spilled.AdvanceQueued() && limited.Stats().spilled && limited.Stats().spilledBytes &&
          limited.Stats().diskReads &&
          spilled.Report().contentHash==cold.report.contentHash,"memory budget changed pack timing or geometry");
    }
    pack(true);
    GroundTileArchive incomplete(scene,{},files);
    incomplete.Preload({name},1024*1024);
    GroundBake mixed(scene,body,all,settings,&incomplete);
    Require(!mixed.AdvanceQueued() && mixed.Report().tiles==1 && mixed.Report().loadedTiles==0,
        "pack miss must not consume a second tile");
    const auto checkpoint=mixed.Checkpoint();
    GroundBake resumed(scene,body,checkpoint,&incomplete,world);
    Require(resumed.Report().loadedTiles==1 && resumed.AdvanceQueued() && mixed.AdvanceQueued() &&
        resumed.Report().contentHash==cold.report.contentHash && mixed.Report().contentHash==cold.report.contentHash,
        "resume lost the new static tile or changed batch boundaries");
    std::filesystem::resize_file(path,std::filesystem::file_size(path)-1);
    GroundTileArchive truncated(scene,{},files);
    truncated.Preload({name},1024*1024);
    Require(truncated.Stats().packed==0,"truncated index was published");
    std::filesystem::remove(path);
    GroundBake second(scene,body,all,settings,&resident);
    Require(hot.AdvanceQueued() && second.AdvanceQueued() && resident.Stats().memoryReads==16 &&
        !resident.Stats().diskReads && hot.Report().loadedTiles==8 &&
        hot.Report().contentHash==cold.report.contentHash && second.Report().contentHash==cold.report.contentHash,
        "resident data depended on a file or a previous Detour installation");
    GroundBake tiny(scene,body,all,settings,&resident);
    Require(!tiny.AdvanceQueued(12,1) && tiny.Report().tiles==1,"large head tile starved or exceeded its turn");
    Require(!tiny.AdvanceQueued(3) && tiny.Report().tiles==4,"batch crossed its tile quota");
    GroundBake continuation(scene,body,tiny.Checkpoint(),&resident,world);
    Require(continuation.AdvanceQueued() && continuation.Report().contentHash==cold.report.contentHash,
        "packed checkpoint installed a different set or order of tiles");
    auto cut=settings;
    GroundObstacle wall;
    wall.base={Point3{16,0,-16},Point3{16,0,0},Point3{18,0,0},Point3{18,0,-16}};
    wall.top=4;
    cut.obstacles={wall};
    GroundBake dynamic(scene,body,all,cut,&resident);
    while (!dynamic.Finished()) {
      const auto before=dynamic.Report();
      dynamic.AdvanceQueued();
      const auto count=dynamic.Report().tiles-before.tiles;
      Require(count==1 || count==dynamic.Report().loadedTiles-before.loadedTiles,"batched a live obstacle");
    }
    Require(dynamic.Report().loadedTiles<8 &&
        Route(dynamic.CompletedMesh(),world,body,{4,0,-8},{20,0,-8}).status==GroundPathStatus::Partial,
        "pack replaced live traffic geometry");
  }
  {
    GroundBake partial(scene,body,all,settings);
    Require(!partial.Advance(1) && partial.Report().tiles==1,"ground bake exceeded one tile");
    ExpectBakeFailure(GroundReason::InvalidInput,[&] { partial.TakeMesh(); },"partially built mesh escaped");
    GroundBake next(std::move(partial));
    GroundBake cancelled(scene,body,all,settings);
    Require(!cancelled.Advance(2),"two tiles completed an eight-tile sector");
    Require(!next.Advance(3) && next.Report().tiles==4 && next.Advance(9),"ground bake lost its cursor");
    Require(next.Finished(),"complete job did not expose its sector");
    auto saved=next.Checkpoint();
    GroundBake ready(scene,body,saved,nullptr,world);
    Require(ready.Finished() && ready.CompletedMesh().Report().contentHash==next.CompletedMesh().Report().contentHash,
        "checkpoint changed a completed sector awaiting a turn");
    ++saved.tilesBuilt;
    ExpectBakeFailure(GroundReason::InvalidInput,[&] { GroundBake invalid(scene,body,saved,nullptr,world); },
        "ground sector accepted an impossible tile count");
    auto mesh=next.TakeMesh();
    const auto path=Route(mesh,world,body,{4,0,-8},{20,0,-8});
    Require(mesh.Report().contentHash==cold.report.contentHash && path.corners.size()==cold.corners.size(),
        "tile slices changed the completed mesh");
    for (std::size_t i=0;i<path.corners.size();++i) {
      const auto a=cold.corners[i],b=path.corners[i];
      Require(a.x==b.x && a.y==b.y && a.z==b.z,"tile slices changed a corner");
    }
  }
  EmptyMemory();
  Require(cold.report.loadedTiles==0 && cold.report.emptyTiles>0 && warm.report.loadedTiles==8 &&
      subset.report.loadedTiles==6 && warm.report.triangleVisits==0,"tile archive missed full, empty or overlapping tiles");
  Require(cold.report.contentHash==warm.report.contentHash && cold.report.polygons==warm.report.polygons &&
      cold.corners.size()>2 && cold.corners.size()==warm.corners.size(),"cache changed baked geometry or route");
  for (std::size_t i=0;i<cold.corners.size();++i) {
    const auto a=cold.corners[i],b=warm.corners[i];
    Require(a.x==b.x && a.y==b.y && a.z==b.z,"cache changed a turn");
  }
  for (const auto& entry:std::filesystem::recursive_directory_iterator(root)) {
    if (entry.path().extension()!=".nav" || entry.file_size()<64) continue;
    std::filesystem::resize_file(entry.path(),63);
    break;
  }
  const auto partialPack=BakeGroundNavigation(scene,body,all,settings,{},&bundled).Report();
  Require(partialPack.packagedTiles==7 && partialPack.contentHash==cold.report.contentHash,
      "damaged packaged tile did not fall back to source geometry");
  const auto repaired=run(scene,all);
  Require(repaired.report.loadedTiles==7 && repaired.report.contentHash==cold.report.contentHash &&
      run(scene,all).report.loadedTiles==8,"truncated tile was used or failed to repair");
  auto changed=std::make_shared<WorldDefinition>(*scene);
  changed->scene.models.front().mesh.vertices.back().y+=.25;
  Require(run(changed,all).report.loadedTiles==0,"changed collision geometry reused stale tiles");
  auto wider=body;
  wider.dimensions.x=wider.dimensions.z=body.dimensions.x+.25;
  GroundTileArchive archive(scene,root);
  Require(BakeGroundNavigation(scene,wider,all,settings,{},&archive).Report().loadedTiles==0,
      "wider body reused tiles eroded for a narrower body");
  Require(BakeGroundNavigation(scene,wider,all,settings,{},&archive).Report().loadedTiles==8,
      "second profile lost its cooked tiles");
  Require(run(scene,all).report.loadedTiles==8,"profiles overwrote each other's tiles");
  {
    auto shore=std::make_shared<WorldDefinition>(*scene);
    shore->scene.waterHeight=1.;
    GroundTileArchive waterArchive(shore,root);
    auto swimmer=body;
    const auto loaded=[&] {return BakeGroundNavigation(shore,swimmer,all,settings,{},&waterArchive).Report().loadedTiles;};
    Require(loaded()==0,"dry shoreline reused the dry scene's tiles");
    swimmer.swim.enabled=true;
    Require(loaded()==0 && loaded()==8,"swimming capability shared stale tiles with a dry pedestrian");
    swimmer.swim.referenceHeight+=.25;
    Require(loaded()==0 && loaded()==8,"changed swimming depth reused the original tiles");
  }
  auto blocked=settings;
  GroundObstacle barrier;
  barrier.base={Point3{16,0,-16},Point3{16,0,0},Point3{18,0,0},Point3{18,0,-16}};
  barrier.top=4;
  blocked.obstacles={barrier};
  const auto temporary=BakeGroundNavigation(scene,body,all,blocked,{},&archive);
  Require(Route(temporary,world,body,{4,0,-8},{20,0,-8}).status==GroundPathStatus::Partial &&
      temporary.Report().loadedTiles>0 && temporary.Report().loadedTiles<8 && !temporary.Covers(body,all,settings),
      "local obstruction affected the wrong tiles or left an open route");
  auto north=barrier,south=barrier;
  north.base[0].z=north.base[3].z=-7.8;
  south.base[1].z=south.base[2].z=-8.2;
  for (const auto& one:{north,south}) {
    blocked.obstacles={one};
    auto side=BakeGroundNavigation(scene,body,all,blocked,{},&archive);
    Require(Route(side,world,body,{4,0,-8},{20,0,-8}).status==GroundPathStatus::Full,
        "single parked body unexpectedly closed both sides");
    GroundBake job(scene,body,all,blocked,&archive,&world);
    Require(job.HasTraffic() && !job.Advance(1),"traffic bypass finished in one slice");
    GroundBake resumed(scene,body,job.Checkpoint(),&archive,world);
    Require(resumed.HasTraffic() && resumed.Report().tiles==1,"traffic checkpoint lost its cursor or footprint");
    for (unsigned n=2;n<=8;++n)
      Require(resumed.Advance(1)==(n==8) && resumed.Report().tiles==n,"traffic job exceeded its slice");
    auto mesh=resumed.TakeMesh();
    const auto path=Route(mesh,world,body,{4,0,-8},{20,0,-8});
    Require(mesh.Report().contentHash==side.Report().contentHash && mesh.Covers(body,all,blocked,&world) &&
        !mesh.Covers(body,all,settings,&world) && mesh.PathClearOfMovedSurfaces(path,world,blocked.obstacles),
        "resumed traffic corridor differs from direct search");
    auto live=blocked;
    const double step=.4*std::min(settings.cellHeight,settings.cellSize);
    for (auto& p:live.obstacles.front().base) { p.x+=step; p.y-=step; }
    live.obstacles.front().top+=step;
    Require(mesh.Covers(body,all,live,&world),"stationary suspension motion restarted the traffic job");
    for (auto& p:live.obstacles.front().base) p.x+=step;
    Require(!mesh.Covers(body,all,live,&world),"successive small displacements escaped the original reservation");
    live.obstacles={barrier};
    Require(mesh.Match(body,all,live,&world)==GroundSectorMatch::ObstaclesMoved &&
        !mesh.PathClearOfMovedSurfaces(path,world,live.obstacles),"new traffic in the corridor went unnoticed");
    for (auto& p:live.obstacles.front().base) p.x+=50;
    Require(mesh.PathClearOfMovedSurfaces(path,world,live.obstacles),"departing traffic cancelled a valid corridor");
  }
  blocked.obstacles={north,south};
  auto both=BakeGroundNavigation(scene,body,all,blocked,{},&archive);
  Require(Route(both,world,body,{4,0,-8},{20,0,-8}).status==GroundPathStatus::Partial,
      "planned through the gap between two parked bodies");
  for (auto& p:barrier.base) p.y=9;
  barrier.top=11;
  blocked.obstacles={barrier};
  const auto overhead=BakeGroundNavigation(scene,body,all,blocked,{},&archive);
  Require(overhead.Report().contentHash==cold.report.contentHash,"overhead vehicle closed the lower floor");
  const auto clear=run(scene,all);
  Require(clear.report.loadedTiles==8 && clear.report.contentHash==cold.report.contentHash,
      "temporary vehicle obstruction changed persistent navigation");
  TrafficOnTwoDecks(root);
  SubmergedRoad(root,false);
  SubmergedRoad(root,true);
  SubmergedRoad(root,false,0.);
  SubmergedRoad(root,false,.02);
  // Both ends of this single sloping deck round into the same height voxel.
  // Only the side above the water plane can accept a pedestrian destination.
  auto shore=Scene("shallow diagonal shoreline");
  shore->terrain.width=8; shore->terrain.height=4; shore->terrain.cellSize=4;
  shore->terrain.heightRatio=.25; shore->terrain.samples.resize(32);
  shore->scene.waterHeight=4;
  Quad(shore->scene.models[0].mesh,{0,3.98,-16},{0,3.98,0},{32,4.02,0},{32,4.02,-16});
  const auto pedestrian=Soldier();
  auto shoreSettings=Settings(pedestrian);
  shoreSettings.cellHeight=.3;
  PhysicsWorld shoreWorld(shore);
  const auto shoreMesh=BakeGroundNavigation(shore,pedestrian,{0,0,4,2},shoreSettings);
  Require(ResolveGroundEndpoint(shoreMesh,shoreWorld,Request(pedestrian,{5,3.98625,-8})).reason==GroundReason::NoPolygon &&
      ResolveGroundEndpoint(shoreMesh,shoreWorld,Request(pedestrian,{27,4.01375,-8})).reason==GroundReason::None,
      "shallow shoreline within a single raster height lost its dry or submerged side");
  std::cout<<"PASS cooked tiles reload, subset reuse, damage recovery, geometry and profile invalidation\n";
}

void OutdoorRouteAroundRidge() {
  LegacyTerrain land{16,16,1.,1.,std::vector<std::uint8_t>(16*16)};
  const Point3 west{3,0,-3},east{12,0,-3};
  for (unsigned row=0;row<12;++row) land.samples[row*land.width+7]=8;
  for (const auto from:{west,east}) {
    const auto to=from.x==west.x ? east : west;
    const auto path=FindTerrainRoute(land,from,to,.7,1.,{});
    Require(!path.empty() && path.front().x==from.x && path.back().x==to.x &&
        std::any_of(path.begin(),path.end(),[](Point3 p){return p.z<=-12;}),
        "outdoor search missed the pass at the far end of the ridge");
  }
  for (unsigned row=12;row<16;++row) land.samples[row*land.width+7]=8;
  Require(FindTerrainRoute(land,west,east,.7,1.,{}).empty(),"outdoor search crossed a cliff or wrapped the level edge");
  Require(!FindTerrainRoute(land,west,east,.7,1.,9.).empty(),"submerged ridge still blocked the surface-swimming hint");
  for (unsigned row=0;row<16;++row) land.samples[row*land.width+7]=2;
  Require(!FindTerrainRoute(land,west,east,1.22,2.,{}).empty() &&
      FindTerrainRoute(land,west,east,1.22,1.,{}).empty(),"outdoor search ignored the raster ledge limit");
  WorldDefinition world;
  world.bounds={{0,-1,-16},{16,20,0}};
  world.terrain=land;
  world.terrain.samples.assign(16*16,0);
  GroundBakeSettings grid;
  grid.cellSize=.01;
  grid.maximumTiles=1;
  const auto one=SelectTerrainCorridor(world,Soldier(),west,{3.4,0,-3.2},grid);
  Require(one && grid.selectedTiles.size()==1,"single-tile budget lost a route that fits without lateral padding");
  const auto tile=grid.selectedTiles.front();
  Require(!SelectTerrainCorridor(world,Soldier(),west,east,grid) && grid.selectedTiles.size()==1 &&
      grid.selectedTiles.front().x==tile.x && grid.selectedTiles.front().z==tile.z,
      "a route beyond the tile budget replaced the last admitted selection");
  grid.maximumTiles=64;
  Require(SelectTerrainCorridor(world,Soldier(),west,east,grid,true) &&
      grid.tileSize==128*grid.cellSize && grid.selectedTiles.size()<=grid.maximumTiles,
      "dense terrain retry did not use smaller tiles within the same budget");
}
void PreparedWalkingCrossing() {
  TileTestDirectory directory;
  const auto file=directory.path/"patrol.walk";
  const auto body=Soldier();
  const Point3 start{4,5,-8},goal{28,5,-8};
  for (const bool moving:{true,false}) {
    auto scene=Scene("walking-crossing");
    scene->terrain={32,16,1,1,std::vector<std::uint8_t>(32*16,5)};
    for (unsigned row=0;row<16;++row)
      for (unsigned x=10;x<=22;++x) scene->terrain.samples[row*32+x]=0;
    scene->scene.waterHeight=3;
    Floor(*scene,8,24,-11,-5,5);
    scene->scene.placements.front().kinematic=moving;
    PhysicsWorld world(scene);
    const auto unit=world.Spawn(Request(body,start));
    Require(unit.status==SpawnStatus::Created,"walking crossing departure");
    world.Tick();
    BodyState live;
    Require(world.Read(unit.body,live),"walking crossing body");
    PatrolWalks::Leg leg{start,goal,{0,0,0},-1.05,.35,false};
    GroundBakeSettings grid;
    grid.tileSize=16;
    auto hints=PatrolWalks::Load({},42);
    Require(!hints.Select(world,unit.body,body,leg,live.pose.position,goal,grid),"implicit walking cook");
    hints.BeginCook();
    const auto area=hints.Select(world,unit.body,body,leg,live.pose.position,goal,grid);
    if (moving) {
      Require(!area && grid.selectedTiles.empty() && !hints.Size(),"moving deck baked as a static crossing");
      continue;
    }
    Require(area && !grid.selectedTiles.empty() && hints.Size()==1,"dry crossing did not propose coverage");
    auto bytes=hints.Encode();
    hints.RejectCoverage();
    bool rejected=false;
    try { (void)hints.Encode(); }
    catch (const std::runtime_error&) { rejected=true; }
    Require(rejected,"a fallback lap validated a rejected walking corridor");
    const auto write=[&] {
      std::ofstream out(file,std::ios::binary|std::ios::trunc);
      out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
      Require(bool(out),"could not write walking coverage fixture");
    };
    write();
    auto loaded=PatrolWalks::Load(file,42);
    Require(loaded.Size()==1 && !PatrolWalks::Load(file,43).Size(),"walking coverage geometry key");
    GroundBakeSettings original;
    original.tileSize=16;
    std::swap(leg.from,leg.to);
    Require(!loaded.Select(world,unit.body,body,leg,live.pose.position,goal,original),"opposite direction accepted");
    std::swap(leg.from,leg.to);
    auto other=body;
    other.dimensions.x+=.02;
    Require(!loaded.Select(world,unit.body,other,leg,live.pose.position,goal,original) &&
        !loaded.Select(world,unit.body,body,leg,goal,goal,original) && original.selectedTiles.empty() &&
        original.tileSize==16,"incompatible walking profile or pose changed the bake");
    Require(loaded.Select(world,unit.body,body,leg,live.pose.position,goal,original) &&
        original.tileSize==grid.tileSize && original.selectedTiles.size()==grid.selectedTiles.size(),
        "loaded walking coverage changed");
    bytes[bytes.size()/2]^=1;
    write();
    Require(!PatrolWalks::Load(file,42).Size(),"damaged walking coverage accepted");
  }
}
void SparseGroundSector() {
  auto scene=Scene("diagonal-sector");
  scene->bounds={{0,-10,-96},{96,50,0}};
  Floor(*scene,0,96,-96,0);
  const auto body=Soldier();
  auto grid=Settings(body);
  const GroundTileRect area{0,0,12,12};
  auto limited=grid;
  limited.selectedTiles=GroundTileCorridor(area,{11,11},{0,0},0,grid.maximumTiles);
  Require(limited.selectedTiles.size()==34,"diagonal corner neighbours were lost or duplicated");
  ExpectBakeFailure(GroundReason::TileCapacity,[&]{GroundTileCorridor(area,{0,0},{11,11},0,33);},"tile band exceeded its budget");
  const Point3 from{4,0,-92},to{92,0,-4};
  const Pose gate{{4,2,-4},{}};
  scene->boxSurfaces.push_back({gate,{.5,2,.5}});
  {
    PhysicsWorld world(scene);
    auto mesh=BakeGroundNavigation(scene,body,area,limited,{},nullptr,&world);
    Require(mesh.Report().tiles==34 && !mesh.Report().fullWorldCoverage && mesh.Covers(body,area,limited,&world) &&
        mesh.Covers(body,{0,0,1,1},grid,&world) && !mesh.Covers(body,area,grid,&world),"wrong sparse ground coverage");
    Require(world.TryResizeSurfaces({{world.SurfaceForBox(0),gate,{0,2,.5}}}),"could not open the distant gate");
    world.Tick();
    Require(mesh.Covers(body,area,limited,&world),"movement outside the selected tiles invalidated the sector");
    Require(Route(mesh,world,body,from,to).status==GroundPathStatus::Full,"diagonal cropped area broke tile joins");
    Require(ResolveGroundEndpoint(mesh,world,Request(body,{4,0,-4})).reason==GroundReason::UnknownCoverage,
        "unbaked interior tile was treated as a known obstruction");
  }
  scene->boxSurfaces.clear();
  {
    // The end of the wall lies in tile (5,8), one lane beyond the span.
    auto street=Scene("side-street");
    street->bounds=scene->bounds;
    Floor(*street,0,96,-96,0);
    Box(*street,{44,0,-96},{48,5,-32});
    PhysicsWorld traffic(street);
    auto band=grid;
    band.maximumTiles=144;
    band.selectedTiles=GroundTileCorridor(area,{0,0},{11,11},1,band.maximumTiles);
    auto first=band;
    first.selectedTiles=GroundTileSpan(band.selectedTiles,{0,0},{11,11});
    const auto back=GroundTileSpan(band.selectedTiles,{11,11},{0,0});
    const auto& span=first.selectedTiles;
    Require(span.size()==54 && back.size()==span.size() && std::includes(span.begin(),span.end(),back.begin(),back.end()) &&
        std::includes(span.begin(),span.end(),limited.selectedTiles.begin(),limited.selectedTiles.end()),
        "swept tile span changed on reversal or lost the centreline");
    auto narrow=BakeGroundNavigation(street,body,area,first);
    const auto partial=Route(narrow,traffic,body,from,to);
    Require(!narrow.Covers(body,area,band) && partial.status==GroundPathStatus::Partial &&
        partial.reason==GroundReason::UnknownCoverage,"span hid a missing side street");
    auto wide=BakeGroundNavigation(street,body,area,band);
    Require(wide.Covers(body,area,first) && wide.Covers(body,area,band) &&
        Route(wide,traffic,body,from,to).status==GroundPathStatus::Full,"widened band did not open the side street");
  }
  Box(*scene,{40,0,-96},{48,5,-20});
  PhysicsWorld world(scene);
  auto mesh=BakeGroundNavigation(scene,body,area,limited);
  const auto blocked=Route(mesh,world,body,from,to);
  Require(blocked.status==GroundPathStatus::Partial && blocked.reason==GroundReason::UnknownCoverage,
      "reachable side opening inside a sparse rectangle was treated as a sealed island");
  grid.maximumTiles=144;
  auto complete=BakeGroundNavigation(scene,body,area,grid);
  Require(Route(complete,world,body,from,to).status==GroundPathStatus::Full,"complete sector lost the way around the wall");
}
void DenseGroundContours() {
  auto scene=Scene("diagonal-quay");
  Quad(scene->scene.models[0].mesh,{0,0,-16},{0,0,-12},{32,0,0},{32,0,-16});
  const auto body=Soldier();
  auto grid=Settings(body);
  grid.tileSize=16;
  const GroundTileRect area{0,0,2,1};
  const auto merged=BakeGroundNavigation(scene,body,area,grid);
  grid.triangulateDenseContours=true;
  const auto triangles=BakeGroundNavigation(scene,body,area,grid);
  Require(triangles.Report().triangulatedTiles>0 && !merged.Covers(body,area,grid),"dense contour recipe did not run");
  PhysicsWorld world(scene);
  for (const auto* mesh:{&merged,&triangles}) {
    Require(Route(*mesh,world,body,{2,0,-14},{29,0,-6}).status==GroundPathStatus::Full,
        "navigation lost the walkable quay or its tile seam");
    Require(ResolveGroundEndpoint(*mesh,world,Request(body,{4,0,-6})).reason==GroundReason::NoSupport,
        "diagonal water-side boundary admitted an unsupported body");
  }
}
void DepartBelowOverhang() {
  const auto person=Soldier();
  enum class Exit { Open, SideWall, Enclosed };
  for (auto course:{Exit::Open,Exit::SideWall,Exit::Enclosed}) {
    auto scene=Scene("walking below a parked overhang");
    if (course==Exit::Enclosed) Floor(*scene,14.5,32,-11.15,-4.85);
    else Floor(*scene);
    if (course!=Exit::Open) Box(*scene,{17.95,0,-16},{18.05,4,0});
    PhysicsWorld world(scene);
    const auto part=[](double width,double low,double high) {
      std::vector<Point3> points;
      for (double x:{-width,width}) for (double y:{low,high}) for (double z:{-3.,3.}) points.push_back({x,y,z});
      return points;
    };
    BodyDefinition blocker;
    blocker.unit=77; blocker.profile=77; blocker.motion=MotionKind::Fixed;
    blocker.shape=ShapeKind::VehicleHull;
    blocker.vehicleHull=PrepareLandingHull({part(.5,-1,1.5),part(1.85,1.5,1.7)});
    const auto parked=world.Spawn(Request(blocker,{16,0,-8}));
    auto grid=Settings(person);
    GroundObstacle outline;
    Require(parked.status==SpawnStatus::Created && world.ReadObstacle(parked.body,outline),"missing obstacle overhang");
    grid.obstacles.push_back(outline);
    const auto mesh=BakeGroundNavigation(scene,person,{0,0,4,2},grid);
    auto request=Request(person,{17.5,0,-8});
    const auto walker=world.Spawn(request);
    Require(walker.status==SpawnStatus::Created,"free space below overhang did not fit pedestrian");
    for (unsigned i=0;i<4;++i) world.Tick();
    BodyState before,after;
    Require(world.Read(walker.body,before),"lost pedestrian below overhang");
    request.pose=before.pose;
    Require(ResolveGroundEndpoint(mesh,world,request).reason==GroundReason::NoPolygon,
        "fixture start should be on the floor cut from the mesh");
    const auto start=ResolveWalkingDeparture(mesh,world,walker.body);
    Require(world.Read(walker.body,after) && before.pose.position.x==after.pose.position.x &&
        before.pose.position.y==after.pose.position.y && before.pose.position.z==after.pose.position.z,
        "walk planning displaced the live pedestrian");
    if (course==Exit::Enclosed) {
      Require(start.reason==GroundReason::NoPolygon,"walking departure crossed a solid partition");
      continue;
    }
    Require(start.reason==GroundReason::None,"pedestrian below overhang has no departure");
    GroundDestination goal{23,-8,-.2,.2};
    if (course==Exit::Open)
      Require(start.point.x>outline.Envelope().maximum.x,"pedestrian missed the open side of the overhang");
    else {
      Require(start.point.x<17.95 && std::abs(start.point.z+8)>3,"pedestrian missed the open end beside the wall");
      goal.x=17.5; goal.z=start.point.z<-8 ? -14 : -2;
    }
    GroundCharacterFollower follower(world,mesh,walker.body);
    Require(follower.Begin(1,goal),"walking route from overhang was refused");
    for (unsigned i=0;i<240 && follower.Status()!=FollowStatus::Arrived;++i) {
      follower.Update();
      world.Tick();
    }
    Require(follower.Status()==FollowStatus::Arrived,"pedestrian could not walk clear and reach the destination");
  }
}

void DepartNearEndOfGrade() {
  auto scene=Scene("departure below a terrain crest");
  scene->scene.placements.clear();
  auto& terrain=scene->terrain;
  terrain={8,4,4.,.0625,{}};
  for (unsigned row=0;row<terrain.height;++row)
    for (unsigned x=0;x<terrain.width;++x) terrain.samples.push_back(static_cast<unsigned char>(12*x));
  // The last cell descends sharply. Erosion ends the navigable ramp short
  // of the crest, while the capsule can still stand on its 3:4 grade.
  const auto body=Soldier();
  PhysicsWorld world(scene);
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
  const double x=27.75;
  const auto actor=world.Spawn(Request(body,{x,.75*x,-8},.5));
  Require(actor.status==SpawnStatus::Created,"failed to stand the pedestrian near the crest");
  for (unsigned tick=0;tick<8;++tick) world.Tick();
  const auto start=ResolveWalkingDeparture(mesh,world,actor.body,2.);
  const auto goal=ResolveGroundEndpoint(mesh,world,Request(body,{20,15,-8},.5));
  Require(start.reason==GroundReason::None && start.point.x<x-.1 && goal.reason==GroundReason::None,
      "grounded pedestrian could not join the lower polygon on its grade");
  auto search=BeginGroundPath(mesh,start,goal);
  Require(Run(search).status==GroundPathStatus::Full,"terrain crest departure did not connect downhill");
}

void DepartFromNarrowEdge() {
  enum class Case { Low, RoundedFoot, Drop, Wall, Water, Clipped, UnderBridge };
  for (double angle:{0.,kPi/4,3*kPi/8}) for (double side:{-1.,1.}) for (double snap:{1.,2.})
  for (auto test:{Case::Low,Case::RoundedFoot,Case::Drop,Case::Wall,Case::Water,Case::Clipped,Case::UnderBridge}) {
    if (test==Case::Clipped && angle!=0.) continue;
    // On the partial grid only the strip under the foot belongs to a baked tile.
    const double edge=test==Case::Clipped ? 16+side*.4 : 16.;
    auto scene=Scene("grounded beside a narrow ledge");
    scene->terrain={8,4,4.,.25,{}};
    scene->terrain.samples.resize(32);
    if (test==Case::Water) scene->scene.waterHeight=.03;
    constexpr double offset=.18;
    const double height=test==Case::Drop ? .48 : test==Case::RoundedFoot ? .263 : .19;
    const double left=side>0 ? edge : edge-.15;
    Floor(*scene,left,left+.15,-14,-2,height);
    if (test==Case::Wall) {
      const double x=edge-side*(offset+.42);
      Box(*scene,{x-.05,0,-15},{x+.05,3,-1});
    }
    const double c=std::cos(angle),s=std::sin(angle);
    for (auto& p:scene->scene.models.front().mesh.vertices) {
      const double x=p.x-edge,z=p.z+8;
      p.x=edge+c*x-s*z; p.z=-8+s*x+c*z;
    }
    if (test==Case::UnderBridge) {
      scene->scene.models.resize(2);
      auto bridge=Identity();
      bridge.model=1;
      scene->scene.placements.push_back(bridge);
      Quad(scene->scene.models[1].mesh,{0,3,-16},{0,3,0},{32,3,0},{32,3,-16});
    }
    auto person=Soldier();
    person.dimensions={.34,.77,.34};
    person.character.speed=2;
    PhysicsWorld world(scene);
    GroundTileRect tiles{0,0,4,2};
    if (test==Case::Clipped) tiles={side>0 ? 2u : 0u,0,2,2};
    const auto mesh=BakeGroundNavigation(scene,person,tiles,Settings(person));
    // Settle from just above the edge so only the side of the foot touches it.
    const double r=person.dimensions.x;
    auto spawn=Request(person,{edge-offset*side*c,height+std::sqrt(r*r-offset*offset)-r+.002,-8-offset*side*s});
    spawn.mode=SpawnMode::Airborne;
    const auto actor=world.Spawn(spawn);
    Require(actor.status==SpawnStatus::Created,"could not place pedestrian over narrow edge");
    for (int i=0;i<20;++i) world.Tick();
    BodyState state;
    CharacterSupport foot;
    const auto read=[&] {
      Require(world.Read(actor.body,state) && world.ReadCharacterSupport(actor.body,foot) && foot.grounded,
          "pedestrian lost contact while leaving the edge");
    };
    read();
    const auto start=state.pose.position;
    const auto velocity=state.linearVelocity;
    const auto tick=world.TickNumber();
    Require(foot.surface==world.SurfaceForPlacement(0),"edge fixture missed the upper support");
    auto strict=Request(person,start);
    strict.pose=state.pose;
    strict.requiredSurface=foot.surface;
    SetCharacterDepartureBand(strict,foot);
    Require(ResolveGroundEndpoint(mesh,world,strict,snap).reason==GroundReason::NoSupport,
        "standing query no longer misses the narrow edge");
    const auto exit=ResolveWalkingDeparture(mesh,world,actor.body,snap);
    read();
    Require(world.TickNumber()==tick && state.pose.position.x==start.x && state.pose.position.y==start.y &&
        state.pose.position.z==start.z && state.linearVelocity.x==velocity.x && state.linearVelocity.y==velocity.y &&
        state.linearVelocity.z==velocity.z,"edge departure moved the live body");
    if (test==Case::Clipped) {
      Require(exit.reason==GroundReason::UnknownCoverage,"unbaked landing was not reported");
      continue;
    }
    if (test==Case::Drop || test==Case::Wall || test==Case::Water) {
      Require(exit.reason==GroundReason::NoSupport,"expected no support at a drop, wall or flooded landing");
      continue;
    }
    const double dx=exit.point.x-start.x,dz=exit.point.z-start.z;
    Require(exit.reason==GroundReason::None && world.IsTerrainSurface(exit.surface) &&
        std::hypot(dx,dz)<=snap && side*(dx*c+dz*s)<0,"no reachable landing beyond narrow edge");
    for (int i=0;i<100;++i) {
      const double x=exit.point.x-state.pose.position.x,z=exit.point.z-state.pose.position.z;
      const double distance=std::hypot(x,z);
      if (distance<.04) break;
      const double gain=std::min(4.,person.character.speed/distance);
      Require(HasWalkingApproach(world,actor.body,state,foot,exit.point) &&
          world.MoveCharacter(actor.body,{x*gain,0,z*gain}),"walking controller refused the approved landing");
      world.Tick();
      read();
    }
    Require(foot.surface==exit.surface && std::hypot(exit.point.x-state.pose.position.x,
        exit.point.z-state.pose.position.z)<.04,"pedestrian did not walk to the predicted landing");
  }
}

void DepartAtRampToe() {
  auto scene=Scene("separate-floor-and-ramp");
  Floor(*scene);
  scene->scene.models.resize(2);
  auto ramp=Identity();
  ramp.model=1;
  scene->scene.placements.push_back(ramp);
  const double grade=std::tan(55*kPi/180);
  Quad(scene->scene.models[1].mesh,{8,0,-16},{8,0,0},{20,12*grade,0},{20,12*grade,-16});
  auto body=Soldier();
  body.dimensions={.9,.8,.9};
  body.character.slopeRadians=70*kPi/180;
  body.character.stepUp=.8;
  PhysicsWorld world(scene);
  const auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
  const auto actor=world.Spawn(Request(body,{7.9,0,-8},2.));
  Require(actor.status==SpawnStatus::Created,"could not stand at the ramp toe");
  for (unsigned i=0;i<4;++i) world.Tick();
  BodyState live;
  CharacterSupport contact;
  Require(world.Read(actor.body,live) && world.ReadCharacterSupport(actor.body,contact) && contact.grounded &&
      live.pose.position.x<8 && contact.point.x>8,"round foot did not touch the ramp uphill of the centre ray");
  auto strict=Request(body,live.pose.position);
  strict.pose=live.pose;
  strict.requiredSurface=contact.surface;
  SetCharacterDepartureBand(strict,contact);
  Require(ResolveGroundEndpoint(mesh,world,strict).reason==GroundReason::NoSupport,
      "a grounded spawn without the requested ramp underneath was accepted");
  const auto start=ResolveWalkingDeparture(mesh,world,actor.body,1.);
  Require(start.reason==GroundReason::None && start.surface==contact.surface,
      "a live pedestrian could not depart from the supported edge of a ramp");
  auto goal=Request(body,{10,2*grade,-8},2.);
  goal.requiredSurface=contact.surface;
  auto route=BeginGroundPath(mesh,start,ResolveGroundEndpoint(mesh,world,goal));
  Require(Run(route).status==GroundPathStatus::Full,"ramp contact did not connect to the uphill corridor");
  SpawnRequest wall;
  wall.body.unit=1777; wall.body.profile=1777; wall.body.dimensions={.1,.2,2};
  wall.mode=SpawnMode::Airborne; wall.pose.position={9.05,2.5,-8};
  Require(world.Spawn(wall).status==SpawnStatus::Created,"ramp capsule obstruction could not be placed");
  Require(ResolveWalkingDeparture(mesh,world,actor.body,1.).reason!=GroundReason::None,
      "the pedestrian was routed through an occupied ramp anchor");
}

void GeometryCases(const BodyDefinition& body) {
  const double height=2*(body.dimensions.x+body.dimensions.y);
  auto floor=Scene("nav-floor"); Floor(*floor);
  ExpectPath(floor,body,{4,0,-8},{28,0,-8},GroundPathStatus::Full,"floor across tile seams");
  auto gap=Scene("nav-disconnected"); Floor(*gap,0,12); Floor(*gap,20,32);
  ExpectPath(gap,body,{4,0,-8},{28,0,-8},GroundPathStatus::Partial,"disconnected islands preserve partial status");
  const double wide=body.profile==1002 ? 6 : 1.5;
  auto narrow=Scene("nav-narrow"); Corridor(*narrow,2*body.dimensions.x-.1);
  ExpectPath(narrow,body,{4,0,-8},{28,0,-8},GroundPathStatus::Partial,"sub-capsule width blocks corridor");
  auto open=Scene("nav-wide"); Corridor(*open,wide);
  ExpectPath(open,body,{4,0,-8},{28,0,-8},GroundPathStatus::Full,"wide corridor admits profile");
  for (const bool fits:{false,true}) {
    auto oblique=Scene("oblique-corridor");
    oblique->bounds={{-8,-10,-32},{40,50,16}};
    Corridor(*oblique,fits ? wide : 2*body.dimensions.x-.1);
    auto& placement=oblique->scene.placements.front();
    const double c=std::cos(kPi/6),s=std::sin(kPi/6);
    placement.transform[0][0]=placement.transform[2][2]=c;
    placement.transform[0][2]=s; placement.transform[2][0]=-s;
    placement.transform[0][3]=16-16*c+8*s; placement.transform[2][3]=-8+16*s+8*c;
    PhysicsWorld world(oblique);
    const auto throat=world.CheckPlacement(Request(body,TransformPoint(placement,{16,0,-8})));
    Require(throat.status==(fits ? SpawnStatus::Created : SpawnStatus::Occupied),
        "oblique passage width disagrees with physical capsule clearance");
    ExpectPath(oblique,body,TransformPoint(placement,{4,0,-8}),TransformPoint(placement,{28,0,-8}),
        fits ? GroundPathStatus::Full : GroundPathStatus::Partial,
        fits ? "oblique corridor across seams admits profile" : "oblique sub-capsule corridor blocks route",{0,0,6,6});
  }
  auto low=Scene("nav-low"); Corridor(*low,wide);
  Box(*low,{12,height-.1,-8-wide*.5},{20,height+.1,-8+wide*.5});
  ExpectPath(low,body,{4,0,-8},{28,0,-8},GroundPathStatus::Partial,"sub-capsule headroom blocks corridor");
  auto high=Scene("nav-high"); Corridor(*high,wide);
  Box(*high,{12,height+.3,-8-wide*.5},{20,height+.5,-8+wide*.5});
  ExpectPath(high,body,{4,0,-8},{28,0,-8},GroundPathStatus::Full,"adequate headroom admits profile");
  for (const bool allowed:{true,false}) {
    const double step=body.character.stepUp+(allowed ? -.10 : .15);
    auto stairs=Scene(allowed ? "nav-step-low" : "nav-step-high");
    Floor(*stairs,0,16); Floor(*stairs,16,32,-16,0,step);
    Quad(stairs->scene.models[0].mesh,{16,0,-16},{16,step,-16},{16,step,0},{16,0,0});
    ExpectPath(stairs,body,{4,0,-8},{28,step,-8},allowed ? GroundPathStatus::Full : GroundPathStatus::Partial,
        allowed ? "step below profile limit" : "step above profile limit");
    const double angle=body.character.slopeRadians+(allowed ? -5*kPi/180 : 5*kPi/180);
    const double top=16*std::tan(angle);
    auto ramp=Scene(allowed ? "nav-slope-low" : "nav-slope-high");
    Floor(*ramp,0,8); Floor(*ramp,24,32,-16,0,top);
    Quad(ramp->scene.models[0].mesh,{8,0,-16},{8,0,0},{24,top,0},{24,top,-16});
    if (allowed&&body.profile==1002) {
      auto coarse=Settings(body); coarse.cellSize=.5;
      const auto mesh=BakeGroundNavigation(ramp,body,{0,0,4,2},coarse);
      PhysicsWorld physics(ramp);
      Require(Route(mesh,physics,body,{4,0,-8},{28,top,-8}).status==GroundPathStatus::Partial,
          "coarse walker ledge-filter regression no longer reproduced");
      std::cout << "DIAGNOSTIC walker_coarse_cs=.5 slope_deg=30 neighbour_range_m=" << 2*.5*std::tan(angle)
          << " climb_m=" << body.character.stepUp << " result=Partial walkable_before_ledges=" << mesh.Report().walkableBeforeLedges
          << " ledge_filtered=" << mesh.Report().ledgeFilteredSpans << '\n';
    }
    ExpectPath(ramp,body,{4,0,-8},{28,top,-8},allowed ? GroundPathStatus::Full : GroundPathStatus::Partial,
        allowed ? "slope below profile limit" : "slope above profile limit");
    if (allowed) {
      const auto mesh=BakeGroundNavigation(ramp,body,{0,0,4,2},Settings(body));
      PhysicsWorld physics(ramp);
      const auto slopeRequest=[&](double x) {
        const double rayY=(x-8)*std::tan(angle);
        auto request=Request(body,{x,rayY,-8});
        // Independent tilted-plane contact geometry, not COM minus halfHeight.
        const double rise=body.dimensions.x*(1/std::cos(angle)-std::cos(angle))+.001/std::cos(angle);
        request.supportMinimumY=rayY-.05; request.supportMaximumY=rayY+rise+.05;
        return request;
      };
      const auto start=ResolveGroundEndpoint(mesh,physics,slopeRequest(12));
      const auto end=ResolveGroundEndpoint(mesh,physics,slopeRequest(20));
      Require(start.reason==GroundReason::None&&end.reason==GroundReason::None,"endpoint on inclined support rejected or projected to another level");
      auto search=BeginGroundPath(mesh,start,end);
      Require(Run(search).status==GroundPathStatus::Full,"inclined endpoints did not connect on the same ramp");
      const auto walker=physics.Spawn(slopeRequest(12));
      Require(walker.status==SpawnStatus::Created,"could not stand the walker on the ramp");
      for (unsigned i=0;i<8;++i) physics.Tick();
      CharacterSupport foot;
      BodyState resting;
      Require(physics.ReadCharacterSupport(walker.body,foot) && foot.grounded && physics.Read(walker.body,resting),
          "walker lost the ramp under its feet");
      auto departure=slopeRequest(12);
      departure.pose=resting.pose;
      departure.requiredSurface=foot.surface;
      SetCharacterDepartureBand(departure,foot);
      Require(ResolveGroundEndpoint(mesh,physics,departure).reason==GroundReason::None,
          "on-foot navigation could not depart from a measured incline");
    }
  }
  if (body.profile==1002) {
    const double top=16*std::tan(34*kPi/180);
    auto near=Scene("nav-walker34deg"); Floor(*near,0,8); Floor(*near,24,32,-16,0,top);
    Quad(near->scene.models[0].mesh,{8,0,-16},{8,0,0},{24,top,0},{24,top,-16});
    ExpectPath(near,body,{4,0,-8},{28,top,-8},GroundPathStatus::Full,"walker34deg near slope limit");
  }
  auto bridge=Scene("nav-bridge"); Floor(*bridge); Floor(*bridge,0,32,-12,-4,8);
  ExpectPath(bridge,body,{4,0,-8},{28,0,-8},GroundPathStatus::Full,"road retained beneath bridge");
  ExpectPath(bridge,body,{4,8,-8},{28,8,-8},GroundPathStatus::Full,"bridge retained above road");
  ExpectPath(bridge,body,{4,0,-8},{28,8,-8},GroundPathStatus::Partial,"disconnected bridge layer is not nearest ground");
  const auto mesh=BakeGroundNavigation(bridge,body,{0,0,4,2},Settings(body));
  PhysicsWorld physics(bridge);
  auto broad=Request(body,{4,0,-8}); broad.supportMinimumY=-.1; broad.supportMaximumY=8.1;
  Require(ResolveGroundEndpoint(mesh,physics,broad).reason==GroundReason::AmbiguousLayer,"broad support band silently chose an overlapping layer");
  auto terrain=Scene("nav-source-terrain"); terrain->scene.placements.clear();
  terrain->terrain.width=8; terrain->terrain.height=4;
  terrain->terrain.cellSize=4; terrain->terrain.heightRatio=1; terrain->terrain.samples.assign(32,0);
  ExpectPath(terrain,body,{4,0,-8},{28,0,-8},GroundPathStatus::Full,"source terrain mesh participates in tiled bake");
  terrain->scene.waterHeight=0;
  {
    PhysicsWorld shore(terrain);
    const auto walker=shore.Spawn(Request(body,{4,0,-8}));
    Require(walker.status==SpawnStatus::Created,"could not place pedestrian at the shoreline");
    for (unsigned tick=0;tick<5;++tick) shore.Tick();
    const auto shoreMesh=BakeGroundNavigation(terrain,body,{0,0,4,2},Settings(body));
    GroundCharacterFollower follower(shore,shoreMesh,walker.body);
    Require(follower.Begin(1,{28,-8,-.1,.1}),"pedestrian rejected a zero-depth destination");
    for (unsigned tick=0;tick<600 && follower.Status()!=FollowStatus::Arrived;++tick) {
      follower.Update(); shore.Tick();
    }
    Require(follower.Status()==FollowStatus::Arrived,"pedestrian stopped on level ground at the waterline");
  }
  for (double depth:{.02,1.}) {
    terrain->scene.waterHeight=depth;
    const auto submerged=BakeGroundNavigation(terrain,body,{0,0,4,2},Settings(body));
    PhysicsWorld wet(terrain);
    Require(ResolveGroundEndpoint(submerged,wet,Request(body,{4,0,-8})).reason==GroundReason::NoPolygon,
        "ground navigation silently routed through submerged terrain");
  }
}

void CrossWaterChannel() {
  auto scene=Scene("pedestrian-channel");
  auto& terrain=scene->terrain;
  terrain.width=8; terrain.height=4; terrain.cellSize=4; terrain.heightRatio=.25;
  for (unsigned row=0;row<terrain.height;++row)
    terrain.samples.insert(terrain.samples.end(),{4,4,3,1,0,1,3,4});
  scene->scene.placements.clear();
  scene->scene.waterHeight=3;
  const Point3 nearBank{4,4,-8},farBank{28,4,-8};
  auto body=Soldier();
  ExpectPath(scene,body,nearBank,farBank,GroundPathStatus::Partial,"dry walker stops at the channel");
  body.swim.enabled=true;
  ExpectPath(scene,body,nearBank,farBank,GroundPathStatus::Full,"swimmer crosses between dry banks");
  scene->scene.placements.push_back(Identity());
  Box(*scene,{15,0,-10},{17,6,-6});
  {
    const auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
    PhysicsWorld world(scene);
    const auto spawn=world.Spawn(Request(body,farBank));
    Require(spawn.status==SpawnStatus::Created,"could not place swimmer on the bank");
    for (unsigned i=0;i<5;++i) world.Tick();
    GroundCharacterFollower follower(world,mesh,spawn.body);
    Require(follower.Begin(1,{nearBank.x,nearBank.z,3.85,4.15}),"swimmer could not start the return crossing");
    unsigned swimmingTicks=0;
    for (unsigned i=0;i<1000 && follower.Status()!=FollowStatus::Arrived;++i) {
      follower.Update(); world.Tick();
      bool swimming=false;
      Require(world.ReadSwimming(spawn.body,swimming),"swimmer disappeared during crossing");
      if (swimming && ++swimmingTicks==50)
        Require(follower.Begin(2,{nearBank.x,nearBank.z,3.85,4.15}),"could not replan from the water surface");
    }
    CharacterSupport support;
    Require(follower.Status()==FollowStatus::Arrived && swimmingTicks>=50 &&
        world.ReadCharacterSupport(spawn.body,support) && support.grounded,
        "follower did not swim through the channel and finish on the opposite bank");
    auto dry=body; dry.swim.enabled=false;
    Require(!mesh.Covers(dry,{0,0,4,2},Settings(dry)),"non-swimmer reused a swimming corridor");
    std::cout<<"PASS swimmer rounded obstruction, replanned afloat and landed, swimming_ticks="<<swimmingTicks<<'\n';
  }
  Box(*scene,{15,3.05,-16},{17,12,0});
  ExpectPath(scene,body,nearBank,farBank,GroundPathStatus::Partial,"low clearance blocks a surface swimmer");
}

void SwimOntoSteepBank() {
  auto scene=Scene("walkable-steep-bank");
  auto& terrain=scene->terrain;
  terrain.width=8; terrain.height=4; terrain.cellSize=4; terrain.heightRatio=.25;
  for (unsigned row=0;row<terrain.height;++row)
    terrain.samples.insert(terrain.samples.end(),{0,0,0,0,6,12,12,0});
  scene->scene.placements.clear();
  scene->scene.waterHeight=5;
  PhysicsWorld world(scene);
  auto body=Soldier();
  body.dimensions={1,0,1};
  body.character={10,100,70*kPi/180,1.,0.};
  body.swim.enabled=true; body.swim.speed=5; body.swim.acceleration=5;
  SpawnRequest request;
  request.body=body; request.mode=SpawnMode::Airborne; request.pose.position={10,4.94,-8};
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"steep shore swimmer spawn failed");
  BodyState state;
  CharacterSupport support;
  bool swimming=true;
  for (unsigned tick=0;tick<600;++tick) {
    Require(world.Read(spawn.body,state) && world.ReadSwimming(spawn.body,swimming),"shore swimmer disappeared");
    const double up=swimming ? std::clamp((4.95-state.pose.position.y)*4.,-4.,4.) : 0.;
    Require(world.MoveCharacter(spawn.body,{1,up,0}),"slow shore input rejected");
    world.Tick();
    if (state.pose.position.x>=16 && !swimming) break;
  }
  if (state.pose.position.x<16) std::cerr<<"steep bank x="<<state.pose.position.x<<" y="<<state.pose.position.y
      <<" swimming="<<swimming<<" support="<<(world.ReadCharacterSupport(spawn.body,support) && support.grounded)
      <<" up="<<support.normal.y<<'\n';
  Require(state.pose.position.x>=16 && !swimming && world.ReadCharacterSupport(spawn.body,support) && support.grounded,
      "swimmer could not climb a walkable bank under slow horizontal input");
}

void FailureAndLifetimeCases() {
  const auto body=Soldier(); auto definition=Scene("nav-contract"); Floor(*definition);
  const auto settings=Settings(body);
  {
    PhysicsWorld physics(definition);
    auto mesh=BakeGroundNavigation(definition,body,{0,0,4,2},settings);
    const auto firstHash=mesh.Report().contentHash;
    auto repeated=BakeGroundNavigation(definition,body,{0,0,4,2},settings);
    Require(firstHash==repeated.Report().contentHash,"repeated bake changed deterministic content");
    const auto a=Route(mesh,physics,body,{4,0,-8},{28,0,-8},{},1);
    const auto b=Route(mesh,physics,body,{4,0,-8},{28,0,-8},{},256);
    Require(a.status==GroundPathStatus::Full&&a.corridor==b.corridor&&a.expansions==b.expansions&&a.corners.size()==b.corners.size(),
        "slicing changed completed search");
    for (std::size_t i=0;i<a.corners.size();++i)
      Require(a.corners[i].x==b.corners[i].x&&a.corners[i].y==b.corners[i].y&&a.corners[i].z==b.corners[i].z,"slicing changed corner geometry");
    auto out=Request(body,{-1,0,-8});
    Require(ResolveGroundEndpoint(mesh,physics,out).reason==GroundReason::OutOfBounds,"out-of-bounds endpoint was projected into world");
    auto air=Request(body,{4,10,-8});
    Require(ResolveGroundEndpoint(mesh,physics,air).reason==GroundReason::NoSupport,"unsupported endpoint snapped ten metres to floor");
    auto changed=Request(body,{4,0,-8}); changed.body.dimensions.x=changed.body.dimensions.z=.4;
    Require(ResolveGroundEndpoint(mesh,physics,changed).reason==GroundReason::InvalidProfile,"changed capsule reused wrong clearance mesh");
    auto copy=std::make_shared<WorldDefinition>(*definition); PhysicsWorld different(copy);
    Require(ResolveGroundEndpoint(mesh,different,Request(body,{4,0,-8})).reason==GroundReason::IdentityMismatch,"different physics world identity accepted");
    const auto from=ResolveGroundEndpoint(mesh,physics,Request(body,{4,0,-8}));
    const auto to=ResolveGroundEndpoint(mesh,physics,Request(body,{28,0,-8}));
    auto mismatch=BeginGroundPath(repeated,from,to);
    Require(Run(mismatch).reason==GroundReason::IdentityMismatch,"foreign polygon references accepted");
    Require(mesh.Report().nativeReferenceBytes==8&&from.polygon>(std::numeric_limits<std::uint32_t>::max)(),
        "native 64-bit references were narrowed or Detour ABI changed");
    // Pinned DT_POLYREF64 uses16 salt/28 tile/20 polygon bits. These are
    // invalid native references, not an overflow of the public uint64 type.
    auto invalidReference=from; invalidReference.polygon^=std::uint64_t(1)<<63;
    auto badSalt=BeginGroundPath(mesh,invalidReference,to);
    Require(Run(badSalt).reason==GroundReason::InvalidInput,"changed native reference salt accepted");
    invalidReference=from; invalidReference.polygon|=std::uint64_t(1)<<47;
    auto badTile=BeginGroundPath(mesh,invalidReference,to);
    Require(Run(badTile).reason==GroundReason::InvalidInput,"out-of-capacity native tile reference accepted");
    invalidReference=from; invalidReference.polygon=0;
    auto nullReference=BeginGroundPath(mesh,invalidReference,to);
    Require(Run(nullReference).reason==GroundReason::InvalidInput,"null polygon reference accepted");
    auto changedPoint=from; changedPoint.point.x=28;
    auto wrongPoint=BeginGroundPath(mesh,changedPoint,to);
    Require(Run(wrongPoint).reason==GroundReason::InvalidInput,"endpoint coordinate no longer belongs to its polygon");
    changedPoint=from; changedPoint.point.y+=1;
    auto wrongHeight=BeginGroundPath(mesh,changedPoint,to);
    Require(Run(wrongHeight).reason==GroundReason::InvalidInput,"endpoint height no longer belongs to its polygon");
    GroundQueryLimits limits;
    limits.maximumExpansions=1;
    Require(Route(mesh,physics,body,{4,0,-8},{28,0,-8},limits).reason==GroundReason::WorkBudget,"query expansion limit became an unreachable result");
    limits={}; limits.nodes=4;
    Require(Route(mesh,physics,body,{4,0,-8},{28,0,-8},limits).reason==GroundReason::NodeCapacity,"native node exhaustion became full/partial success");
    limits={}; limits.pathEntries=1;
    Require(Route(mesh,physics,body,{4,0,-8},{28,0,-8},limits).reason==GroundReason::PathCapacity,"native path truncation became success");
    limits={}; limits.allocationBytes=16;
    const auto before=ReadGroundNavigationMemory().refusedAllocations;
    Require(Route(mesh,physics,body,{4,0,-8},{28,0,-8},limits).reason==GroundReason::AllocationCapacity,"query allocation limit was not enforced");
    Require(ReadGroundNavigationMemory().refusedAllocations>before,"allocation cap did not reach the actual callback");
    auto sector=BakeGroundNavigation(definition,body,{0,0,2,2},settings);
    Require(ResolveGroundEndpoint(sector,physics,Request(body,{28,0,-8})).reason==GroundReason::UnknownCoverage,"sector boundary was treated as world reachability");
    // A search keeps the actual mesh/budget alive after its public owner moves.
    auto retained=BeginGroundPath(mesh,from,to);
    mesh=std::move(repeated);
    Require(Run(retained).status==GroundPathStatus::Full,"search lost mesh or allocation owner lifetime");
  }
  EmptyMemory();
  auto scratch=settings; scratch.scratchBytes=16;
  const auto before=ReadGroundNavigationMemory().refusedAllocations;
  ExpectBakeFailure(GroundReason::AllocationCapacity,[&] { BakeGroundNavigation(definition,body,{0,0,4,2},scratch); },"scratch allocation cap not enforced");
  Require(ReadGroundNavigationMemory().refusedAllocations>before,"scratch cap did not refuse native allocation"); EmptyMemory();
  auto resident=settings; resident.residentBytes=16;
  ExpectBakeFailure(GroundReason::AllocationCapacity,[&] { BakeGroundNavigation(definition,body,{0,0,4,2},resident); },"resident allocation cap not enforced"); EmptyMemory();
  auto work=settings; work.maximumTriangleVisits=1;
  ExpectBakeFailure(GroundReason::TriangleBudget,[&] { BakeGroundNavigation(definition,body,{0,0,4,2},work); },"triangle budget not enforced"); EmptyMemory();
  {
    auto distant=std::make_shared<WorldDefinition>(*definition);
    auto placement=Identity();
    placement.transform[0][3]=1e7-32;
    distant->scene.placements.push_back(placement);
    const GroundTileRect area{0,0,1,1};
    const auto original=BakeGroundNavigation(definition,body,area,settings);
    const auto withDistant=BakeGroundNavigation(distant,body,area,settings);
    Require(withDistant.Report().contentHash==original.Report().contentHash &&
        withDistant.Report().sourceTriangles==2*original.Report().sourceTriangles,
        "off-sector placement changed the tile or disappeared from the source inventory");
    auto invalid=std::make_shared<WorldDefinition>(*distant);
    invalid->scene.placements.back().transform[0][3]+=1;
    ExpectBakeFailure(GroundReason::InvalidInput,[&]{BakeGroundNavigation(invalid,body,area,settings);},
        "invalid transformed vertex outside the sector was skipped");
  }
  auto spans=settings; spans.maximumSpansPerTile=1;
  ExpectBakeFailure(GroundReason::SpanCapacity,[&] { BakeGroundNavigation(definition,body,{0,0,4,2},spans); },"span budget not enforced"); EmptyMemory();
  auto tiles=settings; tiles.maximumTiles=1;
  ExpectBakeFailure(GroundReason::TileCapacity,[&] { BakeGroundNavigation(definition,body,{0,0,4,2},tiles); },"tile work cap not enforced"); EmptyMemory();
  {
    const auto base=BakeGroundNavigation(definition,body,{0,0,1,2},settings);
    const auto local=BakeGroundNavigation(definition,body,{0,0,4,2},settings);
    const auto wrong=BakeGroundNavigation(definition,Walker(),{0,0,4,2},Settings(Walker()));
    PhysicsWorld world(definition);
    const auto spawn=world.Spawn(Request(body,{4,0,-8}));
    Require(spawn.status==SpawnStatus::Created,"missing sector fallback start");
    world.Tick();
    const GroundDestination goal{28,-8,-.15,.15};
    {
      GroundCharacterFollower follower(world,base,spawn.body,&local);
      Require(follower.Begin(1,goal)&&follower.Update()==FollowStatus::Moving,
          "a loaded local sector did not cover a missing endpoint");
    }
    GroundCharacterFollower misconfigured(world,base,spawn.body,&wrong);
    Require(!misconfigured.Begin(1,goal)&&misconfigured.Reason()==GroundReason::InvalidProfile,
        "missing base coverage masked a mismatched local profile");
  }
  EmptyMemory();
  {
    auto large=std::make_shared<WorldDefinition>(*definition);
    large->bounds.minimum.z=-2048; large->bounds.maximum.x=2048;
    const auto sector=BakeGroundNavigation(large,body,{0,254,4,2},settings);
    PhysicsWorld physics(large);
    const auto a=ResolveGroundEndpoint(sector,physics,Request(body,{4,0,-8}));
    const auto b=ResolveGroundEndpoint(sector,physics,Request(body,{28,0,-8}));
    Require(!sector.Report().fullWorldCoverage&&sector.Report().tiles==8&&
        a.reason==GroundReason::None&&b.reason==GroundReason::None,"small resident sector lost its world coordinates");
    auto search=BeginGroundPath(sector,a,b);
    Require(Run(search).status==GroundPathStatus::Full,"local route failed in a world with more than 8192 possible tiles");
    Require(ResolveGroundEndpoint(sector,physics,Request(body,{400,0,-8})).reason==GroundReason::UnknownCoverage,
        "unloaded world region was treated as navigable");
    ExpectBakeFailure(GroundReason::TileCapacity,[&] { BakeGroundNavigation(large,body,{0,0,256,256},settings); },
        "expanded world coordinates bypassed the resident tile limit");
  }
  EmptyMemory();
  auto dynamic=std::make_shared<WorldDefinition>(*definition); dynamic->scene.placements[0].kinematic=true;
  ExpectBakeFailure(GroundReason::DynamicGeometryUnsupported,[&] { BakeGroundNavigation(dynamic,body,{0,0,4,2},settings); },"kinematic geometry silently frozen"); EmptyMemory();
  {
    auto dock=Scene("nav-live-gate"); Floor(*dock); Floor(*dock,0,32,-16,0,16);
    const Pose pose{{16,1.5,-8},{}};
    dock->boxSurfaces.push_back({pose,{.25,1.5,7.9}});
    const Pose overhead{{16,17.5,-8},{}};
    dock->boxSurfaces.push_back({overhead,{0,1.5,7.9}});
    PhysicsWorld physics(dock);
    const auto closed=physics.Capture();
    const GroundTileRect area{0,0,4,2};
    const auto bake=[&]{return BakeGroundNavigation(dock,body,area,settings,{},nullptr,&physics);};
    const auto path=[&](const GroundNavMesh& m){return Route(m,physics,body,{4,0,-8},{28,0,-8}).status;};
    const auto blocked=bake();
    GroundBake pending(dock,body,area,settings,nullptr,&physics);
    Require(!pending.Advance(3),"gate sector finished before its snapshot");
    const auto saved=pending.Checkpoint();
    Require(path(blocked)==GroundPathStatus::Partial && blocked.Covers(body,area,settings,&physics),
        "closed native door admitted a path");
    const auto upperRoad=Route(blocked,physics,body,{4,16,-8},{28,16,-8});
    Require(upperRoad.status==GroundPathStatus::Full,"upper road was closed before its gate moved");
    Require(physics.TryResizeSurfaces({{physics.SurfaceForBox(1),overhead,{.25,1.5,7.9}}}),"overhead gate refused motion");
    physics.Tick();
    const auto nearGate=Route(blocked,physics,body,{4,0,-8},{12,0,-8});
    Require(blocked.Match(body,area,settings,&physics)==GroundSectorMatch::ObstaclesMoved &&
        blocked.PathClearOfMovedSurfaces(nearGate,physics) && !blocked.PathClearOfMovedSurfaces(upperRoad,physics),
        "upper gate did not distinguish the two road levels");
    Require(physics.TryResizeSurfaces({{physics.SurfaceForBox(0),pose,{0,1.5,7.9}}}),"gate could not retract");
    physics.Tick();
    Require(!blocked.Covers(body,area,settings,&physics),"closed gate cache survived opening");
    GroundBake resumed(dock,body,saved,nullptr,physics);
    Require(resumed.Report().tiles==3 && resumed.Advance(5) && pending.Advance(5),"lost partial gate bake");
    const auto restored=resumed.TakeMesh(),original=pending.TakeMesh();
    Require(restored.Report().contentHash==original.Report().contentHash && !restored.Covers(body,area,settings,&physics),
        "reloaded bake mixed the closed door and the open door");
    const auto opened=bake();
    const auto throughGate=Route(opened,physics,body,{4,0,-8},{28,0,-8});
    Require(path(opened)==GroundPathStatus::Full && opened.Covers(body,area,settings,&physics),
        "open native door blocked the floor");
    Require(physics.Restore(closed) && !opened.Covers(body,area,settings,&physics) && blocked.Covers(body,area,settings,&physics),
        "restored gate did not invalidate the open corridor");
    Require(!opened.PathClearOfMovedSurfaces(throughGate,physics),"route accepted a gate that closed during planning");
  }
  EmptyMemory();
  auto tall=std::make_shared<WorldDefinition>(*definition); Floor(*tall,0,32,-16,0,500);
  ExpectBakeFailure(GroundReason::UnsupportedVerticalRange,[&] { BakeGroundNavigation(tall,body,{0,0,4,2},settings); },"vertical span range silently clamped"); EmptyMemory();
  auto occupied=Scene("nav-occupied"); Floor(*occupied); Box(*occupied,{12,0,-10},{20,5,-6});
  {
    PhysicsWorld physics(occupied); const auto mesh=BakeGroundNavigation(occupied,body,{0,0,4,2},settings);
    // A triangle mesh is a boundary, not a filled solid-volume test. The old
    // center point lies strictly inside that shell without touching a wall.
    // Preserve its actual result for diagnosis, but do not call it occupied.
    const auto interiorRequest=Request(body,{16,0,-8});
    const auto interiorPlacement=physics.CheckPlacement(interiorRequest);
    const auto interior=ResolveGroundEndpoint(mesh,physics,interiorRequest);
    std::cout << "DIAGNOSTIC hollow_mesh_interior physical_status=" << int(interiorPlacement.status)
              << " endpoint_reason=" << GroundReasonName(interior.reason) << " occupied_witness=0\n";
    // Center ray is outside the box; radius.35 overlaps its x12 wall by.25m.
    // This is a boundary-intersection witness independent of mesh interior rules.
    const auto wall=ResolveGroundEndpoint(mesh,physics,Request(body,{11.9,0,-8}));
    if (wall.reason!=GroundReason::Occupied)
      std::cerr << "wall-side endpoint reason=" << GroundReasonName(wall.reason) << '\n';
    Require(wall.reason==GroundReason::Occupied && !wall.blockingUnit,"wall-intersecting endpoint lost its static obstruction");
    auto neighbour=body;
    ++neighbour.unit;
    const Point3 shared{5,0,-8};
    const auto parked=physics.Spawn(Request(neighbour,shared));
    Require(parked.status==SpawnStatus::Created,"occupied endpoint fixture spawn failed");
    const auto waiting=ResolveGroundEndpoint(mesh,physics,Request(body,shared));
    Require(waiting.reason==GroundReason::Occupied && waiting.blockingUnit==neighbour.unit,
        "a waiting patrol could not identify the unit occupying its destination");
    Require(physics.Remove(parked.body) && ResolveGroundEndpoint(mesh,physics,Request(body,shared)).reason==GroundReason::None,
        "destination remained occupied after the neighbour left");
  }
  EmptyMemory();
}
void PhysicalFollowerCases() {
  const auto body=Soldier();
  for (bool mesh:{false,true}) {
    auto ridge=Scene("walking-over-crease");
    // The diagonal joins two 38.3 degree faces. On its far side a capsule
    // may still carry the contact normal of the face it just crossed.
    LegacyTerrain land{2,2,10.,.025,{80,50,50,40}};
    if (mesh) ridge->scene.models.front().mesh=BuildTerrainMesh(land,{0,0,1,1});
    else ridge->terrain=land;
    PhysicsWorld world(ridge);
    const auto walker=world.Spawn(Request(body,{6.25,13.8,-6.05},.5));
    BodyState state;
    Require(walker.status==SpawnStatus::Created && world.Read(walker.body,state),"could not place walker across crease");
    CharacterSupport foot;
    foot.grounded=true;
    foot.point={6,14,-6};
    double floor=0;
    Require(world.SampleDriveSurface(5.99,-6.,13.,15.,floor,&foot.surface,0,false,0,nullptr,&foot.normal) &&
        foot.normal.y>std::cos(body.character.slopeRadians),"failed to identify the upstream walking face");
    Require(HasWalkingApproach(world,walker.body,state,foot,{9,0,-7.15}),
        "support witness on the previous face caused a false drop");
  }
  {
    auto porch=Scene("walking-floor-inside-roof");
    Floor(*porch);
    Box(*porch,{4,2.5,-12},{12,3.1,-4});
    PhysicsWorld world(porch);
    auto placement=Request(body,{8,0,-8});
    placement.supportMaximumY=2.9;
    double floor=0;
    Require(world.SampleWalkingFloor(8,-8,-1,2.9,body.character.slopeRadians,floor) && std::abs(floor)<.001,
        "marker inside a roof selected its underside as a walking floor");
    Require(world.SelectGroundLayer(placement,false) && world.Spawn(placement).status==SpawnStatus::Created,
        "pedestrian could not spawn on the floor under the canopy");
  }
  {
    auto quay=Scene("walking-braking-distance");
    Floor(*quay,0,8,-16,0,1);
    Floor(*quay,8,32,-16,0,-2);
    PhysicsWorld pier(quay);
    const auto walker=pier.Spawn(Request(body,{6,1,-8}));
    Require(walker.status==SpawnStatus::Created,"pedestrian on pier could not spawn");
    bool braked=false;
    for (unsigned tick=0;tick<100;++tick) {
      pier.Tick();
      BodyState at;
      CharacterSupport foot;
      Require(pier.Read(walker.body,at) && pier.ReadCharacterSupport(walker.body,foot) && foot.grounded,
          "pedestrian left the pier while braking");
      braked|=!HasWalkingApproach(pier,walker.body,at,foot,{12,1,-8});
      Require(pier.MoveCharacter(walker.body,braked ? Point3{} : Point3{body.character.speed,0,0}),"pier drive refused");
      if (tick==99) Require(braked && at.pose.position.x>6.5 && at.pose.position.x<8 &&
          std::abs(at.linearVelocity.x)<.01,"pedestrian failed to stop on supported ground before the drop");
    }
  }
  auto scene=Scene("physical-corner");
  Floor(*scene);
  Box(*scene,{12,0,-11},{18,4,-5});
  auto mesh=BakeGroundNavigation(scene,body,{0,0,4,2},Settings(body));
  PhysicsWorld world(scene);
  const auto moving=world.Spawn(Request(body,{4,0,-8}));
  Require(moving.status==SpawnStatus::Created,"corner test could not place character");
  world.Tick();
  GroundCharacterFollower follow(world,mesh,moving.body);
  const GroundDestination goal{27,-8,-.1,.1};
  Require(follow.Begin(1,goal)&&!follow.Begin(1,goal),"expected monotonic movement command numbers");
  bool passedBesideWall=false;
  for (unsigned i=0;i<800;++i) {
    const auto status=follow.Update();
    Require(follow.Update()==status,"duplicate update changed follower status");
    BodyState state;
    Require(world.Read(moving.body,state),"corner test lost character");
    if (state.pose.position.x>12&&state.pose.position.x<18) {
      Require(state.pose.position.z<=-11.34||state.pose.position.z>=-4.66,"character crossed the corner obstacle");
      passedBesideWall=true;
    }
    if (status==FollowStatus::Arrived) break;
    Require(status==FollowStatus::Planning||status==FollowStatus::Moving,"corner route stalled");
    world.Tick();
  }
  Require(passedBesideWall&&follow.Status()==FollowStatus::Arrived,"character failed to round the obstacle");
  Require(follow.Begin(2,{4,-8,-.1,.1}),"replacement route failed");
  follow.Update();
  const auto snapshot=world.Capture();
  Require(world.Restore(snapshot),"restore for stale handle failed");
  Require(follow.Update()==FollowStatus::Rejected,"stale follower rebound to a restored unit");

  auto clear=Scene("physical-blocker");
  Floor(*clear);
  auto flat=BakeGroundNavigation(clear,body,{0,0,4,2},Settings(body));
  PhysicsWorld traffic(clear);
  auto slow=body;
  slow.character.speed=1;
  const auto walker=traffic.Spawn(Request(slow,{4,0,-8}));
  auto blockerBody=body;
  blockerBody.unit++;
  const auto blocker=traffic.Spawn(Request(blockerBody,{8,0,-8}));
  Require(blocker.status==SpawnStatus::Created&&walker.status==SpawnStatus::Created,"traffic setup failed");
  traffic.Tick();
  GroundCharacterFollower queue(traffic,flat,walker.body);
  Require(queue.Begin(1,goal),"traffic route refused");
  for (unsigned i=0;i<320&&queue.Update()!=FollowStatus::Stalled;++i) traffic.Tick();
  Require(queue.Status()==FollowStatus::Stalled,"permanently blocked character did not report stall");
  Require(!queue.Retry(2),"retry accepted foreign command");
  Require(traffic.Remove(blocker.body)&&queue.Retry(1),"route retry after blockage failed");
  for (unsigned i=0;i<1000&&queue.Update()!=FollowStatus::Arrived;++i) traffic.Tick();
  Require(queue.Status()==FollowStatus::Arrived,"cleared passage did not lead to arrival");
  std::cout << "PASS physical follower corner, blocked passage, retry, arrival and stale handle\n";
}
void NarrowPassage(const BodyDefinition& body,bool fits) {
  const double radius=body.dimensions.x;
  const double width=fits ? (body.profile==1001 ? .76 : 4.10) : 2*radius-.05;
  auto scene=Scene("local-detail-passage");
  scene->bounds={{0,-10,-8},{16,20,8}};
  Floor(*scene,0,16,-8,8);
  Box(*scene,{6,0,-8},{10,10,-width*.5});
  Box(*scene,{6,0,width*.5},{10,10,8});
  const auto base=BakeGroundNavigation(scene,body,{0,0,2,2},Settings(body));
  auto fine=Settings(body);
  fine.tileSize=4; fine.cellSize=body.profile==1001 ? .01 : .03125;
  const auto detail=BakeGroundNavigation(scene,body,{0,1,4,2},fine);
  PhysicsWorld world(scene);
  const auto throat=world.CheckPlacement(Request(body,{8,0,0}));
  Require(throat.status==(fits ? SpawnStatus::Created : SpawnStatus::Occupied),"wrong physical clearance at throat");
  const auto coarse=Route(base,world,body,{3,0,0},{13,0,0});
  Require(coarse.status==GroundPathStatus::Partial,"coarse fixture must exercise the local route search");
  const auto spawned=world.Spawn(Request(body,{3,0,0}));
  Require(spawned.status==SpawnStatus::Created,"narrow passage start did not spawn");
  world.Tick();
  GroundCharacterFollower follower(world,base,spawned.body,&detail);
  Require(follower.Begin(1,{13,0,-.08,.08}),"could not begin narrow passage route");
  bool crossed=false;
  double lastX=3;
  for (unsigned i=0;i<350;++i) {
    const auto status=follower.Update();
    BodyState state; CharacterSupport support;
    Require(world.Read(spawned.body,state)&&world.ReadCharacterSupport(spawned.body,support)&&support.grounded,
        "lost physical support in the narrow passage");
    const auto& p=state.pose.position;
    Require(std::abs(p.x-lastX)<=body.character.speed*PhysicsWorld::TickSeconds+.001,
        "character jumped along the passage");
    if (p.x>=6&&p.x<=10) {
      Require(std::abs(p.z)+radius<=width*.5+.001,"character clipped the passage wall");
      crossed=true;
    }
    lastX=p.x;
    if (status==FollowStatus::Arrived || status==FollowStatus::Partial) break;
    Require(status==FollowStatus::Planning || status==FollowStatus::Moving,"narrow route stalled or was rejected");
    world.Tick();
  }
  Require(fits ? (crossed&&follower.Status()==FollowStatus::Arrived) :
      (!crossed&&lastX==3&&follower.Status()==FollowStatus::Partial),"local path disagreed with physical clearance");
  std::cout<<"PASS local passage profile="<<body.profile<<" width="<<width<<" traversed="<<crossed
      <<" fine_scratch_bytes="<<detail.Report().scratchPeakBytes<<'\n';
}
void AllocatorProof() {
  auto definition=Scene("nav-allocation-proof"); Floor(*definition);
  const auto body=Soldier(); const auto settings=Settings(body);
  const auto rollbackBefore=ReadGroundNavigationMemory().rolledBackAllocations;
  unsigned failedBake=0,failedQuery=0;
  {
    const auto reference=BakeGroundNavigation(definition,body,{0,0,4,2},settings);
    const auto baseline=ReadGroundNavigationMemory();
    const auto sameMemory=[&] {
      const auto now=ReadGroundNavigationMemory();
      Require(now.scratchBytes==baseline.scratchBytes&&now.residentBytes==baseline.residentBytes&&
          now.queryBytes==baseline.queryBytes&&now.trackedAllocations==baseline.trackedAllocations,
          "cap sweep leaked, freed another owner's storage, or retained a stack allocation owner");
    };
    for (unsigned kind=0;kind<2;++kind) for (unsigned fraction=0;fraction<=24;++fraction) {
      auto limited=settings;
      const std::size_t cap=(std::max)(std::size_t(1),
          (kind==0 ? reference.Report().scratchPeakBytes : reference.Report().residentBytes)*fraction/24);
      if (kind==0) limited.scratchBytes=cap; else limited.residentBytes=cap;
      try {
        auto attempt=BakeGroundNavigation(definition,body,{0,0,4,2},limited);
        Require(attempt.Report().contentHash==reference.Report().contentHash,"memory cap changed a successful bake's content");
      } catch (const GroundNavigationError& error) {
        Require(error.Reason()==GroundReason::AllocationCapacity,"cap sweep returned a different failure class");
        ++failedBake;
      }
      sameMemory();
    }
    PhysicsWorld physics(definition);
    const auto start=ResolveGroundEndpoint(reference,physics,Request(body,{4,0,-8}));
    const auto goal=ResolveGroundEndpoint(reference,physics,Request(body,{28,0,-8}));
    Require(start.reason==GroundReason::None&&goal.reason==GroundReason::None,"allocation proof endpoints missing");
    for (std::size_t cap=16;cap<=1024u*1024u+16;cap+=16384) {
      {
        GroundQueryLimits limits; limits.allocationBytes=cap;
        auto search=BeginGroundPath(reference,start,goal,limits);
        const auto result=Run(search,1);
        if (result.status==GroundPathStatus::Rejected) {
          Require(result.reason==GroundReason::AllocationCapacity,"query cap sweep returned a different failure class");
          ++failedQuery;
        } else Require(result.status==GroundPathStatus::Full,"successful query cap sweep changed reachability");
      }
      sameMemory();
    }
  }
  EmptyMemory();
  Require(failedBake>20&&failedQuery>10,"cap sweep did not exercise enough real allocation failures");
  Require(ReadGroundNavigationMemory().rolledBackAllocations>rollbackBefore,
      "cap sweep never reached a native constructor's orphan-allocation unwind path");
  std::cout << "PASS allocator-proof failed_bakes=" << failedBake << " failed_queries=" << failedQuery
      << " orphan_blocks_reclaimed=" << ReadGroundNavigationMemory().rolledBackAllocations-rollbackBefore << '\n';
}
} // namespace

int main(int argc,char** argv) {
  try {
    static_assert(sizeof(void*) == RR2NW_POINTER_BYTES, "unexpected target ABI");
    if (argc==3 && std::string(argv[1])=="--traffic-terrain") {
      Require(*argv[2]!=0,"missing levels directory");
      TrafficTerrain(argv[2]);
      return EXIT_SUCCESS;
    }
    Require(argc==1||(argc==2&&std::string(argv[1])=="--allocator-proof"),
        "expected no arguments, --allocator-proof or --traffic-terrain <levels>");
    EmptyMemory();
    AllocatorProof();
    if (argc==2) {
      std::cout << "ground-navigation allocator-proof PASS checks=" << checks << " geometry_matrix=not_run\n";
      return EXIT_SUCCESS;
    }
    OccupiedFollowingSlot(false); OccupiedFollowingSlot(true);
    DepartAtRampToe(); EmptyMemory();
    DepartFromNarrowEdge(); EmptyMemory();
    DepartNearEndOfGrade(); EmptyMemory();
    DepartBelowOverhang(); EmptyMemory();
    GeometryCases(Soldier()); EmptyMemory();
    GeometryCases(Walker()); EmptyMemory();
    CrossWaterChannel(); EmptyMemory();
    SwimOntoSteepBank(); EmptyMemory();
    FailureAndLifetimeCases(); EmptyMemory();
    PhysicalFollowerCases(); EmptyMemory();
    WheeledDeckJoint(); EmptyMemory();
    VehicleDeckLayers(false); VehicleDeckLayers(true); EmptyMemory();
    VehicleDepartureJoint(); VehicleDepartureLayers(false); VehicleDepartureLayers(true); EmptyMemory();
    ChassisWallDetour(MotionKind::Wheeled); ChassisWallDetour(MotionKind::Tracked); EmptyMemory();
    ChassisWallDetour(MotionKind::Wheeled,true); ChassisWallDetour(MotionKind::Tracked,true); EmptyMemory();
    ChassisRouteChoice(MotionKind::Wheeled); ChassisRouteChoice(MotionKind::Tracked); EmptyMemory();
    WalkerChecksDeparture(); WalkerWallStep(false); WalkerWallStep(true);
    AvoidSteepBankAtDeparture();
    DividedGroundOrder(MotionKind::Character);
    for (const auto motion:{MotionKind::Wheeled,MotionKind::Tracked,MotionKind::Drum}) {
      VehicleArrivalArea(motion);
      DividedGroundOrder(motion);
      DriveOverRoadCrest(motion);
    }
    TurnAwayFromRearDrop();
    for (double side:{-1.,1.}) for (bool authored:{false,true})
      for (auto space:{BendSpace::RearWall,BendSpace::FrontWall,BendSpace::OutsideEdge})
        LongCrossingTurn(side,space,authored);
    DoubleSidedDeck();
    TrackAtDeckEdge(false);
    TrackAtDeckEdge(true);
    for (bool authored:{false,true}) {
      TyreWidthOnBridge(false,authored);
      TyreWidthOnBridge(true,authored);
    }
    LeaveSteepContact();
    for (double side:{-1.,1.}) {
      DriveAcrossBank(side,2.5);
      DriveAcrossBank(side,9.);
    }
    DriveAlongBevel(MotionKind::Wheeled);
    DriveAlongBevel(MotionKind::Tracked);
    DriveAlongBevel(MotionKind::Wheeled,true);
    for (double direction:{-1.,1.}) CheckArrivalClearance(direction);
    FitArrivalBeforeWall();
    DriveAroundBankCorner(false); DriveAroundBankCorner(true);
    FitThroughMarkerAtQuayEdge(false); FitThroughMarkerAtQuayEdge(true);
    TurnAlongQuay();
    for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
      VehicleCrossing(kind,false); VehicleCrossing(kind,true);
      VehicleCrossing(kind,false,true);
      VehicleCrossing(kind,false,false,true); VehicleCrossing(kind,true,false,true);
      ParkBesideWall(kind,true);
      ParkBesideWall(kind,false);
    }
    WalkerSideStepAtEdge(false); WalkerSideStepAtEdge(true);
    WalkerLeavesOccupiedTurningCircle(true);
    WalkerLeavesOccupiedTurningCircle(false);
    for (double yaw:{.38,-.38}) {
      DepartAlongNarrowDeck(yaw,false);
      DepartAlongNarrowDeck(yaw,true);
    }
    for (double yaw:{kPi-.12,kPi,kPi+.12}) DepartAlongNarrowDeck(yaw,false);
    for (double yaw:{kPi-.35,kPi+.35}) DepartAlongNarrowDeck(yaw,false,true);
    for (double side:{-1.,1.}) {
      FollowDeckBend(side,true);
      FollowDeckBend(side,false);
    }
    BackRoundPost(1); BackRoundPost(-1);
    TrackedTurnBesideNeighbour(false,false);
    TrackedTurnBesideNeighbour(true,false);
    TrackedTurnBesideNeighbour(false,true);
    TrackedTurnBesideNeighbour(true,false,kPi/5);
    WalkerCrossesNarrowPassage(VehiclePathUse::Transit);
    WalkerCrossesNarrowPassage(VehiclePathUse::Destination);
    WalkerTurnNearWall(false);
    WalkerTurnNearWall(false,true);
    WalkerTurnNearWall(true);
    WalkerTurnPastPost();
    StandingMarkerOnGrade(); ReversedMarkerOnGrade();
    StraddleTerrainHollow(MotionKind::Tracked); StraddleTerrainHollow(MotionKind::Wheeled);
    WheeledBankArrival(-1.); WheeledBankArrival(1.);
    WheeledNoseMarker();
    WheeledReverseParking(false); WheeledReverseParking(true);
    WheelLaneKerb();
    for (double side:{-1.,1.}) for (bool moving:{false,true})
      for (auto exit:{DeckExit::Straight,DeckExit::Shallow,DeckExit::Inward})
        for (double width:{.12,.2}) TurnOnDeck(side,exit,moving,width);
    for (auto path:{PavingCrossing::Descent,PavingCrossing::Climb,PavingCrossing::Joint,PavingCrossing::DiagonalJoint}) {
      WalkOverPavingBevel(.16,path,PavingCheck::PhysicsOnly);
      WalkOverPavingBevel(.16,path,PavingCheck::Walk);
      WalkOverPavingBevel(.85,path,PavingCheck::Stop);
    }
    for (double lateral:{-24.,24.}) {
      WalkOverPavingBevel(.16,PavingCrossing::Descent,PavingCheck::PhysicsOnly,lateral);
      WalkOverPavingBevel(.16,PavingCrossing::Descent,PavingCheck::Walk,lateral);
      WalkOverPavingBevel(.22,PavingCrossing::Descent,PavingCheck::Stop,lateral);
    }
    WalkOverPavingBevel(.22,PavingCrossing::Descent,PavingCheck::Stop);
    WalkOverPavingBevel(.16,PavingCrossing::UnsupportedJoint,PavingCheck::Stop);
    WalkOverPavingBevel(.16,PavingCrossing::FloodedJoint,PavingCheck::Stop);
    for (double side:{-1.,1.}) {
      WalkToRecessedPatrolMarker(side);
      WalkAcrossPavingCorner(side,true);
      WalkAcrossPavingCorner(side,false);
    }
    WalkToSlabEdge();
    StopAtParallelBevels();
    PreserveWalkingPaceInAir();
    for (int sign:{-1,1}) {
      PlanSideDescent(sign,false,false);
      PlanSideDescent(sign,true,false);
      PlanSideDescent(sign,true,true);
    }
    for (int sign:{-1,1})
      for (auto test:{Descent::Terraces,Descent::Deep,Descent::Narrow,Descent::Flooded,Descent::Occupied,Descent::LevelGoal,Descent::NearGoal})
        WalkDownTerraces(sign,test);
    WalkToFloodedPatrolMarker();
    WalkingMarkerOnBank(1); WalkingMarkerOnBank(-1); WalkingMarkerOnBank(1,true);
    WalkToPavedPatrolMarker();
    DriveOverPavingBevel(.15,true);
    DriveOverPavingBevel(.85,false);
    DriveAcrossPavingCorner(true);
    DriveAcrossPavingCorner(false);
    RampOntoBridge();
    QueueAtTurnback(false); QueueAtTurnback(true);
    OncomingWheeledTraffic();
    for (double gear:{-1.,1.}) for (double steering:{0.,.5,1.}) HillStart(gear,steering);
    for (double grade:{-.55,0.,.55}) for (double travel:{-6.,6.}) StraightArcOnGrade(grade,travel);
    for (bool walker:{false,true}) for (bool reachable:{false,true}) TrackedDeckJoint(reachable,walker);
    TrackedDeckJoint(true,true,true);
    for (double side:{-1.,1.}) {
      for (bool patrol:{false,true}) {
        WalkerAlongJoint(.25*side*PhysicsWorld::ContactSkin,true,patrol);
        WalkerAlongJoint(2.*side*PhysicsWorld::ContactSkin,false,patrol);
      }
    }
    for (double side:{-1.,1.})
      for (double width:{10.5,11.,11.5,12.}) TrackedRetreatOnDeck(side,width);
    for (double side:{-1.,1.}) {
      TrackShoulder(side);
      TrackedShoulderOnBridge(side,false);
      TrackedShoulderOnBridge(side,true);
    }
    TrackInHollow();
    BipedBend(-1.); BipedBend(1.);
    for (double side:{-1.,1.})
      for (auto run:{RampRun::Direct,RampRun::Wall,RampRun::Planned}) BipedRampEdge(side,run);
    BipedReturn();
    for (double side:{-1.,1.}) {
      TrackThroughMarker(side,1.65,false);
      TrackThroughMarker(side,1.8,false);
      TrackThroughMarker(side,.35,true);
    }
    TrackMarkerApproach(.8); TrackMarkerApproach(1.2);
    for (double grade:{-.1,0.,.1}) WalkerStop(grade);
    for (double width:{1.6,8.}) for (double side:{-1.,1.})
      for (double grade:{-.16,0.,.16}) TrackBend(side,grade,width);
    WheeledReentry();
    for (double side:{-1.,1.}) {
      for (bool second:{false,true}) TurningBetweenPosts(side,second);
      CrossingBank(side,false);
      CrossingBank(side,true);
      CrossingBesideTruck(side,1.,0.,false);
      CrossingBesideTruck(side,1.6,0.,true);
      CrossingBesideTruck(side,2.2,.25,true);
    }
    for (double grade:{-.2,0.,.2}) for (bool upper:{false,true}) PassingOnStackedRoads(grade,upper);
    for (double sign:{-1.,1.}) TrackCrossfallStop(sign);
    for (auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
      for (double rise:{0.,1.,-1.}) SplitDeckStop(kind,rise);
    for (auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
      for (auto use:{VehiclePathUse::Destination,VehiclePathUse::PlannedDestination})
        for (auto space:{WallSpace::Reachable,WallSpace::Blocked,WallSpace::Occupied})
          StopAtWall(kind,use,space);
    for (auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
      for (auto test:{Approach::Clear,Approach::Rolling,Approach::Reversing,Approach::Post,Approach::Gap,Approach::Traffic})
        AlignedRoute(kind,test);
    for (auto kind:{MotionKind::Wheeled,MotionKind::Tracked})
      for (double sign:{-1.,1.})
        for (auto test:{Approach::Clear,Approach::Post,Approach::Gap,Approach::Traffic})
          BankedRoute(kind,test,sign);
    for (double side:{-1.,1.}) {
      for (double speed:{3.,7.}) {
        CloseTransitTurns(side,false,speed);
        CloseTransitTurns(side,true,speed);
      }
      RearAxleAtExit(side,true);
      RearAxleAtExit(side,false);
      SideEntryTurns(LongWheeledChassis(750),side,0.,.06);
      SideEntryTurns(LongWheeledChassis(750),side,-.18,.55);
      SideEntryTurns(WideWheeledChassis(),side,.25,1.);
      RejoinAfterRetreat(side,false);
      RejoinAfterRetreat(side,true);
      RejoinAfterRetreat(side,true,true);
    }
    for (bool split:{false,true}) {
      for (double side:{-2.,-1.7,1.7,2.}) QueueOnBend(side,split,false);
      for (double side:{-1.65,-.65,.65,1.65}) QueueOnBend(side,split,true);
    }
    for (unsigned vertices:{0u,1u,12u}) {
      QueueBeforeTurn(false,-8.,vertices);
      QueueBeforeTurn(false,8.,vertices);
      QueueBeforeTurn(true,0.,vertices);
    }
    BackOutOfNarrowDeck(false); BackOutOfNarrowDeck(true);
    ClearOncomingLane(false);
    ClearOncomingLane(false,true);
    ClearOncomingLane(true);
    ReadOnlyBatch();
    GradeSearchCheckpoint();
    for (double side:{-1.,1.}) for (double offset:{-.25,0.,.25}) WheeledBypass(side,offset);
    WheeledApproachPastWall();
    for (double scale:{1.,2.,3.5}) {
      WheeledTurn(scale,0,0,TurnSpace::Narrow);
      for (double side:{-1.,1.}) for (double yaw:{0.,.715,-2.5})
        WheeledTurn(scale,yaw,side,TurnSpace::Open);
    }
    WheeledTurn(1.,0,1.,TurnSpace::WallAhead);
    WheeledTurn(1.,0,1.,TurnSpace::FullLock);
    for (double side:{-1.,1.}) {
      WheeledTurn(1.,0,side,TurnSpace::Grade);
      for (double yaw:{0.,.8,1.57,2.4}) WheeledTurn(1.,yaw,side,TurnSpace::Bend);
    }
    std::cout<<"PASS wheeled turnarounds and loaded departures\n";
    for (const auto test:{BypassTest::Ground,BypassTest::Moving,BypassTest::Water,BypassTest::Narrow,BypassTest::Edge})
      WalkingAroundParkedBody(1,test);
    WalkingAroundParkedBody(-1,BypassTest::Deck);
    PedestrianPassingPlace();
    WalkerPassingPlace();
    WalkerStepHeight();
    WalkerStepBalance();
    WalkerPassingCorner();
    WalkerPassingBend();
    WalkerPassingOneShoulder();
    WalkerSpurQueue();
    WalkerShoulderClearance(-1.); WalkerShoulderClearance(1.);
    ChassisPassage(MotionKind::Wheeled); ChassisPassage(MotionKind::Tracked); EmptyMemory();
    ChassisGate(MotionKind::Wheeled,2.055); ChassisGate(MotionKind::Tracked,1.55); EmptyMemory();
    WheelGuardClearance(-1); WheelGuardClearance(1); EmptyMemory();
    PreparedPatrolTurn(); PatrolFoldedGate();
    for (auto road:{PatrolRoad::Free,PatrolRoad::Crossing,PatrolRoad::Wall}) PatrolInputOnRoad(road);
    EmptyMemory();
    CookedTileCases(); EmptyMemory();
    DenseGroundContours(); EmptyMemory();
    OutdoorRouteAroundRidge(); PreparedWalkingCrossing(); SparseGroundSector(); EmptyMemory();
    DisconnectedSector(false); DisconnectedSector(true); EmptyMemory();
    for (const auto body:{Soldier(),Walker()}) for (const bool fits:{false,true}) {
      NarrowPassage(body,fits); EmptyMemory();
    }
    {
      auto scene=Scene("erosion-range"); Floor(*scene);
      auto fine=Settings(Walker()); fine.tileSize=4; fine.cellSize=.025;
      auto oversized=Walker(); oversized.dimensions.x=oversized.dimensions.z=3.19; // ceil(3.191/.025) = 128
      ExpectBakeFailure(GroundReason::TileCapacity,[&] { BakeGroundNavigation(scene,oversized,{0,0,1,1},fine); },
          "8-bit native erosion threshold wrapped to zero");
    }
    std::cout << "ground-navigation PASS checks=" << checks
              << " scope=analytical_bake_query_and_physical_follower retail=not_run\n";
    return EXIT_SUCCESS;
  } catch (const GroundNavigationError& error) {
    std::cerr << "ground-navigation FAIL reason=" << GroundReasonName(error.Reason()) << " " << error.what() << '\n';
  } catch (const std::exception& error) {
    std::cerr << "ground-navigation FAIL " << error.what() << '\n';
  }
  return EXIT_FAILURE;
}
