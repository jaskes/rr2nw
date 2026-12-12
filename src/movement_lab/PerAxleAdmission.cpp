#include "PhysicsWorld.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* text) { if (!value) throw std::runtime_error(text); }
std::shared_ptr<WorldDefinition> Scene() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="independent-per-axle-v1";
  scene->bounds={{-30,-10,-40},{30,30,40}};
  StaticModel floor;
  floor.mesh.vertices={{-30,0,-40},{-30,0,40},{30,0,40},{30,0,-40}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  scene->scene.models.push_back(floor);
  StaticPlacement placement{};
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  scene->scene.placements.push_back(placement);
  return scene;
}
SpawnRequest Mixed(MotionKind kind,UnitId unit=1) {
  SpawnRequest r;
  r.body.unit=unit; r.body.motion=kind; r.body.mass=1500;
  r.body.dimensions={.7,.35,1.5};
  // Different heights keep radius-attachmentY=.55. The axles are deliberately
  // asymmetric about the COM and extend beyond all four lateral hull edges.
  r.body.chassis.axles={{{.95,-.25,-2},.3,.2},{{.95,.05,1.25},.6,.35}};
  r.pose.position={0,99,-10}; r.supportMinimumY=-.1; r.supportMaximumY=.1;
  return r;
}
BodyState Read(PhysicsWorld& world,UnitId unit=1) {
  BodyState state; Require(world.Read(world.Find(unit),state),"per-axle state unavailable"); return state;
}
std::vector<WheelState> Wheels(PhysicsWorld& world,UnitId unit=1) {
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(world.Find(unit),wheels),"per-axle wheel state unavailable"); return wheels;
}
Point3 Rotate(Quaternion q,Point3 v) {
  const Point3 t{2*(q.y*v.z-q.z*v.y),2*(q.z*v.x-q.x*v.z),2*(q.x*v.y-q.y*v.x)};
  return {v.x+q.w*t.x+q.y*t.z-q.z*t.y,v.y+q.w*t.y+q.z*t.x-q.x*t.z,
      v.z+q.w*t.z+q.x*t.y-q.y*t.x};
}
Point3 At(const BodyState& state,Point3 local) {
  const auto offset=Rotate(state.pose.rotation,local);
  return {state.pose.position.x+offset.x,state.pose.position.y+offset.y,state.pose.position.z+offset.z};
}
SpawnRequest Tiny(Point3 position) {
  SpawnRequest r; r.body.unit=9; r.body.dimensions={.02,.02,.02};
  r.mode=SpawnMode::Airborne; r.pose.position=position; return r;
}
void MixedMotion(MotionKind kind) {
  PhysicsWorld world(Scene()); const auto request=Mixed(kind);
  const auto before=world.Capture();
  const auto a=world.CheckPlacement(request),b=world.CheckPlacement(request);
  Require(a.status==SpawnStatus::Created && b.status==a.status && a.pose.position.y==b.pose.position.y &&
      world.SamePhysicalState(before),"mixed axle placement is not a repeatable pure query");
  Require(world.Spawn(request).status==SpawnStatus::Created,"mixed axle spawn failed");
  const auto start=Read(world);
  const auto initial=Wheels(world);
  Require(initial.size()==4 && std::abs(initial[0].suspensionLength-initial[2].suspensionLength)>.025,
      "asymmetric COM load was flattened into one suspension length");
  double drift=0;
  for (unsigned i=0;i<80;++i) {
    world.Tick(); drift=(std::max)(drift,std::abs(Read(world).pose.position.y-start.pose.position.y));
    for (const auto& wheel:Wheels(world))
      Require(wheel.contact && std::abs(wheel.angularVelocity)<.05,"mixed axle idle lost contact or spun a wheel");
  }
  Require(drift<.02,"mixed axle equilibrium needs visible settling");
  Require(world.Drive(world.Find(1),4,0),"mixed axle drive rejected");
  double maximumSlip=0,maximumSpread=0;
  for (unsigned tick=0;tick<160;++tick) {
    world.Tick();
    if (tick<100) continue;
    const auto state=Read(world);
    const auto forward=Rotate(state.pose.rotation,{0,0,1});
    const double speed=state.linearVelocity.x*forward.x+state.linearVelocity.y*forward.y+state.linearVelocity.z*forward.z;
    const auto wheels=Wheels(world);
    double low=100,high=-100;
    for (unsigned i=0;i<wheels.size();++i) {
      Require(wheels[i].contact,"mixed axle powered wheel lost contact on flat ground");
      const double rim=wheels[i].angularVelocity*request.body.chassis.axles[i/2].radius;
      low=(std::min)(low,rim); high=(std::max)(high,rim);
      maximumSlip=(std::max)(maximumSlip,std::abs(rim-speed));
    }
    maximumSpread=(std::max)(maximumSpread,high-low);
  }
  const auto driven=Read(world);
  Require(driven.pose.position.z-start.pose.position.z>9,"mixed axle drive failed to cross the flat course");
  Require(maximumSlip<.3 && maximumSpread<.15,"mixed wheel radii impose incompatible rim speeds");
  const auto saved=world.Capture();
  Require(world.Drive(world.Find(1),0,0),"mixed axle brake rejected");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto stopped=Read(world);
  const auto expected=world.Capture();
  Require(std::hypot(stopped.linearVelocity.x,stopped.linearVelocity.z)<.05,"mixed axle failed to brake");
  for (const auto& wheel:Wheels(world)) Require(std::abs(wheel.angularVelocity)<.05,"mixed axle brake left wheel rotation");
  Require(world.Remove(world.Find(1)) && world.Restore(saved),"mixed axle topology restore failed");
  world.Drive(world.Find(1),0,0);
  for (unsigned i=0;i<80;++i) world.Tick();
  Require(world.SamePhysicalState(expected),"mixed axle brake/contact continuation differs after restore");
  std::cout << "per-axle kind=" << int(kind) << " idle-dy=" << drift
            << " rim-slip=" << maximumSlip << " rim-spread=" << maximumSpread << " drive-brake-restore PASS\n";
}
void SingleWheel() {
  PhysicsWorld world(Scene());
  auto trike=Mixed(MotionKind::Wheeled);
  auto& front=trike.body.chassis.axles.back();
  front.single=true;
  front.attachment.x=.95;
  // Move the wide rear pair forward enough to carry the off-centre nose wheel.
  trike.body.chassis.axles.front().attachment.z=-.7;
  const auto vehicle=world.Spawn(trike);
  Require(vehicle.status==SpawnStatus::Created,"three-wheel stance refused");
  const auto state=Read(world);
  const Point3 side{.95,front.attachment.y-.3,front.attachment.z};
  Require(world.CheckPlacement(Tiny(At(state,side))).status==SpawnStatus::Occupied &&
      world.CheckPlacement(Tiny(At(state,{-side.x,side.y,side.z}))).status==SpawnStatus::Created,
      "single tyre guard did not match its signed location");
  for (unsigned i=0;i<40;++i) world.Tick();
  const auto wheels=Wheels(world);
  Require(wheels.size()==3 && std::all_of(wheels.begin(),wheels.end(),[](const WheelState& w){return w.bearing;}),
      "single tyre did not carry its share of the load");
  Require(world.Drive(vehicle.body,3,0),"three-wheel steering refused drive");
  for (unsigned i=0;i<80;++i) world.Tick();
  Require(Read(world).pose.position.z-state.pose.position.z>1,"single-wheel differential did not drive");
}
void OverhangPlacement(MotionKind kind) {
  PhysicsWorld world(Scene()); const auto request=Mixed(kind);
  Require(world.Spawn(request).status==SpawnStatus::Created,"overhang fixture failed");
  for (const bool settled:{false,true}) {
    if (settled) for (unsigned i=0;i<80;++i) world.Tick();
    const auto state=Read(world); const auto wheels=Wheels(world);
    const auto& front=request.body.chassis.axles.back();
    auto tirePoint=front.attachment;
    tirePoint.x+=.15; tirePoint.y-=wheels[2].suspensionLength;
    const auto blocker=Tiny(At(state,tirePoint));
    const auto before=world.Capture();
    Require(world.CheckPlacement(blocker).status==SpawnStatus::Occupied &&
        world.Spawn(blocker).status==SpawnStatus::Occupied && world.SamePhysicalState(before),
        "unit was admitted inside the wider protruding front wheel");
    auto neighbour=Mixed(kind,2); neighbour.pose.position.x=2.1;
    Require(world.Spawn(neighbour).status==SpawnStatus::Occupied && world.SamePhysicalState(before),
        "wheel-only pair overlap was invisible to chassis placement");
    Require(world.CheckPlacement(request).status==SpawnStatus::Created && world.SamePhysicalState(before),
        "existing chassis placement did not ignore its own wheels");
  }
  for (const auto mode:{SpawnMode::Grounded,SpawnMode::Airborne}) {
    auto scene=Scene(); scene->bounds.maximum.x=1;
    PhysicsWorld bounded(scene); auto input=Mixed(kind); input.mode=mode;
    if (mode==SpawnMode::Airborne) input.pose.position.y=3;
    const auto before=bounded.Capture();
    Require(bounded.Spawn(input).status==SpawnStatus::OutOfBounds && bounded.SamePhysicalState(before),
        "protruding wheel escaped world bounds while its hull still fit");
  }
  if (kind==MotionKind::Wheeled) {
    auto scene=Scene(); scene->bounds.maximum.x=1.25;
    PhysicsWorld bounded(scene);
    // Neutral tyre ends at x=1.125, but its constant steering guard extends
    // beyond x=1.4. Bounds admit the actual physical collision shape.
    Require(bounded.Spawn(request).status==SpawnStatus::OutOfBounds,
        "constant steering guard escaped bounds despite neutral tyre fitting");
  }
}
void RigidImplementPlacement() {
  auto request=Mixed(MotionKind::Tracked);
  request.body.shape=ShapeKind::VehicleHull;
  std::vector<std::vector<Point3>> parts(2);
  for (double x:{-.6,.6}) for (double z:{-1.,1.}) for (double y:{-.3,.3})
    parts[0].push_back({x,y,z});
  for (double x:{-1.2,1.2}) for (double z:{3.5,3.8}) for (double y:{-.98,-.3})
    parts[1].push_back({x,y,z});
  PhysicsWorld world(Scene());
  request.body.vehicleHull=PrepareVehicleHull(parts);
  Require(world.CheckPlacement(request).status==SpawnStatus::Occupied,"control blade should penetrate floor at wheel equilibrium");
  request.body.vehicleHull=PrepareChassisHull(parts,1);
  const auto before=world.Capture();
  const auto fit=world.CheckPlacement(request);
  Require(fit.status==SpawnStatus::Created && world.SamePhysicalState(before),"rigid blade equilibrium missing or impure");
  Require(world.Spawn(request).status==SpawnStatus::Created,"rigid blade spawn failed");
  const auto start=Read(world);
  double lowest=100;
  for (auto p:parts[1]) lowest=std::min(lowest,At(start,p).y);
  Require(std::abs(lowest)<.0005,"blade failed to contact the ground");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto parked=Read(world);
  Require(std::abs(parked.pose.position.y-start.pose.position.y)<.015 &&
      std::abs(At(parked,{0,-.98,3.5}).y)<.015,"native body did not retain fitted blade support");
  Require(world.Drive(world.Find(1),3,0),"rigid blade drive refused");
  for (unsigned i=0;i<100;++i) world.Tick();
  Require(Read(world).pose.position.z-parked.pose.position.z>4,"blade prevented traction on flat ground");
}
void CommonTurnCentre() {
  for (double steering:{-1.,-.5,.5,1.}) {
    auto request=Mixed(MotionKind::Wheeled);
    auto& c=request.body.chassis;
    c.axles.insert(c.axles.begin()+1,{{.75,-.25,-.5},.3,.2});
    PhysicsWorld world(Scene());
    auto car=world.Spawn(request);
    Require(car.status==SpawnStatus::Created,"turn centre fixture placement failed");
    Require(world.Drive(car.body,0,steering),"stationary steering rejected");
    world.Tick();
    const auto wheels=Wheels(world);
    const auto bend=std::tan(c.steeringRadians*steering)/c.SteeringWheelbase();
    std::size_t i=0;
    for (const auto& a:c.axles) for (unsigned side=0;side<a.WheelCount();++side) {
      // Rolling direction must be perpendicular to the radius at this tyre.
      const auto angle=wheels.at(i++).steering;
      const double x=a.WheelX(side==0)-1/bend,z=a.attachment.z-c.axles.front().attachment.z;
      Require(std::abs(x*std::sin(angle)+z*std::cos(angle))<1e-5,"wheels disagree on the turn centre");
    }
    const auto saved=world.Capture();
    Require(world.Drive(car.body,0,-steering),"opposite steering rejected");
    world.Tick();
    Require(world.Restore(saved),"steering checkpoint restore failed");
    const auto restored=Wheels(world);
    for (i=0;i<wheels.size();++i)
      Require(wheels[i].steering==restored.at(i).steering,"steering changed before the first restored tick");
  }
}
void SteeringRadius() {
  // Measure the chord traced by the fixed axle, independently of the
  // steering controller. The centre of mass follows a different circle.
  for (double gear:{-1.,1.}) for (double side:{-1.,1.}) {
    PhysicsWorld world(Scene());
    auto request=Mixed(MotionKind::Wheeled);
    const auto& c=request.body.chassis;
    const auto car=world.Spawn(request);
    Require(car.status==SpawnStatus::Created,"turn radius fixture placement failed");
    for (unsigned i=0;i<40;++i) world.Tick();
    const auto start=Read(world);
    Require(world.Drive(car.body,gear*2,side),"turn radius drive failed");
    for (unsigned i=0;i<80;++i) world.Tick();
    const auto end=Read(world);
    const Point3 axle{0,0,c.axles.front().attachment.z};
    const auto p=At(start,axle),q=At(end,axle);
    const auto a=Rotate(start.pose.rotation,{0,0,1}),b=Rotate(end.pose.rotation,{0,0,1});
    const double yaw=std::atan2(a.z*b.x-a.x*b.z,a.x*b.x+a.z*b.z);
    const double chord=std::hypot(q.x-p.x,q.z-p.z);
    const double expected=c.SteeringWheelbase()/std::tan(c.steeringRadians);
    Require(chord>2 && yaw*gear*side>0,"wrong turn direction or no travel");
    Require(std::abs(chord/(2*std::sin(.5*std::abs(yaw)))-expected)<.03*expected,
        "fixed axle missed its full-lock radius");
  }
  auto wide=Mixed(MotionKind::Wheeled);
  auto& c=wide.body.chassis;
  for (auto& axle:c.axles) axle.attachment.x=6.;
  const double tread=6.+c.axles.back().width*.5;
  Require(c.MinimumTurnRadius()==tread && c.SteeringLimit()<c.steeringRadians,
      "turn centre inside the tread on a wide chassis");
  PhysicsWorld world(Scene());
  const auto car=world.Spawn(wide);
  Require(car.status==SpawnStatus::Created && world.Drive(car.body,0,1),"wide chassis steering refused");
  world.Tick();
  const auto wheels=Wheels(world);
  Require(std::abs(wheels.at(2).steering-std::atan2(c.SteeringWheelbase(),tread-6.))<1e-5 &&
      wheels.at(3).steering>0,"inner tyre exceeded the wide chassis steering limit");
}
void SteeringVolume() {
  PhysicsWorld world(Scene()); const auto request=Mixed(MotionKind::Wheeled);
  Require(world.Spawn(request).status==SpawnStatus::Created,"steering footprint fixture failed");
  auto center=request.body.chassis.axles.back().attachment;
  center.y-=Wheels(world)[2].suspensionLength;
  auto obstacle=center; obstacle.x+=.28; obstacle.z+=.4;
  const auto unchanged=world.Capture();
  Require(world.Spawn(Tiny(At(Read(world),obstacle))).status==SpawnStatus::Occupied &&
      world.SamePhysicalState(unchanged),"placement ignored constant steering guard before wheel turn");
  world.Drive(world.Find(1),0,1); world.Tick();
  const auto wheels=Wheels(world);
  Require(wheels[2].steering>.4,"free stationary steering failed inside its reserved guard");
  center.y=request.body.chassis.axles.back().attachment.y-wheels[2].suspensionLength;
  const double radius=request.body.chassis.axles.back().radius*.9;
  center.x+=radius*std::sin(wheels[2].steering);
  center.z+=radius*std::cos(wheels[2].steering);
  const auto before=world.Capture();
  Require(world.Spawn(Tiny(At(Read(world),center))).status==SpawnStatus::Occupied && world.SamePhysicalState(before),
      "placement ignored the actual steered cylinder edge");
}
void NeighbourWheels(MotionKind kind) {
  PhysicsWorld world(Scene()); auto first=Mixed(kind),second=Mixed(kind,2);
  second.pose.position.z=10; second.pose.rotation={0,1,0,0};
  Require(world.Spawn(first).status==SpawnStatus::Created && world.Spawn(second).status==SpawnStatus::Created,
      "mixed wheel neighbour fixture failed");
  world.Drive(world.Find(1),4,0); world.Drive(world.Find(2),4,0);
  for (unsigned i=0;i<220;++i) {
    world.Tick();
    Require(Read(world,2).pose.position.z-Read(world,1).pose.position.z>3.69,
        "head-on protruding wheels crossed before hull-based braking");
  }
  const auto before=Read(world,1);
  Require(std::abs(before.linearVelocity.z)<.1,"mixed wheel neighbour guard keeps driving into tires");
  world.Drive(world.Find(1),-3,0); world.Drive(world.Find(2),0,0);
  for (unsigned i=0;i<80;++i) world.Tick();
  Require(Read(world,1).pose.position.z<before.pose.position.z-2,"wheel guard blocks backing away");
}
void UnloadedTrackTurn() {
  PhysicsWorld world(Scene());
  auto request=Mixed(MotionKind::Tracked);
  request.mode=SpawnMode::Airborne;
  request.pose.position.y=20;
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created && world.Drive(spawn.body,0,1),"unloaded turn setup");
  const auto& p=request.body.chassis;
  const double target=p.pivotTurnRate*p.axles.back().attachment.x;
  double maximum=0;
  for (unsigned tick=0;tick<45;++tick) {
    world.Tick();
    const auto wheels=Wheels(world);
    for (std::size_t i=0;i<wheels.size();++i) {
      Require(!wheels[i].contact,"unloaded track fixture reached the floor");
      const double speed=std::abs(wheels[i].angularVelocity)*p.axles[i/2].radius;
      maximum=std::max(maximum,speed);
    }
  }
  Require(maximum>.9*target && maximum<target+.01,"pivot accumulated excess kinetic energy in unloaded tracks");
}
void ArticulatedPadTraction() {
  PhysicsWorld world(Scene());
  auto r=Mixed(MotionKind::Tracked);
  r.body.chassis.articulatedPads=true;
  r.body.chassis.boostFactor=2.;
  r.mode=SpawnMode::Airborne; r.pose.position.y=12;
  Require(world.Spawn(r).status==SpawnStatus::Created && world.Drive(world.Find(1),3,1,2,true),"airborne boosted pad setup");
  for (unsigned i=0;i<30;++i) world.Tick();
  const auto falling=Read(world);
  Require(std::hypot(falling.linearVelocity.x,falling.linearVelocity.z)<.001 &&
      std::abs(falling.angularVelocity.y)<.001,"pads drove without support");
  Require(world.Remove(world.Find(1)),"pad remove");
  r.mode=SpawnMode::Grounded;
  Require(world.Spawn(r).status==SpawnStatus::Created,"ground pad setup");
  for (unsigned i=0;i<20;++i) world.Tick();
  const auto start=Read(world);
  Require(world.Drive(world.Find(1),0,1),"pad pivot refused");
  for (unsigned i=0;i<40;++i) world.Tick();
  const auto turning=Read(world);
  Require(turning.angularVelocity.y>.3 && std::hypot(turning.pose.position.x-start.pose.position.x,
      turning.pose.position.z-start.pose.position.z)<.4,"pad pivot translated or failed to turn");
  const auto saved=world.Capture();
  const auto run=[&] {
    Require(world.Drive(world.Find(1),0,0,3),"pad sideways drive refused");
    for (unsigned i=0;i<80;++i) world.Tick();
    const auto moving=Read(world);
    const auto side=RotateVector(turning.pose.rotation,{1,0,0});
    Require((moving.pose.position.x-turning.pose.position.x)*side.x+(moving.pose.position.z-turning.pose.position.z)*side.z>3,
        "ground pads failed to advance");
  };
  run();
  const auto expected=world.Capture();
  Require(world.Remove(world.Find(1)) && world.Restore(saved),"pad restore failed");
  run();
  Require(world.SamePhysicalState(expected),"pad traction diverged after topology restore");
  Point3 drive;
  Require(world.Drive(world.Find(1),0,0,3,true) && world.ReadChassisTravel(world.Find(1),drive) &&
      drive.x==6 && drive.z==0,"boosted pads lost their lateral command");
}
void DriveBoost(MotionKind kind) {
  auto request=Mixed(kind);
  auto& profile=request.body.chassis;
  profile.boostFactor=2.5;
  PhysicsWorld world(Scene());
  Require(world.Spawn(request).status==SpawnStatus::Created,"boost chassis spawn failed");
  const auto start=world.Capture();
  const auto advance=[&](unsigned ticks){ for (unsigned i=0;i<ticks;++i) world.Tick(); };
  Require(world.Drive(world.Find(1),profile.speed,0),"nominal drive refused");
  advance(72);
  const double nominal=Read(world).linearVelocity.z;
  Require(world.Restore(start) && world.Drive(world.Find(1),profile.speed,0,0,true),"boost drive refused");
  advance(72);
  const double boosted=Read(world).linearVelocity.z;
  Require(nominal>1. && boosted>nominal+1.,"boost did not increase chassis speed");
  constexpr std::uint64_t build=1;
  const auto save=world.CaptureArchive(build);
  advance(8);
  const auto expected=world.Capture();
  Require(world.RestoreArchive(save,build,[&](auto,auto){return request.body;}),"boost archive restore failed");
  advance(8);
  Require(world.SamePhysicalState(expected),"powered chassis diverged after load");
  Require(world.Drive(world.Find(1),profile.speed,0),"boost release refused");
  Point3 command;
  Require(world.ReadChassisTravel(world.Find(1),command) && command.z==profile.speed,"release retained boosted target speed");
  advance(72);
  const double released=Read(world).linearVelocity.z;
  Require(released<boosted && std::abs(released-profile.speed)<.5,"chassis did not settle to nominal speed after release");
  Require(world.Drive(world.Find(1),-profile.reverseSpeed,0,0,true) && world.ReadChassisTravel(world.Find(1),command) &&
      command.z==-profile.reverseSpeed*profile.boostFactor,"reverse drive lost its own speed limit");
  std::cout<<"chassis boost kind="<<int(kind)<<" nominal="<<nominal<<" boosted="<<boosted<<" released="<<released<<" m/s\n";
}
void ProfileRefusals() {
  PhysicsWorld world(Scene()); const auto before=world.Capture();
  auto soles=Mixed(MotionKind::Wheeled);
  soles.body.chassis.trailingSupportAxles=1;
  Require(world.Spawn(soles).status==SpawnStatus::Invalid,"accepted a supporting sole in place of the only fixed road axle");
  auto r=Mixed(MotionKind::Wheeled); r.body.chassis.axles[1].width=std::numeric_limits<double>::quiet_NaN();
  Require(world.Spawn(r).status==SpawnStatus::Invalid,"non-finite per-axle width accepted");
  r=Mixed(MotionKind::Wheeled); r.body.chassis.axles[1].attachment.x=.2;
  Require(world.Spawn(r).status==SpawnStatus::Invalid,"overlapping steering footprints accepted");
  r=Mixed(MotionKind::Tracked); r.body.chassis.axles[1].attachment.z=-1.5;
  Require(world.Spawn(r).status==SpawnStatus::Invalid,"overlapping longitudinal wheel pairs accepted");
  r=Mixed(MotionKind::Tracked); r.body.chassis.axles[0].attachment.z=2; r.body.chassis.axles[1].attachment.z=3.5;
  Require(world.Spawn(r).status==SpawnStatus::NoSupport,"COM outside effective wheel support was admitted");
  Require(world.SamePhysicalState(before),"rejected per-axle profile changed physical state");
}
}

void CheckPerAxleChassis() {
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    MixedMotion(kind); DriveBoost(kind); OverhangPlacement(kind); NeighbourWheels(kind);
  }
  SingleWheel(); CommonTurnCentre(); SteeringRadius(); SteeringVolume();
  UnloadedTrackTurn(); ArticulatedPadTraction(); RigidImplementPlacement(); ProfileRefusals();
  std::cout << "PASS per-axle independent radius-height-width asymmetric-support bounds occupancy steering neighbours\n";
}
