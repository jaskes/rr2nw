#include "LegacyMovementProfiles.h"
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
      {.34,.77,.34},{0,1.086059374081867,0},75,{2,14,.6981317007977318,.3,.2}}
};
struct CharacterSource { const char* attribute; const char* model; const char* motion; unsigned choice; };
constexpr CharacterSource kCharacterSources[]={
  {"peop.attr.man_hc","sk.peop.man_hc","People.ON_OBJ",0},
  {"peop.attr.Man.P1","sk.peop.man_hc","People.ON_LAND",0},
  {"peop.attr.man_hw","sk.peop.man_hw","People.ON_OBJ",0},
  {"peop.attr.war_t05","sk.peop.war_t05","People.ON_OBJ",1},
  {"peop.attr.Robot.P1","sk.peop.war_t05","People.ON_LAND",1},
  {"Peop.Attr.man6","sk.People.man6","People.ON_OBJ",2},
  {"Peop.Attr.man_knht","sk.peop.man_knht","People.ON_OBJ",3},
  {"Peop.Attr.man_mknt","sk.peop.man_mknt","People.ON_OBJ",3},
  {"Peop.Attr.man_peas","sk.peop.man_peas","People.ON_OBJ",4}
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
    if (source.model!=entry.model || source.motionSource!=entry.motion ||
        unit==0 || !source.bounds.available ||
        source.bounds.vertexFingerprint!=choice.vertexFingerprint || LegacySourceValue(source,"m_speed")!=choice.movement.speed)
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
std::optional<SpawnRequest> GroundSpawnAtLegacyMarker(const PhysicsWorld& world,const LegacyUnitProfile& source,
    const LegacyMovementProfile& profile) {
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi;
  // Aircraft can have their entire landing gear above or behind the model
  // origin. Search the authored layer at the gear beneath the mass centre.
  double floor=source.modelOrigin.y;
  if (taxi && IsFlight(profile.body.motion))
    floor+=source.modelRight.y*profile.modelCOM.x+source.modelUp.y*profile.soleY+source.modelBack.y*profile.modelCOM.z;
  auto request=GroundSpawnForLegacyModel(source,profile,floor-(taxi ? 3 : 5),floor+2);
  if ((!taxi || IsFlight(profile.body.motion)) && !world.SelectGroundLayer(request,source.motionSource=="People.ON_LAND")) {
    // A ground patrol node can lie beneath solid terrain. Keep any authored
    // floor or tunnel found by the first query. Otherwise fit to the native
    // terrain at the same X/Z, allowing level road meshes beside that floor.
    if (source.motionSource!="People.ON_OBJ" || !world.SelectGroundLayer(request,true)) return std::nullopt;
    request.terrainOnly=false;
  }
  return request;
}
}
