#include "PhysicsWorld.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }

std::shared_ptr<WorldDefinition> Floor(double slope,double halfWidth=10) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->bounds={{-12,-16,-12},{12,20,12}};
  scene->identity="drum-spawn";
  StaticModel floor;
  for (const Point3 p:std::array<Point3,4>{{{-halfWidth,0,-10},{-halfWidth,0,10},
      {halfWidth,0,10},{halfWidth,0,-10}}})
    floor.mesh.vertices.push_back({p.x,p.x*slope,p.z});
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  scene->scene.models.push_back(floor);
  StaticPlacement placement{};
  for (unsigned i=0;i<3;++i) placement.transform[i][i]=1;
  scene->scene.placements.push_back(placement);
  return scene;
}
void Check() {
  std::vector<Point3> cabin;
  for (double x:{-.3,.3}) for (double y:{0.,1.}) for (double z:{-1.,1.}) cabin.push_back({x,y,z});
  const std::array<SupportDrum,2> drums={{{-.1,-2,.9,1.5},{-.5,2,.5,.75}}};
  SpawnRequest request;
  request.body.unit=1;
  request.body.shape=ShapeKind::VehicleHull;
  request.body.vehicleHull=PrepareVehicleHull({cabin},drums);
  request.pose.position={0,15,0};
  request.supportMinimumY=-6;
  request.supportMaximumY=6;
  PhysicsWorld flat(Floor(0));
  Require(flat.Spawn(request).status==SpawnStatus::Created,"flat spawn failed");
  SpawnRequest obstacle;
  obstacle.mode=SpawnMode::Airborne;
  obstacle.body.unit=2;
  obstacle.body.dimensions={.06,.06,.06};
  for (const auto p:{Point3{1.42,.95,-2},Point3{.71,.52,2},Point3{0,1.8,0}}) {
    obstacle.pose.position=p;
    Require(flat.CheckPlacement(obstacle).status==SpawnStatus::Occupied,"compound part has no collision");
  }
  obstacle.pose.position={1,.55,0};
  Require(flat.CheckPlacement(obstacle).status==SpawnStatus::Created,"space between drums filled");
  PhysicsWorld incline(Floor(.32));
  const auto accepted=incline.CheckPlacement(request);
  Require(accepted.status==SpawnStatus::Created && std::abs(accepted.pose.position.x)<1e-6 &&
      std::abs(accepted.pose.position.y-1.001*std::hypot(1.,.32))<1e-4,"inclined plane fit");
  request.maximumSlopeRadians=.2;
  Require(incline.CheckPlacement(request).status==SpawnStatus::NoSupport,"excessive slope admitted");
  request.maximumSlopeRadians=.7;
  auto pads=Floor(0);
  pads->scene={};
  for (const auto& d:drums)
    pads->boxSurfaces.push_back({{{0,-.2,d.z},{}},{d.halfWidth+.2,.2,.4},1});
  PhysicsWorld gap(pads);
  const auto bridge=gap.CheckPlacement(request);
  Require(bridge.status==SpawnStatus::Created && bridge.surface==gap.SurfaceForBox(0),
      "independent drum supports require a nonexistent center floor");
  request.requiredSurface=gap.SurfaceForBox(0);
  Require(gap.CheckPlacement(request).status==SpawnStatus::NoSupport,"drum selected a forbidden surface");
  request.requiredSurface=0;
  // Two rear contacts and one front contact enclose the centre of mass.
  // The fourth pad sits 5 cm lower, like one corner of a twisted deck.
  auto uneven=Floor(0);
  uneven->scene={};
  for (const auto& d:drums) for (double side:{-1.,1.}) {
    const double height=d.z>0 && side>0 ? -.05 : 0.;
    uneven->boxSurfaces.push_back({{{side*(d.halfWidth-.05),height-.2,d.z},{}},{.2,.2,.4},1});
  }
  PhysicsWorld tripod(uneven);
  auto driving=request;
  driving.body.motion=MotionKind::Drum;
  driving.body.mass=4000;
  // The wide rear drum overhangs each edge of this two-metre road; both
  // axles still have a bearing line on either side of the centre of mass.
  PhysicsWorld narrowRoad(Floor(0,1));
  auto dropped=driving;
  dropped.mode=SpawnMode::Airborne;
  dropped.pose.position.y=1.02;
  const auto load=narrowRoad.Spawn(dropped);
  Require(load.status==SpawnStatus::Created,"could not establish the independent dynamic control");
  for (int tick=0;tick<120;++tick) narrowRoad.Tick();
  BodyState supported;
  std::array<DrumSupport,2> actual;
  Require(narrowRoad.Read(load.body,supported) && narrowRoad.ReadDrumSupports(load.body,actual) &&
      actual[0].lowestId && actual[1].lowestId && std::abs(supported.pose.position.y-1)<.02 &&
      std::hypot(supported.linearVelocity.x,supported.linearVelocity.y,supported.linearVelocity.z)<.02,
      "narrow road does not physically carry this roller");
  Require(narrowRoad.Remove(load.body) && narrowRoad.Spawn(driving).status==SpawnStatus::Created,
      "supported roller refused because the two ends of one drum overhang");
  auto offCentre=Floor(0);
  offCentre->scene={};
  offCentre->boxSurfaces.push_back({{{.59,-.1,0},{}},{.15,.1,5},1});
  PhysicsWorld oneSide(offCentre);
  Require(oneSide.CheckPlacement(driving).status==SpawnStatus::NoSupport,
      "road entirely to one side of the mass centre carried the roller");
  auto oneAxle=std::make_shared<WorldDefinition>(*pads);
  oneAxle->boxSurfaces.pop_back();
  PhysicsWorld unsupportedAxle(oneAxle);
  Require(unsupportedAxle.CheckPlacement(driving).status==SpawnStatus::NoSupport,
      "a single supported drum held the mass centre between the axles");
  const auto seated=tripod.Spawn(driving);
  Require(seated.status==SpawnStatus::Created,"stable three-corner support refused");
  for (unsigned i=0;i<40;++i) tripod.Tick();
  std::array<DrumSupport,2> contacts;
  Require(tripod.ReadDrumSupports(seated.body,contacts) && contacts[0].lowestId && contacts[1].lowestId,
      "stable placement lost an axle after settling");
  // Both full-width drums can bear on two narrow raised strips under the
  // tread even when all four outer ends of the drums see the lower floor.
  auto strips=Floor(0);
  for (double x : {-.36,.36})
    strips->boxSurfaces.push_back({{{x,.04,0},{}},{.12,.04,4},1});
  PhysicsWorld onStrips(strips);
  const auto raised=onStrips.Spawn(driving);
  Require(raised.status==SpawnStatus::Created,"flush bearing strips inside the drum rims refused");
  BodyState initial,settled;
  Require(onStrips.Read(raised.body,initial) && std::abs(initial.pose.position.y-1.081)<.005,
      "drums were not placed at the tread contact height");
  for (int tick=0;tick<40;++tick) onStrips.Tick();
  Require(onStrips.Read(raised.body,settled) && std::abs(initial.pose.position.y-settled.pose.position.y)<.01 &&
      onStrips.ReadDrumSupports(raised.body,contacts) && contacts[0].lowestId && contacts[1].lowestId,
      "drums lost tread support after the first physics step");
  // A post touching only the belly must still veto this installation.
  auto withPost=std::make_shared<WorldDefinition>(*strips);
  withPost->boxSurfaces.push_back({{{0,.6,0},{}},{.15,.6,.15},1});
  PhysicsWorld obstructed(withPost);
  Require(obstructed.CheckPlacement(driving).status!=SpawnStatus::Created,"chassis belly used as a drum support");
  // Removing a front pad still leaves a stable triangle. Removing a rear
  // pad instead puts the mass centre outside the triangle of the other three.
  auto missing=std::make_shared<WorldDefinition>(*uneven);
  missing->boxSurfaces.pop_back();
  PhysicsWorld supportedTriangle(missing);
  Require(supportedTriangle.CheckPlacement(driving).status==SpawnStatus::Created,
      "stable triangle across a missing pad refused");
  auto unstable=std::make_shared<WorldDefinition>(*uneven);
  unstable->boxSurfaces.back().pose.position.y=-.2;
  unstable->boxSurfaces.erase(unstable->boxSurfaces.begin());
  PhysicsWorld tippingTriangle(unstable);
  Require(tippingTriangle.CheckPlacement(driving).status==SpawnStatus::NoSupport,
      "three contacts on one side of the mass centre admitted");
  PhysicsWorld narrow(Floor(.32));
  auto thin=drums;
  thin[0].halfWidth=thin[1].halfWidth=.1;
  request.body.vehicleHull=PrepareVehicleHull({cabin},thin);
  Require(narrow.CheckPlacement(request).status==SpawnStatus::NoSupport,"unstable COM projection admitted");
  auto bad=drums;
  bad[1].y+=.25;
  bool rejected=false;
  try { (void)PrepareVehicleHull({cabin},bad); } catch (const std::invalid_argument&) { rejected=true; }
  Require(rejected,"inconsistent drum tangent plane admitted");
}
}
int main() {
  try { Check(); std::cout<<"drum-spawn PASS\n"; return 0; }
  catch (const std::exception& e) { std::cerr<<"drum-spawn FAIL "<<e.what()<<'\n'; return 1; }
}
