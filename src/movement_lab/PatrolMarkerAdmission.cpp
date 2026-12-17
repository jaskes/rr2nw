#include "LegacyMovementProfiles.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;

void CheckParkingHeading(MotionKind motion,bool enclosed) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="parking-orientation";
  scene->bounds={{-12,-8,-12},{12,12,12}};
  scene->boxSurfaces.push_back({{{0,-.25,0},{}},{8,.25,8}});
  scene->boxSurfaces.push_back({{{0,-3,0},{}},{10,.25,10}});
  scene->boxSurfaces.push_back({{{0,1,3.5},{}},{.20,1,.15}});
  if (enclosed) scene->boxSurfaces.push_back({{{0,1,0},{}},{.4,1,.4}});
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.modelOriginKnown=true;
  source.forward={0,0,1};
  LegacyMovementProfile profile{};
  profile.modelCOM={0,0,-1.5};
  auto& body=profile.body;
  body.unit=1; body.motion=motion; body.mass=1500; body.dimensions={1,.4,2};
  if (IsChassis(motion)) {
    body.chassis.axles={{{.85,-.3,-1.5},.3,.2},{{.85,-.3,1.5},.3,.2}};
  } else {
    std::vector<Point3> fuselage,wing;
    for (double x : {-1.,1.}) for (double y : {-1.,1.}) for (double z : {-1.,1.}) {
      fuselage.push_back({.45*x,.4*y,2*z});
      wing.push_back({2.2*x,.12*y,.55*z});
    }
    body.shape=ShapeKind::VehicleHull;
    body.vehicleHull=PrepareLandingHull({fuselage,wing});
  }
  const auto request=GroundSpawnForLegacyModel(source,profile,-4,1);
  const auto initial=world.CheckPlacement(request);
  if (initial.status!=SpawnStatus::Occupied || initial.surface!=world.SurfaceForBox(0))
    throw std::runtime_error("parking fixture expected an occupied heading on the upper deck");
  const auto parked=FindParkingPlace(world,request,source.modelOrigin,initial.surface);
  if (enclosed) {
    if (parked) throw std::runtime_error("enclosed parking spot accepted a vehicle");
    return;
  }
  if (!parked) throw std::runtime_error("no reverse parking heading on the upper deck");
  const auto fit=world.CheckPlacement(*parked);
  const auto model=LegacyModelPlacement(fit.pose,profile.modelCOM);
  if (fit.status!=SpawnStatus::Created || fit.surface!=world.SurfaceForBox(0) ||
      std::hypot(model.transform[0][3],model.transform[2][3])>.001 || RotateVector(fit.pose.rotation,{0,0,1}).z>-.99)
    throw std::runtime_error("parking search changed the parking spot or its support layer");
  if (motion==MotionKind::Plane) {
    const auto spawned=world.Spawn(*parked);
    if (spawned.status!=SpawnStatus::Created) throw std::runtime_error("parked aircraft spawn refused");
    for (unsigned tick=0;tick<120;++tick) world.Tick();
    bool grounded=false;
    BodyState idle;
    if (!world.ReadVehicleGrounded(spawned.body,grounded) || !grounded || !world.Read(spawned.body,idle) ||
        std::hypot(idle.pose.position.x-fit.pose.position.x,idle.pose.position.z-fit.pose.position.z)>.05 ||
        std::abs(idle.pose.position.y-fit.pose.position.y)>.05)
      throw std::runtime_error("idle aircraft left its parking spot");
    auto arriving=request;
    arriving.body.unit++;
    auto reversed=*parked;
    reversed.body.unit=arriving.body.unit;
    if (world.CheckLevelPlacement(arriving).status!=SpawnStatus::Occupied ||
        world.CheckLevelPlacement(reversed).status!=SpawnStatus::Created ||
        world.CheckPlacement(reversed).status!=SpawnStatus::Occupied)
      throw std::runtime_error("expected the level to block one heading and the first aircraft to block its reverse");
    const auto neighbour=FindParkingPlace(world,arriving,source.modelOrigin,initial.surface);
    if (!neighbour) throw std::runtime_error("aircraft missed the adjacent bay on a rotated heading");
    const auto placed=world.Spawn(*neighbour);
    BodyState second;
    if (placed.status!=SpawnStatus::Created || placed.surface!=spawned.surface || !world.Read(placed.body,second))
      throw std::runtime_error("second aircraft did not spawn on the parking deck");
    const auto nextModel=LegacyModelPlacement(second.pose,profile.modelCOM);
    if (nextModel.transform[0][3]<1. || std::abs(nextModel.transform[2][3])>.001)
      throw std::runtime_error("second aircraft left the row or overlapped the occupied spot");
  }
}

enum class ParkingRowEnd { Open, Wall, DeckEdge };
void CheckAdjacentParking(ParkingRowEnd end) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="occupied-parking-row";
  scene->bounds={{-20,-8,-12},{16,12,12}};
  const double deckCenter=end==ParkingRowEnd::DeckEdge ? -8.75 : 0;
  scene->boxSurfaces.push_back({{{deckCenter,-.25,0},{}},{10,.25,8}});
  scene->boxSurfaces.push_back({{{0,-3,0},{}},{14,.25,10}});
  if (end==ParkingRowEnd::Wall) scene->boxSurfaces.push_back({{{2.1,1,0},{}},{.2,1,5}});
  PhysicsWorld world(scene);
  SpawnRequest request;
  auto& body=request.body;
  body.unit=1; body.motion=MotionKind::Tracked; body.mass=1500; body.dimensions={1,.4,2};
  body.chassis.axles={{{.85,-.3,-1.5},.3,.2},{{.85,-.3,1.5},.3,.2}};
  request.supportMinimumY=-4; request.supportMaximumY=1;
  const auto first=world.Spawn(request);
  if (first.status!=SpawnStatus::Created) throw std::runtime_error("first parking bay unavailable");
  body.unit=2;
  const auto bay=world.CheckLevelPlacement(request);
  if (world.CheckPlacement(request).status!=SpawnStatus::Occupied || bay.status!=SpawnStatus::Created)
    throw std::runtime_error("expected a bay occupied only by the first vehicle");
  const auto next=FindParkingPlace(world,request,request.pose.position,bay.surface);
  if (end!=ParkingRowEnd::Open) {
    if (next) throw std::runtime_error("parking row crossed its wall or deck edge");
    return;
  }
  if (!next || next->pose.position.x<=0 || next->pose.position.z!=0)
    throw std::runtime_error("second vehicle did not use the same row");
  for (int x=1;x<next->pose.position.x;++x) {
    auto earlier=request;
    earlier.pose.position.x=x;
    if (world.CheckPlacement(earlier).status!=SpawnStatus::Occupied)
      throw std::runtime_error("parking search skipped an open bay");
  }
  const auto second=world.Spawn(*next);
  if (second.status!=SpawnStatus::Created || second.surface!=first.surface)
    throw std::runtime_error("parking row changed deck");
  for (int tick=0;tick<160;++tick) world.Tick();
  BodyState a,b;
  if (!world.Read(first.body,a) || !world.Read(second.body,b) ||
      std::hypot(a.pose.position.x,a.pose.position.z)>.05 ||
      std::hypot(b.pose.position.x-next->pose.position.x,b.pose.position.z)>.05)
    throw std::runtime_error("parked vehicles did not hold their separate positions");
}

void CheckPatrolStart(double edge,bool reachable) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="patrol-start-by-edge";
  scene->bounds={{-12,-8,-12},{12,12,12}};
  scene->boxSurfaces.push_back({{{edge-4,-.25,0},{}},{4,.25,8}});
  scene->boxSurfaces.push_back({{{0,-3,0},{}},{10,.25,10}});
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.modelOriginKnown=true;
  source.forward={0,0,1};
  LegacyMovementProfile profile{};
  auto& body=profile.body;
  body.unit=1; body.motion=MotionKind::Tracked; body.mass=1500; body.dimensions={2,.4,2};
  body.chassis.axles={{{1.5,-.3,-1.5},.3,.2},{{1.5,-.3,1.5},.3,.2}};
  auto request=GroundSpawnForLegacyModel(source,profile,-4,1);
  request.centerSupportY=0;
  if (world.CheckPlacement(request).status!=SpawnStatus::NoSupport)
    throw std::runtime_error("patrol fixture supported a hanging track");
  const auto candidate=FitPatrolStart(world,request,source.subjectOrigin,profile.modelCOM);
  if (candidate.has_value()!=reachable) throw std::runtime_error("patrol start disagrees with reachable deck width");
  if (candidate) {
    const auto fit=world.CheckPlacement(*candidate);
    const auto p=fit.pose.position;
    if (fit.status!=SpawnStatus::Created || fit.surface!=world.SurfaceForBox(0) ||
        std::hypot(p.x,p.z)>LegacyGroundPatrolRadius || std::abs(RotateVector(fit.pose.rotation,{0,0,1}).z-1)>.001)
      throw std::runtime_error("starting outside the marker, on another floor or with a different heading");
  }
}

void CheckInfantryStart(bool covered) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="patrol-infantry-crease";
  scene->bounds={{-2,-5,-45},{45,70,2}};
  // The two sides of the diagonal have 22 and 42 degree slopes.
  scene->terrain={4,4,10.,.125,{30,30,36,36, 30,30,36,36, 29,29,32,32, 29,29,32,32}};
  if (covered) scene->boxSurfaces.push_back({{{18.77,45,-18.92},{}},{3,4.8,3}});
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.key.family=LegacyUnitFamily::People;
  source.motionSource="People.ON_OBJ"; source.modelOriginKnown=true;
  source.subjectOrigin=source.modelOrigin={18.771,42.248,-18.922};
  source.forward={0,0,1};
  LegacyMovementProfile profile{};
  profile.modelCOM={0,1.03,0};
  auto& body=profile.body;
  body.unit=1; body.motion=MotionKind::Character; body.shape=ShapeKind::Capsule;
  body.dimensions={.35,.7,.35}; body.mass=85;
  const auto original=GroundSpawnAtLegacyMarker(world,source,profile);
  if (!original || world.CheckLevelPlacement(*original).status!=SpawnStatus::Occupied)
    throw std::runtime_error("expected the starting capsule to intersect the steep face or ceiling");
  const auto fitted=FitPatrolStart(world,*original,source.subjectOrigin,profile.modelCOM);
  if (bool(fitted)==covered) throw std::runtime_error("infantry fitting ignored the available standing room");
  if (!fitted) return;
  const auto spawned=world.Spawn(*fitted);
  if (spawned.status!=SpawnStatus::Created || !world.IsTerrainSurface(spawned.surface))
    throw std::runtime_error("infantry start lost the selected terrain");
  for (unsigned tick=0;tick<40;++tick) world.Tick();
  BodyState state;
  CharacterSupport support;
  if (!world.Read(spawned.body,state) || !world.ReadCharacterSupport(spawned.body,support) || !support.grounded ||
      std::hypot(state.pose.position.x-source.subjectOrigin.x,state.pose.position.z-source.subjectOrigin.z)>LegacyGroundPatrolRadius)
    throw std::runtime_error("infantry start did not hold its authored waypoint");
}

enum class DeckSeam { Joint, Edge, Step, Gap, Crossing, Corners };
void CheckPatrolSeam(DeckSeam kind) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="patrol along a road joint";
  scene->bounds={{-2,-5,-45},{45,70,2}};
  scene->terrain={4,4,10.,.125,std::vector<std::uint8_t>(16,2)};
  // Two road sections with a shared grade along the patrol.
  constexpr double split=15;
  const auto slab=[&](double lo,double hi,double start,double end,double rise=0.) {
    StaticPlacement placed{};
    placed.model=static_cast<unsigned>(scene->scene.models.size());
    for (unsigned i=0;i<3;++i) placed.transform[i][i]=1;
    StaticModel model;
    const auto y=[&](double z){return 8.+.2*(z+15.)+rise;};
    model.mesh.vertices={{lo,y(start),start},{lo,y(end),end},{hi,y(end),end},{hi,y(start),start}};
    model.mesh.triangles={{0,1,2},{0,2,3}};
    scene->scene.models.push_back(model);
    scene->scene.placements.push_back(placed);
  };
  const double gap=kind==DeckSeam::Gap ? .01 : .25*PhysicsWorld::ContactSkin;
  if (kind==DeckSeam::Crossing || kind==DeckSeam::Corners) {
    slab(10,split-gap,-20,-15-gap);
    slab(split+gap,20,-15+gap,-10);
    if (kind==DeckSeam::Crossing) {
      slab(10,split-gap,-15+gap,-10);
      slab(split+gap,20,-20,-15-gap);
    }
  } else {
    slab(10,split-gap,-20,-10);
    if (kind!=DeckSeam::Edge) slab(split+gap,20,-20,-10,kind==DeckSeam::Step ? .1 : 0.);
  }
  PhysicsWorld world(scene);
  double floor=0;
  SurfaceId layer=0;
  BodyDefinition body;
  constexpr double ride=5;
  body.unit=1; body.motion=MotionKind::Tracked; body.dimensions={1,4,2};
  body.chassis.slopeRadians=.6;
  body.chassis.axles={{{.85,.6-ride,-1.5},.3,.2},{{.85,.6-ride,1.5},.3,.2}};
  const auto check=[&](double top,bool deck) {
    const Point3 marker{split,top,-15},center{split,top,-14};
    if (!SampleLegacyPatrolFloor(world,marker,center,body,ride,floor,&layer) ||
        (deck ? world.IsTerrainSurface(layer) || std::abs(floor-8.2)>.001 : !world.IsTerrainSurface(layer)))
      throw std::runtime_error("patrol chose the wrong level at a deck seam");
  };
  const bool joined=kind==DeckSeam::Joint || kind==DeckSeam::Crossing;
  check(10.,joined);
  check(7.75,joined);
  check(4.,false);
}

void CheckEmbeddedMarker(MotionKind motion) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="patrol crossing above terrain";
  scene->bounds={{-2,-5,-45},{45,70,2}};
  scene->terrain={4,4,10.,.125,std::vector<std::uint8_t>(16,2)};
  double land=0;
  if (!SampleTerrainHeight(scene->terrain,15,-15,land)) throw std::runtime_error("missing lower road");
  const double deck=land+3;
  StaticModel model;
  model.mesh.vertices={{5,deck,-25},{5,deck,-5},{25,deck,-5},{25,deck,-25}};
  model.mesh.triangles={{0,1,2},{0,2,3}};
  scene->scene.models.push_back(model);
  StaticPlacement placed{};
  for (unsigned i=0;i<3;++i) placed.transform[i][i]=1;
  scene->scene.placements.push_back(placed);
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.key.family=LegacyUnitFamily::People;
  source.motionSource="People.ON_OBJ";
  source.modelOriginKnown=true;
  source.forward={0,0,1};
  const auto check=[&](bool tall,double markerY,bool upper,bool fits) {
    source.subjectOrigin=source.modelOrigin={15,markerY,-15};
    LegacyMovementProfile profile{};
    const double ride=tall ? 2. : .9;
    profile.modelCOM={-.5,ride,0};
    auto& body=profile.body;
    body.unit=1; body.motion=motion; body.mass=1500;
    body.dimensions={1,tall ? 1.5 : .4,2};
    body.chassis.axles={{{.85,.6-ride,-1.5},.3,.2},{{.85,.6-ride,1.5},.3,.2}};
    const auto start=GroundSpawnAtLegacyMarker(world,source,profile);
    if (!start || !start->centerSupportY || std::abs(*start->centerSupportY-(upper ? deck : land))>.001)
      throw std::runtime_error("buried patrol marker selected the wrong starting floor");
    if (source.motionSource=="People.ON_OBJ") {
      double floor=0;
      SurfaceId surface=0;
      if (!SampleLegacyPatrolFloor(world,source.subjectOrigin,start->pose.position,body,ride,floor,&surface) ||
          std::abs(floor-*start->centerSupportY)>.001 || world.IsTerrainSurface(surface)==upper)
        throw std::runtime_error("chassis changed level on returning to a buried marker");
    }
    if ((world.CheckLevelPlacement(*start).status==SpawnStatus::Created)!=fits)
      throw std::runtime_error("buried patrol marker ignored body clearance");
  };
  check(false,deck-.25,false,true); // The lower passage is usable.
  check(true,deck-1.,false,false); // A distant roof cannot rescue an invalid route.
  check(true,deck-.7,true,true);
  check(true,land,false,false);
  check(true,deck-.25,true,true);
  source.motionSource="People.ON_LAND";
  check(true,deck-.25,false,false);
}

void CheckMarker(double grade,bool roof,bool split) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="two-level-patrol";
  scene->bounds={{-20,-10,-20},{20,20,20}};
  scene->boxSurfaces.push_back({{{0,-4,0},{}},{10,.5,10}});
  const auto deck=[&](double left,double right) {
    StaticPlacement placed{};
    placed.model=static_cast<unsigned>(scene->scene.models.size());
    for (unsigned i=0;i<3;++i) placed.transform[i][i]=1;
    StaticModel model;
    model.mesh.vertices={{left,left*grade,-8},{left,left*grade,8},{right,right*grade,8},{right,right*grade,-8}};
    model.mesh.triangles={{0,1,2},{0,2,3}};
    if (roof && !split) {
      const double y=1.5*grade+.61;
      model.mesh.vertices.insert(model.mesh.vertices.end(),{{1.2,y,-2},{1.2,y,2},{1.8,y,2},{1.8,y,-2}});
      model.mesh.triangles.insert(model.mesh.triangles.end(),{{4,5,6},{4,6,7}});
    }
    scene->scene.models.push_back(model);
    scene->scene.placements.push_back(placed);
  };
  if (split) { deck(-8,.75); deck(.75,8); }
  else deck(-8,8);
  // This ledge is above the mass centre but does not cover the marker.
  if (roof && split) scene->boxSurfaces.push_back({{{1.5,1.5*grade+.61,0},{}},{.3,.05,2}});
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.key.family=LegacyUnitFamily::People;
  source.motionSource="People.NO_LAND";
  source.subjectOrigin={0,0,0};
  source.modelOrigin={0,-2.5,0};
  source.modelOriginKnown=true;
  source.forward={0,0,1};
  LegacyMovementProfile profile{};
  profile.modelCOM={-1.5,2,0};
  auto& body=profile.body;
  body.unit=1; body.mass=1500; body.dimensions={1,.4,2};
  body.chassis.axles={{{.85,-.3,-1.5},.3,.2},{{.85,-.3,1.5},.3,.2}};
  double floor=0;
  SurfaceId surface=0;
  const Point3 center{1.5,0,0};
  if (!SampleLegacyPatrolFloor(world,source.subjectOrigin,center,body,profile.modelCOM.y,floor,&surface) ||
      std::abs(floor-1.5*grade)>.001 || surface!=world.SurfaceForPlacement(split ? 1 : 0))
    throw std::runtime_error("patrol destination changed floors between its marker and mass centre");
  // A second route through the same X/Z is on the lower deck.
  if (!SampleLegacyPatrolFloor(world,{0,-3.,0},center,body,profile.modelCOM.y,floor,&surface) ||
      std::abs(floor+3.5)>.001 || surface!=world.SurfaceForBox(0))
    throw std::runtime_error("lower patrol destination selected the upper deck");
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    body.motion=kind;
    auto raisedSkin=source;
    raisedSkin.modelOrigin.y=source.subjectOrigin.y;
    const auto raised=GroundSpawnAtLegacyMarker(world,raisedSkin,profile);
    if (!raised || !raised->centerSupportY || std::abs(*raised->centerSupportY-1.5*grade)>.001)
      throw std::runtime_error("spawn with raised skin selected another floor from its patrol");
    const auto request=GroundSpawnAtLegacyMarker(world,source,profile);
    if (!request || !request->centerSupportY || std::abs(*request->centerSupportY-1.5*grade)>.001)
      throw std::runtime_error("skin offset selected the wrong deck at the mass centre");
    const auto status=world.CheckPlacement(*request).status;
    if ((status==SpawnStatus::Created)==roof) {
      std::cerr<<"grade="<<grade<<" roof="<<roof<<" motion="<<int(kind)<<" placement="<<int(status)<<'\n';
      throw std::runtime_error("patrol footing or overhead clearance disagrees with the scene");
    }
  }
}
}

int main() {
  try {
    for (const auto motion : {MotionKind::Tracked,MotionKind::Plane}) {
      CheckParkingHeading(motion,false);
      CheckParkingHeading(motion,true);
    }
    for (const auto end : {ParkingRowEnd::Open,ParkingRowEnd::Wall,ParkingRowEnd::DeckEdge}) CheckAdjacentParking(end);
    CheckPatrolStart(1.,true);
    CheckPatrolStart(.1,false);
    CheckInfantryStart(false);
    CheckInfantryStart(true);
    for (auto motion:{MotionKind::Wheeled,MotionKind::Tracked}) CheckEmbeddedMarker(motion);
    for (auto seam:{DeckSeam::Joint,DeckSeam::Edge,DeckSeam::Step,DeckSeam::Gap,DeckSeam::Crossing,DeckSeam::Corners})
      CheckPatrolSeam(seam);
    for (double grade:{-.25,0.,.25}) for (bool roof:{false,true})
      for (bool split:{false,true}) CheckMarker(grade,roof,split);
    std::cout<<"PASS parking heading, buried patrol markers, graded deck, lower floor and overhead ledge\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr<<"patrol marker FAIL "<<error.what()<<'\n';
    return 1;
  }
}
