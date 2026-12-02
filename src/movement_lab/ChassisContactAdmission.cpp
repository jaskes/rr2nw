#include "PhysicsWorld.h"
#include "ChassisShape.h"
#include "PhysicsTransform.h"
#include "ContactDepth.h"
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
std::shared_ptr<WorldDefinition> Scene() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="chassis-passive-unit-contact-v1";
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
SpawnRequest Chassis(MotionKind kind) {
  SpawnRequest r; r.body.unit=1; r.body.motion=kind; r.body.mass=1500;
  r.body.dimensions={.7,.35,1.5};
  r.body.chassis.axles={{{.95,-.25,-2},.3,.2},{{.95,.05,1.25},.6,.35}};
  r.supportMinimumY=-.1; r.supportMaximumY=.1;
  return r;
}
SpawnRequest Block(Point3 position,double mass=10) {
  SpawnRequest r; r.body.unit=2; r.body.dimensions={.08,.08,.08};
  r.body.mass=mass; r.body.friction=0; r.pose.position=position;
  r.supportMinimumY=-.1; r.supportMaximumY=.1;
  return r;
}
BodyState Read(PhysicsWorld& world,UnitId id) {
  BodyState result; Require(world.Read(world.Find(id),result),"passive wheel-contact body unavailable"); return result;
}
Point3 Rotate(Quaternion q,Point3 v) {
  const Point3 t{2*(q.y*v.z-q.z*v.y),2*(q.z*v.x-q.x*v.z),2*(q.x*v.y-q.y*v.x)};
  return {v.x+q.w*t.x+q.y*t.z-q.z*t.y,v.y+q.w*t.y+q.z*t.x-q.x*t.z,
      v.z+q.w*t.z+q.x*t.y-q.y*t.x};
}
Point3 Local(const BodyState& chassis,const BodyState& other) {
  const auto p=other.pose.position,c=chassis.pose.position;
  const auto q=chassis.pose.rotation;
  return Rotate({-q.x,-q.y,-q.z,q.w},{p.x-c.x,p.y-c.y,p.z-c.z});
}
double FrontHalfWidth(MotionKind kind) {
  // Independent maximum projection of the front tyre's width/radius through
  // the permitted 30 degree steer, not its instantaneous animation pose.
  return kind==MotionKind::Wheeled ? .175*std::cos(3.141592653589793/6)+.6*.5 : .175;
}
JPH::RefConst<JPH::Shape> Guard(MotionKind kind) {
  JPH::RefConst<JPH::Shape> hull=new JPH::BoxShape(JPH::Vec3(.7f,.35f,1.5f),.005f);
  return BuildChassisCollisionShape(Chassis(kind).body,hull);
}
double Depth(const JPH::Shape& a,const JPH::Shape& b,const BodyState& first,const BodyState& second) {
  const auto matrix=[](const Pose& pose,Point3 base) {
    const auto q=pose.rotation;
    auto result=RotationMatrix(JPH::Quat(float(q.x),float(q.y),float(q.z),float(q.w)));
    result.SetTranslation(JPH::Vec3(float(pose.position.x-base.x),float(pose.position.y-base.y),float(pose.position.z-base.z)));
    return result;
  };
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
  JPH::CollideShapeSettings query; query.mCollectFacesMode=JPH::ECollectFacesMode::CollectFaces;
  JPH::CollisionDispatch::sCollideShapeVsShape(&a,&b,JPH::Vec3::sOne(),JPH::Vec3::sOne(),
      matrix(first.pose,first.pose.position),matrix(second.pose,first.pose.position),{},{},query,hits);
  double depth=0;
  for (const auto& hit:hits.mHits) depth=std::max(depth,double(ContactNormalPenetration(hit,{},JPH::RVec3::sZero())));
  return depth;
}
void SideEntry(MotionKind kind) {
  PhysicsWorld world(Scene());
  Require(world.Spawn(Chassis(kind)).status==SpawnStatus::Created,"passive side fixture chassis failed");
  Require(world.Spawn(Block({3,99,1.25})).status==SpawnStatus::Created,"passive side fixture block failed");
  Require(world.ApplyImpulse(world.Find(2),{-50,0,0}),"passive side impulse rejected");
  const double edge=.95+FrontHalfWidth(kind);
  double nearest=100;
  for (unsigned tick=0;tick<100;++tick) {
    world.Tick(); const auto p=Local(Read(world,1),Read(world,2));
    nearest=(std::min)(nearest,p.x);
    // The 8 cm cube cannot pass behind the outer guard plane. A 3 cm solver
    // contact band is allowed; this test is against gross passage, not zero slop.
    Require(p.x>edge+.08-.03,"passive rigid crossed the wheel-only side volume");
  }
  Require(nearest<edge+.2,"passive side fixture never reached the guard");
  const auto checkpoint=world.Capture();
  for (unsigned i=0;i<30;++i) world.Tick();
  const auto expected=world.Capture();
  Require(world.Remove(world.Find(1)) && world.Restore(checkpoint),"passive contact restore failed");
  for (unsigned i=0;i<30;++i) world.Tick();
  Require(world.SamePhysicalState(expected),"passive compound contacts diverged after restore");
  std::cout << "chassis passive side kind=" << int(kind) << " nearest-x=" << nearest << " restore PASS\n";
}
void ChassisLaneClearance(MotionKind kind,bool walker) {
  for (const bool inFootLane:{false,true}) {
    PhysicsWorld world(Scene());
    auto request=Chassis(kind);
    request.body.chassis.articulatedPads=walker;
    const auto chassis=world.Spawn(request);
    const auto block=world.Spawn(Block({inFootLane ? .95 : 0.,0,3.},500));
    Require(chassis.status==SpawnStatus::Created && block.status==SpawnStatus::Created,"chassis clearance setup failed");
    const auto start=Read(world,2).pose.position;
    Require(world.Drive(chassis.body,2,0),"chassis clearance drive refused");
    for (unsigned i=0;i<160;++i) world.Tick();
    const auto travelled=Read(world,1).pose.position.z;
    const auto end=Read(world,2).pose.position;
    std::cout<<"chassis traffic kind="<<int(kind)<<" walker="<<walker<<" wheel_lane="<<inFootLane<<" travelled_m="<<travelled<<'\n';
    Require(inFootLane ? travelled<1.2 : travelled>4.5,"chassis stopped on empty space or crossed an occupied wheel lane");
    Require(std::hypot(end.x-start.x,end.z-start.z)<.02,"chassis displaced a body on the road");
  }
}
void Falling(MotionKind kind,bool blockFirst,bool third) {
  PhysicsWorld world(Scene());
  auto block=Block({.95,4,1.25},2); block.mode=SpawnMode::Airborne;
  if (blockFirst) Require(world.Spawn(block).status==SpawnStatus::Created,"fall fixture block failed");
  Require(world.Spawn(Chassis(kind)).status==SpawnStatus::Created,"fall fixture chassis failed");
  if (!blockFirst) Require(world.Spawn(block).status==SpawnStatus::Created,"fall fixture block failed");
  if (third) {
    auto neighbour=block; neighbour.body.unit=3; neighbour.pose.position.x+=.5;
    const auto spawned=world.Spawn(neighbour);
    Require(spawned.status==SpawnStatus::Created && world.ApplyImpulse(spawned.body,{-1.2,0,0}),"neighbouring box failed");
  }
  const auto guard=Guard(kind);
  const JPH::BoxShape cube(JPH::Vec3::sReplicate(.08f),.005f);
  double lowest=100,guardDepth=0,pairDepth=0,transferred=0;
  for (unsigned i=0;i<100;++i) {
    world.Tick(); const auto car=Read(world,1),box=Read(world,2);
    const auto p=Local(car,box);
    lowest=(std::min)(lowest,p.y);
    guardDepth=std::max(guardDepth,Depth(*guard,cube,car,box));
    if (third) {
      const auto neighbour=Read(world,3);
      guardDepth=std::max(guardDepth,Depth(*guard,cube,car,neighbour));
      pairDepth=std::max(pairDepth,Depth(cube,cube,box,neighbour));
      if (box.pose.position.y>2 && neighbour.pose.position.y>2) transferred=std::max(transferred,-box.linearVelocity.x);
    }
  }
  std::cout<<"wheel impact kind="<<int(kind)<<" box_first="<<blockFirst<<" third="<<third
           <<" guard_depth="<<guardDepth<<" box_depth="<<pairDepth<<'\n';
  Require(guardDepth<=.00101 && pairDepth<=.00101,"wheel impact exceeded 1 mm contact skin plus numerical tolerance");
  if (third) Require(transferred>.15,"falling boxes never struck each other above the guard");
  if (!third) Require(lowest>.05+.6+.08-.03,"falling rigid crossed the wheel-only top volume");
  Require(lowest<.9,"fall fixture never reached the wheel guard");
}
void MovingImpact(MotionKind kind,bool blockFirst) {
  // Pick a location in the path of a wheel on a vehicle already accelerating.
  // Both native bodies can be CCD candidates when the light box lands.
  PhysicsWorld reference(Scene());
  const auto seed=reference.Spawn(Chassis(kind));
  Require(seed.status==SpawnStatus::Created && reference.Drive(seed.body,2,0),"moving fixture setup");
  for (unsigned i=0;i<28;++i) reference.Tick();
  const auto car=Read(reference,1);
  const auto front=Rotate(car.pose.rotation,{.95,.65,1.25});
  auto block=Block({car.pose.position.x+front.x,4,car.pose.position.z+front.z},2);
  block.mode=SpawnMode::Airborne;
  PhysicsWorld world(Scene());
  if (blockFirst) Require(world.Spawn(block).status==SpawnStatus::Created,"moving box first");
  const auto vehicle=world.Spawn(Chassis(kind));
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,2,0),"moving chassis refused");
  if (!blockFirst) Require(world.Spawn(block).status==SpawnStatus::Created,"moving box last");
  double worst=0;
  const auto guard=Guard(kind);
  const JPH::BoxShape cube(JPH::Vec3::sReplicate(.08f),.005f);
  bool reached=false;
  for (unsigned i=0;i<72;++i) {
    world.Tick();
    const auto chassis=Read(world,1),box=Read(world,2);
    const auto p=Local(chassis,box);
    if (std::abs(p.x-.95)<.1 && std::abs(p.z-1.25)<.35 && p.y<.75) {
      reached=true;
      Require(p.y>.65,"falling box passed through the moving guard");
    }
    worst=std::max(worst,Depth(*guard,cube,chassis,box));
  }
  std::cout<<"moving wheel impact kind="<<int(kind)<<" box_first="<<blockFirst<<" depth="<<worst<<'\n';
  Require(reached && worst<=.00101,"moving wheel impact missed or exceeded the overlap limit");
}
void PassivePush(MotionKind kind) {
  PhysicsWorld world(Scene());
  Require(world.Spawn(Chassis(kind)).status==SpawnStatus::Created,"push fixture chassis failed");
  Require(world.Spawn(Block({2,99,1.25},20000)).status==SpawnStatus::Created,"push fixture block failed");
  // No Drive call: this impulse must be stopped by native contacts, not an
  // intent sweep. The neighbour is too low for the old hull to touch it.
  Require(world.ApplyImpulse(world.Find(1),{6000,0,0}),"passive chassis impulse rejected");
  const double edge=.95+FrontHalfWidth(kind);
  double nearest=100;
  for (unsigned tick=0;tick<70;++tick) {
    world.Tick(); const auto p=Local(Read(world,1),Read(world,2));
    nearest=(std::min)(nearest,p.x);
    Require(p.x>edge+.08-.03,"passively pushed chassis passed through its tyre neighbour");
  }
  Require(nearest<edge+.25,"passive push fixture did not reach the neighbour");
}
void DistantFall() {
  PhysicsWorld near(Scene()),remote(Scene());
  auto car=Chassis(MotionKind::Wheeled);
  Require(near.Spawn(car).status==SpawnStatus::Created && remote.Spawn(car).status==SpawnStatus::Created,"remote fixture");
  auto block=Block({16,18,0},2); block.mode=SpawnMode::Airborne;
  const auto falling=remote.Spawn(block);
  Require(falling.status==SpawnStatus::Created && remote.ApplyImpulse(falling.body,{0,-55,0}),"remote fall failed");
  for (unsigned i=0;i<40;++i) {
    near.Tick(); remote.Tick();
    const auto a=Read(near,1),b=Read(remote,1);
    Require(a.pose.position.x==b.pose.position.x && a.pose.position.y==b.pose.position.y &&
        a.pose.position.z==b.pose.position.z && a.pose.rotation.x==b.pose.rotation.x &&
        a.pose.rotation.y==b.pose.rotation.y && a.pose.rotation.z==b.pose.rotation.z &&
        a.pose.rotation.w==b.pose.rotation.w,"distant fall changed the resting chassis");
  }
}
void CharacterEntry(MotionKind kind) {
  PhysicsWorld world(Scene());
  Require(world.Spawn(Chassis(kind)).status==SpawnStatus::Created,"character side chassis failed");
  auto character=Block({3,99,1.25},70);
  character.body.motion=MotionKind::Character; character.body.shape=ShapeKind::Capsule;
  character.body.dimensions={.12,.12,.12};
  character.body.character.stepUp=.1;
  Require(world.Spawn(character).status==SpawnStatus::Created,"character side spawn failed");
  Require(world.MoveCharacter(world.Find(2),{-3,0,0}),"character side intent rejected");
  const double edge=.95+FrontHalfWidth(kind);
  double nearest=100;
  for (unsigned tick=0;tick<80;++tick) {
    world.Tick(); const auto p=Local(Read(world,1),Read(world,2));
    nearest=(std::min)(nearest,p.x);
    Require(p.x>edge+.12-.015,"character walked through the wheel-only side volume");
  }
  Require(nearest<edge+.2,"character did not reach the wheel guard");
}

void ScriptedExit(MotionKind kind) {
  PhysicsWorld world(Scene());
  auto request=Chassis(kind);
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule;
    request.body.dimensions={.35,.55,.35};
    request.body.mass=70;
  }
  const auto player=world.Spawn(request);
  auto barrier=Block({8,1,0},1500);
  barrier.body.dimensions={1,1.5,1};
  Require(player.status==SpawnStatus::Created && world.Spawn(barrier).status==SpawnStatus::Created,
      "scripted exit fixture failed");
  Require(kind==MotionKind::Character ? world.MoveCharacter(player.body,{0,0,2}) : world.Drive(player.body,2,0),
      "scripted exit movement refused");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(Read(world,1).linearVelocity.z>.1,"scripted exit fixture never moved");
  const auto moving=world.Capture();
  Require(world.PlaceAtExit(player.body,{8,3,0},3)==SpawnStatus::Occupied && world.SamePhysicalState(moving),
      "blocked script exit changed a live body");
  Require(world.PlaceAtExit(player.body,{-7,3,0},3)==SpawnStatus::Created,"open script exit refused");
  BodyState state;
  const auto stopped=[](Point3 v){return v.x==0 && v.y==0 && v.z==0;};
  Require(world.Read(player.body,state) && std::abs(state.pose.position.x+7)<.001 &&
      std::abs(state.pose.position.z)<.001 && stopped(state.linearVelocity) && stopped(state.angularVelocity),
      "script exit lost identity, placement or velocity reset");
  for (unsigned i=0;i<40;++i) world.Tick();
  Require(world.Read(player.body,state) && std::hypot(state.pose.position.x+7,state.pose.position.z)<.05 &&
      state.pose.position.y>0 && state.pose.position.y<2,"script exit retained motion or lost its support");
}

void PassengerAtSurface() {
  auto scene=Scene();
  auto ceiling=scene->scene.placements.front();
  ceiling.transform[1][3]=3;
  scene->scene.placements.push_back(ceiling);
  PhysicsWorld world(scene);
  const auto vehicle=world.Spawn(Chassis(MotionKind::Wheeled)).body;
  Require(vehicle.unit!=0,"missing vehicle in boarding clearance test");
  SpawnRequest person;
  person.body.unit=100; person.body.motion=MotionKind::Character; person.body.shape=ShapeKind::Capsule;
  person.body.dimensions={1,0,1}; person.mode=SpawnMode::Airborne;
  // At the 01N garage the settled sphere overlaps the floor by 1/65536 m.
  // Both sides must still distinguish moving away from crossing a face.
  for (double y:{1.,2.,1.-1./65536,2.+1./65536}) {
    person.pose.position={8,y,0};
    const auto body=world.Spawn(person);
    Require(body.status==SpawnStatus::Created,"could not stage a touching passenger");
    Require(world.CanReachCabin(body.body,vehicle,{4,1.5,0},20),"surface rejected departing passenger");
    Require(!world.CanReachCabin(body.body,vehicle,{4,.8,0},20),"passenger crossed floor");
    Require(!world.CanReachCabin(body.body,vehicle,{4,2.2,0},20),"passenger crossed ceiling");
    Require(world.Remove(body.body),"could not remove touching passenger");
  }
  SpawnRequest exit;
  Require(world.FindPassengerExit(vehicle,person.body,{0,4.1,0},{1,0,0},exit)==SpawnStatus::Occupied,
      "exit projected a passenger through a solid deck");
}

void InspectParkedChassis(MotionKind kind) {
  PhysicsWorld world(Scene());
  const auto car=world.Spawn(Chassis(kind));
  Require(car.status==SpawnStatus::Created,"could not park chassis on test floor");
  for (unsigned i=0;i<60;++i) world.Tick();
  const auto parked=Read(world,1).pose;
  std::vector<HullOverlap> hits;
  Require(world.InspectHullOverlaps(car.body,parked,hits) && hits.empty(),
      "parked chassis reported wheel clearance below the road as a hull overlap");
  auto lowered=parked;
  lowered.position.y=0;
  Require(world.InspectHullOverlaps(car.body,lowered,hits) && std::any_of(hits.begin(),hits.end(),
      [](const HullOverlap& h){return h.surface && h.depth>0;}),"buried chassis missed the road surface");

  auto traffic=Block({4,parked.position.y,1.25});
  traffic.mode=SpawnMode::Airborne;
  Require(world.Spawn(traffic).status==SpawnStatus::Created,"could not place traffic alongside front wheel");
  auto alongside=parked;
  alongside.position.x=4-.95;
  Require(world.InspectHullOverlaps(car.body,alongside,hits) && std::any_of(hits.begin(),hits.end(),
      [&](const HullOverlap& h){return h.unit==traffic.body.unit;}),"chassis missed traffic at wheel outside hull");
}
void WheelDriveAgainstWall() {
  auto scene=Scene();
  scene->boxSurfaces.push_back({{{0,2,6},{}},{6,3,.5}});
  PhysicsWorld world(scene);
  auto truck=Chassis(MotionKind::Wheeled);
  truck.body.mass=4500;
  const auto vehicle=world.Spawn(truck);
  Require(vehicle.status==SpawnStatus::Created && world.Drive(vehicle.body,8,0),"could not drive into the wall");
  double peak=0;
  std::vector<WheelState> wheels;
  for (unsigned i=0;i<240;++i) {
    world.Tick();
    Require(world.ReadWheels(vehicle.body,wheels) && wheels.size()==4,"lost driven wheels at the wall");
    for (std::size_t j=0;j<wheels.size();++j)
      peak=std::max(peak,std::abs(wheels[j].angularVelocity)*truck.body.chassis.axles[j/2].radius);
  }
  const auto state=Read(world,truck.body.unit);
  Require(state.pose.position.z>3 && state.pose.position.z<4.1 && std::abs(state.linearVelocity.z)<.1,
      "wheeled chassis did not come to rest against the wall");
  std::cout<<"wall wheel peak_m_s="<<peak<<'\n';
  Require(peak<2*truck.body.chassis.speed,"wheel rim speed ran away under sustained throttle");
}

void PassengerExit() {
  PhysicsWorld world(Scene());
  const auto vehicle=world.Spawn(Chassis(MotionKind::Wheeled)).body;
  BodyDefinition person;
  person.unit=100; person.shape=ShapeKind::Capsule; person.motion=MotionKind::Character;
  person.dimensions={.35,.7,.35};
  SpawnRequest exit;
  const auto before=world.Capture();
  Require(world.FindPassengerExit(vehicle,person,{0,1.3,0},{1,0,0},exit)==SpawnStatus::Created &&
      exit.pose.position.x>1 && world.SamePhysicalState(before),"open door exit failed");
  auto approach=exit;
  approach.pose.position.x+=5;
  const auto pedestrian=world.Spawn(approach);
  Require(pedestrian.status==SpawnStatus::Created && world.CanReachCabin(pedestrian.body,vehicle,{0,1.3,0},20),
      "open approach to the cabin rejected");
  const Point3 muzzle{approach.pose.position.x,1.3,0},aim{0,1.3,0};
  Require(world.ClearFireLine(pedestrian.body,vehicle,muzzle,aim),"open firing line blocked by shooter or target");
  auto barrier=Block({3,0,0});
  barrier.body.dimensions={.05,2,2};
  const auto obstruction=world.Spawn(barrier);
  Require(obstruction.status==SpawnStatus::Created && !world.CanReachCabin(pedestrian.body,vehicle,{0,1.3,0},20),
      "passenger boarded through a wall");
  Require(!world.ClearFireLine(pedestrian.body,vehicle,muzzle,aim) &&
      !world.ClearFireLine(vehicle,pedestrian.body,aim,muzzle),"shot crossed intervening body");
  Require(world.Remove(obstruction.body) && world.Remove(pedestrian.body),"boarding fixture cleanup failed");
  for (unsigned side=0;side<4;++side) {
    auto wall=Block(exit.pose.position);
    wall.body.unit=10+side; wall.body.dimensions={.25,1,.25};
    Require(world.Spawn(wall).status==SpawnStatus::Created,"door blocker failed");
    const auto checkpoint=world.Capture();
    const auto status=world.FindPassengerExit(vehicle,person,{0,1.3,0},{1,0,0},exit);
    Require(status==(side==3 ? SpawnStatus::Occupied : SpawnStatus::Created) && world.SamePhysicalState(checkpoint),
        "blocked exit selected an occupied door or mutated the vehicle");
  }
  auto high=Chassis(MotionKind::Tracked); high.body.unit=30;
  high.mode=SpawnMode::Airborne; high.pose.position={12,12,0};
  const auto airborne=world.Spawn(high);
  Require(airborne.status==SpawnStatus::Created && world.FindPassengerExit(airborne.body,person,{12,13,0},{1,0,0},exit)==SpawnStatus::NoSupport,
      "airborne chassis offered a ground exit onto a distant floor");
  Require(world.FindPassengerExit(airborne.body,person,{12,13,0},{1,0,0},exit,SpawnMode::Airborne)==SpawnStatus::Created &&
      exit.mode==SpawnMode::Airborne && exit.pose.position.y==13,"airborne ejection snapped to floor");
  const auto sealed=world.Capture();
  Require(world.ReleasePassengerAtSeat(vehicle,person,{0,.25,0}).status==SpawnStatus::Occupied &&
      world.SamePhysicalState(sealed),"sealed cabin released passenger inside the floor");
  const auto pilot=world.ReleasePassengerAtSeat(vehicle,person,{0,1.3,0});
  BodyState walker;
  Require(pilot.status==SpawnStatus::Created && !world.Read(vehicle,walker) && world.Read(pilot.body,walker) &&
      std::abs(walker.pose.position.y-1.3)<1.e-6,"destroyed cabin and pilot have conflicting bodies");
}
}
void CheckChassisUnitContacts() {
  WheelDriveAgainstWall();
  DistantFall();
  ChassisLaneClearance(MotionKind::Tracked,true);
  ChassisLaneClearance(MotionKind::Wheeled,false);
  ChassisLaneClearance(MotionKind::Tracked,false);
  PassengerAtSurface();
  PassengerExit();
  ScriptedExit(MotionKind::Character);
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    InspectParkedChassis(kind);
    ScriptedExit(kind);
    SideEntry(kind);
    for (bool first:{false,true}) {
      Falling(kind,first,false); Falling(kind,first,true); MovingImpact(kind,first);
    }
    PassivePush(kind); CharacterEntry(kind);
  }
  std::cout << "PASS chassis native Unit guards side-entry falling passive-push Character restore\n";
}
