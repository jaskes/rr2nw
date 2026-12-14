#include "PhysicsWorld.h"
#include "PhysicsFingerprint.h"
#include "PhysicsArchiveFiles.h"
#include "VehicleHull.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }

void FlatPanelCollision() {
  const std::vector<std::vector<Point3>> parts={
      {{-1,-1,-1},{1,-1,-1},{0,-1,1},{0,0,0}},
      {{-4,2,-1},{4,2,-1},{0,2,3}}};
  const auto body=PrepareVehicleHull(parts);
  const auto radius=body->shape->GetInnerRadius();
  Require(radius>0 && radius<=PhysicsWorld::ContactSkin*1.01,
      "a flat panel made the compound invalid for a linear cast");
  const auto top=body->shape->GetLocalBounds().mMax.GetY();
  Require(std::abs(top-(2+PhysicsWorld::ContactSkin))<1e-5,"sheet changed the authored silhouette beyond its skin");
  Require(body->geometryFingerprint!=HullGeometryFingerprint(parts,std::nullopt,0,std::nullopt),
      "save identity omitted collision sheet thickness");
}

std::shared_ptr<WorldDefinition> Scene() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="physics-owner-fixture-v1";
  scene->bounds={{-30,-10,-30},{30,100,30}};
  StaticModel floor;
  floor.mesh.vertices={{-20,0,-20},{-20,0,20},{20,0,20},{20,0,-20}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  StaticModel bridge;
  bridge.mesh.vertices={{-3,5,-3},{-3,5,3},{3,5,3},{3,5,-3}};
  bridge.mesh.triangles=floor.mesh.triangles;
  scene->scene.models={floor,bridge};
  for (unsigned i=0; i<2; ++i) {
    StaticPlacement placement{};
    placement.model=i;
    for (unsigned row=0; row<3; ++row) placement.transform[row][row]=1;
    scene->scene.placements.push_back(placement);
  }
  return scene;
}
SpawnRequest Ground(UnitId id,double x=0,double z=0) {
  SpawnRequest request;
  request.body.unit=id;
  request.body.dimensions={0.5,1,0.5};
  request.pose.position={x,99,z}; // Deliberately wrong marker height.
  request.supportMinimumY=-1;
  request.supportMaximumY=2;
  return request;
}
BodyState Read(PhysicsWorld& world,BodyHandle body) {
  BodyState result;
  Require(world.Read(body,result),"body handle rejected");
  return result;
}

void FixedHullOnCrest() {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="fixed hull on a convex terrain seam";
  scene->terrain={4,4,10.,.025,{}};
  for (unsigned row=0;row<4;++row)
    scene->terrain.samples.insert(scene->terrain.samples.end(),{20,20,15,10});
  PhysicsWorld world(scene);
  std::vector<Point3> base;
  for (double x:{-.6,.6}) for (double y:{-.82,.82}) for (double z:{-1.35,.8})
    base.push_back({x,y,z});
  auto request=Ground(1,10.02,-11.19);
  request.body.motion=MotionKind::Fixed;
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareLandingHull({base});
  request.pose.position.y=16.92;
  request.supportMaximumY=18.;
  Require(world.SelectGroundLayer(request,false),"missing floor at terrain seam");
  for (unsigned heading=0;heading<16;++heading) {
    const double halfYaw=heading*3.141592653589793/16.;
    request.pose.rotation={0,std::sin(halfYaw),0,std::cos(halfYaw)};
    const auto fit=world.CheckPlacement(request);
    Require(fit.status==SpawnStatus::Created && std::abs(fit.pose.position.y-5.82)<.04,
        "flat-bottomed mount did not settle across the crest");
  }
  PhysicsWorld bridge(Scene());
  request.pose.position={3.25,8,0};
  request.requiredSurface=2;
  request.centerSupportY=5.;
  request.supportMinimumY=4.75; request.supportMaximumY=5.25;
  Require(bridge.CheckPlacement(request).status==SpawnStatus::NoSupport,
      "overhanging mount rested outside the support polygon");
}

void SpawnAndHandles() {
  PhysicsWorld world(Scene());
  const auto ground=world.Spawn(Ground(1));
  Require(ground.status==SpawnStatus::Created && ground.surface==1,"ground spawn failed");
  Require(std::abs(Read(world,ground.body).pose.position.y-1)<0.005,"spawn used marker altitude");
  const auto unchanged=world.Capture();
  Require(world.Spawn(Ground(1,3)).status==SpawnStatus::DuplicateUnit,"duplicate unit accepted");
  Require(world.Spawn(Ground(2)).status==SpawnStatus::Occupied,"occupied spawn accepted");
  Require(world.Spawn(Ground(3,25)).status==SpawnStatus::NoSupport,"unsupported spawn accepted");
  auto invalid=Ground(4); invalid.pose.position.x=std::numeric_limits<double>::quiet_NaN();
  Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"NaN spawn accepted");
  invalid=Ground(4); invalid.body.dimensions.x=-1;
  Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"negative shape accepted");
  auto airborne=Ground(4); airborne.mode=SpawnMode::Airborne; airborne.pose.position={30,10,0};
  Require(world.Spawn(airborne).status==SpawnStatus::OutOfBounds,"partial out-of-bounds body accepted");
  Require(world.SamePhysicalState(unchanged) && world.UnitCount()==1,"rejected spawn changed world");
  auto upper=Ground(5);
  upper.supportMinimumY=4; upper.supportMaximumY=6; upper.requiredSurface=2;
  const auto onBridge=world.Spawn(upper);
  Require(onBridge.status==SpawnStatus::Created && onBridge.surface==2,"explicit bridge layer failed");
  Require(std::abs(Read(world,onBridge.body).pose.position.y-6)<0.005,"bridge spawn snapped below bridge");
  auto overhang=upper; overhang.body.unit=6; overhang.pose.position.x=3.2;
  Require(world.Spawn(overhang).status==SpawnStatus::NoSupport,"unsupported footprint accepted");
  auto tooTall=Ground(7,2); tooTall.body.dimensions.y=3;
  Require(world.Spawn(tooTall).status==SpawnStatus::Occupied,"ceiling intersection accepted");
  Require(world.Remove(ground.body),"remove failed");
  const auto replacement=world.Spawn(Ground(1));
  Require(replacement.status==SpawnStatus::Created,"reuse of removed unit ID failed");
  BodyState ignored;
  Require(!world.Read(ground.body,ignored) && !world.ApplyImpulse(ground.body,{1,0,0}) &&
          !world.Remove(ground.body),"stale handle aliases new body");
  for (unsigned i=0; i<200; ++i) world.Tick();
  Require(std::abs(Read(world,replacement.body).pose.position.y-1)<0.005,"grounded body sank or floated");
  Require(std::abs(Read(world,onBridge.body).pose.position.y-6)<0.005,"bridge body sank or floated");
  std::cout << "PASS transactional-spawn layers footprint ceiling stale-handles\n";
}

void RestoreTopology() {
  const auto definition=Scene();
  PhysicsWorld world(definition);
  auto first=world.Spawn(Ground(21,-8,8));
  auto second=world.Spawn(Ground(22,8,8));
  Require(first.status==SpawnStatus::Created && second.status==SpawnStatus::Created,"restore fixture spawn");
  Require(world.ApplyImpulse(first.body,{400,30,0}),"fixture impulse");
  for (unsigned i=0; i<7; ++i) world.Tick();
  const auto start=world.Capture();
  for (unsigned i=0; i<2000; ++i) world.Tick();
  const auto expected=world.Capture();
  Require(world.Remove(first.body),"fixture delete before restore");
  Require(world.Spawn(Ground(23,-8,-8)).status==SpawnStatus::Created,"fixture new topology");
  Require(world.Restore(start),"transactional topology restore failed");
  Require(world.UnitCount()==2 && world.Find(21).unit==21 && world.Find(23).unit==0,"restored topology differs");
  BodyState ignored;
  Require(!world.Read(second.body,ignored),"restore retained stale external handle");
  Require(world.SamePhysicalState(start),"exact restored state differs before continuation");
  for (unsigned i=0; i<2000; ++i) world.Tick();
  Require(world.SamePhysicalState(expected),"2000 tick continuation differs after topology restore");
  const auto beforeRejected=world.Capture();
  PhysicsWorld other(Scene());
  Require(!world.Restore(other.Capture()) && !world.Restore({}),"foreign/empty snapshot accepted");
  Require(world.SamePhysicalState(beforeRejected),"rejected restore mutated world");
  Require(world.Restore(start) && world.Restore(start),"repeated restore failed");
  std::cout << "PASS topology-restore exact-2000-ticks foreign-rejection repeated-load\n";
}

void Capacity() {
  PhysicsWorld world(Scene(),{3,128,128}); // Two statics plus one dynamic.
  const auto created=world.Spawn(Ground(31,-8));
  Require(created.status==SpawnStatus::Created,"capacity fixture spawn failed");
  const auto before=world.Capture();
  Require(world.Spawn(Ground(32,8)).status==SpawnStatus::Capacity,"capacity failure not reported");
  Require(world.SamePhysicalState(before),"capacity failure changed world");
  Require(world.Remove(created.body) && world.Spawn(Ground(32,8)).status==SpawnStatus::Created,"body capacity not reusable");
  std::cout << "PASS bounded-capacity atomic-refusal reuse\n";
}
void FutureTopology() {
  PhysicsWorld world(Scene());
  const auto removed=world.Spawn(Ground(41,-8));
  Require(removed.status==SpawnStatus::Created && world.Remove(removed.body),"future topology fixture");
  const auto emptyWithHistory=world.Capture();
  auto continueWithSpawn=[&]() {
    const auto body=world.Spawn(Ground(42,8));
    Require(body.status==SpawnStatus::Created,"future topology spawn");
    world.ApplyImpulse(body.body,{10,10,0});
    for (unsigned i=0; i<20; ++i) world.Tick();
  };
  continueWithSpawn();
  const auto expected=world.Capture();
  Require(world.Restore(emptyWithHistory),"empty topology restore");
  continueWithSpawn();
  Require(world.SamePhysicalState(expected),"future body IDs differ after restoring allocation history");
  std::cout << "PASS restored-allocation-history future-spawn\n";
}
void SlopesAndCapsule() {
  auto scene=Scene();
  scene->scene.placements.resize(1);
  const double angle=0.3;
  for (auto& p : scene->scene.models[0].mesh.vertices) p.y=p.x*std::tan(angle);
  PhysicsWorld world(scene);
  auto spawn=Ground(51);
  const auto box=world.Spawn(spawn);
  Require(box.status==SpawnStatus::Created,"box on supported slope rejected");
  const auto pose=Read(world,box.body).pose;
  Require(std::abs(pose.rotation.z-std::sin(angle/2))<1e-5,"body not aligned to support normal");
  spawn=Ground(52,3); spawn.maximumSlopeRadians=0.2;
  Require(world.Spawn(spawn).status==SpawnStatus::NoSupport,"slope above profile accepted");
  spawn=Ground(53,-4); spawn.body.shape=ShapeKind::Capsule; spawn.body.dimensions={0.335,0.705,0.335};
  spawn.supportMinimumY=-3; spawn.supportMaximumY=0;
  const auto capsule=world.Spawn(spawn);
  Require(capsule.status==SpawnStatus::Created,"capsule on supported slope rejected");
  Require(std::isfinite(Read(world,capsule.body).pose.position.y),"capsule unavailable");
  // Reject a bridge footprint extending beyond its supported edge even when
  // the center ray succeeds. This catches the common center-ray-only spawn.
  PhysicsWorld flat(Scene());
  spawn=Ground(54,2.8); spawn.supportMinimumY=4; spawn.supportMaximumY=6;
  Require(flat.Spawn(spawn).status==SpawnStatus::NoSupport,"center-supported overhang accepted");
  std::cout << "PASS slope-limit alignment capsule full-footprint\n";
}
SpawnRequest Person(UnitId id,double x,double z=8) {
  auto request=Ground(id,x,z);
  request.body.motion=MotionKind::Character;
  request.body.shape=ShapeKind::Capsule;
  request.body.dimensions={0.335,0.705,0.335};
  request.body.mass=80;
  return request;
}
void CharacterSlopeLanding() {
  for (const double slope : {0.3,0.9}) {
    auto scene=Scene();
    scene->scene.placements.resize(1);
    scene->bounds.minimum.y=-50;
    for (auto& p : scene->scene.models[0].mesh.vertices) p.y=p.x*std::tan(slope);
    PhysicsWorld world(scene);
    auto request=Person(55,0);
    request.mode=SpawnMode::Airborne; request.pose.position.y=5;
    request.body.character.slopeRadians=0.4;
    const auto person=world.Spawn(request);
    Require(person.status==SpawnStatus::Created,"slope landing fixture failed");
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto landed=Read(world,person.body).pose.position;
    for (unsigned i=0; i<20; ++i) world.Tick();
    const auto later=Read(world,person.body).pose.position;
    // Independent analytic capsule clearance above y=x*tan(slope).
    const double clearance=request.body.dimensions.y+request.body.dimensions.x/std::cos(slope);
    Require(std::abs(later.y-later.x*std::tan(slope)-clearance)<0.05,"character lost slope contact after landing");
    if (slope<request.body.character.slopeRadians)
      Require(std::hypot(later.x-landed.x,later.y-landed.y)<0.02,"character drifts on a walkable slope");
    else
      Require(later.x<landed.x-0.2 && later.y<landed.y-0.2,"character remains suspended on an unwalkable slope");
  }
  std::cout << "PASS character airborne-slope-landing walkable-rest steep-slide\n";
}
void CharacterUphillDrive() {
  auto scene=Scene();
  scene->scene.placements.resize(1);
  scene->bounds.minimum.y=-50;
  for (auto& p:scene->scene.models[0].mesh.vertices) p.y=1.5*p.x;
  PhysicsWorld world(scene);
  auto request=Person(55,0);
  request.body.dimensions={.8,0,.8};
  request.body.character={10.,100.,1.22,.8,0.};
  request.mode=SpawnMode::Airborne;
  request.pose.position.y=3.;
  const auto person=world.Spawn(request);
  Require(person.status==SpawnStatus::Created,"uphill pedestrian spawn failed");
  for (unsigned i=0;i<80;++i) world.Tick();
  CharacterSupport contact;
  Require(world.ReadCharacterSupport(person.body,contact) && contact.grounded,"pedestrian did not land on the grade");
  const auto from=Read(world,person.body).pose.position;
  Require(world.MoveCharacter(person.body,{4.,0,0}),"uphill walking input rejected");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto end=Read(world,person.body).pose.position;
  std::cout<<"character uphill horizontal_m="<<end.x-from.x<<" rise_m="<<end.y-from.y<<'\n';
  Require(end.x-from.x>4. && end.y-from.y>6. && world.ReadCharacterSupport(person.body,contact) && contact.grounded,
      "pedestrian lost sustained progress on a walkable grade");
  Require(world.MoveCharacter(person.body,{0,0,0}),"slope stop rejected");
  for (unsigned i=0;i<40;++i) world.Tick();
  const auto stopped=Read(world,person.body).pose.position;
  Require(std::abs(stopped.x-end.x)<.2,"released walker drifted downhill");
  Require(world.MoveCharacter(person.body,{-4.,0,0}),"downhill command rejected");
  for (unsigned i=0;i<80;++i) world.Tick();
  const auto returned=Read(world,person.body).pose.position;
  Require(stopped.x-returned.x>4. && stopped.y-returned.y>6. && world.ReadCharacterSupport(person.body,contact) && contact.grounded,
      "pedestrian lost ground contact or speed on the descent");
  Require(world.MoveCharacter(person.body,{0,0,0}) && world.ApplyImpulse(person.body,{0,request.body.mass*5.,0}),
      "jump from the slope rejected");
  for (unsigned i=0;i<8;++i) world.Tick();
  Require(Read(world,person.body).pose.position.y>returned.y+.4 && world.ReadCharacterSupport(person.body,contact) && !contact.grounded,
      "slope motor absorbed an explicit jump");
}
void Characters() {
  PhysicsWorld world(Scene());
  auto left=world.Spawn(Person(61,-3));
  auto right=world.Spawn(Person(62,3));
  Require(left.status==SpawnStatus::Created && right.status==SpawnStatus::Created,"character spawn failed");
  Require(world.MoveCharacter(left.body,{3.5,0,0}) && world.MoveCharacter(right.body,{-3.5,0,0}),"character command rejected");
  const auto advance=[&](unsigned ticks) {
    for (unsigned i=0; i<ticks; ++i) {
      world.Tick();
      const auto a=Read(world,world.Find(61)).pose.position;
      const auto b=Read(world,world.Find(62)).pose.position;
      Require(b.x-a.x>=0.668,"characters overlap or pass through");
      Require(std::abs(a.y-1.04)<0.01 && std::abs(b.y-1.04)<0.01,"characters climb one another or lose support");
    }
  };
  advance(160);
  Require(world.BlockingWalkingContact(left.body,{1,0,0}).unit==right.body.unit &&
      world.BlockingWalkingContact(right.body,{-1,0,0}).unit==left.body.unit,
      "head-on walkers did not identify their opposing contact");
  std::cout << "character-head-on left_x=" << Read(world,left.body).pose.position.x
            << " right_x=" << Read(world,right.body).pose.position.x << '\n';
  Require(Read(world,left.body).pose.position.x>-0.5,"character made no progress");
  const auto saved=world.Capture();
  advance(2000);
  const auto expected=world.Capture();
  Require(world.Remove(right.body),"character remove failed");
  Require(world.Restore(saved),"character topology restore failed");
  advance(2000);
  Require(world.SamePhysicalState(expected),"character contact continuation differs");
  Require(!world.MoveCharacter(left.body,{0,0,0}),"stale character command accepted");
  Require(world.Remove(world.Find(62)),"remove colliding neighbour failed");
  for (unsigned i=0; i<40; ++i) world.Tick();
  Require(Read(world,world.Find(61)).pose.position.x>2,"deleted character left a blocking contact");
  std::cout << "PASS character-head-on no-climbing topology-restore-2000-ticks\n";
}
void AddBox(WorldDefinition& scene,Point3 center,Point3 half) {
  StaticModel model;
  for (unsigned i=0; i<8; ++i)
    model.mesh.vertices.push_back({center.x+(i&1 ? half.x : -half.x),center.y+(i&2 ? half.y : -half.y),center.z+(i&4 ? half.z : -half.z)});
  model.mesh.triangles={{0,2,1},{1,2,3},{4,5,6},{5,7,6},{0,4,2},{2,4,6},
      {1,3,5},{3,7,5},{0,1,4},{1,5,4},{2,6,3},{3,6,7}};
  StaticPlacement placement{};
  placement.model=static_cast<std::uint32_t>(scene.scene.models.size());
  for (int i=0; i<3; ++i) placement.transform[i][i]=1;
  scene.scene.models.push_back(std::move(model));
  scene.scene.placements.push_back(placement);
}
void CharacterSteps() {
  for (const double height : {0.2,0.7}) {
    auto scene=Scene();
    AddBox(*scene,{1,height*0.5,8},{1,height*0.5,2});
    PhysicsWorld world(scene);
    const auto character=world.Spawn(Person(71,-2));
    Require(character.status==SpawnStatus::Created,"step character spawn failed");
    Require(world.MoveCharacter(character.body,{3.5,0,0}),"step movement rejected");
    bool crossed=false;
    for (unsigned i=0; i<100; ++i) {
      world.Tick();
      const auto position=Read(world,character.body).pose.position;
      if (position.x>0.5 && position.x<1.5) {
        Require(height==0.2 && std::abs(position.y-(1.04+height))<0.015,"step height invalid");
        crossed=true;
        break;
      }
      if (height==0.7) Require(position.x<0 && position.y<1.08,"character climbed forbidden step");
    }
    Require(crossed==(height==0.2),"character step result wrong");
  }
  std::cout << "PASS character-step allowed-0.2 forbidden-0.7\n";
}
void CharacterUnitSupport() {
  PhysicsWorld world(Scene());
  auto obstacle=Ground(81,0,8);
  obstacle.body.dimensions={0.6,0.1,0.6};
  obstacle.body.mass=5000;
  const auto unit=world.Spawn(obstacle);
  const auto person=world.Spawn(Person(82,-2));
  Require(unit.status==SpawnStatus::Created && person.status==SpawnStatus::Created,"unit-support fixture spawn");
  Require(world.MoveCharacter(person.body,{3.5,0,0}),"unit-support command");
  for (unsigned i=0; i<240; ++i) {
    world.Tick();
    const auto p=Read(world,person.body).pose.position;
    Require(p.y<1.055 && p.x<-0.65,"character used another unit as a low step");
  }
  Require(world.BlockingWalkingContact(person.body,{1,0,0}).unit==unit.body.unit,
      "stalled pedestrian did not identify the unit in front");
  Require(!world.BlockingWalkingContact(person.body,{-1,0,0}).unit,
      "contact behind the pedestrian blocked retreat");
  Require(world.MoveCharacter(person.body,{-3.5,0,0}),"back-away command");
  for (unsigned i=0; i<40; ++i) world.Tick();
  Require(Read(world,person.body).pose.position.x<-2,"unit avoidance prevents backing away");
  Require(!world.BlockingWalkingContact(person.body,{1,0,0}).unit,"departed unit still blocks the walker");
  std::cout << "PASS character-unit-no-support back-away\n";
}
SpawnRequest Chassis(UnitId id,MotionKind kind,double x=0,double z=-8) {
  auto request=Ground(id,x,z);
  request.body.motion=kind;
  request.body.dimensions={1,0.4,2};
  request.body.mass=1500;
  request.body.chassis.axles={{{0.85,-0.3,-1.5},0.3,0.2},{{0.85,-0.3,1.5},0.3,0.2}};
  return request;
}
constexpr std::uint64_t archiveBuild=0x5252324e574c4142ull;
SpawnRequest ArchiveUnit(UnitId id) {
  auto r=id==22 ? Person(id,-7) : id==23 ? Chassis(id,MotionKind::Tracked,3) : Ground(id,8,8);
  r.body.profile=std::uint32_t(id);
  return r;
}
void StartArchiveWorld(PhysicsWorld& world) {
  const auto removed=world.Spawn(Ground(8,-10));
  Require(removed.status==SpawnStatus::Created && world.Remove(removed.body),"archive slot reuse failed");
  for (UnitId id:{23,21,22}) Require(world.Spawn(ArchiveUnit(id)).status==SpawnStatus::Created,"archive spawn failed");
  Require(world.MoveCharacter(world.Find(22),{1,0,0}) && world.Drive(world.Find(23),1.5,.1),"archive input failed");
  for (unsigned i=0;i<17;++i) world.Tick();
}
std::optional<BodyDefinition> ArchiveProfile(std::uint32_t profile,std::uint64_t) {
  if (profile<21 || profile>23) return {};
  return ArchiveUnit(profile).body;
}
void VerifyArchive(const std::vector<std::uint8_t>& saved,const std::vector<std::uint8_t>& expected) {
  PhysicsWorld fresh(Scene());
  const auto old=fresh.Spawn(Ground(88,-10));
  const auto before=fresh.Capture();
  auto damaged=saved;
  damaged[damaged.size()/2]^=1;
  Require(!fresh.RestoreArchive(damaged,archiveBuild,ArchiveProfile) &&
      !fresh.RestoreArchive(saved,archiveBuild+1,ArchiveProfile),"accepted corrupt or incompatible archive");
  Require(!fresh.RestoreArchive(saved,archiveBuild,[](std::uint32_t profile,std::uint64_t fingerprint) {
    auto body=ArchiveProfile(profile,fingerprint);
    if (body) body->mass+=1;
    return body;
  }) && fresh.SamePhysicalState(before),"incompatible template changed destination");
  auto altered=Scene(); altered->scene.placements[1].transform[1][3]=.5;
  PhysicsWorld wrong(altered);
  Require(!wrong.RestoreArchive(saved,archiveBuild,ArchiveProfile),"changed bridge accepted archived contacts");
  Require(fresh.RestoreArchive(saved,archiveBuild,ArchiveProfile) && !fresh.Find(old.body.unit).unit &&
      fresh.CaptureArchive(archiveBuild)==saved,"fresh world failed exact archive round trip");
  for (unsigned i=0;i<80;++i) fresh.Tick();
  Require(fresh.CaptureArchive(archiveBuild)==expected,"fresh world diverged after archive restore");
  std::cout<<"physics archive PASS ticks=17+80 roster=3 bytes="<<saved.size()<<'\n';
}
void ArchiveTest(const char* mode=nullptr,const std::string& path={}) {
  using namespace rr2nw::lab;
  if (mode && std::string(mode)=="--read-archive") {
    VerifyArchive(ReadArchiveFile(path),ReadArchiveFile(path+".expected")); return;
  }
  PhysicsWorld source(Scene()); StartArchiveWorld(source);
  const auto saved=source.CaptureArchive(archiveBuild);
  for (unsigned i=0;i<80;++i) source.Tick();
  const auto expected=source.CaptureArchive(archiveBuild);
  if (!mode) { VerifyArchive(saved,expected); return; }
  Require(std::string(mode)=="--write-archive","unknown physics archive mode");
  WriteArchiveFile(path,saved); WriteArchiveFile(path+".expected",expected);
}
void ChassisMotionTest() {
  // A slot can be written in the same frame a vehicle enters the world.
  // Compare independent starts before any wheel has touched the road.
  // Advance the first world so its wheels acquire real contact data.
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    const auto firstFrame=[kind](bool pads) {
      PhysicsWorld world(Scene());
      auto request=Chassis(91,kind);
      request.body.profile=91;
      request.body.chassis.articulatedPads=pads;
      Require(world.Spawn(request).status==SpawnStatus::Created,"first-frame chassis spawn failed");
      auto initial=world.CaptureArchive(archiveBuild);
      world.Tick();
      return initial;
    };
    const auto initial=firstFrame(false);
    Require(firstFrame(false)==initial,"new chassis inherited wheel contact data");
    if (kind==MotionKind::Tracked) {
      const auto walker=firstFrame(true);
      Require(firstFrame(true)==walker,"new walker inherited foot contact data");
    }
  }
  for (const auto kind : {MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(Scene());
    const auto spawned=world.Spawn(Chassis(91,kind));
    Require(spawned.status==SpawnStatus::Created,"chassis grounded spawn failed");
    const auto start=Read(world,spawned.body).pose.position;
    // attachment=-0.3, neutral suspension=0.3, radius=0.3 -> center=0.9.
    Require(std::abs(start.y-0.9)<0.003,"chassis spawn did not use suspension equilibrium");
    std::vector<WheelState> wheels;
    const auto firstFrame=world.Capture();
    Require(world.ReadWheels(spawned.body,wheels),"first-frame wheel query failed");
    for (const auto& wheel : wheels)
      Require(wheel.contact && wheel.angularVelocity==0 && std::abs(wheel.suspensionLength-0.3)<0.003,"first-frame wheel has wrong support or rotation");
    Require(world.SamePhysicalState(firstFrame),"first-frame wheel query advances simulation");
    for (unsigned i=0; i<80; ++i) {
      world.Tick();
      Require(std::abs(Read(world,spawned.body).pose.position.y-0.9)<0.02,"chassis spawn needs visible settling");
      Require(world.ReadWheels(spawned.body,wheels),"chassis support telemetry failed");
      for (const auto& wheel : wheels) Require(wheel.contact && std::abs(wheel.angularVelocity)<0.01,"stationary chassis wheels unsupported or spinning");
    }
    Require(world.Drive(spawned.body,4,0),"chassis drive rejected");
    for (unsigned i=0; i<120; ++i) world.Tick();
    const auto moved=Read(world,spawned.body);
    Require(moved.pose.position.z-start.z>6 && std::abs(moved.pose.position.x-start.x)<0.1,"chassis failed straight drive");
    Require(world.Drive(spawned.body,0,0),"chassis brake rejected");
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto stopped=Read(world,spawned.body);
    Require(std::hypot(stopped.linearVelocity.x,stopped.linearVelocity.z)<0.05,"chassis failed to brake");
    Require(world.Drive(spawned.body,-3,0),"chassis reverse rejected");
    for (unsigned i=0; i<80; ++i) world.Tick();
    Require(Read(world,spawned.body).pose.position.z<stopped.pose.position.z-2,"chassis failed to reverse");
    Require(world.Drive(spawned.body,3,0.6),"chassis steering rejected");
    for (unsigned i=0; i<60; ++i) world.Tick();
    const auto turning=Read(world,spawned.body);
    std::cout << "chassis-check kind=" << int(kind) << " forward_distance=" << moved.pose.position.z-start.z
              << " turn_qy=" << turning.pose.rotation.y << " turn_vx=" << turning.linearVelocity.x
              << " turn_vz=" << turning.linearVelocity.z << '\n';
    Require(turning.pose.rotation.y>0.01,"positive steering did not turn toward positive X");
    std::vector<WheelState> beforeLoad;
    Require(world.ReadWheels(spawned.body,beforeLoad),"cannot inspect wheels during a turn");
    const auto saved=world.Capture();
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto expected=world.Capture();
    Require(world.Remove(spawned.body) && world.Restore(saved),"chassis topology restore failed");
    Require(world.ReadWheels(world.Find(spawned.body.unit),wheels) && wheels.size()==beforeLoad.size(),"restored wheels unavailable");
    for (std::size_t i=0;i<wheels.size();++i)
      Require(wheels[i].steering==beforeLoad[i].steering,"load changed a tyre angle before the first driving query");
    for (unsigned i=0; i<80; ++i) world.Tick();
    Require(world.SamePhysicalState(expected),"chassis continuation differs after topology restore");
    Require(world.Restore(firstFrame),"pre-tick chassis restore failed");
    Require(world.ReadWheels(world.Find(91),wheels),"restored first-frame wheel query failed");
    for (const auto& wheel : wheels)
      Require(wheel.contact && wheel.angularVelocity==0 && std::abs(wheel.suspensionLength-0.3)<0.003,"pre-tick restore loses wheel support");
    Require(world.SamePhysicalState(firstFrame),"restored first-frame query advances simulation");
  }
  std::cout << "PASS chassis-spawn-equilibrium idle drive brake reverse steer restore\n";
}
void SpawnInsideChassis() {
  const auto rail=[](double left,double right,double back,double front) {
    std::vector<Point3> corners;
    for (double x:{left,right}) for (double y:{-.2,.5}) for (double z:{back,front})
      corners.push_back({x,y,z});
    return corners;
  };
  enum class Exit { Closed, Straight, Side };
  for (auto motion:{MotionKind::Wheeled,MotionKind::Tracked}) for (double angle:{0.,.37,1.3})
  for (auto opening:{Exit::Closed,Exit::Straight,Exit::Side}) {
    PhysicsWorld world(Scene());
    auto car=Chassis(10,motion);
    car.body.shape=ShapeKind::VehicleHull;
    std::vector<std::vector<Point3>> frame{rail(-1.,-.7,-2.,2.),rail(.7,1.,-2.,2.),rail(-.7,.7,-2.,-1.6)};
    const bool closed=opening==Exit::Closed;
    const bool side=opening==Exit::Side;
    if (side) {
      frame[1]=rail(.7,1.,-2.,.38);
      frame.push_back(rail(.7,1.,1.46,2.));
    }
    if (opening!=Exit::Straight) frame.push_back(rail(-.7,.7,1.6,2.));
    car.body.vehicleHull=PrepareVehicleHull(frame);
    car.pose.rotation={0,std::sin(angle*.5),0,std::cos(angle*.5)};
    const auto vehicle=world.Spawn(car);
    Require(vehicle.status==SpawnStatus::Created,"could not set a chassis around a pedestrian marker");
    const auto who=Person(20,0,-8);
    const auto before=world.Capture();
    const auto check=world.CheckPlacement(who);
    Require(world.CheckLevelPlacement(who).status==SpawnStatus::Created,"chassis occupied a level-only spawn");
    const auto result=world.Spawn(who);
    if (closed) {
      Require(check.status==SpawnStatus::Occupied && check.blockingUnit==car.body.unit &&
          result.status==SpawnStatus::Occupied && !world.Find(who.body.unit).unit,"pedestrian was created inside a closed chassis");
      auto sphere=who;
      sphere.body.dimensions.y=0;
      Require(world.CheckPlacement(sphere).status==SpawnStatus::Created,"frame blocked a sphere that fits beneath it");
      sphere.body.dimensions={.5,0,.5};
      Require(world.CheckPlacement(sphere).status==SpawnStatus::Occupied,"spherical pedestrian ignored the frame");
      Require(world.SamePhysicalState(before),"refused pedestrian spawn changed the world");
      auto outside=who;
      outside.pose.position.x=-5;
      const auto existing=world.Spawn(outside);
      Require(existing.status==SpawnStatus::Created && world.CheckPlacement(who).status==SpawnStatus::Created,
          "spawn clearance affected existing pedestrian placement");
      Require(world.Remove(existing.body),"could not remove test pedestrian");
      Require(world.Remove(vehicle.body) && world.Spawn(who).status==SpawnStatus::Created,"spawn remained blocked after chassis left");
    } else {
      Require(check.status==SpawnStatus::Created && result.status==SpawnStatus::Created,"free passage through chassis was closed");
      const auto forward=RotateVector(car.pose.rotation,{0,0,1});
      const auto exit=side ? RotateVector(car.pose.rotation,{1,0,0}) : forward;
      for (unsigned tick=0;tick<110;++tick) {
        const auto direction=side && tick<15 ? forward : exit;
        Require(world.MoveCharacter(result.body,{2*direction.x,0,2*direction.z}),"pedestrian could not leave open chassis");
        world.Tick();
      }
      const auto p=Read(world,result.body).pose.position;
      Require(p.x*exit.x+(p.z+8)*exit.z>3,"pedestrian stayed inside the open chassis");
    }
  }
}
void ChassisPlacement() {
  PhysicsWorld world(Scene());
  auto blocker=Ground(100,0.85,-9.5);
  blocker.body.dimensions={0.12,0.12,0.12};
  Require(world.Spawn(blocker).status==SpawnStatus::Created,"wheel blocker fixture failed");
  const auto before=world.Capture();
  Require(world.Spawn(Chassis(101,MotionKind::Wheeled)).status==SpawnStatus::Occupied,"wheel-only occupied volume accepted");
  for (const auto kind : {MotionKind::Tracked,MotionKind::Wheeled}) {
    auto invalid=Chassis(102,kind,6);
    invalid.body.chassis.axles={{{0.85,-0.3,0},0.3,0.2},{{0.85,-0.3,0},0.3,0.2}};
    Require(world.Spawn(invalid).status==SpawnStatus::Invalid,"coincident chassis axles passed validation");
  }
  auto person=Person(103,6);
  person.mode=SpawnMode::Airborne; person.pose.position.y=10;
  person.pose.rotation={std::sin(0.1),0,0,std::cos(0.1)};
  Require(world.Spawn(person).status==SpawnStatus::Invalid,"tilted airborne character accepted");
  Require(world.SamePhysicalState(before),"invalid wheel/character placement mutated world");
  std::cout << "PASS wheel-volume spawn axle-validation upright-character\n";
}
void BipedStanceStop() {
  for (double grade:{-.12,.12}) {
    auto scene=Scene();
    auto& road=scene->scene.models[0].mesh;
    road.vertices={{-20,0,-20},{-20,0,-5},{20,0,-5},{20,0,-20},
        {-20,25*grade,20},{20,25*grade,20}};
    road.triangles={{0,1,2},{0,2,3},{1,4,5},{1,5,2}};
    PhysicsWorld world(scene);
    auto request=Chassis(120,MotionKind::Tracked,9,-9);
    request.body.dimensions={.65,1.,.55};
    auto& legs=request.body.chassis;
    legs.axles={{{.65,-1.5,-.45},.2,.25},{{.65,-1.5,.45},.2,.25}};
    legs.stanceLeanRadians=std::atan2(.45,2.);
    const auto spawned=world.Spawn(request);
    Require(spawned.status==SpawnStatus::Created,"biped stance spawn failed");
    Require(world.Drive(spawned.body,3,0),"biped drive rejected");
    for (unsigned i=0;i<120;++i) world.Tick();
    const auto approach=Read(world,spawned.body);
    Require(approach.pose.position.z>-4 && approach.linearVelocity.z>2,"biped did not drive onto grade");
    Require(world.Drive(spawned.body,0,0),"biped brake rejected");
    for (unsigned i=0;i<12;++i) world.Tick();
    const auto braking=world.Capture();
    double peak=0;
    std::vector<WheelState> feet;
    for (unsigned tick=13;tick<=160;++tick) {
      world.Tick();
      if (tick<80) continue;
      const auto state=Read(world,spawned.body);
      Require(world.ReadWheels(spawned.body,feet) &&
          std::any_of(feet.begin(),feet.end(),[](const auto& foot){return foot.bearing;}),
          "biped lost stance during stop");
      peak=std::max(peak,std::hypot(state.linearVelocity.x,state.linearVelocity.z));
    }
    std::cout<<"biped stance stop grade="<<grade<<" peak_speed_2s_to_4s="<<peak<<std::endl;
    Require(peak<.2,"biped rocked beyond stopping speed");
    const auto expected=world.Capture();
    Require(world.Restore(braking),"biped braking restore failed");
    for (unsigned tick=13;tick<=160;++tick) world.Tick();
    Require(world.SamePhysicalState(expected),"biped braking diverged after restore");
  }
}
void ChassisSlopeAndPivot() {
  for (const auto kind : {MotionKind::Wheeled,MotionKind::Tracked}) {
    auto scene=Scene(); scene->scene.placements.resize(1);
    const double slope=0.4;
    for (auto& p : scene->scene.models[0].mesh.vertices) p.y=p.z*std::tan(slope);
    PhysicsWorld world(scene);
    auto request=Chassis(110,kind);
    request.supportMinimumY=-10; request.supportMaximumY=10;
    const auto body=world.Spawn(request);
    Require(body.status==SpawnStatus::Created,"chassis slope placement failed");
    const auto start=Read(world,body.body).pose.position;
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto idle=Read(world,body.body).pose.position;
    std::cout << "chassis-slope kind=" << int(kind) << " idle_delta_y=" << idle.y-start.y << " idle_delta_z=" << idle.z-start.z << '\n';
    Require(std::abs(idle.z-start.z)<0.1 && std::abs(idle.y-start.y)<0.05,"chassis does not hold on supported slope");
    world.Drive(body.body,3,0);
    for (unsigned i=0; i<120; ++i) world.Tick();
    const auto climbed=Read(world,body.body).pose.position;
    std::cout << "chassis-climb kind=" << int(kind) << " dz=" << climbed.z-idle.z << " dy=" << climbed.y-idle.y << '\n';
    Require(climbed.z>idle.z+4 && climbed.y>idle.y+1.5,"chassis cannot climb supported slope");
  }
  PhysicsWorld world(Scene());
  const auto tank=world.Spawn(Chassis(111,MotionKind::Tracked));
  Require(tank.status==SpawnStatus::Created,"pivot fixture spawn failed");
  for (unsigned direction=0; direction<2; ++direction) {
    world.Drive(tank.body,0,0);
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto start=Read(world,tank.body).pose;
    world.Drive(tank.body,0,direction==0 ? 1 : -1);
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto finish=Read(world,tank.body).pose;
    const double angle=2*(std::atan2(finish.rotation.y,finish.rotation.w)-std::atan2(start.rotation.y,start.rotation.w));
    std::cout << "chassis-pivot direction=" << direction << " yaw=" << angle << '\n';
    Require((direction==0 ? angle : -angle)>0.2,"tracked pivot has no intended rotation");
    Require(std::hypot(finish.position.x-start.position.x,finish.position.z-start.position.z)<0.5,"tracked pivot translates excessively");
  }
  std::cout << "PASS chassis-slope hold climb tracked-pivot-both-directions\n";
}

void StraightHeadingOnGrade() {
  auto scene=Scene();
  scene->scene.placements.resize(1);
  for (auto& p:scene->scene.models[0].mesh.vertices) p.y=.25*p.x;
  for (bool pads:{false,true}) for (double speed:{-3.,3.}) {
    PhysicsWorld world(scene);
    auto request=Chassis(121,MotionKind::Tracked,0,0);
    request.body.profile=121;
    request.body.dimensions={.65,1,.55};
    auto& legs=request.body.chassis;
    legs.articulatedPads=pads;
    legs.axles={{{1.25,-1.48,-.26},.09,.1},{{1.25,-1.48,.26},.09,.5}};
    legs.suspensionMinimum=.03; legs.suspensionMaximum=.83; legs.restCompression=.4;
    legs.stanceLeanRadians=std::atan2(.26,2.); legs.holdStraightHeading=true;
    const auto placed=world.Spawn(request);
    Require(placed.status==SpawnStatus::Created,"straight-heading slope spawn failed");
    for (unsigned tick=0;tick<40;++tick) world.Tick();
    const auto start=Read(world,placed.body);
    Require(world.Drive(placed.body,speed,0),"straight drive refused");
    for (unsigned tick=0;tick<40;++tick) world.Tick();
    const auto saved=world.CaptureArchive(archiveBuild);
    for (unsigned tick=0;tick<120;++tick) world.Tick();
    const auto end=Read(world,placed.body);
    const auto forward=RotateVector(start.pose.rotation,{0,0,1});
    const double dx=end.pose.position.x-start.pose.position.x,dz=end.pose.position.z-start.pose.position.z;
    Require(std::copysign(1.,speed)*(dx*forward.x+dz*forward.z)>7. && std::abs(dx*forward.z-dz*forward.x)<1.,
        "straight drive veered on a cross slope");
    PhysicsWorld replay(scene);
    Require(replay.RestoreArchive(saved,archiveBuild,[&](std::uint32_t,std::uint64_t){return request.body;}),
        "straight-heading archive refused");
    for (unsigned tick=0;tick<120;++tick) replay.Tick();
    Require(world.CaptureArchive(archiveBuild)==replay.CaptureArchive(archiveBuild),"heading diverged after load");
    Require(world.Drive(placed.body,0,1),"pivot after a straight drive refused");
    for (unsigned tick=0;tick<60;++tick) world.Tick();
    const auto turned=RotateVector(Read(world,placed.body).pose.rotation,{0,0,1});
    Require(forward.x*turned.x+forward.z*turned.z<.85,"straight drive suppressed a new turn order");
  }
}
void ChassisNeighboursAndRestore() {
  for (const auto kind : {MotionKind::Wheeled,MotionKind::Tracked}) {
    PhysicsWorld world(Scene());
    const auto first=world.Spawn(Chassis(121,kind,8,-8));
    auto opposite=Chassis(122,kind,8,8); opposite.pose.rotation={0,1,0,0};
    const auto second=world.Spawn(opposite);
    Require(first.status==SpawnStatus::Created && second.status==SpawnStatus::Created,"opposing chassis fixture");
    world.Drive(first.body,6,0); world.Drive(second.body,6,0);
    for (unsigned i=0; i<240; ++i) {
      world.Tick();
      const auto a=Read(world,first.body),b=Read(world,second.body);
      Require(b.pose.position.z-a.pose.position.z>3.99,"opposing chassis overlap");
      Require(std::abs(a.pose.position.y-0.9)<0.03 && std::abs(b.pose.position.y-0.9)<0.03,"chassis climbed neighbour");
    }
    Require(std::abs(Read(world,first.body).linearVelocity.z)<0.05,"chassis keeps pushing neighbour");
    const double before=Read(world,first.body).pose.position.z;
    world.Drive(first.body,-3,0); world.Drive(second.body,0,0);
    for (unsigned i=0; i<80; ++i) world.Tick();
    std::cout << "chassis-back-away kind=" << int(kind) << " before=" << before << " after=" << Read(world,first.body).pose.position.z << '\n';
    Require(Read(world,first.body).pose.position.z<before-2,"neighbour avoidance blocks backing away");
    const auto third=world.Spawn(Chassis(120,kind,-8,-8));
    Require(third.status==SpawnStatus::Created && world.Remove(first.body),"constraint reorder fixture failed");
    const auto fourth=world.Spawn(Chassis(119,kind,8,-12));
    Require(fourth.status==SpawnStatus::Created,"constraint slot reuse failed");
    world.Drive(third.body,3,0.3); world.Drive(fourth.body,4,0);
    for (unsigned i=0; i<10; ++i) world.Tick();
    const auto saved=world.Capture();
    for (unsigned i=0; i<80; ++i) world.Tick();
    const auto expected=world.Capture();
    Require(world.Remove(second.body) && world.Restore(saved),"multi-chassis topology restore failed");
    for (unsigned i=0; i<80; ++i) world.Tick();
    Require(world.SamePhysicalState(expected),"constraint order or commands differ after restore");
  }
  PhysicsWorld world(Scene());
  const auto tank=world.Spawn(Chassis(131,MotionKind::Tracked));
  auto low=Ground(132,0,-3); low.body.dimensions={1,0.1,1};
  const auto blocker=world.Spawn(low);
  Require(tank.status==SpawnStatus::Created && blocker.status==SpawnStatus::Created,"low unit fixture failed");
  world.Drive(tank.body,5,0);
  for (unsigned i=0; i<160; ++i) world.Tick();
  const auto stopped=Read(world,tank.body);
  Require(stopped.pose.position.z<-6 && std::abs(stopped.pose.position.y-0.9)<0.03,"low unit used as chassis support");
  world.Remove(blocker.body);
  auto beside=Ground(133,2.5,stopped.pose.position.z);
  const auto close=world.Spawn(beside);
  Require(close.status==SpawnStatus::Created,"pivot neighbour fixture failed");
  world.Drive(tank.body,0,1);
  for (unsigned i=0; i<80; ++i) world.Tick();
  Require(std::abs(Read(world,tank.body).pose.rotation.y)<0.01,"tracked pivot ignored neighbour envelope");
  world.Remove(close.body);
  for (unsigned i=0; i<80; ++i) world.Tick();
  Require(Read(world,tank.body).pose.rotation.y>0.1,"tracked pivot did not resume after neighbour removal");
  std::cout << "PASS chassis-neighbours brake back-away no-climbing multi-constraint-restore\n";
}
}
void CheckChassisGroundFit();
void CheckPerAxleChassis();
void CheckChassisUnitContacts();
void CheckPlacementPoses();
void CheckCharacterVelocities();
void CheckCylinderOccupancyDepth();
void CheckCharacterSupportReadback();
int main(int argc,char** argv) {
  try {
    if (argc==3) { ArchiveTest(argv[1],argv[2]); return 0; }
    Require(argc==1,"expected --write-archive or --read-archive followed by a path");
    FlatPanelCollision();
    FixedHullOnCrest();
    ArchiveTest(); CheckPlacementPoses(); CheckCharacterVelocities(); CheckCharacterSupportReadback(); CheckCylinderOccupancyDepth(); CheckChassisGroundFit(); CheckPerAxleChassis(); SpawnAndHandles(); RestoreTopology(); Capacity(); FutureTopology(); SlopesAndCapsule(); CharacterSlopeLanding(); CharacterUphillDrive(); Characters(); CharacterSteps(); CharacterUnitSupport(); ChassisMotionTest(); SpawnInsideChassis(); ChassisPlacement(); BipedStanceStop(); ChassisSlopeAndPivot(); StraightHeadingOnGrade(); ChassisNeighboursAndRestore(); CheckChassisUnitContacts(); return 0; }
  catch (const std::exception& error) { std::cerr << "physics-owner FAIL " << error.what() << '\n'; return 1; }
}
