#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include "GroundVehicleFollower.h"
#include "WheeledManeuver.h"
#include "GroundCharacterFollower.h"
#include "WaterFollower.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
constexpr double length=24.;
constexpr double quarterTurn=1.5707963267948966;
struct Course {
  Point3 start,end;
  double yaw,grade;
  const char* name;
  bool water;
  int turn=0; // Signed quarter-circle on the unobstructed reference floor.
  double radius=0.;
};

std::shared_ptr<WorldDefinition> ReferenceFloor(double radius,double descent=0.) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="fleet-reference";
  const double extent=std::max(95.,radius+30.);
  scene->bounds={{-extent-5,-15,-extent-5},{extent+5,45,100}};
  if (descent) {
    scene->bounds.minimum.y=-extent-5;
    scene->bounds.maximum.y=extent+5;
  }
  StaticModel floor;
  // A wide deck, an 8% ramp and its crest. Each strip uses actual mesh triangles.
  const std::array<Point3,5> profile={{{0,0,-extent},{0,0,45},{0,.96,57},{0,.96,69},{0,.96,95}}};
  for (auto p:profile) {
    if (descent) p.y=-descent*p.z;
    const auto i=static_cast<unsigned>(floor.mesh.vertices.size());
    floor.mesh.vertices.push_back({-extent,p.y,p.z});
    floor.mesh.vertices.push_back({ extent,p.y,p.z});
    if (i) {
      floor.mesh.triangles.push_back({i-2,i,i+1});
      floor.mesh.triangles.push_back({i-2,i+1,i-1});
    }
  }
  scene->scene.models.push_back(std::move(floor));
  StaticPlacement placement{};
  for (int axis=0;axis<3;++axis) placement.transform[axis][axis]=1;
  scene->scene.placements.push_back(placement);
  return scene;
}

std::vector<Course> ReferenceCourses(double radius) {
  const double z=std::min(0.,32.-radius); // Keep both turns on the flat strip.
  return {{{0,0,0},{0,0,length},0,0,"reference-flat",false},
          {{0,0,41},{0,.96,41+length},0,.08,"reference-crest",false},
          {{0,0,z},{-radius,0,z+radius},0,0,"reference-left",false,-1,radius},
          {{0,0,z},{ radius,0,z+radius},0,0,"reference-right",false,1,radius}};
}

// Survey the map before spawning any vehicle. Selection sees only physical
// surfaces, never the performance of a particular motor or controller.
std::vector<Course> Survey(PhysicsWorld& world,std::uint32_t seed) {
  std::mt19937 random(seed);
  const auto fraction=[&]{return double(random())/4294967296.;};
  const auto& bounds=world.WorldBounds();
  const auto water=world.Definition()->scene.waterHeight;
  std::array<std::optional<Course>,4> chosen{};
  for (unsigned attempt=0;attempt<4096;++attempt) {
    Point3 start{bounds.minimum.x+32+fraction()*(bounds.maximum.x-bounds.minimum.x-64),0,
        bounds.minimum.z+32+fraction()*(bounds.maximum.z-bounds.minimum.z-64)};
    const double yaw=fraction()*6.283185307179586,dx=std::sin(yaw),dz=std::cos(yaw);
    std::array<double,3> previous{};
    double grade=0.,last=0.,highest=-1.e9,lowest=1.e9;
    bool deck=false,valid=true;
    for (int step=0;step<=12 && valid;++step) {
      std::array<double,3> heights{};
      for (int lane=0;lane<3;++lane) {
        const double side=(lane-1)*3.;
        SurfaceId surface=0;
        if (!world.SampleDriveSurface(start.x+2*step*dx+side*dz,start.z+2*step*dz-side*dx,
            bounds.minimum.y,bounds.maximum.y,heights[lane],&surface)) { valid=false; break; }
        deck|=!world.IsTerrainSurface(surface);
        highest=std::max(highest,heights[lane]); lowest=std::min(lowest,heights[lane]);
        if (step) grade=std::max(grade,std::abs(heights[lane]-previous[lane])/2.);
        if (lane) grade=std::max(grade,std::abs(heights[lane]-heights[lane-1])/3.);
      }
      if (!step) start.y=heights[1];
      last=heights[1]; previous=heights;
    }
    if (!valid) continue;
    const bool submerged=water && highest<*water-6.;
    if (!submerged && (grade>.35 || (water && lowest<=*water))) continue;
    const unsigned kind=submerged ? 3 : deck ? 2 : grade>.065 ? 1 : 0;
    if (!chosen[kind]) {
      const char* names[]={"level-ground","incline","structure","open-water"};
      if (submerged) start.y=last=*water;
      chosen[kind]=Course{start,{start.x+length*dx,last,start.z+length*dz},yaw,grade,names[kind],submerged};
    }
    if (std::all_of(chosen.begin(),chosen.end(),[](const auto& c){return bool(c);})) break;
  }
  std::vector<Course> courses;
  for (const auto& c:chosen) if (c) courses.push_back(*c);
  return courses;
}

const char* DriveKind(const BodyDefinition& body) {
  if (body.motion==MotionKind::Character) return "foot";
  if (body.motion==MotionKind::Drum) return "drum";
  if (body.motion==MotionKind::Boat) return body.boat.submersible ? "submarine" : "boat";
  if (body.motion==MotionKind::Wheeled) return "wheeled";
  if (body.motion==MotionKind::Tracked) return body.chassis.articulatedPads ? "articulated" : "tracked";
  return nullptr;
}

enum class FleetInput { Direct, Follower, Planned, Descent, Park };

// The routed trial uses the same surveyed road and physical finish as the
// steering trials. Limit the bake to a one-tile apron around the 24 m leg.
GroundNavMesh CourseMesh(const PhysicsWorld& world,const Course& course,const BodyDefinition& body) {
  GroundBakeSettings grid;
  if (body.motion!=MotionKind::Character) {
    grid.cellSize=.25;
    grid.cellHeight=.1;
  }
  grid.triangulateDenseContours=true;
  const auto& bounds=world.WorldBounds();
  const auto span=[&](double a,double b,double low,double high) {
    const int last=int(std::ceil((high-low)/grid.tileSize))-1;
    const int first=std::max(0,int(std::floor((std::min(a,b)-low)/grid.tileSize))-1);
    const int end=std::min(last,int(std::floor((std::max(a,b)-low)/grid.tileSize))+1);
    return std::pair<unsigned,unsigned>{unsigned(first),unsigned(end-first+1)};
  };
  const auto x=span(course.start.x,course.end.x,bounds.minimum.x,bounds.maximum.x);
  const auto z=span(course.start.z,course.end.z,bounds.minimum.z,bounds.maximum.z);
  return BakeGroundNavigation(world.Definition(),body,{x.first,z.first,x.second,z.second},grid,{},nullptr,&world);
}

const char* PlanDrive(const GroundNavMesh& mesh,const PhysicsWorld& world,BodyHandle vehicle,const LegacyMovementProfile& profile,
    const Course& course,Point3 at,VehiclePathPoint& goal,std::vector<VehiclePathPoint>& path) {
  auto direct=goal;
  direct.use=VehiclePathUse::PlannedDestination;
  const auto resolve=[&](Point3 center,double road,double snap,VehiclePathPoint* destination) {
    SpawnRequest request;
    request.body=profile.body;
    request.pose.position=center;
    request.supportMinimumY=road-1.;
    request.supportMaximumY=road+1.;
    // A surface ID matters on a bridge. A zero ID selects the terrain below it.
    double floor=0;
    SurfaceId surface=0;
    if (!world.SampleDriveSurface(center.x,center.z,road-.3,road+.3,floor,&surface))
      return GroundEndpoint{GroundReason::NoSupport};
    request.terrainOnly=world.IsTerrainSurface(surface);
    if (!request.terrainOnly) request.requiredSurface=surface;
    if (destination) {
      destination->terrainOnly=request.terrainOnly;
      destination->requiredSurface=request.requiredSurface;
    }
    return ResolveGroundEndpoint(mesh,world,request,snap,GroundEndpointUse::SurfaceTransit);
  };
  const auto start=resolve(at,course.start.y,1.,nullptr);
  const auto end=resolve(goal.center,course.end.y,goal.radius,&direct);
  std::cout<<" start_nav="<<GroundReasonName(start.reason)<<" finish_nav="<<GroundReasonName(end.reason);
  const auto eligible=[](GroundReason r){return r==GroundReason::None || r==GroundReason::NoPolygon;};
  if ((start.reason==GroundReason::NoPolygon || end.reason==GroundReason::NoPolygon) &&
      eligible(start.reason) && eligible(end.reason) && !course.turn &&
      GroundVehicleFollower::CanApproachOffMesh(world,vehicle,direct)) {
    std::cout<<" physical_lane=1";
    goal=direct;
    return nullptr;
  }
  if (start.reason!=GroundReason::None) return "no-departure";
  if (end.reason!=GroundReason::None) return "no-destination";
  auto search=BeginGroundPath(mesh,start,end);
  const GroundPathResult* route;
  do { route=&AdvanceGroundPath(search); } while (route->status==GroundPathStatus::Pending);
  std::cout<<" path_reason="<<GroundReasonName(route->reason)<<" corners="<<route->corners.size();
  if (route->status!=GroundPathStatus::Full || route->corners.size()<2) return "no-full-path";
  const double ride=profile.modelCOM.y-profile.soleY;
  for (std::size_t i=1;i+1<route->corners.size();++i) {
    const auto p=route->corners[i];
    path.push_back({{p.x,p.y+ride,p.z},.35,.8,0,false,VehiclePathUse::Transit});
  }
  // Only intermediate corners come from Detour. A projected polygon is
  // not a substitute for arriving and stopping at the original destination.
  goal.use=VehiclePathUse::PlannedDestination;
  return nullptr;
}

const char* Run(PhysicsWorld& world,const Course& course,const LegacyMovementProfile& profile,FleetInput input) {
  const auto& body=profile.body;
  const bool follower=input!=FleetInput::Direct,planned=input==FleetInput::Planned;
  const bool boat=body.motion==MotionKind::Boat,foot=body.motion==MotionKind::Character;
  const bool swimmer=course.water && !boat;
  SpawnRequest request;
  request.body=body; request.pose.position=course.start;
  double yaw=course.yaw,steering=0.;
  if (course.turn && !follower) {
    // A centre-of-mass circle and a fixed-axle circle share their centre.
    // A constant steering order can traverse the arc only from its tangent pose.
    const auto& chassis=body.chassis;
    const double axleZ=chassis.axles[chassis.trailingSupportAxles].attachment.z;
    const double axleRadiusSquared=course.radius*course.radius-axleZ*axleZ;
    if (axleRadiusSquared<=0) return "outside-steering-envelope";
    const double axleRadius=std::sqrt(axleRadiusSquared);
    steering=course.turn*std::atan(chassis.SteeringWheelbase()/axleRadius)/chassis.SteeringLimit();
    if (std::abs(steering)>1.) return "outside-steering-envelope";
    yaw+=course.turn*std::atan2(axleZ,axleRadius);
  }
  request.pose.rotation={0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
  if (boat) request.mode=SpawnMode::Waterborne;
  else if (swimmer) { request.mode=SpawnMode::Airborne; request.pose.position.y-=2.; }
  else {
    request.supportMaximumY=course.start.y+.3;
    request.maximumSlopeRadians=foot ? body.character.slopeRadians :
        body.motion==MotionKind::Drum ? body.drum.slopeRadians : body.chassis.slopeRadians;
    if (!world.SelectGroundLayer(request,false)) return "no-start-layer";
  }
  const auto spawn=world.Spawn(request);
  if (spawn.status!=SpawnStatus::Created) {
    std::cout<<" spawn_status="<<int(spawn.status);
    return "start-refused";
  }
  struct RemoveBody { PhysicsWorld& world; BodyHandle handle; ~RemoveBody() {world.Remove(handle);} } cleanup{world,spawn.body};
  BodyState initial;
  BodyState parked;
  const bool gradeTest=input==FleetInput::Descent || input==FleetInput::Park;
  if (gradeTest && !world.Read(spawn.body,parked)) throw std::runtime_error("missing grade start");
  constexpr unsigned halfMinute=30*PhysicsWorld::TicksPerSecond;
  const unsigned settleTicks=input==FleetInput::Park ? 2*halfMinute : 40;
  Point3 halfway{};
  double drift=0.,tiltChange=0.,creep=0.;
  double minUp=1.;
  for (unsigned tick=1;tick<=settleTicks;++tick) {
    world.Tick();
    if (!world.Read(spawn.body,initial)) throw std::runtime_error("fleet probe lost its body");
    const auto up=RotateVector(initial.pose.rotation,{0,1,0});
    minUp=std::min(minUp,up.y);
    if (gradeTest) {
      const auto p=parked.pose.position,q=initial.pose.position;
      const auto start=RotateVector(parked.pose.rotation,{0,1,0});
      drift=std::max(drift,std::hypot(p.x-q.x,p.y-q.y,p.z-q.z));
      tiltChange=std::max(tiltChange,std::hypot(start.x-up.x,start.y-up.y,start.z-up.z));
      if (tick==halfMinute) halfway=q;
      if (tick>halfMinute) creep=std::max(creep,std::hypot(q.x-halfway.x,q.y-halfway.y,q.z-halfway.z));
    }
    if (minUp<=0.) return "overturned-at-start";
  }
  if (gradeTest) std::cout<<" drift_m="<<drift<<" tilt_change="<<tiltChange;
  if (input==FleetInput::Park) {
    const auto p=parked.pose.position,q=initial.pose.position;
    std::cout<<" creep_m="<<creep<<" final_drift_m="<<std::hypot(p.x-q.x,p.y-q.y,p.z-q.z);
    if (tiltChange>=.01) return "tilt-change";
    return drift<.05 && creep<.01 ? "pass" : "sliding";
  }
  if (swimmer) {
    bool swimming=false;
    if (!world.ReadSwimming(spawn.body,swimming) || !swimming) return "swim-drive-inactive";
  }
  const double rated=swimmer ? body.swim.speed : foot ? body.character.speed : boat ? body.boat.speed :
      body.motion==MotionKind::Drum ? body.drum.speed : body.chassis.speed;
  if (rated<=0) return "unpowered";
  const double speed=std::min(4.,rated);
  const auto at=initial.pose.position;
  VehiclePathPoint goal{course.end,1.,1.};
  goal.center.y+=at.y-course.start.y;
  std::optional<GroundNavMesh> mesh;
  std::optional<GroundCharacterFollower> pedestrian;
  SurfaceId walkingLayer=0;
  std::optional<GroundVehicleFollower> ground;
  if (planned) {
    mesh.emplace(CourseMesh(world,course,body));
    if (foot) {
      pedestrian.emplace(world,*mesh,spawn.body);
      const auto p=course.end;
      double floor=0;
      if (!world.SampleWalkingFloor(p.x,p.z,p.y-.3,p.y+.3,body.character.slopeRadians,floor,&walkingLayer))
        return "no-destination-layer";
      const bool terrain=world.IsTerrainSurface(walkingLayer);
      if (!pedestrian->Begin(1,{p.x,p.z,p.y-.3,p.y+.3,terrain ? 0 : walkingLayer,goal.radius,terrain})) {
        std::cout<<" walk_reason="<<GroundReasonName(pedestrian->Reason());
        return "no-walking-path";
      }
    }
  }
  WaterFollower ship;
  bool bypass=false;
  if (follower && !boat && !foot) {
    if (request.mode==SpawnMode::Grounded) {
      // A long chassis can straddle a crest at one end of the course. Its
      // settled height above the start's centre sample need not fit the finish.
      auto finish=request;
      finish.pose.position=course.end;
      const double heading=course.yaw+course.turn*quarterTurn;
      finish.pose.rotation={0,std::sin(heading*.5),0,std::cos(heading*.5)};
      finish.supportMaximumY=course.end.y+.3;
      if (world.SelectGroundLayer(finish,false)) {
        const auto fit=world.CheckPlacement(finish);
        if (fit.status==SpawnStatus::Created) goal.center.y=fit.pose.position.y;
        else std::cout<<" finish_fit_status="<<int(fit.status);
      } else std::cout<<" finish_layer_missing=1";
    }
    std::vector<VehiclePathPoint> path;
    // Bound the chord's deviation from the ideal arc to a quarter metre.
    const int segments=std::max(8,int(std::ceil(quarterTurn*std::sqrt(course.radius/(8*.25)))));
    for (int i=1;course.turn && i<segments;++i) {
      const double angle=i*quarterTurn/segments;
      VehiclePathPoint point{{course.start.x+course.turn*course.radius*(1-std::cos(angle)),at.y,
          course.start.z+course.radius*std::sin(angle)},1.,1.};
      point.use=VehiclePathUse::Transit;
      path.push_back(point);
    }
    if (planned) {
      if (const auto failure=PlanDrive(*mesh,world,spawn.body,profile,course,at,goal,path)) return failure;
    }
    path.push_back(goal);
    const WheeledCorridor leg{path,0,path.size()-1};
    if (planned && leg.NeedsSteering(body,initial)) {
      WheeledApproachSearch search(world,spawn.body,initial,leg.last);
      std::optional<std::vector<VehiclePathPoint>> arcs;
      do { arcs=search.Advance(world,spawn.body,body,path.back(),goal.terrainOnly,3,&leg); } while (!arcs);
      std::cout<<" steering_arcs="<<arcs->size();
      if (!arcs->empty()) {
        bypass=true;
        path=std::move(*arcs);
        path.push_back(goal);
      }
    }
    ground.emplace(world,spawn.body,std::move(path),speed);
  }
  const double dx=std::sin(course.yaw),dz=std::cos(course.yaw);
  const auto courseHeadingError=[&](const BodyState& sample) {
    const auto f=RotateVector(sample.pose.rotation,{0,0,1});
    return std::atan2(f.x*dz-f.z*dx,f.x*dx+f.z*dz)*90./quarterTurn;
  };
  BodyState state=initial;
  double sideError=0.,advance=0.;
  double peakHeadingError=0.;
  unsigned brake=0;
  const double distance=course.turn ? course.radius*quarterTurn : length;
  const auto limit=unsigned(std::ceil((2*distance/speed+6)*PhysicsWorld::TicksPerSecond));
  const char* result="timeout";
  bool reportedShunt=false,drove=false;
  // A vehicle that arrives on its last driving tick still gets the same
  // two seconds of braking as every other vehicle.
  // Keep the original straight-course deadline. Observe a fitted bypass
  // separately so a late, supported stop is distinguishable from a stall.
  const unsigned observation=bypass ? std::max(limit,120u*unsigned(PhysicsWorld::TicksPerSecond)) : limit;
  bool late=false;
  for (unsigned tick=0;tick<observation || brake;++tick) {
    if (tick==limit && !brake) late=true;
    VehicleFollowStatus status=VehicleFollowStatus::Driving;
    if (pedestrian && !brake) {
      const auto step=pedestrian->Update();
      if (step==FollowStatus::Arrived) status=VehicleFollowStatus::Arrived;
      else if (step!=FollowStatus::Planning && step!=FollowStatus::Moving) {
        std::cout<<" walk_status="<<int(step)<<" walk_reason="<<GroundReasonName(pedestrian->Reason());
        result="walk-incomplete";
        break;
      }
    } else if (follower && !brake) status=boat ? ship.Update(world,spawn.body,goal,speed) : ground->Update();
    if (status==VehicleFollowStatus::Driving && ground && ground->Shunting() && !reportedShunt) {
      const auto& wp=ground->Path().at(ground->Next());
      const auto q=state.pose.rotation;
      const auto arm=RotateVector({-q.x,-q.y,-q.z,q.w},
          {wp.center.x-state.pose.position.x,wp.center.y-state.pose.position.y,wp.center.z-state.pose.position.z});
      std::cout<<" shunt_tick="<<tick<<" shunt_next="<<ground->Next()
          <<" shunt_side_m="<<arm.x<<" shunt_ahead_m="<<arm.z
          <<" fixed_axle_z="<<body.chassis.axles[body.chassis.trailingSupportAxles].attachment.z;
      reportedShunt=true;
    }
    if (status==VehicleFollowStatus::Invalid) { result="controller-invalid"; break; }
    if (status==VehicleFollowStatus::Stalled) {
      if (ground) {
        const auto last=ground->Obstruction();
        std::cout<<" obstruction_surface="<<last.surface<<" obstruction_unit="<<last.unit;
      }
      result="controller-stalled";
      break;
    }
    if (planned && !brake && status==VehicleFollowStatus::Arrived) std::cout<<" arrival_tick="<<tick;
    if ((!follower && advance>=distance) || status==VehicleFollowStatus::Arrived || brake) ++brake;
    if (!follower || brake) {
      const double command=brake ? 0. : speed;
      const bool accepted=foot ? world.MoveCharacter(spawn.body,{command*dx,0,command*dz}) :
          swimmer ? world.Swim(spawn.body,{0,0,command},0) : world.Drive(spawn.body,command,brake ? 0. : steering);
      if (!accepted) { result="command-refused"; break; }
    }
    if (input==FleetInput::Descent) {
      Point3 command;
      if (!world.ReadChassisTravel(spawn.body,command)) return "missing-command";
      if (command.z*dz<0) return "changed-gear";
      drove|=command.z!=0;
    }
    world.Tick();
    if (!world.Read(spawn.body,state)) throw std::runtime_error("fleet drive lost its body");
    const double x=state.pose.position.x-course.start.x,z=state.pose.position.z-course.start.z;
    if (course.turn) {
      const double radiusX=course.radius-course.turn*x;
      advance=course.radius*std::atan2(z,radiusX);
      sideError=std::max(sideError,std::abs(std::hypot(radiusX,z)-course.radius));
    } else {
      advance=dx*x+dz*z;
      sideError=std::max(sideError,std::abs(dz*x-dx*z));
      if (!follower && IsChassis(body.motion))
        peakHeadingError=std::max(peakHeadingError,std::abs(courseHeadingError(state)));
    }
    minUp=std::min(minUp,RotateVector(state.pose.rotation,{0,1,0}).y);
    if (minUp<=0.) { result="overturned"; break; }
    if (brake>=80) {
      const auto v=state.linearVelocity;
      const double miss=std::hypot(state.pose.position.x-course.end.x,state.pose.position.z-course.end.z);
      // A detour can arrive accurately but leave the reference lane. In
      // routed trials qualify the stop and support before scoring the lane.
      const bool missed=(planned || input==FleetInput::Descent) ?
          miss>goal.radius || std::abs(state.pose.position.y-goal.center.y)>goal.verticalTolerance : miss>2.;
      if (input==FleetInput::Descent && !drove) return "no-drive";
      result=!planned && sideError>2. ? "left-lane" : missed ? "missed-stop" :
          std::hypot(v.x,v.z)>.2 ? "still-moving" : "pass";
      break;
    }
  }
  if (!course.water && IsChassis(body.motion) && !body.chassis.articulatedPads &&
      !body.chassis.stanceLeanRadians && !body.chassis.uprightOnFeet && std::string_view(result)=="pass") {
    // Coasting to a stop on the belly can look like a direct arrival even
    // with an entire axle group off the deck. Check the final native loads
    // after braking for both inputs, using the driver's support criterion.
    std::vector<WheelState> wheels;
    if (!world.ReadWheels(spawn.body,wheels)) throw std::runtime_error("lost ground finish state");
    std::vector<Point3> loaded;
    for (const auto& wheel:wheels) if (wheel.bearing && wheel.surface) loaded.push_back(wheel.forceArm);
    if (!SupportsProjectedCenter(loaded)) {
      std::cout<<" loaded_stations="<<loaded.size()<<" stations=";
      for (const auto& wheel:wheels) std::cout<<(wheel.bearing && wheel.surface ? 'B' : wheel.contact ? 'C' : '-');
      result="no-drive-support";
    }
  }
  if (pedestrian && std::string_view(result)=="pass") {
    CharacterSupport support;
    if (!world.ReadCharacterSupport(spawn.body,support) || !support.grounded ||
        std::abs(support.point.y-course.end.y)>.3 ||
        (world.IsTerrainSurface(walkingLayer) ? !world.IsTerrainSurface(support.surface) : support.surface!=walkingLayer))
      result="no-walking-support";
  }
  if (planned) {
    std::cout<<" deadline_ticks="<<limit<<" stop="<<result;
    if (late) result="timeout";
    else if (std::string_view(result)=="pass" && sideError>2.) result="left-lane";
  }
  if (boat && course.water && std::string_view(result)=="pass") {
    // A hull can slide up a bank, brake within the arrival radius and still
    // be aground. Compare the stopped hull with its normal floating trim.
    BodyContacts contacts;
    BoatTrim trim;
    if (!world.ReadContacts(spawn.body,contacts) || !world.ReadBoatTrim(spawn.body,trim))
      throw std::runtime_error("lost open-water finish state");
    const auto bow=RotateVector(state.pose.rotation,{0,0,1});
    const auto p=state.pose.position;
    if (!contacts.surfaces.empty() && !world.ClearWaterLeg(spawn.body,p,p,std::atan2(bow.x,bow.z),trim.target)) {
      std::cout<<" stopped_against_surface="<<contacts.surfaces.front();
      result="no-floating-stop";
    }
  }
  std::cout<<" advance_m="<<advance<<" lateral_m="<<sideError<<" min_up="<<minUp
      <<" miss_m="<<std::hypot(state.pose.position.x-course.end.x,state.pose.position.z-course.end.z)
      <<" speed_mps="<<std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (planned) std::cout<<" height_error_m="<<std::abs(state.pose.position.y-goal.center.y);
  if (ground) std::cout<<" next="<<ground->Next()<<'/'<<ground->Path().size();
  if (!follower && !course.turn && IsChassis(body.motion))
    std::cout<<" start_heading_error_deg="<<courseHeadingError(initial)<<" peak_heading_error_deg="<<peakHeadingError
        <<" start_lateral_m="<<dz*(at.x-course.start.x)-dx*(at.z-course.start.z);
  if (course.turn && body.motion==MotionKind::Wheeled)
    std::cout<<" min_radius_m="<<body.chassis.MinimumTurnRadius();
  return result;
}
BodyDefinition ChassisFromLevel(SimulationContext& context,const std::string& attribute) {
  const auto people=BuildLegacyPeopleArchetypes(context);
  const auto taxis=BuildLegacyTaxiArchetypes(context);
  const auto models=BuildLegacyBodyTemplates(context,people,taxis,BuildLegacyTankArchetypes(context));
  const auto entry=models.find(attribute);
  if (entry==models.end() || !IsChassis(entry->second.movement.body.motion))
    throw std::runtime_error("expected a chassis attribute from this level: "+attribute);
  return entry->second.movement.body;
}
}

void CheckRetailChassisOrder(SimulationContext& context,const std::shared_ptr<const WorldDefinition>& level,
    const std::string& attribute) {
  SpawnRequest request;
  double yaw=0,low=0,high=0,speed=0;
  Point3 target;
  int budget=0;
  auto& start=request.pose.position;
  std::string input,option,extra;
  std::getline(std::cin,input);
  std::istringstream fields(input);
  const auto finite=[](Point3 p){ return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
  if (!(fields>>start.x>>start.y>>start.z>>yaw>>low>>high>>target.x>>target.y>>target.z>>speed>>budget) ||
      !finite(start) || !finite(target) || !std::isfinite(yaw) ||
      !std::isfinite(low) || !std::isfinite(high) || low>high ||
      !std::isfinite(speed) || speed<=0 || budget<=0)
    throw std::runtime_error("expected start XYZ, yaw radians, support min/max Y, target XYZ, cruise m/s and positive tick limit");
  if (fields>>option && (option!="hold" || fields>>extra))
    throw std::runtime_error("expected optional 'hold' after the chassis tick limit");
  request.body=ChassisFromLevel(context,attribute);
  request.body.unit=1;
  request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  request.maximumSlopeRadians=request.body.chassis.slopeRadians;
  request.supportMinimumY=low; request.supportMaximumY=high;
  PhysicsWorld world(level);
  const auto created=world.Spawn(request);
  if (created.status!=SpawnStatus::Created)
    throw std::runtime_error("chassis start refused (spawn status "+std::to_string(int(created.status))+")");
  for (int i=0;i<60;++i) world.Tick();
  const VehiclePathPoint goal{target,.5,.8};
  GroundVehicleFollower driver(world,created.body,{goal},speed);
  BodyState state;
  if (!world.Read(created.body,state)) throw std::runtime_error("missing settled chassis");
  double minUp=RotateVector(state.pose.rotation,{0,1,0}).y;
  int ticks=0,unsupported=0;
  std::vector<WheelState> wheels;
  auto status=driver.Update();
  while (status==VehicleFollowStatus::Driving && ticks<budget) {
    world.Tick(); ++ticks;
    if (!world.Read(created.body,state) || !world.ReadWheels(created.body,wheels))
      throw std::runtime_error("lost the chassis during the order");
    minUp=std::min(minUp,RotateVector(state.pose.rotation,{0,1,0}).y);
    if (std::none_of(wheels.begin(),wheels.end(),[](const auto& w){return w.bearing;})) ++unsupported;
    status=driver.Update();
  }
  const auto p=state.pose.position;
  const char* result=status==VehicleFollowStatus::Arrived ? "arrived" : status==VehicleFollowStatus::Stalled ? "stalled" :
      status==VehicleFollowStatus::Driving ? "timeout" : "invalid";
  const double miss=std::hypot(p.x-target.x,p.z-target.z);
  std::vector<Point3> loaded,contacts;
  world.ReadWheels(created.body,wheels);
  for (const auto& wheel:wheels) {
    if (wheel.bearing) loaded.push_back(wheel.forceArm);
    if (wheel.contact) contacts.push_back(wheel.forceArm);
  }
  BodyContacts hullContacts;
  world.ReadContacts(created.body,hullContacts);
  std::cout<<"chassis-stance up="<<RotateVector(state.pose.rotation,{0,1,0}).y<<" hull_surfaces="<<hullContacts.surfaces.size()
      <<" available_polygon="<<SupportsProjectedCenter(contacts)<<" stations=";
  for (const auto& wheel:wheels) std::cout<<(wheel.bearing ? 'B' : wheel.contact ? 'C' : '-');
  std::cout<<'\n';
  std::cout<<"chassis-order attribute="<<attribute<<" result="<<result<<" ticks="<<ticks
      <<" at="<<p.x<<','<<p.y<<','<<p.z<<" miss_m="<<miss<<" height_error_m="<<std::abs(p.y-target.y)
      <<" min_up="<<minUp<<" unsupported_ticks="<<unsupported<<" loaded_stations="<<loaded.size()
      <<" projected_support="<<SupportsProjectedCenter(loaded)<<" final_speed="<<std::hypot(state.linearVelocity.x,state.linearVelocity.z)<<std::endl;
  if (status!=VehicleFollowStatus::Arrived || miss>goal.radius || std::abs(p.y-target.y)>goal.verticalTolerance)
    throw std::runtime_error("chassis did not arrive inside the requested position tolerance");
  if (option=="hold") {
    double maxMiss=miss;
    unsigned supported=0;
    for (unsigned i=0;i<160;++i) {
      world.Tick();
      if (!world.Read(created.body,state)) throw std::runtime_error("lost the parked chassis");
      const auto pos=state.pose.position;
      maxMiss=std::max(maxMiss,std::hypot(pos.x-target.x,pos.z-target.z));
      if (driver.AtDestination()) ++supported;
    }
    std::cout<<"chassis-hold ticks=160 at_destination_ticks="<<supported<<" max_miss_m="<<maxMiss<<std::endl;
    if (supported!=160) throw std::runtime_error("chassis did not hold the supported destination");
  }
}

void CheckRetailChassisStop(SimulationContext& context,const std::shared_ptr<const WorldDefinition>& level,
    const std::string& attribute) {
  SpawnRequest request;
  auto& p=request.pose.position;
  double yaw=0,maximumTilt=0;
  unsigned powered=0;
  if (!(std::cin>>p.x>>p.y>>p.z>>yaw>>request.supportMinimumY>>request.supportMaximumY>>powered>>maximumTilt) ||
      !std::isfinite(yaw) || !(maximumTilt>0 && maximumTilt<90) || !powered || powered>2400)
    throw std::runtime_error("invalid boost departure or maximum tilt in degrees");
  request.body=ChassisFromLevel(context,attribute);
  request.body.unit=1;
  request.maximumSlopeRadians=request.body.chassis.slopeRadians;
  request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
  PhysicsWorld world(level);
  const auto car=world.Spawn(request);
  if (car.status!=SpawnStatus::Created) throw std::runtime_error("boost departure spawn refused");
  for (unsigned i=0;i<60;++i) world.Tick();
  BodyState state;
  if (!world.Drive(car.body,request.body.chassis.speed,0,0,true)) throw std::runtime_error("boost refused");
  for (unsigned i=0;i<powered;++i) world.Tick();
  if (!world.Read(car.body,state)) throw std::runtime_error("missing boosted chassis");
  const double initial=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (!world.Drive(car.body,0,0)) throw std::runtime_error("braking refused");
  WorldSnapshot braking;
  double minimumUp=1;
  constexpr unsigned checkpoint=40,stopTicks=400;
  for (unsigned i=1;i<=stopTicks;++i) {
    world.Tick();
    if (!world.Read(car.body,state)) throw std::runtime_error("missing braking chassis");
    minimumUp=std::min(minimumUp,RotateVector(state.pose.rotation,{0,1,0}).y);
    if (i==checkpoint) braking=world.Capture();
  }
  std::vector<WheelState> wheels;
  if (!world.ReadWheels(car.body,wheels)) throw std::runtime_error("missing final support");
  std::vector<Point3> support;
  for (const auto& wheel:wheels) if (wheel.bearing) support.push_back(wheel.forceArm);
  const bool parked=SupportsProjectedCenter(support);
  const double final=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  const double peak=std::acos(std::clamp(minimumUp,-1.,1.))*90/quarterTurn;
  std::cout<<"chassis-stop attribute="<<attribute<<" initial_mps="<<initial<<" final_mps="<<final
      <<" peak_tilt_deg="<<peak<<" loaded_stations="<<support.size()<<" supported="<<parked<<std::endl;
  if (initial<=request.body.chassis.speed || !parked || final>.15 || peak>maximumTilt)
    throw std::runtime_error("boosted chassis exceeded the tilt allowance or failed to settle on its running gear");
  const auto stopped=world.Capture();
  if (!world.Restore(braking)) throw std::runtime_error("braking checkpoint refused");
  for (unsigned i=checkpoint;i<stopTicks;++i) world.Tick();
  if (!world.SamePhysicalState(stopped)) throw std::runtime_error("restored braking trajectory changed");
  std::cout<<"chassis-stop replay_ticks="<<stopTicks-checkpoint<<" matched=1"<<std::endl;
}

void CheckRetailCrestStance(SimulationContext& context,const std::string& attribute) {
  const auto body=ChassisFromLevel(context,attribute);
  PhysicsWorld world(ReferenceFloor(32));
  const auto requestAt=[&](double x,double z,double yaw=0.) {
    SpawnRequest request;
    request.body=body;
    request.maximumSlopeRadians=request.body.chassis.slopeRadians;
    double floor=0;
    if (!world.SampleDriveSurface(x,z,-10,10,floor)) throw std::runtime_error("missing reference road");
    request.pose={{x,floor,z},{0,std::sin(yaw*.5),0,std::cos(yaw*.5)}};
    request.supportMaximumY=floor+.3;
    if (!world.SelectGroundLayer(request,false)) throw std::runtime_error("missing reference layer");
    return request;
  };
  for (int z=29;z<=65;++z) {
    const auto fit=world.CheckPlacement(requestAt(0,z));
    std::cout<<"crest-station z="<<z<<" status="<<int(fit.status)<<'\n';
  }
  const auto start=world.Spawn(requestAt(0,22));
  if (start.status!=SpawnStatus::Created) throw std::runtime_error("approach start refused");
  BodyState state;
  const auto read=[&](BodyHandle h) {
    if (!world.Read(h,state)) throw std::runtime_error("lost crest vehicle");
    return state.pose.position;
  };
  for (unsigned tick=0;tick<1600;++tick) {
    const double remaining=41-read(start.body).z;
    if (remaining<=.35) break;
    if (!world.Drive(start.body,std::min(remaining,2.),0)) throw std::runtime_error("crest drive refused");
    world.Tick();
  }
  if (!world.Drive(start.body,0,0)) throw std::runtime_error("crest brake refused");
  for (unsigned i=0;i<120;++i) world.Tick();
  const auto stopped=read(start.body);
  if (std::hypot(stopped.x,stopped.z-41)>.5 || std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z)>.02)
    throw std::runtime_error("vehicle did not park at the reference crest");
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  if (!world.Remove(start.body)) throw std::runtime_error("could not clear parked chassis");
  const auto request=requestAt(stopped.x,stopped.z,std::atan2(forward.x,forward.z));
  const auto fit=world.CheckPlacement(request);
  const auto created=world.Spawn(request);
  std::cout<<"crest-respawn attribute="<<attribute<<" x="<<stopped.x<<" z="<<stopped.z
      <<" fit_status="<<int(fit.status)<<" spawn_status="<<int(created.status)<<'\n';
  if (fit.status!=SpawnStatus::Created || created.status!=fit.status) throw std::runtime_error("parked position rejected");
  const auto initial=read(created.body);
  const auto initialUp=RotateVector(state.pose.rotation,{0,1,0});
  double drift=0,spin=0,tilt=0;
  std::vector<WheelState> wheels;
  unsigned minimumLoad=static_cast<unsigned>(request.body.chassis.axles.size()*2);
  for (unsigned i=0;i<=120;++i) {
    const auto p=read(created.body);
    drift=std::max(drift,std::hypot(p.x-initial.x,p.y-initial.y,p.z-initial.z));
    const auto up=RotateVector(state.pose.rotation,{0,1,0});
    tilt=std::max(tilt,std::hypot(up.x-initialUp.x,up.y-initialUp.y,up.z-initialUp.z));
    if (!world.ReadWheels(created.body,wheels) || wheels.empty()) throw std::runtime_error("missing wheel contacts");
    unsigned loaded=0;
    for (const auto& w:wheels) {
      loaded+=unsigned(w.bearing);
      spin=std::max(spin,std::abs(w.angularVelocity));
    }
    minimumLoad=std::min(minimumLoad,loaded);
    if (i<120) world.Tick();
  }
  std::cout<<"crest-idle ticks=120 drift_m="<<drift<<" max_up_delta="<<tilt<<" max_wheel_rad_s="<<spin
      <<" minimum_loaded="<<minimumLoad<<" wheels="<<wheels.size()<<'\n';
  if (drift>.02 || tilt>.01745 || spin>.05 || !minimumLoad) throw std::runtime_error("respawn is not at rest on the road");
}

void CheckRetailFleetGrade(SimulationContext& context,unsigned percent,bool park) {
  const double grade=percent/100.;
  const char* label=park ? "park" : "descent";
  PhysicsWorld world(ReferenceFloor(0,grade));
  const auto people=BuildLegacyPeopleArchetypes(context);
  const auto taxis=BuildLegacyTaxiArchetypes(context);
  const auto tanks=BuildLegacyTankArchetypes(context);
  const auto models=BuildLegacyBodyTemplates(context,people,taxis,tanks);
  unsigned tested=0,failed=0,excluded=0;
  for (const auto& [name,model]:models) {
    const auto& body=model.movement.body;
    if (body.motion!=MotionKind::Wheeled) continue;
    for (int heading:{180,0,-45,45,-90,90,-135,135}) {
      const int gear=heading==180 ? -1 : heading==0 ? 1 : 0;
      if (!park && !gear) continue;
      std::cout<<label<<"-run attribute="<<name<<" grade_pct="<<percent<<" gear="<<gear;
      if (park) std::cout<<" heading_deg="<<heading;
      if (std::atan(grade)>body.chassis.slopeRadians || (!park && gear<0 && !body.chassis.reverseSpeed)) {
        ++excluded;
        std::cout<<" result=outside-profile"<<std::endl;
        continue;
      }
      const Course course{{0,0,0},{0,-grade*length,length},heading/90.*quarterTurn,grade,"descent",false};
      const std::string_view result=Run(world,course,model.movement,park ? FleetInput::Park : FleetInput::Descent);
      std::cout<<" result="<<result<<std::endl;
      ++tested;
      if (result!="pass") ++failed;
    }
  }
  std::cout<<label<<"-summary grade_pct="<<percent<<" tested="<<tested<<" failed="<<failed<<" excluded="<<excluded<<std::endl;
  if (!tested || failed) throw std::runtime_error("fleet grade check incomplete");
}

void CheckRetailFleetMobility(SimulationContext& context,const std::shared_ptr<const WorldDefinition>& level,
    std::optional<std::uint32_t> seed,unsigned radius,bool routes) {
  if (routes && !seed) throw std::invalid_argument("fleet routes require a surveyed level");
  PhysicsWorld world(seed ? level : ReferenceFloor(radius));
  const auto courses=seed ? Survey(world,*seed) : ReferenceCourses(radius);
  const auto people=BuildLegacyPeopleArchetypes(context);
  const auto taxis=BuildLegacyTaxiArchetypes(context);
  const auto tanks=BuildLegacyTankArchetypes(context);
  const auto models=BuildLegacyBodyTemplates(context,people,taxis,tanks);
  // Unknown legacy assets must remain visible even before they have a body to drive.
  for (const auto* roster:{&people,&taxis,&tanks}) for (const auto& source:*roster) {
    if (models.find(source.attribute)==models.end())
      std::cout<<"fleet-unmapped attribute="<<source.attribute<<" model="<<source.model
          <<" motion_source="<<source.motionSource<<'\n';
  }
  unsigned tested=0,failed=0,unpowered=0,infeasible=0;
  unsigned missedAfterDirectArrival=0;
  const std::string selection=seed ? "seed="+std::to_string(*seed) : "reference radius_m="+std::to_string(radius);
  unsigned included=0,stoppedOutsideLane=0;
  for (const auto& c:courses) {
    if (routes && c.water) continue;
    ++included;
    std::cout<<(routes ? "route-course " : "fleet-course ")<<selection<<" kind="<<c.name<<" start="<<c.start.x<<','<<c.start.y<<','<<c.start.z
        <<" end="<<c.end.x<<','<<c.end.y<<','<<c.end.z<<" grade="<<c.grade<<std::endl;
    for (const auto& [attribute,model]:models) {
      const auto& body=model.movement.body;
      const char* kind=DriveKind(body);
      if (!kind || (!c.water && body.motion==MotionKind::Boat) ||
          (c.water && body.motion!=MotionKind::Boat && !body.swim.enabled)) continue;
      bool directArrived=false;
      for (auto input:{FleetInput::Direct,FleetInput::Follower,FleetInput::Planned}) {
        if ((input==FleetInput::Planned)!=routes) continue;
        const bool follower=input==FleetInput::Follower;
        if (c.turn && input==FleetInput::Direct && body.motion!=MotionKind::Wheeled) continue;
        if (follower && (body.motion==MotionKind::Character || (c.water && body.motion!=MotionKind::Boat))) continue;
        std::cout<<(routes ? "route-run course=" : "fleet-run course=")<<c.name<<" family="<<kind<<" model="<<model.model
            <<" attribute="<<attribute<<" input="<<(routes ? "planned" : follower ? "follower" : "direct");
        std::string result;
        try { result=Run(world,c,model.movement,input); }
        catch (const GroundNavigationError& e) {
          if (!routes) throw;
          std::cout<<" navigation_reason="<<GroundReasonName(e.Reason());
          result="navigation-error";
        }
        // Only a straight run issues both orders from the same starting pose.
        if (input==FleetInput::Direct && !c.turn) directArrived=result=="pass";
        if (routes && result=="left-lane") ++stoppedOutsideLane;
        if (follower && directArrived && result!="pass") {
          std::cout<<" same_start_direct_arrived=1";
          ++missedAfterDirectArrival;
        }
        std::cout<<" result="<<result<<std::endl;
        if (result=="unpowered") ++unpowered;
        else if (result=="outside-steering-envelope") ++infeasible;
        else {
          ++tested;
          if (result!="pass") ++failed;
        }
      }
    }
  }
  std::cout<<(routes ? "route-summary " : "fleet-summary ")<<selection<<" courses="<<included<<" tested="<<tested<<" failed="<<failed
      <<" unpowered="<<unpowered;
  if (routes) std::cout<<" stopped_outside_lane="<<stoppedOutsideLane;
  else std::cout<<" outside_steering_envelope="<<infeasible<<" missed_after_direct_arrival="<<missedAfterDirectArrival;
  std::cout<<std::endl;
  if (!tested || failed) throw std::runtime_error("fleet mobility course incomplete");
}
