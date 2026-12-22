#include "PhysicsWorld.h"
#include "PhysicsTransform.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace rr2nw::physics;
constexpr double kX=12,kZ=-12;
void Require(bool value,const std::string& text) { if (!value) throw std::runtime_error(text); }
Quaternion Yaw(double angle) { return {0,std::sin(angle/2),0,std::cos(angle/2)}; }
Point3 Local(double x,double y,double z,double yaw=0) {
  return {kX+x*std::cos(yaw)+z*std::sin(yaw),y,kZ-x*std::sin(yaw)+z*std::cos(yaw)};
}
BodyState Read(PhysicsWorld& world) {
  BodyState state; Require(world.Read(world.Find(1),state),"ground-fit body unavailable"); return state;
}
void Quad(WorldDefinition& scene,Point3 a,Point3 b,Point3 c,Point3 d) {
  StaticModel model;
  model.mesh.vertices={a,b,c,d}; model.mesh.triangles={{0,1,2},{0,2,3}};
  StaticPlacement placement{}; placement.model=static_cast<std::uint32_t>(scene.scene.models.size());
  for (unsigned axis=0; axis<3; ++axis) placement.transform[axis][axis]=1;
  scene.scene.models.push_back(model); scene.scene.placements.push_back(placement);
}
void Pad(WorldDefinition& scene,double x,double z,double height,double yaw=0) {
  Quad(scene,Local(x-.45,height,z-.45,yaw),Local(x-.45,height,z+.45,yaw),
      Local(x+.45,height,z+.45,yaw),Local(x+.45,height,z-.45,yaw));
}
std::shared_ptr<WorldDefinition> Scene(double floor=0) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="chassis-ground-fit-independent-v1";
  scene->bounds={{-20,-10,-40},{40,20,20}};
  Quad(*scene,{-15,floor,-35},{-15,floor,15},{35,floor,15},{35,floor,-35});
  return scene;
}
SpawnRequest Chassis(MotionKind kind,double yaw=0,bool threeAxles=false) {
  SpawnRequest request;
  request.body.unit=1; request.body.motion=kind;
  request.body.dimensions={1,0.4,2}; request.body.mass=1500;
  request.body.chassis.axles={{{.85,-.3,-1.5},.3,.2},{{.85,-.3,1.5},.3,.2}};
  if (threeAxles) request.body.chassis.axles.insert(request.body.chassis.axles.begin()+1,{{.85,-.3,0},.3,.2});
  request.pose.position=Local(0,99,0); request.pose.rotation=Yaw(yaw);
  request.supportMinimumY=-.1; request.supportMaximumY=.7;
  return request;
}
void IdleAndReplay(PhysicsWorld& world,const SpawnRequest& request,unsigned expectedContacts,bool nonuniform,
                   const std::string& context) {
  const auto unchanged=world.Capture();
  const auto first=world.CheckPlacement(request),second=world.CheckPlacement(request);
  if (first.status!=SpawnStatus::Created)
    std::cerr << context << " placement-status=" << static_cast<int>(first.status) << '\n';
  Require(first.status==SpawnStatus::Created && second.status==first.status &&
      first.pose.position.y==second.pose.position.y && world.SamePhysicalState(unchanged),
      context+" placement did not produce a repeatable read-only accepted pose");
  const auto created=world.Spawn(request);
  Require(created.status==SpawnStatus::Created,context+" spawn differs from placement query");
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(world.Find(1),wheels),context+" first-frame wheel state missing");
  unsigned contactCount=0;
  double shortest=10,longest=0;
  for (const auto& wheel:wheels) {
    contactCount+=wheel.contact ? 1u : 0u;
    Require(wheel.suspensionLength>=request.body.chassis.suspensionMinimum-.001 &&
        wheel.suspensionLength<=request.body.chassis.suspensionMaximum+.001,
        context+" native wheel is outside its suspension travel");
    if (wheel.contact) { shortest=(std::min)(shortest,wheel.suspensionLength); longest=(std::max)(longest,wheel.suspensionLength); }
  }
  Require(contactCount==expectedContacts,context+" native initial support count "+std::to_string(contactCount)+
      ", expected "+std::to_string(expectedContacts));
  Require(!nonuniform || longest-shortest>.02,context+" uneven ground was flattened to one wheel length");
  const auto start=Read(world);
  const auto saved=world.Capture();
  auto rest=[&]() {
    double drift=0;
    for (unsigned tick=0; tick<80; ++tick) {
      world.Tick();
      const auto state=Read(world);
      drift=(std::max)(drift,std::abs(state.pose.position.y-start.pose.position.y));
      Require(world.ReadWheels(world.Find(1),wheels),context+" settled wheel state missing");
      for (const auto& wheel:wheels) Require(std::abs(wheel.angularVelocity)<.05,context+" resting wheel started spinning");
    }
    std::cout << context << " idle-max-dy=" << drift << '\n';
    Require(drift<.02,context+" accepted spawn needs visible settling");
  };
  rest(); const auto expected=world.Capture();
  Require(world.Restore(saved) && world.SamePhysicalState(saved),context+" initial contact restore failed");
  rest(); Require(world.SamePhysicalState(expected),context+" uneven-ground continuation differs");
}
void Uneven(MotionKind kind,double yaw,bool singleCorner,bool wet=false) {
  auto scene=Scene();
  if (wet) {
    scene->scene.models.clear(); scene->scene.placements.clear();
    scene->terrain.width=scene->terrain.height=4; scene->terrain.cellSize=8;
    scene->terrain.heightRatio=1; scene->terrain.samples.resize(16,0);
    scene->scene.waterHeight=.9;
  }
  Pad(*scene,.85,1.5,singleCorner ? .08 : .06,yaw);
  if (!singleCorner) Pad(*scene,-.85,-1.5,.06,yaw);
  PhysicsWorld world(scene);
  auto request=Chassis(kind,yaw); request.body.swim.enabled=wet;
  const std::string context="ground-fit kind="+std::to_string(static_cast<int>(kind))+
      (singleCorner ? " one-corner" : " diagonal")+" yaw="+std::to_string(yaw)+(wet ? " wet" : " dry");
  IdleAndReplay(world,request,4,true,context);
}
void UnsupportedMiddle(MotionKind kind) {
  auto scene=Scene(-2);
  for (const double x:{-.85,.85}) for (const double z:{-1.5,0.0,1.5}) {
    if (x>.0 && z==0) continue;
    Pad(*scene,x,z,0);
  }
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,true); request.supportMaximumY=.1;
  IdleAndReplay(world,request,5,true,"ground-fit unsupported-middle kind="+std::to_string(static_cast<int>(kind)));
}
void DeckEdgeAboveGround(MotionKind kind) {
  auto scene=Scene(-3);
  // The right rear wheel overhangs the diagonal edge. Its ray reaches the
  // lower floor, but its suspension cannot. The other five carry the body.
  Quad(*scene,Local(-5,0,-5.4),Local(-5,0,8),Local(5,0,8),Local(5,0,2.6));
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,true);
  request.supportMinimumY=-3.1;
  request.centerSupportY=0;
  IdleAndReplay(world,request,5,true,"five wheels on deck above lower floor");
}
void SplitDeckEdge(MotionKind kind,bool bothSides) {
  auto scene=Scene(-3);
  // The centre slab supports just the left wheels. A second slab
  // carries two right wheels. The rear right ray reaches the floor.
  Quad(*scene,Local(-5,0,-5),Local(-5,0,5),Local(.25,0,5),Local(.25,0,-5));
  if (bothSides)
    Quad(*scene,Local(.25,0,-.8),Local(.25,0,5),Local(5,0,5),Local(5,0,-.8));
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,true);
  request.supportMinimumY=-3.1;
  request.centerSupportY=0;
  if (bothSides)
    IdleAndReplay(world,request,5,true,"five wheels on adjacent slabs over a lower floor");
  else
    Require(world.CheckPlacement(request).status!=SpawnStatus::Created,"one side held a chassis over a drop");
}
std::shared_ptr<WorldDefinition> Deck() {
  auto scene=Scene(-3.);
  scene->boxSurfaces.push_back({{Local(0,-1.,-6),{}},{8,1,6}});
  return scene;
}
SpawnRequest DeckCrawler(double yaw) {
  auto request=Chassis(MotionKind::Tracked,yaw);
  request.body.dimensions={.8,.18,.84};
  auto& c=request.body.chassis;
  c.axles.clear();
  for (double z:{-.73,-.39,.39,.73}) c.axles.push_back({{1.18,-.25,z},.06,.42});
  c.suspensionMinimum=.01; c.suspensionMaximum=.41; c.restCompression=.20;
  return request;
}
void SideOfDeck(double yaw) {
  PhysicsWorld world(Deck());
  auto request=DeckCrawler(yaw);
  request.pose.position=Local(0,0,-2.3);
  const auto unit=world.Spawn(request);
  Require(unit.status==SpawnStatus::Created && world.Drive(unit.body,.5,0),"deck approach refused");
  // Stop obliquely with one corner over the edge. The outside roller
  // pushes against the vertical face while the others carry the hull.
  bool braking=false,touched=false;
  std::vector<WheelState> wheels;
  for (unsigned tick=0; tick<280; ++tick) {
    world.Tick();
    if (!braking && Read(world).pose.position.z>=kZ-1.1) {
      Require(world.Drive(unit.body,0,0),"deck stop refused");
      braking=true;
    }
    Require(world.ReadWheels(unit.body,wheels),"lost deck contacts");
    for (const auto& wheel:wheels) if (wheel.contact && std::abs(wheel.contactNormal.y)<1e-5) {
      touched=true;
      Require(!wheel.bearing,"vertical deck face counted as support");
      Require(std::any_of(wheels.begin(),wheels.end(),[](const auto& other) {
        return other.bearing && other.contactNormal.y>.99;
      }),"lost support on top of deck");
    }
  }
  Require(braking && touched,"did not reach the side of the deck");
}
void ParkAcrossDeckEdge(double yaw,double setback) {
  PhysicsWorld world(Deck());
  auto request=DeckCrawler(yaw);
  request.pose.position=Local(0,0,-setback);
  request.maximumSlopeRadians=request.body.chassis.slopeRadians=1.0471975511965977;
  Require(world.SelectGroundLayer(request,false),"missing deck layer");
  const auto empty=world.Capture();
  const auto fit=world.CheckPlacement(request);
  Require(fit.status==SpawnStatus::Created && world.SamePhysicalState(empty),"edge placement failed");
  auto limited=request;
  limited.supportMinimumY=-.001;
  Require(world.CheckPlacement(limited).status!=SpawnStatus::Created && world.SamePhysicalState(empty),
      "ignored the side contact below the requested band");
  auto weak=request;
  weak.body.chassis.brakeAcceleration=.1;
  Require(world.CheckPlacement(weak).status==SpawnStatus::NoSupport && world.SamePhysicalState(empty),
      "insufficient brake force held a chassis against a wall");
  const auto unit=world.Spawn(request);
  Require(unit.status==SpawnStatus::Created && unit.surface==fit.surface,"deck spawn disagrees with fit");
  const auto start=Read(world).pose.position;
  Require(start.x==request.pose.position.x && start.z==request.pose.position.z &&
      std::abs(start.y-fit.pose.position.y)<1e-5,"deck spawn moved the requested centre");
  const auto saved=world.Capture();
  const auto hold=[&] {
    std::vector<WheelState> wheels;
    for (unsigned tick=0;tick<=200;++tick) {
      if (tick) world.Tick();
      const auto p=Read(world).pose.position;
      Require(std::hypot(p.x-start.x,p.y-start.y,p.z-start.z)<.02,"braked track slid down deck edge");
      Require(world.ReadWheels(world.Find(request.body.unit),wheels),"missing parked rollers");
      unsigned side=0,bearing=0;
      for (const auto& roller:wheels) {
        if (roller.contact && std::abs(roller.contactNormal.y)<=1.e-5) ++side;
        if (roller.bearing) ++bearing;
        Require(std::abs(roller.angularVelocity)<.05,"parked track spinning");
      }
      Require(side==1 && bearing==7,"expected seven supports and one side contact");
    }
  };
  hold();
  const auto settled=world.Capture();
  Require(world.Restore(saved),"deck start restore failed");
  hold();
  Require(world.SamePhysicalState(settled),"deck brake changed after restore");
}
void ParkOnTyreEdge() {
  auto scene=Scene();
  auto& road=scene->scene.models.front().mesh;
  road.vertices={{-30,0,-30},{-30,0,30},{30,0,30},{30,0,-30},
      {-12,0,0},{-12,.16,.1},{12,.16,.1},{12,0,0},
      {-12,.16,.1},{-12,.16,20},{12,.16,20},{12,.16,.1}};
  road.triangles={{0,1,2},{0,2,3},{4,5,6},{4,6,7},{8,9,10},{8,10,11}};
  PhysicsWorld world(scene);
  constexpr double heading=.13,stop=-1.64;
  auto request=Chassis(MotionKind::Wheeled,heading);
  request.body.dimensions={.8,.3,1.8};
  for (auto& axle:request.body.chassis.axles) { axle.radius=.5; axle.width=.36; }
  request.pose.position={-2*std::sin(heading),1.,stop-2*std::cos(heading)};
  request.supportMaximumY=.3;
  request.maximumSlopeRadians=request.body.chassis.slopeRadians;
  const auto car=world.Spawn(request);
  Require(car.status==SpawnStatus::Created,"could not start the angled approach to the paving");
  for (unsigned tick=0;tick<320;++tick) {
    const double error=(stop-Read(world).pose.position.z)/std::cos(heading);
    world.Drive(car.body,tick<230 ? std::clamp(1.9*error,-1.2,2.5) : 0.,0.);
    world.Tick();
  }
  const auto rest=Read(world).pose;
  const auto forward=RotateVector(rest.rotation,{0,0,1});
  request.pose={rest.position,Yaw(std::atan2(forward.x,forward.z))};
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(car.body,wheels) && wheels.size()==4 &&
      std::all_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing;}),
      "the parked control lost a wheel at the edge");
  Require(world.Remove(car.body),"could not clear the parked car");
  const auto placed=world.Spawn(request);
  Require(placed.status==SpawnStatus::Created,"stationary tyre on the edge of a road slab was rejected");
  const auto initial=Read(world).pose.position;
  for (unsigned i=0;i<120;++i) world.Tick();
  const auto final=Read(world).pose.position;
  Require(std::hypot(final.x-initial.x,final.z-initial.z)<.003 && std::abs(final.y-initial.y)<.001 &&
      world.ReadWheels(placed.body,wheels) &&
      std::all_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing;}),
      "recreated tyre contact did not hold the chassis on the edge");
  auto separate=std::make_shared<WorldDefinition>(*scene);
  auto& vertices=separate->scene.models.front().mesh.vertices;
  for (std::size_t i=8;i<vertices.size();++i) vertices[i].y+=2.;
  PhysicsWorld gap(separate);
  Require(gap.CheckPlacement(request).status==SpawnStatus::NoSupport,
      "an upper road on the same mesh supplied contact to an isolated steep bevel");
  // Bracket the lip independently of the stopping pose. With both front
  // tyres square to it, the radius fixes where they first touch its edge.
  const auto& front=request.body.chassis.axles.back();
  const double rise=vertices[5].y-vertices[4].y;
  const double reach=std::sqrt(rise*(2*front.radius-rise));
  const double touch=vertices[5].z-front.attachment.z-reach;
  request.pose={{0,1,touch-.02},{}};
  Require(gap.CheckPlacement(request).status==SpawnStatus::Created,"lower floor before the bevel was rejected");
  request.pose.position.z=touch+.02;
  Require(gap.CheckPlacement(request).status==SpawnStatus::NoSupport,"isolated steep bevel supported the front axle");
}
void WheelStopOnFlatRoad() {
  PhysicsWorld world(Scene());
  auto request=Chassis(MotionKind::Wheeled,0,true);
  request.body.chassis.axles[0].attachment.z=-3.1;
  request.body.chassis.axles[1].attachment.z=-2.1;
  request.body.chassis.axles[2].attachment.z=.5;
  auto released=request;
  released.mode=SpawnMode::Airborne;
  released.pose.position.y=1.25;
  const auto dropped=world.Spawn(released);
  Require(dropped.status==SpawnStatus::Created,"six-wheel test cannot start above the road");
  for (unsigned i=0;i<200;++i) world.Tick();
  std::vector<WheelState> reference;
  Require(world.ReadWheels(dropped.body,reference),"missing settled suspension");
  Require(reference.size()==6 && !reference[0].bearing && !reference[1].bearing &&
      reference[2].bearing && reference[3].bearing && reference[4].bearing && reference[5].bearing,
      "settled six-wheel reference did not rest on the front two axles");
  const double minimum=request.body.chassis.suspensionMinimum;
  for (unsigned i:{4u,5u}) Require(std::abs(reference[i].suspensionLength-minimum)<.001,
      "settled front axle did not reach both stops");
  Require(world.Remove(dropped.body),"could not clear axle fixture");
  IdleAndReplay(world,request,4,true,"front axle supporting a forward centre of mass");
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(world.Find(1),wheels),"six-wheel axle load missing");
  for (unsigned i:{4u,5u}) Require(std::abs(wheels[i].suspensionLength-request.body.chassis.suspensionMinimum)<.001,
      "loaded front axle must rest at the compression stop");
}
void ParkOnContactPatch(double offset) {
  auto scene=Scene();
  // The same mesh has a lower wheel lane and a raised triangular bearing
  // surface under the chassis. Its asymmetric outline needs three reactions.
  auto& mesh=scene->scene.models.front().mesh;
  const auto first=static_cast<std::uint32_t>(mesh.vertices.size());
  mesh.vertices.insert(mesh.vertices.end(),{Local(offset-.5,.35,-1.),Local(offset-.3,.35,1.2),Local(offset+.52,.35,-.55)});
  mesh.triangles.push_back({first,first+1,first+2});
  auto request=Chassis(MotionKind::Wheeled);
  for (auto& axle:request.body.chassis.axles) axle.attachment.x=.9;
  std::vector<Point3> plate;
  for (double x:{-.7,.7}) for (double y:{-.65,.3}) for (double z:{-2.,2.}) plate.push_back({x,y,z});
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareVehicleHull({plate});
  PhysicsWorld world(scene);
  auto released=request;
  released.mode=SpawnMode::Airborne;
  released.pose.position.y=1.25;
  const auto dropped=world.Spawn(released);
  Require(dropped.status==SpawnStatus::Created,"could not release chassis above triangular ledge");
  for (unsigned i=0;i<200;++i) world.Tick();
  const auto rest=Read(world).pose;
  Require(std::abs(rest.position.y-1.)<.001 && world.Remove(dropped.body),"chassis did not settle on its underside");
  IdleAndReplay(world,request,4,false,"four wheels sharing load with a triangular ledge");
  Require(std::abs(Read(world).pose.position.y-rest.position.y)<.001,"ground placement differs from native settled height");
}
void TerrainBelowBridge(MotionKind kind) {
  auto scene=Scene();
  scene->scene.models.clear(); scene->scene.placements.clear();
  scene->terrain.width=scene->terrain.height=4; scene->terrain.cellSize=8;
  scene->terrain.heightRatio=1; scene->terrain.samples.resize(16,0);
  Quad(*scene,Local(-5,3,-5),Local(-5,3,5),Local(5,3,5),Local(5,3,-5));
  PhysicsWorld world(scene);
  auto request=Chassis(kind);
  request.supportMaximumY=20;
  Require(world.SelectGroundLayer(request,false),"bridge under elevated marker not found");
  const auto upper=world.CheckPlacement(request);
  Require(upper.status==SpawnStatus::Created && !world.IsTerrainSurface(upper.surface),"marker lost bridge support");
  Require(world.SelectGroundLayer(request,true),"terrain under bridge not found");
  // Both layers are inside this band. Keep the terrain identity through
  // the wheel casts, and keep the bridge in the ordinary occupancy query.
  request.supportMaximumY=20;
  const auto lower=world.CheckPlacement(request);
  Require(lower.status==SpawnStatus::Created && world.IsTerrainSurface(lower.surface) &&
      std::abs(upper.pose.position.y-lower.pose.position.y-3)<.001,"terrain-only actor chose the overhead bridge");
}
void UnsupportedMiddlePairZeroSlope(MotionKind kind) {
  auto scene=Scene(-2);
  for (const double x:{-.85,.85}) for (const double z:{-1.5,1.5}) Pad(*scene,x,z,0);
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,true);
  request.maximumSlopeRadians=0;
  request.supportMaximumY=.1;
  // Six equal springs, but only the four corner wheels touch. Each supported
  // spring bears 1/4 of the weight: c=.15*(6/4)=.225 and length=.225.
  // Upright heave alone solves this; angular derivative probes must not reject
  // it merely because the admissible chassis tilt is exactly zero.
  const auto placement=world.CheckPlacement(request);
  Require(placement.status==SpawnStatus::Created && std::abs(placement.pose.position.y-.825)<.003,
      "ground-fit zero-slope 4-of-6 support rejected its height-only equilibrium");
  const auto up=Point3{2*(placement.pose.rotation.x*placement.pose.rotation.y-placement.pose.rotation.w*placement.pose.rotation.z),
      1-2*(placement.pose.rotation.x*placement.pose.rotation.x+placement.pose.rotation.z*placement.pose.rotation.z),
      2*(placement.pose.rotation.y*placement.pose.rotation.z+placement.pose.rotation.w*placement.pose.rotation.x)};
  Require(std::hypot(up.x,up.z)<1e-6,"ground-fit zero-slope accepted a tilted chassis");
  IdleAndReplay(world,request,4,false,"ground-fit zero-slope-four-of-six kind="+std::to_string(static_cast<int>(kind)));
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(world.Find(1),wheels) && wheels.size()==6,"ground-fit 4-of-6 wheels unavailable");
  for (unsigned i=0; i<wheels.size(); ++i) {
    const bool middle=i==2 || i==3;
    Require(wheels[i].contact!=middle &&
        std::abs(wheels[i].suspensionLength-(middle ? .45 : .225))<.003,
        "ground-fit 4-of-6 native suspension does not match the independent load calculation");
  }
}
void RoadUnderCrossbeam(MotionKind kind) {
  auto scene=Scene();
  Quad(*scene,Local(-3,2.6,-.3),Local(-3,2.6,.3),Local(3,2.6,.3),Local(3,2.6,-.3));
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,true);
  request.body.chassis.slopeRadians=1.0471975511965976;
  request.supportMaximumY=1;
  Require(world.SelectGroundLayer(request,false) && request.supportMaximumY>2.6,"road beam fixture missed the competing layer");
  IdleAndReplay(world,request,6,false,"road under crossbeam");
}
void BeamOverAxle(MotionKind kind,bool front,bool threeAxles,bool blocked) {
  auto scene=Scene();
  // The beam and the road are triangles of the same surface. Selecting
  // the deck by body ID alone cannot distinguish them.
  auto& mesh=scene->scene.models.front().mesh;
  const double z=front ? 1.5 : -1.5,y=2.6;
  mesh.vertices.insert(mesh.vertices.end(),{Local(-3,y,z-.3),Local(-3,y,z+.3),Local(3,y,z+.3),Local(3,y,z-.3)});
  mesh.triangles.insert(mesh.triangles.end(),{{4,5,6},{4,6,7},{4,6,5},{4,7,6}});
  if (blocked) {
    // A narrow post between the wheels leaves all the seed rays unchanged.
    Quad(*scene,Local(-.25,0,z),Local(.25,0,z),Local(.25,y,z),Local(-.25,y,z));
  }
  PhysicsWorld world(scene);
  auto request=Chassis(kind,0,threeAxles);
  request.body.chassis.slopeRadians=1.0471975511965976;
  request.supportMaximumY=1;
  Require(world.SelectGroundLayer(request,false) && request.supportMaximumY>y,"missed beam over axle");
  if (blocked) {
    Require(world.CheckPlacement(request).status!=SpawnStatus::Created,"chassis fitted through a supporting post");
    return;
  }
  IdleAndReplay(world,request,threeAxles ? 6 : 4,false,"road and overhead beam on one mesh");
}
void ChassisOverHollow(MotionKind kind) {
  auto scene=Scene();
  for (double x:{-.85,.85}) for (double z:{-1.5,1.5}) Pad(*scene,x,z,.6);
  PhysicsWorld world(scene);
  auto request=Chassis(kind);
  Require(world.SelectGroundLayer(request,false),"missing floor in hollow");
  const auto pose=world.CheckPlacement(request);
  Require(pose.status==SpawnStatus::Created && pose.pose.position.y>1.2,
      "four elevated pads mistaken for an overhead deck");
}
void FullDeckOverChassis(MotionKind kind,bool shared,bool blocked,double grade=0) {
  auto scene=Scene();
  for (auto& vertex:scene->scene.models.front().mesh.vertices) vertex.y=grade*(vertex.z-kZ);
  constexpr double y=2.6;
  if (shared) {
    auto& mesh=scene->scene.models.front().mesh;
    mesh.vertices.insert(mesh.vertices.end(),{Local(-5,y,-5),Local(-5,y,5),Local(5,y,5),Local(5,y,-5)});
    mesh.triangles.insert(mesh.triangles.end(),{{4,5,6},{4,6,7}});
  } else Quad(*scene,Local(-5,y,-5),Local(-5,y,5),Local(5,y,5),Local(5,y,-5));
  if (blocked) Quad(*scene,Local(-.25,0,1),Local(.25,0,1),Local(.25,y,1),Local(-.25,y,1));
  PhysicsWorld world(scene);
  auto request=Chassis(kind);
  request.body.chassis.slopeRadians=1.0471975511965976;
  for (double floor:{y,0.}) {
    request.supportMaximumY=floor+.2;
    Require(world.SelectGroundLayer(request,false) && std::abs(*request.centerSupportY-floor)<.001 &&
        request.supportMaximumY>y,"failed to select road in wide suspension band");
    const auto pose=world.CheckPlacement(request);
    if (blocked && floor==0) {
      Require(pose.status!=SpawnStatus::Created,"blocked underpass moved the vehicle onto the roof");
    } else {
      Require(pose.status==SpawnStatus::Created && pose.pose.position.y>floor && pose.pose.position.y<floor+1.5,
          "all suspension rays fitted a different storey");
      if (floor==0 && grade==0) IdleAndReplay(world,request,4,false,"lower road under a complete deck");
    }
  }
}
void ParkOverCrest(MotionKind kind,bool rear,bool footed=false) {
  auto scene=Scene(-3);
  const double yaw=rear ? .47 : 0.;
  const double sign=rear ? -1. : 1.;
  const auto strip=[&](double from,double low,double to,double high) {
    if (rear) { std::swap(from,to); std::swap(low,high); }
    Quad(*scene,Local(-5,low,sign*from,yaw),Local(-5,high,sign*to,yaw),
        Local(5,high,sign*to,yaw),Local(5,low,sign*from,yaw));
  };
  strip(-12,0,2,0); strip(2,0,6,.32); strip(6,.32,12,.32);
  auto request=Chassis(kind,yaw);
  std::vector<Point3> deck;
  for (double x:{-.8,.8}) for (double y:{-.68,.3}) for (double z:{-2.,7.}) deck.push_back({x,y,sign*z});
  request.body.shape=ShapeKind::VehicleHull;
  PhysicsWorld world(scene);
  if (footed) {
    auto roof=deck;
    for (auto& vertex:roof) vertex.y+=2;
    request.body.chassis.articulatedPads=true;
    request.body.vehicleHull=PrepareFootedHull({deck,roof},{1});
    Require(world.CheckPlacement(request).status!=SpawnStatus::Created,
        "walker used an unmarked body panel as a foot on a crest");
    request.body.vehicleHull=PrepareFootedHull({deck,roof},{0});
  } else {
    request.body.vehicleHull=PrepareVehicleHull({deck});
  }
  IdleAndReplay(world,request,4,true,rear ? "rear overhang on crest" : "front overhang on crest");
  Require(world.Remove(world.Find(1)),"could not clear the parked chassis");
  SpawnRequest neighbour;
  neighbour.body.unit=2; neighbour.body.dimensions={.25,.25,.25};
  neighbour.mode=SpawnMode::Airborne;
  neighbour.pose.position=Local(0,.75,sign*5,yaw);
  Require(world.Spawn(neighbour).status==SpawnStatus::Created,"missing neighbour under the overhang");
  const auto before=world.Capture();
  Require(world.CheckPlacement(request).status==SpawnStatus::Occupied && world.SamePhysicalState(before),
      "a parked overhang treated another unit as road support");
}
void ParkOnBankedCrest() {
  auto scene=Scene(-8);
  constexpr double bank=.25,grade=.2;
  const auto strip=[&](double z0,double h0,double z1,double h1) {
    Quad(*scene,Local(-8,h0-8*bank,z0),Local(-8,h1-8*bank,z1),
        Local(8,h1+8*bank,z1),Local(8,h0+8*bank,z0));
  };
  strip(-16,0,1.8,0); strip(1.8,0,10,8.2*grade);
  auto request=Chassis(MotionKind::Tracked);
  request.maximumSlopeRadians=std::atan(std::hypot(bank,grade))+.01;
  request.supportMinimumY=-1.5; request.supportMaximumY=3;
  request.body.friction=.8;
  std::vector<Point3> deck;
  for (double x:{-.8,.8}) for (double y:{-.69,.3}) for (double z:{-2.,4.5}) deck.push_back({x,y,z});
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareVehicleHull({deck});
  PhysicsWorld world(scene);
  // The four tyres and the overhanging hull share the load on the bank.
  const auto start=world.CheckPlacement(request).pose.position;
  IdleAndReplay(world,request,4,true,"tracked overhang on banked crest");
  const auto end=Read(world).pose.position;
  Require(std::hypot(end.x-start.x,end.z-start.z)<.02,"parked chassis slid along the crest");
}
void ParkAtSuspensionStop() {
  auto scene=Scene(-4);
  const auto strip=[&](double z0,double h0,double z1,double h1) {
    Quad(*scene,Local(-5,h0,z0),Local(-5,h1,z1),Local(5,h1,z1),Local(5,h0,z0));
  };
  strip(-22,0,2,0);
  strip(2,0,14,2.4);
  strip(14,2.4,24,2.4);
  auto request=Chassis(MotionKind::Wheeled);
  request.supportMaximumY=3.;
  auto& axles=request.body.chassis.axles;
  axles.clear();
  for (double z:{-8.,-7.,-6.,6.,7.,8.}) axles.push_back({{1.,-1.2,z},.4,.3});
  std::vector<Point3> deck;
  for (double x:{-.8,.8}) for (double y:{-1.58,.3}) for (double z:{-16.,9.}) deck.push_back({x,y,z});
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareVehicleHull({deck});
  PhysicsWorld world(scene);
  IdleAndReplay(world,request,8,true,"rear overhang with a fully compressed front axle");
  std::vector<WheelState> wheels;
  Require(world.ReadWheels(world.Find(1),wheels),"missing front suspension telemetry");
  const double minimum=request.body.chassis.suspensionMinimum;
  Require(std::abs(wheels[10].suspensionLength-minimum)<.001 && std::abs(wheels[11].suspensionLength-minimum)<.001,
      "front axle did not retain its native compression limit");
}
void Refusals(MotionKind kind) {
  {
    auto scene=Scene();
    Pad(*scene,.85,1.5,.5); Pad(*scene,-.85,-1.5,.5);
    PhysicsWorld world(scene); const auto before=world.Capture();
    Require(world.CheckPlacement(Chassis(kind)).status==SpawnStatus::NoSupport && world.SamePhysicalState(before),
        "ground-fit impossible diagonal warp was accepted or mutated the world");
  }
  {
    auto scene=Scene();
    Quad(*scene,Local(-.3,.8,-.3),Local(-.3,.8,.3),Local(.3,.8,.3),Local(.3,.8,-.3));
    PhysicsWorld world(scene); const auto before=world.Capture();
    Require(world.Spawn(Chassis(kind)).status==SpawnStatus::Occupied && world.SamePhysicalState(before),
        "ground-fit belly obstacle was ignored or failed spawn changed state");
  }
  {
    auto scene=Scene(-2);
    Pad(*scene,-.85,-1.5,0); Pad(*scene,-.85,1.5,0);
    PhysicsWorld world(scene); const auto before=world.Capture();
    Require(world.CheckPlacement(Chassis(kind)).status==SpawnStatus::NoSupport && world.SamePhysicalState(before),
        "ground-fit collinear support outside COM was accepted");
  }
  {
    auto scene=Scene();
    Quad(*scene,Local(-5,3,-5),Local(-5,3,5),Local(5,3,5),Local(5,3,-5));
    PhysicsWorld world(scene);
    auto request=Chassis(kind); request.supportMinimumY=2.8; request.supportMaximumY=3.2;
    request.requiredSurface=world.SurfaceForPlacement(0);
    const auto before=world.Capture();
    Require(world.CheckPlacement(request).status==SpawnStatus::NoSupport && world.SamePhysicalState(before),
        "ground-fit selected a different bridge layer");
    request.requiredSurface=world.SurfaceForPlacement(1);
    Require(world.Spawn(request).status==SpawnStatus::Created,"ground-fit explicit upper bridge support failed");
  }
  {
    auto scene=Scene();
    // Below the hull, above the final tire at its radial edge. The wheel's
    // suspension sweep hits this ledge before the floor, although its final
    // volume would be clear. Runtime must not discover a different support.
    Quad(*scene,Local(-.9,.45,-1.202),Local(-.9,.45,-1.201),
        Local(-.8,.45,-1.201),Local(-.8,.45,-1.202));
    PhysicsWorld world(scene);
    const auto before=world.Capture();
    for (const bool explicitSurface:{false,true}) {
      auto request=Chassis(kind);
      if (explicitSurface) request.requiredSurface=world.SurfaceForPlacement(0);
      else request.supportMaximumY=.1;
      Require(world.CheckPlacement(request).status==SpawnStatus::NoSupport && world.SamePhysicalState(before),
          "ground-fit filtered an earlier native wheel hit and admitted different runtime suspension");
    }
  }
}
double RiseHeight(double z) {
  if (z<=-4 || z>=4) return 0;
  return .12*(1-std::abs(z)/4);
}
Point3 Rotate(Quaternion q,Point3 v) {
  const Point3 t{2*(q.y*v.z-q.z*v.y),2*(q.z*v.x-q.x*v.z),2*(q.x*v.y-q.y*v.x)};
  return {v.x+q.w*t.x+q.y*t.z-q.z*t.y,v.y+q.w*t.y+q.z*t.x-q.x*t.z,
      v.z+q.w*t.z+q.x*t.y-q.y*t.x};
}
void CheckAffineTransforms() {
  const Quaternion cases[]={
      {-.004844553768634796,.0049766129814088345,.7165327668190002,.6975189447402954},
      {0,0,0,1},{.13,-.21,.31,.92},{.6,.2,-.7,.3},{0,.7071067811865476,0,.7071067811865476}};
  const JPH::RVec3 translation(12345.125,.123456789,-1234.25);
  for (auto q:cases) {
    const double length=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    q={q.x/length,q.y/length,q.z/length,q.w/length};
    const JPH::Quat native(float(q.x),float(q.y),float(q.z),float(q.w));
    const auto matrix=RotationMatrix(native);
    const auto transform=RigidTransform(native,translation);
    Require(transform.GetTranslation()==translation,"rigid transform lost double translation precision");
    for (unsigned column=0; column<3; ++column) {
      Require(matrix.GetColumn4(column).GetW()==0 && transform.GetColumn4(column).GetW()==0,
          "rigid rotation retained a nonzero homogeneous lane");
      Point3 axis{0,0,0};
      if (column==0) axis.x=1; else if (column==1) axis.y=1; else axis.z=1;
      const auto expected=Rotate(q,axis);
      const auto actual=matrix.GetColumn3(column);
      Require(std::abs(actual.GetX()-expected.x)<2e-6 && std::abs(actual.GetY()-expected.y)<2e-6 &&
          std::abs(actual.GetZ()-expected.z)<2e-6,"rigid transform changed its quaternion-derived basis");
    }
  }
  std::cout << "PASS rigid-transform homogeneous-lanes double-quaternion double-translation\n";
}
void DriveRise(MotionKind kind) {
  auto scene=Scene(); scene->scene.models.clear(); scene->scene.placements.clear();
  const double sections[]={-12,-4,0,4,12};
  for (unsigned i=0; i<4; ++i) {
    const double a=sections[i],b=sections[i+1];
    Quad(*scene,Local(-8,RiseHeight(a),a),Local(-8,RiseHeight(b),b),
        Local(8,RiseHeight(b),b),Local(8,RiseHeight(a),a));
  }
  PhysicsWorld world(scene);
  auto request=Chassis(kind); request.pose.position=Local(0,99,-6);
  Require(world.Spawn(request).status==SpawnStatus::Created,"ground-fit drive-rise spawn failed");
  Require(world.Drive(world.Find(1),3,0),"ground-fit drive-rise command rejected");
  for (unsigned tick=0; tick<200; ++tick) {
    world.Tick(); const auto state=Read(world);
    for (const double x:{-1.0,1.0}) for (const double z:{-2.0,2.0}) {
      const auto corner=Rotate(state.pose.rotation,{x,-.4,z});
      Require(state.pose.position.y+corner.y>=RiseHeight(state.pose.position.z+corner.z-kZ)-.005,
          "ground-fit chassis hull penetrated the analytic rise");
    }
    Require(state.pose.position.y<1.3,"ground-fit small rise launched the chassis");
  }
  Require(Read(world).pose.position.z>kZ+6,"ground-fit chassis failed to cross the small rise");
}
void LowFrictionCrossSlopeDiagnostic() {
  constexpr double slope=0.17453292519943295; // 10 degrees, local lateral direction.
  auto scene=Scene();
  for (auto& point:scene->scene.models[0].mesh.vertices) point.y=(point.x-kX)*std::tan(slope);
  PhysicsWorld world(scene);
  auto request=Chassis(MotionKind::Tracked);
  request.body.chassis.trackLateralFriction=.01;
  request.maximumSlopeRadians=.3;
  request.supportMinimumY=-2; request.supportMaximumY=2;
  Require(world.Spawn(request).status==SpawnStatus::Created,
      "ground-fit low-friction diagnostic has no geometrically valid support");
  const auto initial=Read(world);
  for (unsigned i=0; i<80; ++i) world.Tick();
  const auto final=Read(world);
  const double available=std::sqrt(.01*.8),required=std::tan(slope);
  const double downhill=initial.pose.position.x-final.pose.position.x;
  Require(required>available && std::isfinite(downhill) && downhill>.1,
      "ground-fit insufficient lateral friction was hidden by a hold/pose correction");
  std::cout << "ground-fit low-friction-diagnostic required-mu=" << required
            << " native-mu=" << available << " downhill-x=" << downhill
            << " dy=" << final.pose.position.y-initial.pose.position.y
            << " supported-but-sliding=1\n";
}

void UprightBipedCrossSlope() {
  auto scene=Scene(-4);
  Quad(*scene,Local(-4,-.64,-8),Local(-4,-.64,8),Local(4,.64,8),Local(4,.64,-8));
  PhysicsWorld world(scene);
  auto request=Chassis(MotionKind::Tracked);
  auto& chassis=request.body.chassis;
  chassis.axles={{{1.4,-2.24,-.68},.15,.8},{{1.4,-2.24,.68},.15,.8}};
  chassis.articulatedPads=true; chassis.uprightOnFeet=true;
  chassis.suspensionMinimum=.06; chassis.suspensionMaximum=1.16; chassis.restCompression=.55;
  request.supportMinimumY=-1; request.supportMaximumY=1;
  auto edge=request;
  edge.pose.position.x+=3.9;
  Require(world.CheckPlacement(edge).status==SpawnStatus::NoSupport,
      "biped accepted an edge with only the downhill foot bearing");
  IdleAndReplay(world,request,4,true,"upright biped cross-slope");
  const auto start=Read(world);
  const auto up=Rotate(start.pose.rotation,{0,1,0});
  Require(up.y>.999,"biped leaned onto downhill foot on a walkable cross-slope");
  Require(world.Drive(world.Find(1),3,0),"biped forward command failed");
  for (unsigned tick=0;tick<80;++tick) world.Tick();
  Require(Read(world).pose.position.z>start.pose.position.z+3,"upright biped did not advance on the slope");

  auto hillside=Scene(-8);
  Quad(*hillside,Local(-8,-2,-10),Local(-8,-2,10),Local(8,2,10),Local(8,2,-10));
  PhysicsWorld turn(hillside);
  Require(turn.Spawn(request).status==SpawnStatus::Created,"biped hillside spawn failed");
  Require(turn.Drive(turn.Find(1),1.5,1.),"biped hillside turn refused");
  for (unsigned tick=0;tick<80;++tick) {
    turn.Tick();
    Require(Rotate(Read(turn).pose.rotation,{0,1,0}).y>.95,"biped fell during a supported hillside turn");
  }
  Require(std::abs(Rotate(Read(turn).pose.rotation,{0,0,1}).z-1)>.5,
      "biped hillside test never changed heading");

  auto ledge=Scene(-4);
  Quad(*ledge,Local(1,0,-3),Local(1,0,3),Local(2,0,3),Local(2,0,-3));
  PhysicsWorld drop(ledge);
  request.mode=SpawnMode::Airborne;
  request.pose.position=Local(0,3.8,0);
  Require(drop.Spawn(request).status==SpawnStatus::Created,"one-foot landing setup intersects the ledge");
  double minimumUp=1;
  for (unsigned tick=0;tick<60;++tick) {
    drop.Tick();
    minimumUp=std::min(minimumUp,Rotate(Read(drop).pose.rotation,{0,1,0}).y);
  }
  Require(minimumUp<.85,"upright biped balanced over empty space with only one foot on the ledge");

  auto heelLedge=Scene(-4);
  Quad(*heelLedge,Local(-2,0,-1),Local(-2,0,-.45),Local(2,0,-.45),Local(2,0,-1));
  PhysicsWorld heels(heelLedge);
  Require(heels.Spawn(request).status==SpawnStatus::Created,"heel-only landing setup intersects the ledge");
  minimumUp=1;
  for (unsigned tick=0;tick<60;++tick) {
    heels.Tick();
    minimumUp=std::min(minimumUp,Rotate(Read(heels).pose.rotation,{0,1,0}).y);
  }
  Require(minimumUp<.85,"biped balanced over empty space with only its heels on the ledge");
}

void BipedTraverseBank(double grade,double yaw) {
  auto scene=Scene(-9);
  Quad(*scene,Local(-6,-6*grade,-18),Local(-6,-6*grade,18),
      Local(6,6*grade,18),Local(6,6*grade,-18));
  PhysicsWorld world(scene);
  auto request=Chassis(MotionKind::Tracked,yaw);
  auto& chassis=request.body.chassis;
  chassis.articulatedPads=true;
  chassis.uprightOnFeet=true;
  chassis.holdStraightHeading=true;
  chassis.axles={{{2,-1.65,-.55},.2,.65},{{2,-1.65,.55},.2,.65}};
  chassis.suspensionMaximum=2.15;
  chassis.restCompression=1.;
  request.maximumSlopeRadians=chassis.slopeRadians=1.0471975511965977;
  request.supportMinimumY=-7; request.supportMaximumY=7;
  Require(world.Spawn(request).status==SpawnStatus::Created,"biped could not plant on cross-slope");
  const auto start=Read(world).pose.position;
  double slide=0,lateral=0,minimumUp=1;
  for (unsigned i=0;i<80;++i) {
    world.Tick();
    const auto p=Read(world).pose.position;
    slide=std::max(slide,std::hypot(p.x-start.x,p.z-start.z));
  }
  const auto parked=Read(world).pose.position;
  Require(world.Drive(world.Find(1),3,0),"biped refused cross-slope drive");
  std::vector<WheelState> feet;
  const auto advance=[&] {
    for (unsigned i=0;i<60;++i) {
      world.Tick();
      const auto pose=Read(world).pose;
      lateral=std::max(lateral,std::abs(pose.position.x-parked.x));
      minimumUp=std::min(minimumUp,Rotate(pose.rotation,{0,1,0}).y);
      Require(world.ReadWheels(world.Find(1),feet) &&
          std::any_of(feet.begin(),feet.end(),[](const auto& foot){return foot.bearing;}),
          "biped lost all leg support during traverse");
    }
  };
  advance();
  const auto moving=world.Capture();
  advance();
  const auto arrived=world.Capture();
  Require(world.Restore(moving),"could not restore a moving biped on the bank");
  advance();
  Require(world.SamePhysicalState(arrived),"biped load transfer diverged after restore");
  const auto end=Read(world).pose.position;
  std::cout<<"biped bank idle_drift="<<slide<<" max_cross_track="<<lateral<<" min_up="<<minimumUp
      <<" advance="<<end.z-parked.z<<'\n';
  Require(slide<.25 && lateral<.5 && minimumUp>std::cos(request.maximumSlopeRadians) && (end.z-parked.z)*std::cos(yaw)>4.,
      "biped slid down the bank or failed to traverse it");
}
}

void CheckChassisGroundFit() {
  CheckAffineTransforms();
  for (double yaw:{-.59,.59}) {
    SideOfDeck(yaw);
    ParkAcrossDeckEdge(yaw,1.055);
  }
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    Uneven(kind,0,false);
    Uneven(kind,0,true);
    Uneven(kind,.7,false);
    Uneven(kind,.7,true);
    Uneven(kind,0,false,true);
    UnsupportedMiddle(kind);
    DeckEdgeAboveGround(kind);
    SplitDeckEdge(kind,true);
    SplitDeckEdge(kind,false);
    TerrainBelowBridge(kind);
    RoadUnderCrossbeam(kind);
    ChassisOverHollow(kind);
    for (bool shared:{false,true}) {
      FullDeckOverChassis(kind,shared,false);
      FullDeckOverChassis(kind,shared,true);
      FullDeckOverChassis(kind,shared,false,.2);
      FullDeckOverChassis(kind,shared,false,-.2);
    }
    for (bool front:{false,true}) for (bool threeAxles:{false,true}) {
      BeamOverAxle(kind,front,threeAxles,false);
      BeamOverAxle(kind,front,threeAxles,true);
    }
    ParkOverCrest(kind,false);
    ParkOverCrest(kind,true);
    UnsupportedMiddlePairZeroSlope(kind);
    Refusals(kind);
    DriveRise(kind);
  }
  LowFrictionCrossSlopeDiagnostic();
  ParkOverCrest(MotionKind::Tracked,false,true);
  ParkOnBankedCrest();
  ParkAtSuspensionStop();
  WheelStopOnFlatRoad();
  ParkOnTyreEdge();
  for (double offset:{-.15,0.,.15}) ParkOnContactPatch(offset);
  UprightBipedCrossSlope();
  for (const auto grade:{1.125,-1.125}) for (const auto yaw:{0.,3.141592653589793})
    BipedTraverseBank(grade,yaw);
  std::cout << "ground-fit independent wheel-support pure-query stability exact-replay drive-rise PASS\n";
}
