#include "LegacyMovementProfiles.h"
#include "DeckJoint.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
SpawnRequest LegacyPlayerSpawn(const LegacyUnitProfile& source,UnitId id,const PhysicsWorld& world) {
  if (source.attribute!="Vehicle.Attr.default" || source.vesselProfile!="TankGenn0" ||
      source.motionSource!="Vehicle.CVesselWheels" || !source.wheelSphere || !source.vesselOriginKnown)
    throw std::runtime_error("unsupported occupied vehicle: "+source.attribute);
  const auto& sphere=*source.wheelSphere;
  const auto value=[&](const char* field){ return LegacySourceValue(source,field); };
  SpawnRequest request;
  auto& body=request.body;
  body.unit=id; body.profile=3001;
  body.motion=MotionKind::Character;
  body.shape=ShapeKind::Capsule;
  body.dimensions={sphere.radius,0,sphere.radius};
  body.mass=value("runtime.vesselMass");
  body.character.speed=value("vessel.fMaxSpeed");
  body.character.maximumSpeedFactor=(std::max)(1.,value("vessel.fForceageFactor"));
  body.character.acceleration=body.character.speed/value("vessel.fMaxSpeedTime");
  body.character.slopeRadians=value("vessel.fMaxClimbAngle")*3.14159265358979323846/180;
  body.character.stepUp=std::min(sphere.radius,value("vessel.fStepUp"));
  // Suspension travel belongs to the old wheel solver. A walking player who
  // leaves a ledge descends under gravity.
  body.character.stepDown=0;
  auto& swim=body.swim;
  swim.enabled=value("vessel.bSwimming")!=0;
  if (swim.enabled) {
    swim.speed=value("vessel.fSwimmingSpeed"); swim.strafeSpeed=value("vessel.fSwimmingStrafeSpeed");
    swim.verticalSpeed=swim.strafeSpeed;
    swim.acceleration=swim.speed/value("vessel.fSwimmingAccelTime");
  }
  const double yaw=std::atan2(source.forward.x,source.forward.z);
  request.pose={sphere.center,{0,std::sin(yaw*.5),0,std::cos(yaw*.5)}};
  request.supportMaximumY=sphere.center.y-sphere.radius+2;
  request.supportMinimumY=world.WorldBounds().minimum.y;
  double floor=0;
  // The retail start marker is a viewpoint. A platform may be several
  // metres below it. Select the first support and keep that layer explicit.
  if (world.SampleDriveSurface(sphere.center.x,sphere.center.z,request.supportMinimumY,request.supportMaximumY,
      floor,&request.requiredSurface)) request.supportMinimumY=floor-sphere.radius;
  request.maximumSlopeRadians=body.character.slopeRadians;
  // Original viewpoints are points, occasionally placed against the frame
  // of a portal. Fit the initial body within its own radius on that floor
  // before publishing it. Runtime movement never calls this search.
  if (request.requiredSurface && world.CheckPlacement(request).status==SpawnStatus::Occupied) {
    for (unsigned ring=1;ring<=8;++ring) for (unsigned bearing=0;bearing<8;++bearing) {
      const double angle=yaw+bearing*.7853981633974483;
      auto candidate=request;
      candidate.pose.position.x+=ring*sphere.radius/8*std::sin(angle);
      candidate.pose.position.z+=ring*sphere.radius/8*std::cos(angle);
      if (world.CheckPlacement(candidate).status==SpawnStatus::Created) return candidate;
    }
  }
  return request;
}

namespace {
struct CharacterChoice {
  const char* name;
  std::uint64_t vertexFingerprint;
  std::uint32_t profile;
  Point3 dimensions,modelCOM;
  double mass;
  CharacterProfile movement;
};
// Capsule silhouettes deliberately omit firearms/arms. Their lower pole
// matches the baseline model's feet. Mass/acceleration/slope/step are explicit
// arcade choices; source m_speed and decoded geometry are checked below.
constexpr CharacterChoice kCharacters[]={
  {"soldier_man_hc",15529413922873402686ULL,1001,
      {.35,.7,.35},{0,1.028235794619879,0},85,{3.5,14,.6981317007977318,.3,.2}},
  {"walker_war_t05",12505544085284951636ULL,1002,
      {1.95,1.05,1.95},{0,3,-.45},2500,{8,12,.6108652381980153,.55,.35}},
  {"soldier_man6",18434320882852890352ULL,1003,
      {.35,.7,.35},{0,1.028235794619879,0},85,{5,14,.6981317007977318,.3,.2}},
  {"knight",484438428764347994ULL,1004,
      {.34,.77,.34},{0,1.086059374081867,0},95,{4,14,.6981317007977318,.3,.2}},
  {"peasant",12427651853118160929ULL,1005,
      {.34,.77,.34},{0,1.086059374081867,0},75,{2,14,.6981317007977318,.3,.2}},
  {"rifleman",8155629118974765423ULL,1006,
      {.34,.67,.34},{0,.988235794619879,0},85,{3.5,14,.6981317007977318,.3,.2}},
  {"civilian",14347866696832824596ULL,1007,
      {.32,.575,.32},{0,-.105,0},70,{3,14,.6981317007977318,.3,.2}}
};
struct CharacterSource { const char* attribute; const char* model; const char* motion; unsigned choice; double speed=0; };
constexpr CharacterSource kCharacterSources[]={
  {"peop.attr.man_hc","sk.peop.man_hc","People.ON_OBJ",0},
  {"peop.attr.Man.P1","sk.peop.man_hc","People.ON_LAND",0},
  {"peop.attr.man_hw","sk.peop.man_hw","People.ON_OBJ",0},
  {"peop.attr.war_t05","sk.peop.war_t05","People.ON_OBJ",1},
  {"peop.attr.Robot.P1","sk.peop.war_t05","People.ON_LAND",1},
  {"Peop.Attr.man6","sk.People.man6","People.ON_OBJ",2},
  {"Peop.Attr.man_knht","sk.peop.man_knht","People.ON_OBJ",3},
  {"Peop.Attr.man_mknt","sk.peop.man_mknt","People.ON_OBJ",3},
  {"Peop.Attr.man_peas","sk.peop.man_peas","People.ON_OBJ",4},
  {"Peop.Attr.man_01","sk.Peop.man_01","People.ON_OBJ",0},
  {"Peop.Attr.man_a00","sk.Peop.man_a00","People.ON_OBJ",5},
  {"Peop.Attr.man_a01","sk.Peop.man_a01","People.ON_OBJ",4,3.5},
  {"Peop.Attr.man_wmn","sk.Peop.man_wmn","People.ON_OBJ",6},
  {"peop.attr.man_c0","sk.peop.man_c0","People.ON_OBJ",0},
  {"peop.attr.man_r0","sk.peop.man_r0","People.ON_OBJ",0},
  {"peop.attr.man_c1","sk.peop.man_c0","People.ON_LAND",0},
  {"peop.attr.man_mc","sk.peop.man_mc","People.ON_OBJ",0},
  {"peop.attr.man_mw","sk.peop.man_mw","People.ON_OBJ",0},
  {"Peop.Attr.man_00","sk.Peop.man_00","People.ON_OBJ",0},
  {"Peop.Attr.Flyer.Man","sk.htk.flyer.man","People.ON_OBJ",0,5},
  {"Peop.Attr.Robot.Man","sk.htk.robot.man","People.ON_OBJ",0,5},
  {"Peop.Attr.Tank.Man","sk.htk.tank.man","People.ON_OBJ",0,5},
  {"Peop.Attr.Man.Zek","sk.htk.zek","People.ON_OBJ",4,5},
  {"peop.attr.Robot.01","sk.peop.war_t05","People.ON_LAND",1},
  {"peop.attr.man_r1","sk.peop.man_r0","People.ON_LAND",0}
};
void Column(StaticPlacement& placement,unsigned column,Point3 value) {
  placement.transform[0][column]=value.x;
  placement.transform[1][column]=value.y;
  placement.transform[2][column]=value.z;
}
Point3 Negate(Point3 value) { return {-value.x,-value.y,-value.z}; }
}

std::optional<LegacyMovementProfile> SelectLegacyMovementProfile(const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::People) return std::nullopt;
  for (const auto& entry:kCharacterSources) {
    if (source.attribute!=entry.attribute) continue;
    const auto& choice=kCharacters[entry.choice];
    const double speed=entry.speed ? entry.speed : choice.movement.speed;
    if (source.model!=entry.model || source.motionSource!=entry.motion ||
        unit==0 || !source.bounds.available ||
        source.bounds.vertexFingerprint!=choice.vertexFingerprint || LegacySourceValue(source,"m_speed")!=speed)
      throw std::runtime_error(std::string("movement profile baseline mismatch: ")+choice.name);
    LegacyMovementProfile result{choice.name,{},choice.modelCOM,choice.modelCOM.y-choice.dimensions.x-choice.dimensions.y};
    result.body.unit=unit;
    result.body.profile=choice.profile;
    result.body.shape=ShapeKind::Capsule;
    result.body.motion=MotionKind::Character;
    result.body.dimensions=choice.dimensions;
    result.body.mass=choice.mass;
    result.body.friction=.6;
    result.body.character=choice.movement;
    result.body.character.speed=speed;
    return result;
  }
  return std::nullopt;
}

Pose PhysicsPoseForLegacyModel(const LegacyUnitProfile& source,Point3 modelCOM) {
  if (!source.modelOriginKnown) throw std::runtime_error("source has no proved model origin");
  StaticPlacement model{};
  Column(model,0,source.modelRight); Column(model,1,source.modelUp); Column(model,2,source.modelBack);
  Column(model,3,source.modelOrigin);
  ValidatePlacement(model);
  const auto center=TransformPoint(model,modelCOM);
  auto body=model;
  Column(body,0,Negate(source.modelRight)); Column(body,2,Negate(source.modelBack));
  Column(body,3,center);
  return PoseForPlacement(body);
}

StaticPlacement LegacyModelPlacement(const Pose& bodyPose,Point3 modelCOM) {
  const auto q=bodyPose.rotation;
  const double norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
  if (!std::isfinite(norm) || std::abs(norm-1)>1e-6)
    throw std::runtime_error("model publication requires a unit body quaternion");
  StaticPlacement model{};
  Column(model,0,RotateVector(q,{-1,0,0})); Column(model,1,RotateVector(q,{0,1,0})); Column(model,2,RotateVector(q,{0,0,-1}));
  const auto offset=TransformPoint(model,modelCOM);
  Column(model,3,{bodyPose.position.x-offset.x,bodyPose.position.y-offset.y,bodyPose.position.z-offset.z});
  ValidatePlacement(model);
  return model;
}

SpawnRequest GroundSpawnForLegacyModel(const LegacyUnitProfile& source,const LegacyMovementProfile& profile,
    double minimumY,double maximumY) {
  if (!source.modelOriginKnown || std::hypot(source.forward.x,source.forward.z)<1e-6)
    throw std::runtime_error("grounded spawn requires a model origin and horizontal heading");
  const double yaw=std::atan2(source.forward.x,source.forward.z);
  const Quaternion heading{0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
  const auto offset=RotateVector(heading,LegacyModelToPhysicsLocal(profile.modelCOM));
  SpawnRequest request;
  request.body=profile.body;
  request.pose={{source.modelOrigin.x+offset.x,source.modelOrigin.y+offset.y,source.modelOrigin.z+offset.z},heading};
  request.supportMinimumY=minimumY;
  request.supportMaximumY=maximumY;
  return request;
}
static std::optional<SpawnRequest> FindAdjacentParking(const PhysicsWorld& world,const SpawnRequest& occupied) {
  auto candidate=occupied;
  const double minUp=std::cos(occupied.maximumSlopeRadians);
  const double risePerMetre=std::tan(occupied.maximumSlopeRadians)+.05;
  auto& at=candidate.pose.position;
  const double initialFloor=occupied.centerSupportY.value();
  double floor=initialFloor;
  // KR_SET_ATTR scans positive world X in one-metre steps when another
  // unit occupies the bay. Stop the row at a gap, wall or change of deck.
  for (int offset=1;offset<=512;++offset) {
    at.x=occupied.pose.position.x+offset;
    if (!world.SampleDriveSurface(at.x,at.z,floor-risePerMetre,floor+risePerMetre,
        floor,nullptr,candidate.requiredSurface,candidate.terrainOnly,minUp)) break;
    candidate.centerSupportY=floor;
    candidate.supportMinimumY=occupied.supportMinimumY+(floor-initialFloor);
    candidate.supportMaximumY=occupied.supportMaximumY+(floor-initialFloor);
    const auto placement=world.CheckPlacement(candidate);
    if (placement.status==SpawnStatus::Created) return candidate;
    if (placement.status!=SpawnStatus::Occupied || !world.PlacementClearOfLevel(candidate)) break;
  }
  return {};
}
std::optional<SpawnRequest> FindParkingPlace(const PhysicsWorld& world,const SpawnRequest& request,Point3 origin,SurfaceId support) {
  if (!support) return {};
  auto candidate=request;
  candidate.terrainOnly=world.IsTerrainSurface(support);
  candidate.requiredSurface=candidate.terrainOnly ? 0 : support;
  const auto start=request.pose.position;
  double floor=0;
  const double slope=request.maximumSlopeRadians;
  const double minUp=std::cos(slope);
  if (!world.SampleDriveSurface(start.x,start.z,request.supportMinimumY,request.supportMaximumY,
      floor,nullptr,candidate.requiredSurface,candidate.terrainOnly,minUp)) return {};
  const auto forward=RotateVector(request.pose.rotation,{0,0,1});
  const double heading=std::atan2(forward.x,forward.z);
  std::optional<SpawnRequest> occupied;
  const auto fits=[&](double turn) {
    // Rotate the mass centre around the authored parking spot.
    const Quaternion rotation{0,std::sin(turn/2),0,std::cos(turn/2)};
    const auto offset=RotateVector(rotation,{start.x-origin.x,0,start.z-origin.z});
    const double half=(heading+turn)/2;
    candidate.pose={{origin.x+offset.x,start.y,origin.z+offset.z},{0,std::sin(half),0,std::cos(half)}};
    double centerFloor=0;
    if (!world.SampleDriveSurface(candidate.pose.position.x,candidate.pose.position.z,
        request.supportMinimumY,request.supportMaximumY,centerFloor,nullptr,candidate.requiredSurface,candidate.terrainOnly,minUp) ||
        std::abs(centerFloor-floor)>std::hypot(candidate.pose.position.x-start.x,candidate.pose.position.z-start.z)*
            std::tan(slope)+.10) return false;
    candidate.centerSupportY=centerFloor;
    const auto placement=world.CheckPlacement(candidate);
    if (placement.status==SpawnStatus::Created) return true;
    // A valid heading against the level can be hidden by earlier vehicles.
    if (!occupied && placement.status==SpawnStatus::Occupied && world.PlacementClearOfLevel(candidate)) occupied=candidate;
    return false;
  };
  // Reversing within the same bay preserves the axis of a row of vehicles.
  constexpr double pi=3.14159265358979323846;
  if (fits(0) || fits(pi)) return candidate;
  for (int step=1;step<12;++step)
    if (fits(step*pi/12) || fits(-step*pi/12)) return candidate;
  return occupied ? FindAdjacentParking(world,*occupied) : std::nullopt;
}
std::optional<SpawnRequest> FitPatrolStart(const PhysicsWorld& world,const SpawnRequest& request,Point3 marker,Point3 modelCOM) {
  if (!request.centerSupportY) return {};
  const double floor=*request.centerSupportY;
  const auto from=request.pose.position;
  const double slope=request.maximumSlopeRadians;
  SurfaceId layer=0;
  double height=0;
  if (!world.SampleDriveSurface(from.x,from.z,floor-.05,floor+.05,height,&layer,request.requiredSurface,request.terrainOnly,std::cos(slope))) return {};
  auto candidate=request;
  candidate.terrainOnly=world.IsTerrainSurface(layer);
  candidate.requiredSurface=candidate.terrainOnly ? 0 : layer;
  const auto forward=RotateVector(request.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  for (unsigned ring=1;ring<=4;++ring) {
    const double distance=LegacyGroundPatrolRadius*ring/4;
    const double rise=distance*std::tan(slope)+.05;
    for (unsigned bearing=0;bearing<16;++bearing) {
      const double angle=yaw+bearing*3.14159265358979323846/8;
      auto& at=candidate.pose.position;
      at.x=from.x+distance*std::sin(angle);
      at.z=from.z+distance*std::cos(angle);
      if (!world.SampleDriveSurface(at.x,at.z,floor-rise,floor+rise,height,nullptr,
          candidate.requiredSurface,candidate.terrainOnly,std::cos(slope))) continue;
      candidate.centerSupportY=height;
      candidate.supportMinimumY=request.supportMinimumY+(height-floor);
      candidate.supportMaximumY=request.supportMaximumY+(height-floor);
      const auto fit=world.CheckPlacement(candidate);
      if (fit.status!=SpawnStatus::Created) continue;
      // Route events observe the published subject, including its offset on a slope.
      const auto model=LegacyModelPlacement(fit.pose,modelCOM);
      if (std::hypot(model.transform[0][3]-marker.x,model.transform[2][3]-marker.z)<=LegacyGroundPatrolRadius) return candidate;
    }
  }
  return {};
}
SpawnRequest WaterSpawnForLegacyModel(const LegacyUnitProfile& source,const LegacyMovementProfile& profile) {
  auto request=GroundSpawnForLegacyModel(source,profile,0,0);
  if (source.requestedParking) {
    // The original ground ray can put a moored boat on an inclined riverbed.
    // Preserve its scripted mooring X/Z and let the hull determine the draft.
    request.pose.position.x+=source.requestedParking->x-source.modelOrigin.x;
    request.pose.position.z+=source.requestedParking->z-source.modelOrigin.z;
  }
  request.mode=SpawnMode::Waterborne;
  return request;
}
bool SampleLegacyPatrolFloor(const PhysicsWorld& world,Point3 marker,Point3 center,const BodyDefinition& body,
    double rideHeight,double& floor,SurfaceId* surface) {
  constexpr double tolerance=.001;
  const double dx=center.x-marker.x,dz=center.z-marker.z;
  const double slope=body.chassis.slopeRadians;
  const double minUp=std::cos(slope);
  const auto support=[&](double low,double high)->std::optional<DeckContact> {
    DeckContact face{};
    const bool hit=world.SampleDriveSurface(marker.x,marker.z,low,high,face.height,&face.surface,0,false,
        minUp,nullptr,&face.normal);
    if (hit && !world.IsTerrainSurface(face.surface)) return face;
    // An object marker may sit exactly on a crack above the terrain.
    if (const auto joint=SampleDeckJoint(world,marker.x,marker.z,hit ? face.height+tolerance : low,high,minUp))
      return joint;
    if (hit) return face;
    return {};
  };
  auto base=support(world.WorldBounds().minimum.y,marker.y+tolerance);
  if (!base) return false;
  // A buried road marker can see only the terrain below the bridge. Keep
  // a reachable lower passage, any authored lower deck and all low markers.
  constexpr double band=LegacyGroundPatrolVerticalTolerance;
  if (world.IsTerrainSurface(base->surface) && marker.y-base->height>band) {
    const auto road=support(marker.y+tolerance,marker.y+band);
    if (road && !world.IsTerrainSurface(road->surface)) {
      const auto bounds=GroundVehicleBounds(body);
      if (bounds && road->height-base->height+tolerance<rideHeight+bounds->maximum.y) base=road;
    }
  }
  const auto& [layer,atMarker,normal]=*base;
  if (dx==0 && dz==0) {
    floor=atMarker;
    if (surface) *surface=layer;
    return true;
  }
  const double projected=atMarker-(normal.x*dx+normal.z*dz)/normal.y;
  if (world.SampleDriveSurface(center.x,center.z,projected-tolerance,projected+tolerance,floor,surface,0,false,minUp))
    return true;
  if (const auto joint=SampleDeckJoint(world,center.x,center.z,projected-tolerance,projected+tolerance,minUp)) {
    floor=joint->height;
    if (surface) *surface=joint->surface;
    return true;
  }
  const bool terrain=world.IsTerrainSurface(layer);
  const double rise=std::hypot(dx,dz)*std::tan(slope)+tolerance;
  return world.SampleDriveSurface(center.x,center.z,atMarker-rise,atMarker+rise,floor,surface,terrain ? 0 : layer,terrain,minUp);
}
std::optional<SpawnRequest> GroundSpawnAtLegacyMarker(const PhysicsWorld& world,const LegacyUnitProfile& source,
    const LegacyMovementProfile& profile) {
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi;
  // Search beneath the mass centre. Gear far behind the model origin can
  // be metres uphill even when all its feet stand on the same surface.
  double floor=source.modelOrigin.y;
  if (taxi)
    floor+=source.modelRight.y*profile.modelCOM.x+source.modelUp.y*profile.soleY+source.modelBack.y*profile.modelCOM.z;
  auto request=GroundSpawnForLegacyModel(source,profile,floor-(taxi ? 3 : 5),floor+2);
  if (source.key.family==LegacyUnitFamily::People && IsChassis(profile.body.motion) && source.motionSource!="People.ON_LAND") {
    // A patrol marker locates the subject; m_centerHeight moves only its skin.
    // Follow the layer beneath that marker when the mass centre lies uphill
    // beyond the skin probe. Raising the ray alone could select a bridge above it.
    const auto& marker=source.subjectOrigin;
    const auto& center=request.pose.position;
    double atCenter=0;
    if (SampleLegacyPatrolFloor(world,marker,center,profile.body,profile.modelCOM.y-profile.soleY,atCenter))
      request.supportMaximumY=atCenter+.001;
  }
  if (source.motionSource=="People.ON_OBJ" && profile.body.motion==MotionKind::Character) {
    // People::getPosition is the authored foot marker. The skin's centre
    // offset and the vehicle search margin must not select an overhead roof.
    request.supportMaximumY=source.subjectOrigin.y+profile.body.character.stepUp;
  }
  if (taxi && IsChassis(profile.body.motion)) {
    // Bound the layer probe at all tyres or feet in the authored attitude.
    // A long stance spans several metres vertically on a moderate grade.
    // On flat parking decks this keeps the original narrow floor window.
    const auto& c=profile.body.chassis;
    request.maximumSlopeRadians=c.slopeRadians;
    for (const auto& axle:c.axles) for (unsigned i=0;i<axle.WheelCount();++i) {
      const auto& hub=axle.attachment;
      const double modelY=profile.modelCOM.y+hub.y-axle.radius-c.suspensionMaximum+c.restCompression;
      const double y=source.modelOrigin.y+source.modelRight.y*(profile.modelCOM.x-axle.WheelX(i!=0))+
          source.modelUp.y*modelY+source.modelBack.y*(profile.modelCOM.z-hub.z);
      request.supportMinimumY=std::min(request.supportMinimumY,y-3);
      request.supportMaximumY=std::max(request.supportMaximumY,y+2);
    }
    // A change in grade between front and rear feet can exceed the plane
    // inferred from the parked skin. Retry on the actual layer beneath the
    // centre. Constrain this wider search to that deck or to native terrain.
    if (source.modelUp.y<.99999 && world.CheckPlacement(request).status==SpawnStatus::NoSupport) {
      double height=0;
      SurfaceId layer=0;
      const auto& center=request.pose.position;
      if (world.SampleDriveSurface(center.x,center.z,request.supportMinimumY,request.supportMaximumY,height,&layer)) {
        const bool terrain=world.IsTerrainSurface(layer);
        auto sameLayer=request;
        if (world.SelectGroundLayer(sameLayer,terrain)) {
          if (!terrain) sameLayer.requiredSurface=layer;
          return sameLayer;
        }
      }
    }
  }
  if ((!taxi || IsFlight(profile.body.motion)) && !world.SelectGroundLayer(request,source.motionSource=="People.ON_LAND")) {
    // A ground patrol node can lie beneath solid terrain. Keep any authored
    // floor or tunnel found by the first query. Otherwise fit to the native
    // terrain at the same X/Z, allowing level road meshes beside that floor.
    if ((source.motionSource!="People.ON_OBJ" && source.key.family!=LegacyUnitFamily::Tank) ||
        !world.SelectGroundLayer(request,true)) return std::nullopt;
    request.terrainOnly=false;
  }
  return request;
}
}
