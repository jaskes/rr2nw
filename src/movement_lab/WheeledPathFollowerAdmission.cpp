#include "WheeledPathFollower.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
void Require(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
SpawnRequest CarAt(Point3 position,double low,double high) {
  SpawnRequest r;
  r.body.unit=1; r.body.motion=MotionKind::Wheeled; r.body.mass=1450;
  r.body.dimensions={.8,.45,1.5};
  r.body.chassis.axles={{{.9,-.25,-1},.45,.2},{{.9,-.25,1},.45,.2}};
  r.pose.position=position; r.supportMinimumY=low; r.supportMaximumY=high;
  return r;
}
// Two approaches to one patrol marker, after opposite detours around
// a roadblock. The first car must have room to change gear and steer.
void MergeAfterDetour(double side) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="converging-patrol";
  scene->bounds={{-50,-50,-50},{50,50,50}};
  scene->boxSurfaces.push_back({{{0,-.25,0},{}},{30,.25,40},1});
  PhysicsWorld world(scene);
  const auto car=[&](UnitId id,double x,double z) {
    auto r=CarAt({x,2,z},-2,3);
    r.body.unit=id;
    const auto spawn=world.Spawn(r);
    Require(spawn.status==SpawnStatus::Created,"merge spawn refused");
    return spawn.body;
  };
  const auto first=car(7,1.5*side,-3.8),second=car(2,-1.5*side,-6.);
  const auto backing=car(9,1.5*side,-11.),wide=car(11,15.*side,-11.);
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(first,state),"missing merge leader");
  const double y=state.pose.position.y;
  const Point3 from{0,y,-25},gate{0,y,0},exit{0,y,25};
  GroundVehicleFollower lead(world,first,{{exit,.75,.8}},4.);
  GroundVehicleFollower follow(world,second,{{{0,y,12},.75,.8}},4.);
  Require(follow.MergeSpeedLimit(first,from,gate,exit,false)==0. &&
      !lead.MergeSpeedLimit(second,from,gate,exit,false),"merge priority followed unit ID ahead of distance");
  Require(!follow.MergeSpeedLimit(first,from,gate,from,true) &&
      !follow.MergeSpeedLimit(first,exit,gate,from,true),"queue occupied a return or exit lane");
  const Point3 bend{15*side,y,-4};
  Require(follow.MergeSpeedLimit(first,from,gate,bend,true)==0. &&
      !follow.MergeSpeedLimit(wide,from,gate,bend,true),"failed to reserve and release a sharp turn");
  // Crossing the radius backwards into the approach must not
  // release the queue. A bypass well clear of that lane must.
  Require(follow.MergeSpeedLimit(backing,from,gate,exit,true)==0. &&
      !follow.MergeSpeedLimit(backing,from,gate,exit,false) &&
      !follow.MergeSpeedLimit(wide,from,gate,exit,true),"incorrect retreat reservation");
  Require(world.Remove(backing) && world.Remove(wide) &&
      !follow.MergeSpeedLimit(backing,from,gate,exit,true),"stale retreat reservation");
  unsigned queued=0;
  bool released=false;
  VehicleFollowStatus front=VehicleFollowStatus::Driving,rear=VehicleFollowStatus::Driving;
  for (int tick=0;tick<560;++tick) {
    Require(world.Read(first,state),"lost merging car");
    const bool leaving=state.pose.position.z>=gate.z;
    const auto limit=follow.MergeSpeedLimit(first,from,gate,exit,leaving);
    if (limit==0.) {
      ++queued;
      Require(!released && follow.Hold()==VehicleFollowStatus::Driving,"merge queue failed to hold");
    } else {
      Require(leaving,"released before the car reached the merge");
      released=true;
      rear=follow.Update({},limit);
    }
    front=lead.Update();
    world.Tick();
    BodyContacts contacts;
    Require(world.ReadContacts(first,contacts) && contacts.units.empty(),"contact while merging");
    if (front==VehicleFollowStatus::Arrived && rear==VehicleFollowStatus::Arrived) break;
  }
  Require(queued>0 && released && front==VehicleFollowStatus::Arrived && rear==VehicleFollowStatus::Arrived,
      "did not clear a patrol merge");
}
void ApproachOccupiedTurn(double side) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="approach-occupied-turn";
  scene->bounds={{-50,-50,-50},{50,50,50}};
  scene->boxSurfaces.push_back({{{0,-.25,0},{}},{30,.25,40},1});
  PhysicsWorld world(scene);
  auto request=CarAt({0,2,-27},-2,3);
  const auto bounds=GroundVehicleBounds(request.body);
  Require(bool(bounds),"queue dimensions missing");
  const double room=2*std::hypot(bounds->maximum.x,bounds->maximum.z)+request.body.chassis.MinimumTurnRadius();
  const auto car=world.Spawn(request);
  request.body.unit=2;
  request.pose.position={4*side,2,0};
  const auto other=world.Spawn(request);
  Require(car.status==SpawnStatus::Created && other.status==SpawnStatus::Created,"queue spawn refused");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"queue body missing");
  const double y=state.pose.position.y;
  const Point3 from{0,y,-30},gate{0,y,0},exit{0,y,15};
  GroundVehicleFollower follower(world,car.body,{{exit,.75,.8}},7.);
  // The leader has a physical body but no active path during a replan.
  double previous=7.;
  unsigned braking=0,held=0;
  for (int i=0;i<480;++i) {
    const auto limit=follower.MergeSpeedLimit(other.body,from,gate,exit,true);
    Require(follower.Update({},limit)==VehicleFollowStatus::Driving,"queue consumed the stall timeout");
    Point3 drive;
    Require(world.ReadChassisTravel(car.body,drive),"missing queue controls");
    if (limit) {
      Require(*limit<=previous && drive.z>=0 && drive.z<=*limit,"driver accelerated into a reserved turn");
      previous=*limit;
      if (*limit>0) ++braking;
      else ++held;
    } else Require(!braking && !held,"queue released while the turn was occupied");
    world.Tick();
  }
  Require(braking>20 && held>160 && world.Read(car.body,state) && std::abs(state.linearVelocity.z)<.05 &&
      -state.pose.position.z>=room && -state.pose.position.z<room+.5,"incomplete approach to a reserved turn");
  // The leader drives away across the exit plane, then reverses back.
  // Its return must reserve the turn before it re-enters the circle.
  Require(world.Drive(other.body,4,0),"queue departure failed");
  for (int i=0;i<120;++i) world.Tick();
  Require(!follower.MergeSpeedLimit(other.body,from,gate,exit,true) && world.Drive(other.body,-3,0),
      "clear exit stayed reserved");
  bool returning=false;
  for (int i=0;i<160 && !returning;++i) {
    world.Tick();
    Require(world.Read(other.body,state),"reversing leader missing");
    if (follower.MergeSpeedLimit(other.body,from,gate,exit,true)==0.) {
      returning=true;
      Require(state.linearVelocity.z<-1 && std::hypot(state.pose.position.x,state.pose.position.z)>room+.5,
          "late reservation for a reversing leader");
    }
  }
  Require(returning && world.Remove(other.body),"missed the returning leader");
  auto status=VehicleFollowStatus::Driving;
  for (int i=0;i<360 && status==VehicleFollowStatus::Driving;++i) {
    status=follower.Update({},follower.MergeSpeedLimit(other.body,from,gate,exit,true));
    world.Tick();
  }
  Require(status==VehicleFollowStatus::Arrived,"queue did not drive on after the turn cleared");
}
void RampSpeed(int gear,bool uphill) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity=uphill ? "uphill-speed" : "downhill-speed";
  scene->bounds={{-50,-50,-50},{50,50,50}};
  const double angle=std::atan(uphill ? -.6 : .6);
  scene->boxSurfaces.push_back({{{0,0,0},{std::sin(angle/2),0,0,std::cos(angle/2)}},{10,.25,45},1});
  PhysicsWorld world(scene);
  auto request=CarAt({0,2,0},-3,3);
  if (uphill) {
    // The same drive must carry a large wheel through a sustained climb.
    request.body.dimensions={1.5,.65,2.};
    request.body.chassis.axles={{{1.75,-.45,-2},1.,.4},{{1.75,-.45,2},1.,.4}};
  }
  if (gear<0) request.pose.rotation={0,1,0,0};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"ramp spawn refused");
  for (int i=0;i<40;++i) world.Tick();
  Require(world.Drive(car.body,gear*4.,0),"ramp drive refused");
  for (int i=0;i<(uphill ? 160 : 100);++i) world.Tick();
  const auto moving=world.Capture();
  double sum=0,peakError=0;
  for (int i=0;i<80;++i) {
    world.Tick();
    BodyState state;
    Require(world.Read(car.body,state),"ramp body lost");
    const double pace=state.linearVelocity.z*std::cos(angle)-state.linearVelocity.y*std::sin(angle);
    sum+=pace;
    peakError=std::max(peakError,std::abs(pace-4.));
  }
  std::cout<<scene->identity<<" gear="<<gear<<" mean_mps="<<sum/80<<" peak_error="<<peakError<<'\n';
  Require(peakError<.25,"driver did not hold the requested ramp speed");
  const auto end=world.Capture();
  Require(world.Restore(moving),"ramp checkpoint refused");
  for (int i=0;i<80;++i) world.Tick();
  Require(world.SamePhysicalState(end),"restored ramp drive diverged");
  const auto restored=world.Find(request.body.unit);
  Require(world.Drive(restored,0,0),"ramp stop refused");
  for (int i=0;i<120;++i) world.Tick();
  BodyState parked;
  Require(world.Read(restored,parked) && std::hypot(parked.linearVelocity.x,parked.linearVelocity.y,
      parked.linearVelocity.z)<.05,"ramp brake did not hold");
}
void DescendingStop(int gear,bool trailing) {
  const double grade=trailing ? .6 : .8;
  const double angle=std::atan(grade);
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="descending-stop";
  scene->bounds={{-50,-50,-50},{50,50,50}};
  scene->boxSurfaces.push_back({{{0,0,0},{std::sin(angle/2),0,0,std::cos(angle/2)}},{10,.25,45},1});
  PhysicsWorld world(scene);
  auto request=CarAt({0,2,0},-4,4);
  auto& c=request.body.chassis;
  request.maximumSlopeRadians=c.slopeRadians=std::atan(1.);
  c.axles={{{1.5,-.45,-2},1.,.4},{{1.5,-.45,2},1.,.4}};
  if (trailing) {
    c.axles.back().attachment.z=3;
    c.axles.insert(c.axles.begin()+1,ChassisAxle{{1.5,-.65,.8},.8,.4});
    c.trailingSupportAxles=1;
  }
  if (gear<0) request.pose.rotation={0,1,0,0};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"downhill stop spawn refused");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"missing downhill start");
  const Point3 goal{0,state.pose.position.y-24*grade,24};
  GroundVehicleFollower driver(world,car.body,{{goal,1.,1.}},4.);
  for (int i=0;i<200;++i) {
    Require(driver.Update()==VehicleFollowStatus::Driving,"descent ended prematurely");
    world.Tick();
  }
  Point3 command;
  Require(world.ReadChassisTravel(car.body,command) && gear*command.z>0,"wrong downhill gear");
  const auto saved=world.Capture();
  const auto cursor=driver.Capture();
  const auto finish=[&] {
    VehicleFollowStatus status=VehicleFollowStatus::Driving;
    for (int i=200;i<720 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
    Require(status==VehicleFollowStatus::Arrived,"downhill driver missed the stop");
    for (int i=0;i<80;++i) world.Tick();
  };
  finish();
  const auto end=world.Capture();
  Require(world.Restore(saved) && driver.Restore(cursor),"could not restore downhill approach");
  finish();
  Require(world.SamePhysicalState(end),"restored downhill approach diverged");
  Require(world.Read(world.Find(request.body.unit),state),"lost downhill stop");
  const auto p=state.pose.position,v=state.linearVelocity;
  const auto miss=std::hypot(p.x-goal.x,p.z-goal.z);
  std::cout<<"descending-stop gear="<<gear<<" grade="<<grade<<" miss_m="<<miss<<'\n';
  Require(miss<=1. && std::hypot(v.x,v.y,v.z)<.05,
      "could not stop and hold on the descent");
}
// The car brakes with its axles on opposite sides of an oblique crest.
// The centre can be nearly still before the last transfer of wheel load.
void StopAcrossCrest(double join,double halfTrack,int gear) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="diagonal-crest";
  scene->bounds={{-80,-80,-80},{80,80,80}};
  const auto surface=[&](double x,double z) {
    return Point3{x,-.45*z+.35*x+.35*std::min(0.,z-x-join),z};
  };
  StaticModel floor;
  floor.mesh.vertices={surface(-12,-20),surface(12,-20),surface(-12,join-12),
      surface(12,join+12),surface(-12,55),surface(12,55)};
  floor.mesh.triangles={{0,2,3},{0,3,1},{2,4,5},{2,5,3}};
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement placement{};
  for (int i=0;i<3;++i) placement.transform[i][i]=1;
  scene->scene.placements.push_back(placement);
  PhysicsWorld world(scene);
  const double y=surface(0,0).y;
  auto request=CarAt({0,y+2,0},y-5,y+5);
  auto& c=request.body.chassis;
  request.maximumSlopeRadians=c.slopeRadians=std::atan(.8);
  c.axles={{{halfTrack,-.5,-2},1.,.4},{{halfTrack,-.5,2},1.,.4}};
  if (gear<0) request.pose.rotation={0,1,0,0};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"crest approach spawn refused");
  for (int i=0;i<40;++i) world.Tick();
  const Point3 goal{0,surface(0,20).y+1.8,20};
  GroundVehicleFollower driver(world,car.body,{{goal,1.,1.}},5.);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (int i=0;i<560 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  Require(status==VehicleFollowStatus::Arrived,"did not stop on crest");
  for (int i=0;i<160;++i) {
    world.Tick();
    Require(driver.AtDestination(),"crest arrival lost after braking");
  }
}
// One trailing tyre encounters a depression on a 30% descent.
// A deeper one exceeds the available spring travel. A full-width
// break leaves no load-bearing triangle on the road.
void DownhillDip(int gear,int column,int depth) {
  const bool drop=column<0;
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="one-wheel-dip";
  scene->bounds={{-10,-15,-55},{50,35,15}};
  auto& land=scene->terrain;
  land.width=16; land.height=32; land.cellSize=1; land.heightRatio=.05;
  for (int row=0;row<32;++row) for (int x=0;x<16;++x) {
    const bool hollow=drop ? row<16 : row==16 && x==column;
    land.samples.push_back(static_cast<std::uint8_t>(42+6*row-(hollow ? depth : 0)));
  }
  PhysicsWorld world(scene);
  const int start=drop ? 21 : 16;
  const double floor=(42+6*start)*land.heightRatio;
  auto request=CarAt({8,floor+1.,-double(start)},floor-4.,floor+4.);
  auto& c=request.body.chassis;
  request.maximumSlopeRadians=c.slopeRadians=std::atan(.8);
  c.axles={{{2.,-.35,-2},.65,.2},{{2.,-.35,2},.65,.2}};
  if (gear<0) request.pose.rotation={0,1,0,0};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"dip approach spawn refused");
  for (int i=0;i<60;++i) world.Tick();
  const double finish=floor-3.-(drop ? depth*land.heightRatio : 0.);
  GroundVehicleFollower driver(world,car.body,{{{8,finish+1.3,10.-start},.6,.8}},3.);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (int i=0;i<480 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) world.Tick();
  BodyState state;
  Require(world.Read(car.body,state),"lost dip approach");
  if (!drop && depth==12) {
    Require(status==VehicleFollowStatus::Arrived,"failed to cross a short one-wheel dip");
    for (int i=0;i<80;++i) {
      world.Tick();
      Require(driver.AtDestination(),"lost stop beyond dip");
    }
  } else {
    for (int i=0;i<80;++i) world.Tick();
    Require(status==VehicleFollowStatus::Stalled && world.Read(car.body,state),"failed to stop for a drop");
    if (drop) {
      // The body pitches on the slope. Check the actual tyre contacts
      // against the lip on the upper surface.
      std::vector<WheelState> wheels;
      Require(world.ReadWheels(car.body,wheels) && wheels.size()==4,"lost wheels at the lip");
      for (const auto& wheel:wheels)
        Require(wheel.bearing && wheel.contactPoint.z<=-16.+PhysicsWorld::ContactSkin,
            "tyre fell over the lip");
    } else Require(state.pose.position.z<-14.,"crossed a deep hollow");
  }
}
void CheckParking(PhysicsWorld& world,const SpawnRequest& car,const PlacementResult& fit,double yaw,double width) {
  const auto up=RotateVector(fit.pose.rotation,{0,1,0});
  const auto spawn=world.Spawn(car);
  Require(spawn.status==SpawnStatus::Created,"grade fit and spawn disagreed");
  double peak=0,drift=0;
  Point3 halfway{};
  double creep=0;
  constexpr int halfMinute=30*PhysicsWorld::TicksPerSecond;
  for (int tick=1;tick<=2*halfMinute;++tick) {
    world.Tick();
    BodyState state;
    Require(world.Read(spawn.body,state),"lost chassis at rest");
    const auto u=RotateVector(state.pose.rotation,{0,1,0});
    const auto p=state.pose.position;
    peak=std::max(peak,std::hypot(u.x-up.x,u.y-up.y,u.z-up.z));
    const auto start=fit.pose.position;
    drift=std::max(drift,std::hypot(p.x-start.x,p.y-start.y,p.z-start.z));
    if (tick==halfMinute) halfway=p;
    if (tick>halfMinute) creep=std::max(creep,std::hypot(p.x-halfway.x,p.y-halfway.y,p.z-halfway.z));
  }
  std::cout<<"grade-rest yaw="<<yaw<<" half_track="<<width<<" peak_up_change="<<peak
      <<" drift_m="<<drift<<" creep_m="<<creep<<'\n';
  Require(peak<.01,"grade spawn snapped to a different tilt");
  Require(drift<.05,"grade spawn slid before its first command");
  Require(creep<.01,"locked wheels did not settle on the grade");
}
void SuspensionOnGrade(double yaw,double width) {
  const double grade=std::atan(.7);
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="suspension-on-grade";
  scene->bounds={{-50,-50,-50},{50,50,50}};
  scene->boxSurfaces.push_back({{{0,0,0},{std::sin(grade/2),0,0,std::cos(grade/2)}},{12,.25,30},1});
  PhysicsWorld world(scene);
  auto car=CarAt({0,2,0},-4,4);
  car.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  car.body.dimensions={width-.15,.4,1.4};
  auto& c=car.body.chassis;
  c.axles={{{width,-.25,-1.8},.45,.2},{{width,-.25,1.8},.45,.2}};
  // A road just below 35 degrees can pitch the sprung body beyond 35.
  car.maximumSlopeRadians=c.slopeRadians=35.*std::acos(-1.)/180.;
  auto steep=car;
  steep.maximumSlopeRadians=steep.body.chassis.slopeRadians=std::atan(.69);
  Require(world.CheckPlacement(steep).status==SpawnStatus::NoSupport,"accepted a road over the slope limit");
  const auto fit=world.CheckPlacement(car);
  Require(fit.status==SpawnStatus::Created,"rejected a supported near-limit road");
  const auto up=RotateVector(fit.pose.rotation,{0,1,0});
  if (width>1.) Require(up.y<std::cos(c.slopeRadians),"test did not compress the downhill springs");
  CheckParking(world,car,fit,yaw,width);
}
// A planar pair of triangles isolates contact precision from road edges.
// Check mirrored approaches, including a chassis whose front and rear
// suspension forces act at different heights.
void BankedParking(double grade,double width,double yaw,bool unequal) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="banked-parking";
  scene->bounds={{-100,-100,-100},{100,100,100}};
  StaticModel floor;
  floor.mesh.vertices={{-95,95*grade,-95},{95,95*grade,-95},{-95,-45*grade,45},{95,-45*grade,45}};
  floor.mesh.triangles={{0,2,3},{0,3,1}};
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement placement{};
  for (int i=0;i<3;++i) placement.transform[i][i]=1;
  scene->scene.placements.push_back(placement);
  PhysicsWorld world(scene);
  auto car=CarAt({0,0,0},-4,4);
  car.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  car.body.mass=1000;
  car.body.dimensions={.5,.4,1.4};
  auto& c=car.body.chassis;
  c.suspensionMaximum=2.15;
  c.restCompression=.5;
  c.brakeAcceleration=75;
  car.maximumSlopeRadians=c.slopeRadians=50.*std::acos(-1.)/180.;
  if (unequal) c.axles={{{width,1.25,-1.7},1.,.275},{{1.3,.8,1.3},.55,.275}};
  else c.axles={{{width,1.25,-2.},.45,.18},{{width,1.25,2.},.45,.18}};
  auto steep=car;
  steep.maximumSlopeRadians=steep.body.chassis.slopeRadians=std::atan(grade-.01);
  Require(world.CheckPlacement(steep).status==SpawnStatus::NoSupport,"banked parking ignored the slope limit");
  const auto fit=world.CheckPlacement(car);
  Require(fit.status==SpawnStatus::Created,"banked parking rejected");
  CheckParking(world,car,fit,yaw,width);
  const auto stop=world.Capture();
  const auto release=[&] {
    for (int i=0;i<PhysicsWorld::TicksPerSecond;++i) world.Tick();
    Require(world.Drive(world.Find(car.body.unit),2.,0.),"banked departure refused");
    for (int i=0;i<80;++i) world.Tick();
  };
  release();
  BodyState moving;
  Require(world.Read(world.Find(car.body.unit),moving),"lost banked departure");
  const auto p=moving.pose.position,start=fit.pose.position;
  Require((p.x-start.x)*std::sin(yaw)+(p.z-start.z)*std::cos(yaw)>1.,"parking brake did not release");
  const auto end=world.Capture();
  Require(world.Restore(stop),"banked parking checkpoint refused");
  release();
  Require(world.SamePhysicalState(end),"banked departure diverged after load");
}
void BridgeJoint() {
  auto def=std::make_shared<WorldDefinition>();
  def->identity="bridge-joint";
  def->bounds={{-40,-10,-40},{40,30,40}};
  def->boxSurfaces={{{{0,0,-5},{}},{3,.1,5},1},{{{0,0,5},{}},{3,.1,5},1},
      {{{0,-.7,0},{}},{8,.1,18},1}};
  PhysicsWorld world(def);
  const auto car=world.Spawn(CarAt({0,2,.3},0,.2));
  Require(car.status==SpawnStatus::Created,"bridge joint spawn");
  for (int i=0;i<30;++i) world.Tick();
  BodyState state;
  std::vector<WheelState> wheels;
  Require(world.Read(car.body,state) && world.ReadWheels(car.body,wheels),"bridge joint contacts");
  const auto north=world.SurfaceForBox(1),south=world.SurfaceForBox(0);
  Require(wheels[0].bearing && wheels[0].surface==south && wheels[2].bearing && wheels[2].surface==north,
      "missing load on both sides of joint");
  for (const auto floor:{world.SurfaceForBox(2),south,north}) {
    WheeledPathFollower pilot(world,car.body,{{state.pose.position,.3,.8,floor}},3);
    auto result=pilot.Update();
    for (unsigned tick=0; tick<200 && result==WheelFollowStatus::Driving; ++tick) {
      world.Tick();
      result=pilot.Update();
    }
    Require(result==(floor==north ? WheelFollowStatus::Arrived : WheelFollowStatus::Stalled),
        "joint arrival selected the wrong driving surface");
  }
}
SpawnRequest LongChassis() {
  auto request=CarAt({0,2,0},-1,1);
  request.body.dimensions={2.2,.7,14.};
  request.body.mass=14000;
  auto& chassis=request.body.chassis;
  chassis.axles.clear();
  for (double z:{-15.,-12.,-9.,9.,12.,15.}) chassis.axles.push_back({{2.4,0,z},1.2,.45});
  return request;
}
void ReverseInsideWheelbase() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="reverse-inside-wheelbase";
  scene->bounds={{-60,-6,-65},{60,25,65}};
  scene->boxSurfaces.push_back({{{0,-.5,0},{}},{50,.5,60},1});
  PhysicsWorld world(scene);
  const auto truck=world.Spawn(LongChassis());
  Require(truck.status==SpawnStatus::Created,"reverse truck spawn failed");
  for (int i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(truck.body,state),"missing reverse truck");
  // The centre can reach the disc by backing straight up. Chasing a
  // lateral offset with the nose swings the body away from the goal.
  const Point3 target{.4,state.pose.position.y,-20.};
  GroundVehicleFollower driver(world,truck.body,{{target,1.,1.}},4.);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (int i=0;i<600 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    Point3 command;
    Require(!driver.Shunting() && world.ReadChassisTravel(truck.body,command) && command.z<=0,
        "reverse truck requested an unnecessary gear change");
    world.Tick();
  }
  Require(status==VehicleFollowStatus::Arrived && world.Read(truck.body,state),"reverse truck missed its stop");
  const auto p=state.pose.position;
  Require(std::hypot(p.x-target.x,p.z-target.z)<=1.,"reverse truck left the destination");
}
void MultiAxleBend(int turn) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="multi-axle-bend";
  scene->bounds={{-110,-6,-40},{110,25,105}};
  scene->boxSurfaces.push_back({{{0,-.5,30},{}},{105,.5,69},1});
  PhysicsWorld world(scene);
  const auto spawned=world.Spawn(LongChassis());
  Require(spawned.status==SpawnStatus::Created,"long-wheelbase spawn failed");
  for (unsigned i=0;i<40;++i) world.Tick();
  BodyState state;
  Require(world.Read(spawned.body,state),"lost multi-axle body");
  std::vector<VehiclePathPoint> points;
  constexpr double radius=64.;
  for (unsigned i=1;i<=9;++i) {
    const double a=i*std::acos(-1.)/18.;
    points.push_back({{turn*radius*(1-std::cos(a)),state.pose.position.y,radius*std::sin(a)},1.,1.,
        0,false,i<9 ? VehiclePathUse::Transit : VehiclePathUse::Destination});
  }
  GroundVehicleFollower driver(world,spawned.body,points,4.);
  VehicleFollowStatus status=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<2200 && (status=driver.Update())==VehicleFollowStatus::Driving;++i) {
    world.Tick();
    Require(world.Read(spawned.body,state),"multi-axle drive lost its body");
    const double radial=std::hypot(state.pose.position.x-turn*radius,state.pose.position.z);
    Require(std::abs(radial-radius)<2.,"multi-axle chassis left the turning lane");
  }
  Require(status==VehicleFollowStatus::Arrived && driver.Next()==points.size() &&
      std::hypot(state.linearVelocity.x,state.linearVelocity.z)<=.15,"multi-axle driver missed its stop");
}
void ReversePastPost() {
  auto def=std::make_shared<WorldDefinition>();
  def->identity="reverse-past-post";
  def->bounds={{-25,-5,-25},{25,15,25}};
  def->boxSurfaces={{{{0,-.5,0},{}},{20,.5,20},1},{{{-.65,1,-2.05},{}},{.26,1,.26},1}};
  PhysicsWorld world(def);
  const auto r=CarAt({0,2,0},-1,.2);
  const auto car=world.Spawn(r);
  Require(car.status==SpawnStatus::Created,"post fixture spawn");
  BodyState state;
  Require(world.Read(car.body,state),"post fixture body missing");
  double gap=0; SurfaceId hit=0;
  Require(world.ChassisHullClearance(car.body,-2,.6,gap,nullptr,&hit) && hit==world.SurfaceForBox(1) && gap<.35,
      "post did not obstruct initial reverse");
  GroundObstacle post;
  Require(world.ReadSurfaceObstacle(hit,post),"missing post footprint");
  const auto clear=FindVehicleRetreat(world,car.body,r.body,state,{0,hit,true});
  Require(clear && clear->use==VehiclePathUse::PullForward && clear->center.z>2,"rear obstacle needs forward room");
  WheeledPathFollower pilot(world,car.body,{*clear},4.);
  auto result=pilot.Update();
  for (unsigned tick=0;tick<1500 && result==WheelFollowStatus::Driving;++tick) {
    world.Tick();
    result=pilot.Update();
  }
  Require(result==WheelFollowStatus::Arrived && world.ChassisHullClearance(car.body,-2,.6,gap) && gap==2,
      "car failed to pull clear of the post");
}
void ShallowTransitBend(int gear,int side) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="shallow-transit-bend";
  scene->bounds={{-8,-2,-36},{8,8,36}};
  scene->boxSurfaces={{{{0,-.5,0},{}},{7,.5,35},1},
      {{{-1.85,1,gear*22.},{}},{.1,1,10},1},{{{1.85,1,gear*22.},{}},{.1,1,10},1}};
  PhysicsWorld world(scene);
  auto request=CarAt({-2.*side,1,0},-.1,.1);
  const auto half=.5*std::atan2(2.*gear*side,11.);
  request.pose.rotation={0,std::sin(half),0,std::cos(half)};
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"transit bend spawn");
  BodyState state;
  Require(world.Read(car.body,state),"transit bend body missing");
  const auto y=state.pose.position.y;
  const std::vector<VehiclePathPoint> path{
      {{0,y,gear*11.},.35,.4,0,false,VehiclePathUse::Transit},
      {{0,y,gear*11.25},.35,.4,0,false,VehiclePathUse::Transit},
      {{-.25*side,y,gear*17.75},.35,.4,0,false,VehiclePathUse::Transit},
      {{-.25*side,y,gear*30.},.35,.4}};
  GroundVehicleFollower pilot(world,car.body,path,5.);
  auto result=VehicleFollowStatus::Driving;
  for (unsigned i=0;i<1000 && (result=pilot.Update())==VehicleFollowStatus::Driving;++i) {
    if (pilot.Shunting()) throw std::runtime_error("shunt on a through lane, gear="+std::to_string(gear));
    world.Tick();
  }
  if (result!=VehicleFollowStatus::Arrived) {
    Require(world.Read(car.body,state),"lost through-lane chassis");
    std::cerr<<"through lane gear="<<gear<<" mirror="<<side<<" point="<<pilot.Next()<<" position="
        <<state.pose.position.x<<','<<state.pose.position.z<<" status="<<int(result)<<'\n';
    throw std::runtime_error("failed to stop at the end of the through lane");
  }
}
void Run() {
  auto def=std::make_shared<WorldDefinition>();
  def->bounds={{-40,-5,-40},{40,30,40}};
  def->identity="wheeled-path";
  def->boxSurfaces={{{{0,-.5,0},{}},{25,.5,25},1},{{{0,2,7},{}},{8,2,.4},1}};
  PhysicsWorld world(def);
  auto r=CarAt({0,7,0},-1,1);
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
  for (unsigned frame=0;frame<17;++frame) { loop.Update(); world.Tick(); }
  const auto savedRoute=[&](const GroundVehicleFollower& follower) {
    archive::Writer out; follower.WriteState(out); return out.Seal();
  };
  const auto course=savedRoute(loop);
  const auto physical=world.CaptureArchive(1);
  PhysicsWorld receiver(def);
  std::unique_ptr<GroundVehicleFollower> restored;
  const auto restore=[&](UnitId expected) {
    return receiver.RestoreArchive(physical,1,[&](std::uint32_t,std::uint64_t){return r.body;},[&](const PhysicsWorld& candidate) {
      try {
        auto in=archive::Reader::Open(course);
        restored=GroundVehicleFollower::ReadState(in,receiver,candidate,expected);
        return in.pos==in.end;
      } catch (const archive::BadArchive&) { return false; }
    });
  };
  Require(!restore(2) && receiver.UnitCount()==0,"wrong route owner replaced the target world");
  Require(restore(1) && savedRoute(*restored)==course,"cyclic route did not restore at its exact cursor");
  unsigned crossings=0;
  for (unsigned frame=0;frame<1200;++frame) {
    const auto previous=loop.Next();
    const auto first=loop.Update(),second=restored->Update();
    Require(first==WheelFollowStatus::Driving && second==first && loop.Next()==restored->Next(),
        "restored cyclic steering changed its target");
    crossings+=previous!=loop.Next();
    world.Tick(); receiver.Tick();
  }
  Require(crossings>=3 && world.CaptureArchive(1)==receiver.CaptureArchive(1) && savedRoute(loop)==savedRoute(*restored),
      "restored ground follower diverged on subsequent physical legs");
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
  try { Run(); BridgeJoint(); ReversePastPost(); MultiAxleBend(-1); MultiAxleBend(1);
    ReverseInsideWheelbase();
    for (double side:{-1.,1.}) {
      MergeAfterDetour(side);
      ApproachOccupiedTurn(side);
    }
    for (int gear:{-1,1}) for (bool uphill:{false,true}) RampSpeed(gear,uphill);
    for (bool trailing:{true,false}) for (int gear:{-1,1}) DescendingStop(gear,trailing);
    for (int gear:{-1,1}) {
      StopAcrossCrest(18.,2.,gear);
      StopAcrossCrest(23.,2.5,gear);
      for (int column:{6,10}) {
        DownhillDip(gear,column,12);
        DownhillDip(gear,column,24);
      }
      DownhillDip(gear,-1,40);
    }
    const double rad=std::acos(-1.)/180;
    for (double width:{.85,.95}) for (int angle:{-150,150}) BankedParking(.7,width,angle*rad,false);
    for (int angle:{0,-45,45,90}) BankedParking(.35,1.,angle*rad,true);
    for (double width:{1.4,.75}) for (double yaw:{0.,std::acos(-1.),std::acos(-1.)/2}) SuspensionOnGrade(yaw,width);
    for (int gear:{-1,1}) for (int side:{-1,1}) ShallowTransitBend(gear,side);
    std::cout<<"wheeled-path PASS\n"; return 0; }
  catch (const std::exception& e) { std::cerr<<"wheeled-path FAIL "<<e.what()<<'\n'; return 1; }
}
