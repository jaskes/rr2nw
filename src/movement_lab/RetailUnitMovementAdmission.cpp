#include "LegacyMovementProfiles.h"
#include "HoverFollower.h"
#include "GroundTileArchive.h"
#include "WaterFollower.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "LegacyPhysicsSession.h"
#include "PhysicsArchiveFiles.h"
#include "RetailVehicleAdmission.h"
#include "RetailMissionPlaythrough.h"
#include "obase/Taxi/TaxiSubjectState.h"
#include "RetailGuidewayBake.h"
#include "RetailAmphibians.h"
#include "LegacyAnimatedWorld.h"
#include "LegacyTerrain.h"
#include "RecoveredDrawableSceneRuntime.h"
#include "RecoveredFramePreview.h"
#include "GameEntryRuntimeState.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredArenaSeanceRuntime.h"
#include "RecoveredModRuntime.h"
#include "ZavShutdownState.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "obase/people/People.h"
#include "obase/train/TrainAttribute.h"
#include "obase/train/TrainSubject.h"
#include "h/super.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "suavik.h"
#include "zav.h"
#include "hardware.h"
#include "obase/vehicle/VehicleRuntimeState.h"
#include "i/dynobj.i"

namespace rr2nw::lab {
void CookPatrolTurns(const LegacyLevelMovement&,const std::filesystem::path&);
void RecordSoloPatrol(SimulationContext&,const std::string&,const std::filesystem::path&,unsigned,bool);
}
namespace {
using namespace rr2nw::physics;
constexpr double kTick=PhysicsWorld::TickSeconds;
constexpr double kStripLength=48;
constexpr unsigned kMaximumStripCandidates=8192;
constexpr unsigned kMaximumWallCandidates=32768;
constexpr double kFlatTolerance=.03;

void Require(bool condition,const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
void CheckRetailPhysicsArchive(const std::filesystem::path& path,bool write,const LegacyPhysicsSession& session) {
  using namespace rr2nw::lab;
  constexpr std::uint64_t buildIdentity=0x5252325245544c31ull;
  const auto& live=session.World();
  PhysicsWorld world(live.Definition());
  auto expectedPath=path;
  expectedPath+=".expected";
  if (write) {
    for (unsigned tick=0;tick<40;++tick)
      if (!RecoveredGameServices_RunScheduledPresentation(kTick)) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    Require(live.TickNumber()==40 && live.UnitCount()>1,"scheduled game did not populate the archive course");
    WriteArchiveFile(path,live.CaptureArchive(buildIdentity));
    // Keep the renderer, routes and game clock in their live session. The
    // reference branch advances the last accepted physical commands alone.
    Require(world.Restore(live.Capture()),"could not branch the populated reference world");
  } else {
    const auto saved=ReadArchiveFile(path);
    Require(world.RestoreArchive(saved,buildIdentity,session.ProfilesForRestore()),"retail physics restore failed");
    Require(world.TickNumber()==40 && world.CaptureArchive(buildIdentity)==saved,
        "restored retail physics checkpoint differs from disk");
  }
  for (unsigned tick=0;tick<80;++tick) world.Tick();
  auto expected=world.CaptureArchive(buildIdentity);
  if (write) WriteArchiveFile(expectedPath,expected);
  else Require(expected==ReadArchiveFile(expectedPath),"retail physics diverged after 80 more ticks");
  std::cout<<"retail physics archive "<<(write ? "written" : "PASS")<<" roster="<<world.UnitCount()
      <<" tick="<<world.TickNumber()<<" checkpoint_bytes="<<std::filesystem::file_size(path)<<std::endl;
}
Point3 Add(Point3 a,Point3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Point3 Sub(Point3 a,Point3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Point3 Scale(Point3 a,double n) { return {a.x*n,a.y*n,a.z*n}; }
double Dot(Point3 a,Point3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Point3 Cross(Point3 a,Point3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
double Length(Point3 a) { return std::sqrt(Dot(a,a)); }
double Horizontal(Point3 a) { return std::hypot(a.x,a.z); }
double PenetrationEpsilon(const LegacyMovementProfile& profile) {
  const double height=2*(profile.body.dimensions.x+profile.body.dimensions.y);
  return std::clamp(.005*height,.001,.02);
}
void PrintPoint(Point3 p) { std::cout << p.x << ',' << p.y << ',' << p.z; }
void PrintGuidewayPose(const BodyState& state) {
  const auto q=state.pose.rotation;
  std::cout<<" body "; PrintPoint(state.pose.position);
  std::cout<<" rotation "<<q.x<<','<<q.y<<','<<q.z<<','<<q.w;
  std::cout<<" velocity "; PrintPoint(state.linearVelocity);
}
std::optional<BodyState> DriveGuidewayStop(PhysicsWorld& world,BodyHandle vehicle,Pose stop,double speed) {
  using namespace rr2nw::navigation;
  auto status=HoverStatus::Moving;
  for (unsigned tick=0;tick<2400 && status==HoverStatus::Moving;++tick) {
    status=FollowHoverPose(world,vehicle,stop,speed);
    world.Tick();
  }
  BodyState actual;
  Require(world.Read(vehicle,actual) && status!=HoverStatus::Invalid,"lost control of guideway vehicle");
  if (status!=HoverStatus::Arrived) return std::nullopt;
  return actual;
}
void PublishGuideway(const std::filesystem::path& directory,const rr2nw::navigation::GuidewayRecording& recording,
    Point3 model,Point3 offset,const BodyState& actual) {
  using namespace rr2nw::navigation;
  Require(!recording.stops.empty(),"cannot publish an empty guideway");
  const auto& last=recording.stops.back();
  Require(Length(Sub(last.position,Add(model,RotateVector(last.rotation,offset))))<GuidewayRecording::GoalTolerance,
      "recorded stop exceeds tracking tolerance");
  Require(Length(Sub(actual.pose.position,Add(model,RotateVector(actual.pose.rotation,offset))))<.55,
      "driven path missed the original route marker");
  Require(WriteGuidewayRecording(directory,Add(model,offset),recording),"could not publish driven guideway");
}
// Diagnostic only. A shifted candidate repeats the same layer selection as
// a scripted placement at those coordinates. Nothing is moved in the game.
void ReportClearNeighbor(PhysicsWorld& world,const LegacyUnitProfile& source,const LegacyMovementProfile& profile) {
  if (IsFlight(profile.body.motion) && source.motionSource=="People.NO_LAND") return;
  static constexpr std::array<Point3,8> directions{{{-1,0,0},{1,0,0},{0,0,-1},{0,0,1},
      {-.70710678,0,-.70710678},{-.70710678,0,.70710678},{.70710678,0,-.70710678},{.70710678,0,.70710678}}};
  for (unsigned ring=1;ring<=48;++ring) for (const auto dir:directions) {
    auto shifted=source;
    const auto delta=Scale(dir,ring*.25);
    shifted.modelOrigin=Add(source.modelOrigin,delta);
    if (shifted.requestedParking) shifted.requestedParking=Add(*shifted.requestedParking,delta);
    const auto candidate=profile.body.motion==MotionKind::Boat ? WaterSpawnForLegacyModel(shifted,profile) :
        GroundSpawnAtLegacyMarker(world,shifted,profile);
    if (candidate && world.CheckPlacement(*candidate).status==SpawnStatus::Created) {
      std::cout<<" clear_dx "<<delta.x<<" clear_dz "<<delta.z<<" floor "<<candidate->centerSupportY.value_or(shifted.modelOrigin.y);
      return;
    }
  }
}
Quaternion Heading(Point3 forward) {
  const double yaw=std::atan2(forward.x,forward.z);
  return {0,std::sin(yaw*.5),0,std::cos(yaw*.5)};
}
std::vector<std::uint8_t> Continuation() {
  std::vector<std::uint8_t> bytes;
  SLevelContinuationSummary summary;
  Require(RecoveredGameServices_CaptureLevelContinuation(&bytes,&summary) && summary.ready,
      RecoveredGameServices_LastLevelContinuationError());
  return bytes;
}

void SaveFramePreview(const std::filesystem::path& file) {
  std::vector<std::uint8_t> png;
  SRecoveredFramePreviewSummary report;
  std::string failure;
  if (!RecoveredFramePreview_CapturePng(&png,&report,&failure)) throw std::runtime_error(failure);
  std::ofstream stream(file,std::ios::binary);
  stream.write(reinterpret_cast<const char*>(png.data()),png.size()); stream.close();
  Require(bool(stream),"could not write game frame preview");
}

// The observer uses the same view for Arena's dynamic-object cull and drawing.
void CaptureWorldView(Point3 focus, Point3 eye, const std::filesystem::path& file,
                      const LegacyTerrain* terrain=nullptr) {
  if (terrain) {
    const auto ray=Sub(eye,focus);
    double lift=0;
    for (unsigned i=1;i<=16;++i) {
      const double t=i/16.;
      const auto p=Add(focus,Scale(ray,t));
      double ground=0;
      if (SampleTerrainHeight(*terrain,p.x,p.z,ground)) lift=(std::max)(lift,(ground+.75-p.y)/t);
    }
    eye.y+=lift;
  }
  const auto normalize=[](Point3 p){return Scale(p,1/Length(p));};
  const auto back=normalize(Sub(eye,focus));
  const auto right=normalize(Cross({0,1,0},back));
  const Point3 rows[]={right,Cross(back,right),back};
  CFMatrix3x4 camera;
  for (int i=0;i<3;++i) {
    camera.m[i][0]=rows[i].x; camera.m[i][1]=rows[i].y; camera.m[i][2]=rows[i].z;
    camera.m[i][3]=-Dot(rows[i],eye);
  }
  CViewDynamicList dynamics;
  Require(GRSoftwareBeginFrame(GRFillColor(0,0,0)) && GRStartScene(),"could not begin guide preview");
  const auto oldView=CViewObject::m_viewPointDirMx;
  const auto scale=CViewObject::m_viewPointScale;
  CViewObject::SetViewPoint(camera,scale);
  SUA_BeginRender(ZAV_Scene(),dynamics);
  ZAV_RenderFrame(&camera,dynamics);
  ZAV_PrintFrameInfo(); SUA_EndRender(ZAV_Scene()); ZAV_EndRenderFrame();
  CViewObject::SetViewPoint(oldView,scale);
  SaveFramePreview(file);
}

void CaptureGuideView(const LegacyUnitProfile& guide,const std::filesystem::path& file,bool atWall=false,
    const LegacyTerrain* terrain=nullptr) {
  const auto center=guide.bounds.center;
  const auto offset=Add(Scale(guide.modelRight,center.x),Add(Scale(guide.modelUp,center.y),Scale(guide.modelBack,center.z)));
  const auto focus=Add(guide.modelOrigin,atWall ? Point3{0,1.2,0} : offset);
  const auto distance=(std::max)(1.,guide.bounds.radius/6.);
  auto eye=atWall ? Add(focus,{-6,3,8}) :
      Add(focus,Scale(Add(Scale(guide.modelRight,14),Add(Scale(guide.forward,7),{0,4,0})),distance));
  CaptureWorldView(focus,eye,file,terrain);
}

void StageMission(const char* center,const char* project,bool briefing=false) {
  RecruitCenterMissionProbeSummary mission{};
  bool staged=false;
  const auto stage=briefing ? RecruitCenterSubjectState_StageMissionPresentationProbeForCenter :
      RecruitCenterSubjectState_StageMissionExecutionProbeForCenter;
  if (!stage(g_super.m_context,Session::m_viewTime,center,&staged,&mission) || !staged)
    throw std::runtime_error(std::string("could not start mission at ")+center+": "+RecruitCenterSubjectState_LastError());
  if (std::string(mission.projectName)!=project)
    throw std::runtime_error(std::string("unexpected project at ")+center+": "+mission.projectName);
}
void StageGuideMission(bool jeep) {
  StageMission(jeep ? "Marauders.Recruit.0" : "Inhabitants.Recruit.0",jeep ? "ProjectS25" : "ProjectS22");
}

void CheckPortalApproach(SimulationContext& context,bool walk) {
  AdvanceRetailTicks(4);
  const auto player=context.searchObject("Vehicle.Default");
  auto* sensor=static_cast<IDynamicObject*>(context.queryInterface(context.searchObject("PortalObj"),IPlayerContactSphereIID));
  auto* actor=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
  Require(sensor && actor,"portal or player sphere is unavailable");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  BodyHandle handle;
  BodyState state;
  BodyDefinition body;
  Require(movement.ReadBody(player,handle,state) && movement.PhysicsSession().World().ReadDefinition(handle,body)
      && body.motion==MotionKind::Character,"missing walking body at level start");
  const auto start=actor->getPos(),target=sensor->getPos();
  const double radius=actor->getRadius()+sensor->getRadius();
  std::cout<<"portal approach from "<<start.x<<','<<start.y<<','<<start.z
      <<" to "<<target.x<<','<<target.y<<','<<target.z<<" radius="<<radius
      <<" body_radius="<<body.dimensions.x<<" slope_rad="<<body.character.slopeRadians
      <<" step_m="<<body.character.stepUp<<std::endl;
  const auto route=movement.GroundApproach(player,target,radius);
  Require(!route.empty(),"portal approach returned no corners");
  const auto end=route.back();
  Require(std::hypot(end.x-target.x,end.z-target.z)<=radius+1. && end.y>=target.y-6 && end.y<=target.y+3,
      "route missed the portal perimeter or its support layer");
  double length=0;
  auto previous=start;
  for (const auto corner:route) {
    length+=std::hypot(corner.x-previous.x,corner.z-previous.z);
    previous=corner;
  }
  std::cout<<"portal approach PASS corners="<<route.size()<<" horizontal_m="<<length
      <<" end="<<end.x<<','<<end.y<<','<<end.z<<std::endl;
  if (walk) {
    const auto ticks=rr2nw::WalkThroughPortal(context,false,[&]{movement.Tick(movement.NextTickTime());});
    std::cout<<"movement-only portal crossing PASS ticks="<<ticks<<std::endl;
  }
}

// At this briefing camera X/Z, the road and the top of the structure overlap.
void CheckSpaceportLayers(SimulationContext& context) {
  std::set<int> parked;
  for (const auto& unit:BuildLegacyUnitProfiles(context))
    if (unit.key.family==LegacyUnitFamily::Taxi) parked.insert(unit.liveOwner);
  StageMission("Recruit.Outsider","Mission");
  AdvanceRetailTicks(4);
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  KR_ObjectID car=KR_ObjectID::NUL();
  for (const auto& unit:BuildLegacyUnitProfiles(context)) {
    if (unit.key.family!=LegacyUnitFamily::Taxi || unit.attribute!="Taxi.Attr.CarSmall" || parked.count(unit.liveOwner)) continue;
    Require(car.isNUL(),"expected one newly placed mission car");
    car=KR_ObjectID(unit.liveOwner,unit.liveSlot);
  }
  Require(!car.isNUL(),"missing spaceport car");
  constexpr double x=3616.012,z=-3060.343,radius=8.;
  double ground=0,top=0;
  Require(SampleTerrainHeight(world.Definition()->terrain,x,z,ground) &&
      world.SampleDriveSurface(x,z,ground,world.WorldBounds().maximum.y,top,nullptr,0,false,.65) &&
      top-ground>70.,"expected two distinct levels in the original spaceport");
  const auto sameLevel=[&](const std::vector<CFVector3>& path,double height) {
    return !path.empty() && std::hypot(path.back().x-x,path.back().z-z)<=radius+1. &&
        std::abs(path.back().y-height)<3.;
  };
  const auto lower=movement.GroundApproach(car,{x,ground,z},radius);
  Require(sameLevel(lower,ground),"lower road approach missed its layer");
  try {
    const auto upper=movement.GroundApproach(car,{x,top,z},radius);
    Require(sameLevel(upper,top),"upper approach ended on the lower road");
  } catch (const rr2nw::navigation::GroundNavigationError& error) {
    using rr2nw::navigation::GroundReason;
    Require(error.Reason()==GroundReason::NoSupport || error.Reason()==GroundReason::NoPolygon ||
        error.Reason()==GroundReason::UnknownCoverage,"unexpected upper-layer planner failure");
  }
  std::cout<<"spaceport approach PASS lower="<<ground<<" end="<<lower.back().y<<" upper="<<top<<std::endl;
  // The script gives the terminal portal as X/Z. Request its ground approach
  // from the same parked mission car, across the long bend out of the lot.
  constexpr double portalX=2804.427,portalZ=-2708.523;
  double floor=0;
  Require(SampleTerrainHeight(world.Definition()->terrain,portalX,portalZ,floor),
      "missing terrain at the canyon objective");
  const auto canyon=movement.GroundApproach(car,{portalX,floor,portalZ},radius);
  Require(!canyon.empty(),"missing route to the canyon objective");
  const auto end=canyon.back();
  const double error=std::hypot(end.x-portalX,end.z-portalZ);
  double endFloor=0;
  Require(error<=radius+0.1 && SampleTerrainHeight(world.Definition()->terrain,end.x,end.z,endFloor) &&
      std::abs(end.y-endFloor)<1.,"long approach missed the canyon floor or arrival ring");
  std::cout<<"spaceport canyon approach PASS corners="<<canyon.size()<<" end_y="<<end.y<<" error_m="<<error<<std::endl;
}

// Repeat the long requests separately from player steering and the arena battle.
void CheckArenaApproaches(SimulationContext& context) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  std::set<int> previousTaxis;
  for (const auto& unit:BuildLegacyUnitProfiles(context))
    if (unit.key.family==LegacyUnitFamily::Taxi) previousTaxis.insert(unit.liveOwner);
  StageGuideMission(true);
  AdvanceRetailTicks(24);
  auto* player=static_cast<IDynamicObject*>(context.queryInterface(context.searchObject("Vehicle.Default"),IDynamicObjectIID));
  Require(player!=nullptr,"approach check lacks player");
  KR_ObjectID start=KR_ObjectID::NUL(),upper=KR_ObjectID::NUL();
  double nearest=std::numeric_limits<double>::infinity(),farthest=-1;
  for (const auto& unit:BuildLegacyUnitProfiles(context)) {
    if (unit.key.family!=LegacyUnitFamily::Taxi || unit.attribute!="taxi.attr.war_t07" || previousTaxis.count(unit.liveOwner)) continue;
    const double distance=std::hypot(unit.subjectOrigin.x-player->getPos().x,unit.subjectOrigin.z-player->getPos().z);
    if (distance<nearest) { start=KR_ObjectID(unit.liveOwner,unit.liveSlot); nearest=distance; }
    if (distance>farthest) { upper=KR_ObjectID(unit.liveOwner,unit.liveSlot); farthest=distance; }
  }
  Require(!start.isNUL() && start!=upper,"briefing did not issue two jeeps");
  BodyHandle handle;
  for (const auto car:{start,upper}) {
    BodyState origin;
    Require(movement.ReadBody(car,handle,origin),"issued jeep has no body");
    for (const char* name:{"i.unit.ms25.jp00","i.unit.ms25.jp01","i.unit.ms25.jp02"}) {
      BodyState target;
      Require(movement.ReadBody(context.searchObject(name),handle,target),"mission jeep was not fielded");
      const auto at=target.pose.position,from=origin.pose.position;
      const auto path=movement.GroundApproach(car,{at.x,at.y,at.z},6.);
      Require(!path.empty() && std::hypot(path.back().x-at.x,path.back().z-at.z)<7.5 &&
          std::abs(path.back().y-at.y)<3.,"approach did not reach the intended arena or target");
      std::cout<<"arena approach PASS from="<<(car==start ? "street" : "upper")<<" target="<<name
          <<" range="<<std::hypot(at.x-from.x,at.z-from.z)<<" corners="<<path.size()<<std::endl;
    }
  }
}

// Keep the original event queue running while measuring the authored starts in
// a separate world. The normal runtime aborts on the first invalid placement.
void CheckMissionFooting(const std::shared_ptr<const WorldDefinition>& definition) {
  auto& context=*g_super.m_context;
  const auto profiles=BuildLegacyBodyTemplates(context,BuildLegacyPeopleArchetypes(context),BuildLegacyTaxiArchetypes(context));
  LegacyPhysicsSession physics(definition,context);
  std::set<std::int32_t> initial;
  for (const auto& source:BuildLegacyUnitProfiles(context)) initial.insert(source.liveOwner);
  RecruitCenterMissionProbeSummary mission{};
  bool staged=false;
  if (!RecruitCenterSubjectState_StageMissionExecutionProbe(&context,Session::m_viewTime,&staged,&mission) || !staged)
    throw std::runtime_error(std::string("mission footing could not stage mission: ")+RecruitCenterSubjectState_LastError());
  std::set<std::int32_t> measured;
  unsigned failures=0,refusedBeforeShow=0;
  for (unsigned frame=0;frame<=1;++frame) {
    if (frame) Require(RecoveredGameServices_RunFrameAt(Session::m_viewTime+kTick),"legacy mission frame failed");
    for (const auto& source:BuildLegacyUnitProfiles(context)) {
      if (!frame && !source.dead && source.notCreated && !initial.count(source.liveOwner) &&
          source.key.family==LegacyUnitFamily::People &&
          (source.motionSource=="People.ON_OBJ" || source.motionSource=="People.ON_LAND")) {
        auto profile=profiles.at(source.attribute).movement;
        profile.body.unit=UINT32_MAX;
        const auto candidate=GroundSpawnAtLegacyMarker(physics.World(),source,profile);
        const auto status=candidate ? physics.World().CheckPlacement(*candidate).status : SpawnStatus::NoSupport;
        const bool waiting=status==SpawnStatus::Occupied && physics.World().PlacementClearOfLevel(*candidate);
        if (status!=SpawnStatus::Created && !waiting) {
          ++refusedBeforeShow;
          std::cout<<"before show "<<source.key.name<<' '<<source.attribute<<" status="<<int(status)<<" pose=";
          PrintPoint(source.modelOrigin); std::cout<<" forward="; PrintPoint(source.forward);
          ReportClearNeighbor(physics.World(),source,profile);
          std::cout<<std::endl;
        }
      }
      if (source.dead || source.notCreated || physics.Binding(source.liveOwner) || !measured.insert(source.liveOwner).second) continue;
      try { physics.Activate(source); }
      catch (const LegacySpawnFailure& failure) {
        ++failures;
        std::cout<<failure.what()<<" forward=";
        PrintPoint(source.forward);
        // Use a fresh identity for placement queries so no initial actor is ignored.
        auto profile=profiles.at(source.attribute).movement;
        profile.body.unit=UINT32_MAX;
        ReportClearNeighbor(physics.World(),source,profile);
        std::cout<<std::endl;
      }
    }
  }
  std::cout<<"mission-footing project="<<mission.projectName<<" additions="<<measured.size()
           <<" refused_before_show="<<refusedBeforeShow<<" refused_after_show="<<failures<<std::endl;
  Require(!failures && !refusedBeforeShow,"mission footing refused at least one authored start");
}

void CheckPopulation(const std::shared_ptr<const WorldDefinition>& definition,bool jeep,const std::vector<LegacyUnitProfile>& initialSources) {
  auto& context=*g_super.m_context;
  LegacyPhysicsSession session(definition,context);
  const auto initial=session.World().UnitCount();
  StageGuideMission(jeep);
  const double start=Session::m_viewTime;
  std::set<std::int32_t> refused;
  std::set<std::int32_t> previous;
  for (const auto& source:initialSources) if (!source.dead && !source.notCreated) previous.insert(source.liveOwner);
  unsigned additions=0,heavyCount=0,failures=0;
  bool guideSeen=false;
  const auto guide=jeep ? "m.unit.ms25.jp00" : "i.unit.ms22.rl00";
  for (unsigned tick=1;tick<=40;++tick) {
    Require(RecoveredGameServices_RunFrameAt(start+tick*kTick),"population frame failed");
    const auto before=Continuation();
    // The admission runner observes both simulations independently. The
    // renderer can already have animated the shared model at this boundary.
    const auto sources=BuildLegacyUnitProfiles(context);
    std::set<std::int32_t> active;
    for (const auto& source:sources) if (!source.dead && !source.notCreated) active.insert(source.liveOwner);
    for (const auto old:previous) if (!active.count(old) && !refused.erase(old))
      Require(session.Remove(old),"despawn left a stale owner");
    for (const auto& source:sources) {
      if (!active.count(source.liveOwner) || refused.count(source.liveOwner) || session.Binding(source.liveOwner)) continue;
      try { session.Activate(source); }
      catch (const LegacySpawnFailure& failure) {
        ++failures;
        refused.insert(source.liveOwner);
        double surfaceHeight=0,terrainHeight=0;
        SurfaceId surface=0;
        const auto p=source.modelOrigin;
        session.World().SampleDriveSurface(p.x,p.z,p.y-80,p.y+2,surfaceHeight,&surface);
        SampleTerrainHeight(definition->terrain,p.x,p.z,terrainHeight);
        std::cerr<<"population refused tick="<<tick<<" owner="<<source.key.name<<" attribute="<<source.attribute
            <<" marker="<<source.modelOrigin.x<<','<<source.modelOrigin.y<<','<<source.modelOrigin.z
            <<" status="<<int(failure.status)<<" surface="<<surface<<" surface_y="<<surfaceHeight
            <<" terrain_y="<<terrainHeight<<'\n';
        continue;
      }
      ++additions;
      if (source.attribute=="peop.attr.war_t04") ++heavyCount;
      if (source.key.name==guide) guideSeen=true;
    }
    Require(session.World().UnitCount()+refused.size()==active.size(),"physical roster count differs from live roster");
    previous=std::move(active);
    session.World().Tick();
    Require(before==Continuation(),"admitting the new population changed the live mission");
  }
  Require(!failures && guideSeen && heavyCount==9 && initial==94 && session.World().UnitCount()==(jeep ? 172u : 166u),
      "incomplete physical population after mission start");
  const auto beforeDrive=Continuation();
  CheckRetailHeavyWalker(session,ExtractLegacyUnitProfile(context,{LegacyUnitFamily::People,"r.unit.rb47.1",0}));
  Require(Continuation()==beforeDrive,"heavy walker drive mutated the live mission");
  const auto checkpoint=session.World().Capture();
  const auto last=session.Binding(*previous.rbegin());
  Require(last && session.World().Remove(session.World().Find(last->unit)),"could not stage missing final body");
  bool rejected=false;
  try { session.Publish(Session::m_viewTime); } catch (const std::runtime_error&) { rejected=true; }
  Require(rejected && Continuation()==beforeDrive && session.World().Restore(checkpoint),
      "partial publication changed the Arena after a missing body");
  CheckRetailPublishedPoses(session,context,BuildLegacyUnitProfiles(context),Session::m_viewTime);
  std::cout<<"retail-population PASS initial="<<initial<<" final="<<session.World().UnitCount()
      <<" additions="<<additions<<" heavy_walkers="<<heavyCount<<" guide="<<guide<<'\n';
}

// Let the retail event queue dispatch STARTMOVE on its own fixed frame.
// Sampling either side of that frame distinguishes a delayed departure from
// a hidden actor or an event that never actually activated movement.
unsigned WaitForGuideStart(const LegacyUnitProfile& guide,const LegacyPeopleRoute& route,unsigned expectedDelay) {
  Require(!guide.notCreated && !guide.dead && route.pendingStartTime && !route.moveScheduled &&
      route.startDelay==expectedDelay,"unexpected movement schedule for "+guide.key.name);
  const double start=Session::m_viewTime,departure=*route.pendingStartTime;
  Require(departure>start && departure<=start+route.startDelay,"departure outside guide delay");
  auto& context=*g_super.m_context;
  for (unsigned tick=1;tick<=unsigned(std::ceil(route.startDelay/kTick))+1;++tick) {
    const double now=start+tick*kTick;
    if (now>=departure) {
      const auto before=ReadLegacyPeopleRoute(context,guide.key);
      const auto waiting=ExtractLegacyUnitProfile(context,guide.key);
      Require(before.pendingStartTime==route.pendingStartTime && !before.moveScheduled &&
          !waiting.notCreated && Length(Sub(waiting.subjectOrigin,guide.subjectOrigin))<.001,
          "guide left the marker before STARTMOVE");
    }
    Require(RecoveredGameServices_RunFrameAt(now),"guide waiting frame failed");
    if (now>=departure) {
      const auto after=ReadLegacyPeopleRoute(context,guide.key);
      Require(!after.pendingStartTime && after.moveScheduled,"STARTMOVE did not activate guide movement");
      std::cout<<"guide-start unit="<<guide.key.name<<" delay_s="<<route.startDelay<<" capture_time="<<start
               <<" event_time="<<departure<<" dispatch_frame="<<now<<" wait_ticks="<<tick<<'\n';
      return tick;
    }
  }
  throw std::runtime_error("missing guide departure");
}

struct Course {
  Point3 start{},direction{};
  double floor=0,length=0;
  unsigned candidates=0;
  // Collision course references one immutable imported vertical triangle.
  bool wall=false;
  std::size_t placement=0,triangle=0;
  std::array<Point3,3> wallVertices{};
  Point3 normal{},planePoint{};
};

SpawnRequest Request(const LegacyMovementProfile& profile,Point3 point,Point3 direction,double floor) {
  SpawnRequest request;
  request.body=profile.body;
  request.pose.position=point;
  request.pose.position.y=floor+profile.body.dimensions.x+profile.body.dimensions.y;
  request.pose.rotation=Heading(direction);
  request.supportMinimumY=floor-.08;
  request.supportMaximumY=floor+.08;
  request.maximumSlopeRadians=profile.body.character.slopeRadians;
  request.maximumSupportGap=.02;
  return request;
}

bool FlatFootprint(const WorldDefinition& definition,const LegacyMovementProfile& profile,
                   Point3 point,double floor) {
  const double radius=profile.body.dimensions.x+.04;
  for (const Point3 offset : {Point3{0,0,0},Point3{radius,0,0},Point3{-radius,0,0},
                             Point3{0,0,radius},Point3{0,0,-radius}}) {
    double h=0;
    if (!SampleTerrainHeight(definition.terrain,point.x+offset.x,point.z+offset.z,h) ||
        std::abs(h-floor)>kFlatTolerance) return false;
  }
  return !definition.scene.waterHeight || floor>*definition.scene.waterHeight+.1;
}

bool ClearLine(PhysicsWorld& world,const WorldDefinition& definition,const LegacyMovementProfile& profile,
               Point3 start,Point3 direction,double floor,double length) {
  // Sampled fixture selection, not proof of continuous clearance. Check the
  // exact end and capsule occupancy at no more than .5 m spacing. Terrain
  // footprint probes are also discrete; the subsequent run is checked apart.
  const unsigned steps=static_cast<unsigned>(std::ceil(length/.5));
  for (unsigned i=0;i<=steps;++i) {
    const auto point=Add(start,Scale(direction,length*i/(steps ? steps : 1)));
    if (!FlatFootprint(definition,profile,point,floor)) return false;
  }
  for (unsigned i=0;i<=steps;++i) {
    const auto point=Add(start,Scale(direction,length*i/(steps ? steps : 1)));
    const auto result=world.CheckPlacement(Request(profile,point,direction,floor));
    if (result.status!=SpawnStatus::Created ||
        std::abs(result.pose.position.y-floor-profile.body.dimensions.x-profile.body.dimensions.y)>.05)
      return false;
  }
  return true;
}

Course SelectStrip(PhysicsWorld& world,const WorldDefinition& definition,const LegacyMovementProfile& profile) {
  unsigned candidates=0;
  for (double x=64;x<definition.bounds.maximum.x-64;x+=32)
    for (double z=-64;z>definition.bounds.minimum.z+64;z-=32)
      for (const Point3 direction : {Point3{0,0,1},Point3{1,0,0}}) {
        if (++candidates>kMaximumStripCandidates)
          throw std::runtime_error("bounded flat strip preflight exhausted");
        double floor=0;
        if (!SampleTerrainHeight(definition.terrain,x,z,floor)) continue;
        const Point3 start{x,floor,z};
        if (ClearLine(world,definition,profile,start,direction,floor,kStripLength))
          return {start,direction,floor,kStripLength,candidates};
      }
  throw std::runtime_error("no flat open terrain strip in imported Level");
}

bool InTriangle(Point3 p,const std::array<Point3,3>& vertices) {
  const auto a=Sub(vertices[1],vertices[0]),b=Sub(vertices[2],vertices[0]),v=Sub(p,vertices[0]);
  const double aa=Dot(a,a),bb=Dot(b,b),ab=Dot(a,b),av=Dot(a,v),bv=Dot(b,v);
  const double denominator=aa*bb-ab*ab;
  if (denominator<=1e-12) return false;
  const double u=(bb*av-ab*bv)/denominator,w=(aa*bv-ab*av)/denominator;
  return u>=1e-6 && w>=1e-6 && u+w<=1-1e-6;
}

bool CoversCapsule(const Course& course,const LegacyMovementProfile& profile,Point3 center) {
  const auto tangent=Cross(Point3{0,1,0},course.normal);
  const double halfHeight=profile.body.dimensions.x+profile.body.dimensions.y;
  // A rectangle slightly larger than the capsule guarantees the static
  // triangle covers every possible first-contact point on this approach.
  for (const double y : {-halfHeight+.04,halfHeight+.04})
    for (const double x : {-profile.body.dimensions.x-.1,profile.body.dimensions.x+.1}) {
      auto point=Add(center,Add(Scale(tangent,x),Point3{0,y,0}));
      point=Sub(point,Scale(course.normal,Dot(Sub(point,course.planePoint),course.normal)));
      if (!InTriangle(point,course.wallVertices)) return false;
    }
  return true;
}

Course SelectWall(PhysicsWorld& world,const WorldDefinition& definition,const LegacyMovementProfile& profile) {
  unsigned candidates=0;
  const double approach=(std::max)(10.0,profile.body.character.speed*2+profile.body.dimensions.x);
  for (std::size_t p=0;p<definition.scene.placements.size();++p) {
    const auto& placement=definition.scene.placements[p];
    if (placement.kinematic) continue;
    const auto& mesh=definition.scene.models.at(placement.model).mesh;
    for (std::size_t t=0;t<mesh.triangles.size();++t) {
      const auto indices=mesh.triangles[t];
      const std::array<Point3,3> vertices={TransformPoint(placement,mesh.vertices[indices.a]),
          TransformPoint(placement,mesh.vertices[indices.b]),TransformPoint(placement,mesh.vertices[indices.c])};
      auto normal=Cross(Sub(vertices[1],vertices[0]),Sub(vertices[2],vertices[0]));
      const double norm=Length(normal);
      if (norm<1e-6) continue;
      normal=Scale(normal,1/norm);
      if (std::abs(normal.y)>1e-4) continue;
      const auto centroid=Scale(Add(Add(vertices[0],vertices[1]),vertices[2]),1.0/3);
      for (const double side : {1.0,-1.0}) {
        if (++candidates>kMaximumWallCandidates)
          throw std::runtime_error("bounded imported-wall preflight exhausted");
        Course course;
        course.wall=true; course.placement=p; course.triangle=t; course.wallVertices=vertices;
        course.normal=Scale(normal,side); course.planePoint=centroid; course.candidates=candidates;
        course.direction=Scale(course.normal,-1); course.direction.y=0;
        course.direction=Scale(course.direction,1/Length(course.direction));
        course.start=Add(centroid,Scale(course.direction,-approach)); course.length=approach;
        if (!SampleTerrainHeight(definition.terrain,course.start.x,course.start.z,course.floor)) continue;
        course.start.y=course.floor;
        auto center=centroid; center.y=course.floor+profile.body.dimensions.x+profile.body.dimensions.y;
        if (!CoversCapsule(course,profile,center)) continue;
        if (!ClearLine(world,definition,profile,course.start,course.direction,course.floor,
                       approach-profile.body.dimensions.x-.15)) continue;
        // A floor exists but the actual wall forbids occupancy at its plane.
        if (world.CheckPlacement(Request(profile,center,course.direction,course.floor)).status!=SpawnStatus::Occupied)
          continue;
        return course;
      }
    }
  }
  throw std::runtime_error("no imported vertical wall with a flat capsule approach");
}

void CheckRoundtrip(const LegacyUnitProfile& source,const LegacyMovementProfile& profile) {
  auto check=[&](const LegacyUnitProfile& input,const std::string& orientation) {
    const auto pose=PhysicsPoseForLegacyModel(input,profile.modelCOM);
    const auto model=LegacyModelPlacement(pose,profile.modelCOM);
    const std::array<Point3,4> columns={input.modelRight,input.modelUp,input.modelBack,input.modelOrigin};
    double maximumError=0;
    for (unsigned column=0;column<4;++column) {
      const Point3 actual{model.transform[0][column],model.transform[1][column],model.transform[2][column]};
      const double error=Length(Sub(actual,columns[column]));
      maximumError=(std::max)(maximumError,error);
    }
    const auto& q=pose.rotation;
    std::cout << "roundtrip profile=" << profile.name << " orientation=" << orientation
              << " max_error=" << maximumError << " q=" << q.x << ',' << q.y << ',' << q.z << ',' << q.w << '\n';
    Require(maximumError<1e-7,"model/COM roundtrip changed source transform");
    const auto physicalForward=TransformPoint(LegacyModelPlacement(pose,{0,0,0}),{0,0,-1});
    Require(Length(Sub(Sub(physicalForward,pose.position),input.forward))<1e-7,"model forward mapping changed direction");
  };
  check(source,"source");
  for (unsigned cardinal=0;cardinal<4;++cardinal) {
    auto input=source;
    const double yaw=cardinal*3.14159265358979323846*.5;
    input.modelRight={std::cos(yaw),0,-std::sin(yaw)};
    input.modelUp={0,1,0}; input.modelBack={std::sin(yaw),0,std::cos(yaw)};
    input.forward=Scale(input.modelBack,-1);
    check(input,"cardinal"+std::to_string(cardinal));
  }
}

struct Trace {
  std::ofstream output;
  const LegacyTerrain& terrain;
  Trace(const std::filesystem::path& path,const LegacyTerrain& terrainSource)
      : output(path,std::ios::trunc),terrain(terrainSource) {
    Require(bool(output),"cannot open requested trace CSV");
    output << "profile,phase,tick,phase_tick,x,y,z,owner_vx,owner_vy,owner_vz,"
              "qx,qy,qz,qw,command_x,command_z,wall_distance,floor_gap,measured_vx,measured_vy,measured_vz\n"
           << std::setprecision(17);
  }
  double FloorGap(const LegacyMovementProfile& profile,const BodyState& state) const {
    double floor=0;
    Require(SampleTerrainHeight(terrain,state.pose.position.x,state.pose.position.z,floor),
        "lab body left independently sampled terrain");
    return state.pose.position.y-profile.body.dimensions.x-profile.body.dimensions.y-floor;
  }
  void Write(const LegacyMovementProfile& profile,const char* phase,unsigned phaseTick,
             const PhysicsWorld& world,const BodyState& state,Point3 intent,const Course& course,double floorGap,
             std::optional<Point3> measuredVelocity=std::nullopt) {
    const auto& p=state.pose.position; const auto& v=state.linearVelocity; const auto& q=state.pose.rotation;
    output << profile.name << ',' << phase << ',' << world.TickNumber() << ',' << phaseTick << ','
           << p.x << ',' << p.y << ',' << p.z << ',' << v.x << ',' << v.y << ',' << v.z << ','
           << q.x << ',' << q.y << ',' << q.z << ',' << q.w << ',' << intent.x << ',' << intent.z << ',';
    if (course.wall) output << Dot(Sub(p,course.planePoint),course.normal);
    output << ',' << floorGap << ',';
    if (measuredVelocity)
      output << measuredVelocity->x << ',' << measuredVelocity->y << ',' << measuredVelocity->z;
    else output << ",,"; // Spawn has no preceding motion interval.
    output << '\n';
    Require(bool(output),"trace CSV write failed");
  }
};

BodyState Read(const PhysicsWorld& world,UnitId id) {
  BodyState state;
  Require(world.Read(world.Find(id),state),"lab copy disappeared");
  for (const double value : {state.pose.position.x,state.pose.position.y,state.pose.position.z,
      state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z,
      state.pose.rotation.x,state.pose.rotation.y,state.pose.rotation.z,state.pose.rotation.w})
    Require(std::isfinite(value),"nonfinite lab body state");
  return state;
}

struct TickMeasurement { BodyState state; Point3 measuredVelocity; };
TickMeasurement Tick(PhysicsWorld& world,const LegacyMovementProfile& profile,const Course& course,
                     Point3 intent,const char* phase,unsigned tick,Trace& trace) {
  const auto before=Read(world,profile.body.unit);
  Require(world.MoveCharacter(world.Find(profile.body.unit),intent),"character intent rejected");
  world.Tick();
  const auto after=Read(world,profile.body.unit);
  // CharacterVirtual retains its requested velocity against a blocking wall.
  // Measure this tick locally, including the first tick after native restore;
  // never difference unrelated CSV rows across a spawn/restore boundary.
  const auto measuredVelocity=Scale(Sub(after.pose.position,before.pose.position),1/kTick);
  const double floorGap=trace.FloorGap(profile,after);
  trace.Write(profile,phase,tick,world,after,intent,course,floorGap,measuredVelocity);
  Require(Length(Sub(after.linearVelocity,measuredVelocity))<=1e-9,
      "published character velocity differs from independently measured tick displacement");
  Require(Length(Sub(after.pose.position,before.pose.position))<=profile.body.character.speed*kTick+.04,
      "body exceeded nonteleport displacement bound");
  Require(floorGap>=-PenetrationEpsilon(profile) && floorGap<=.05,
      "body exceeded independent terrain penetration/support-gap bound");
  Require(std::abs(after.pose.position.y-course.floor-profile.body.dimensions.x-profile.body.dimensions.y)<.08,
      "body left the selected nearly-flat vertical region");
  const Point3 lateral{course.direction.z,0,-course.direction.x};
  Require(std::abs(Dot(Sub(after.pose.position,course.start),lateral))<.15,"body left frozen straight corridor");
  return {after,measuredVelocity};
}

void Spawn(PhysicsWorld& world,const LegacyMovementProfile& profile,const Course& course) {
  const auto result=world.Spawn(Request(profile,course.start,course.direction,course.floor));
  Require(result.status==SpawnStatus::Created,"preselected lab copy spawn failed");
  const auto state=Read(world,profile.body.unit);
  Require(Horizontal(Sub(state.pose.position,course.start))<1e-6,"ground placement changed horizontal start");
  Require(std::abs(state.pose.position.y-course.floor-profile.body.dimensions.x-profile.body.dimensions.y)<.05,
      "ground placement did not align capsule foot");
}

void Straight(PhysicsWorld& world,const LegacyMovementProfile& profile,const Course& course,Trace& trace) {
  Spawn(world,profile,course);
  const auto initial=Read(world,profile.body.unit);
  trace.Write(profile,"straight_spawn",0,world,initial,{0,0,0},course,trace.FloorGap(profile,initial));
  const auto checkpoint=world.Capture();
  auto run=[&](bool replay) {
    const double speed=profile.body.character.speed;
    const bool soldier=profile.body.profile==1001;
    for (unsigned tick=1;tick<=80;++tick) {
      const auto measured=Tick(world,profile,course,Scale(course.direction,speed),replay ? "drive_replay" : "drive",tick,trace);
      if (tick==(soldier ? 20u : 40u))
        // Both deadlines follow completion of the acceleration ramp, so the
        // full-tick average must already match terminal speed. No a*dt slack.
        Require(std::abs(Dot(measured.measuredVelocity,course.direction)-speed)<=(soldier ? .1 : .4),
            "real capsule missed fixed acceleration target");
    }
    const auto driven=Read(world,profile.body.unit);
    const double progress=Dot(Sub(driven.pose.position,course.start),course.direction);
    Require(progress>speed*(2-speed/profile.body.character.acceleration),"insufficient straight progress");
    for (unsigned tick=1;tick<=40;++tick) {
      const auto measured=Tick(world,profile,course,{0,0,0},replay ? "stop_replay" : "stop",tick,trace);
      if (tick==(soldier ? 14u : 32u))
        Require(Horizontal(measured.measuredVelocity)<=(soldier ? .05 : .1),
            "real capsule missed fixed braking target");
    }
    const auto stopped=Read(world,profile.body.unit);
    Require(Dot(Sub(stopped.pose.position,course.start),course.direction)<course.length-2,
        "movement escaped preflight strip");
    // Equal constant acceleration/deceleration cancel the ramp's lost distance
    // with stopping distance: after a complete stop, expected progress is V*T.
    // This independently bounds the actual terminal position as well as speed.
    const double expectedDistance=speed*80*kTick;
    const double terminalError=std::abs(Dot(Sub(stopped.pose.position,initial.pose.position),course.direction)-expectedDistance);
    Require(terminalError<=PenetrationEpsilon(profile),"straight terminal position differs from acceleration/braking expectation");
  };
  run(false);
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"straight checkpoint restore rejected");
  run(true);
  Require(world.SamePhysicalState(expected),"straight native replay differs after restore");
  Require(world.Remove(world.Find(profile.body.unit)),"lab straight copy cleanup failed");
}

void Collision(PhysicsWorld& world,const LegacyMovementProfile& profile,const Course& course,Trace& trace) {
  Spawn(world,profile,course);
  const auto initial=Read(world,profile.body.unit);
  trace.Write(profile,"wall_spawn",0,world,initial,{0,0,0},course,trace.FloorGap(profile,initial));
  const auto checkpoint=world.Capture();
  auto run=[&](bool replay) {
    const double speed=profile.body.character.speed;
    const auto ticks=static_cast<unsigned>(std::ceil((course.length/speed+3)/kTick));
    unsigned consecutiveBlockedTicks=0;
    for (unsigned tick=1;tick<=ticks;++tick) {
      const auto measured=Tick(world,profile,course,Scale(course.direction,speed),replay ? "wall_replay" : "wall",tick,trace);
      const auto& state=measured.state;
      const double distance=Dot(Sub(state.pose.position,course.planePoint),course.normal);
      Require(distance>=profile.body.dimensions.x-PenetrationEpsilon(profile),"capsule crossed imported wall plane");
      if (distance<profile.body.dimensions.x+.08 && Horizontal(measured.measuredVelocity)<.15)
        ++consecutiveBlockedTicks;
      else consecutiveBlockedTicks=0;
    }
    Require(consecutiveBlockedTicks>=40,"imported wall did not continuously block powered capsule for the final second");
    Require(CoversCapsule(course,profile,Read(world,profile.body.unit).pose.position),
        "capsule reached an unproved triangle edge");
  };
  run(false);
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"wall checkpoint restore rejected");
  run(true);
  Require(world.SamePhysicalState(expected),"wall native replay differs after restore");
}

void PrintCourse(const char* name,const char* phase,const Course& course) {
  std::cout << "fixture profile=" << name << " phase=" << phase << " start="; PrintPoint(course.start);
  std::cout << " direction="; PrintPoint(course.direction);
  std::cout << " floor=" << course.floor << " length=" << course.length << " preflight_candidates=" << course.candidates;
  if (course.wall) {
    std::cout << " placement=" << course.placement << " triangle=" << course.triangle << " normal="; PrintPoint(course.normal);
    std::cout << " wall_a="; PrintPoint(course.wallVertices[0]);
    std::cout << " wall_b="; PrintPoint(course.wallVertices[1]);
    std::cout << " wall_c="; PrintPoint(course.wallVertices[2]);
  }
  std::cout << '\n';
}
void DriveGuideDrums(PhysicsWorld& world,const LegacyUnitProfile& guide,UnitId id,Point3 com) {
  const auto route=ReadLegacyPeopleRoute(*g_super.m_context,guide.key);
  Require(route.nodes.size()==15 && route.previous==0 && route.next==1,"unexpected S22 route");
  auto direction=Sub(route.nodes[1],route.nodes[0]);
  direction.y=0;
  const double length=Length(direction);
  direction=Scale(direction,1/length);
  Require(length>20 && Dot(direction,guide.forward)>.99,"invalid S22 initial heading");
  BodyDefinition body;
  Require(world.ReadDefinition(world.Find(id),body) && body.motion==MotionKind::Drum && body.drum.speed==6 &&
      body.drum.turnRate==.5,"S22 drive profile differs from the script");
  const auto observe=[&]() {
    BodyState state;
    Require(world.Read(world.Find(id),state),"lost physical S22 guide");
    const auto model=LegacyModelPlacement(state.pose,com);
    const auto p=TransformPoint(model,{0,0,0});
    const auto dx=p.x-route.nodes[0].x,dz=p.z-route.nodes[0].z;
    Require(std::abs(dx*direction.z-dz*direction.x)<1 && model.transform[1][1]>.9,
        "S22 left the initial straight or tipped");
    return std::pair<double,double>{dx*direction.x+dz*direction.z,Horizontal(state.linearVelocity)};
  };
  const auto start=world.Capture();
  std::optional<WorldSnapshot> moving;
  auto finish=[&](bool record) {
    const auto vehicle=world.Find(id);
    auto previous=observe().first;
    for (unsigned step=0;step<320;++step) {
      const auto [along,speed]=observe();
      Require(along>=previous-.02 && along-previous<=body.drum.speed*kTick*1.25,"unbounded S22 drive");
      if (record && !moving && along>length/2 && speed>4) moving=world.Capture();
      if (along>=length-1.6) {
        Require(world.Drive(vehicle,0,0),"S22 brake refused");
        for (unsigned i=0;i<60;++i) world.Tick();
        const auto [stopped,restSpeed]=observe();
        Require(std::abs(stopped-length)<2 && restSpeed<.1,"S22 did not stop at its first route point");
        if (record) std::cout<<"roller-drive source_speed="<<body.drum.speed<<" segment_m="<<length
            <<" stopped_m="<<stopped<<" final_speed="<<restSpeed<<'\n';
        return;
      }
      previous=along;
      world.Tick();
    }
    throw std::runtime_error("S22 failed to reach its first route point");
  };
  Require(world.Drive(world.Find(id),body.drum.speed,0),"S22 drive refused");
  finish(true);
  const auto end=world.Capture();
  Require(moving && world.Remove(world.Find(id)) && world.Restore(*moving),"S22 moving restore failed");
  finish(false); // The restored intent alone must drive the remaining distance.
  Require(world.SamePhysicalState(end),"S22 drive restore diverged");
  Require(world.Restore(start) && world.Drive(world.Find(id),body.drum.speed,0),"S22 replay start failed");
  finish(false);
  Require(world.SamePhysicalState(end),"S22 drive replay diverged");
  std::cout<<"retail-roller-drive PASS route="<<route.name<<" first_segment=1 replay=exact moving_resume=exact\n";
}
void CheckMissionSpawn(const std::shared_ptr<const WorldDefinition>& definition,
    const std::vector<LegacyUnitProfile>& sources,bool drive,const LegacyPeopleRoute* patrol=nullptr,unsigned wait=0) {
  PhysicsWorld world(definition);
  const LegacyUnitProfile* guideSource=nullptr;
  UnitId guideId=0;
  Point3 guideCom{};
  unsigned guides=0,parked=0;
  for (const auto& source:sources) {
    if (source.model!="sk.peop.vhl_roll" && source.model!="sk.taxi.vhl_roll") continue;
    const bool guide=source.key.family==LegacyUnitFamily::People;
    if (guide) {
      Require(source.key.name=="i.unit.ms22.rl00" && !source.notCreated,"expected visible S22 guide");
      ++guides;
    } else ++parked;
    const auto profile=PrepareLegacyRollerPlacement(*g_super.m_context,source,1+guides+parked);
    if (guide) { guideSource=&source; guideId=profile.body.unit; guideCom=profile.modelCOM; }
    const auto request=GroundSpawnForLegacyModel(source,profile,source.modelOrigin.y-3,source.modelOrigin.y+.25);
    const auto placement=world.CheckPlacement(request);
    Require(placement.status==SpawnStatus::Created,"ground placement refused "+source.key.name+
        " status="+std::to_string(int(placement.status)));
    const auto spawn=world.Spawn(request);
    Require(spawn.status==SpawnStatus::Created && spawn.surface==placement.surface,"spawn disagrees with preflight");
    BodyState state;
    Require(world.Read(spawn.body,state),"spawned machine missing");
    const auto pose=LegacyModelPlacement(state.pose,profile.modelCOM);
    const auto origin=TransformPoint(pose,{0,0,0});
    double worstGap=0;
    for (double x:{-1.,0.,1.}) for (bool front:{false,true}) {
      const auto foot=TransformPoint(pose,{x*(front ? 1. : 2.),0,front ? -4.25 : 2.8});
      double floor=0;
      Require(SampleTerrainHeight(definition->terrain,foot.x,foot.z,floor),"drum outside retail terrain");
      worstGap=(std::max)(worstGap,std::abs(foot.y-floor));
    }
    Require(worstGap<.005,"retail drum clearance exceeds 5 mm");
    if (guide) Require(std::abs(source.modelOrigin.y-origin.y-2)<.005,"expected authored two-metre offset");
    auto duplicate=request;
    duplicate.body.unit+=1000;
    Require(world.Spawn(duplicate).status==SpawnStatus::Occupied,"overlapping machine accepted");
    auto miss=request;
    miss.supportMinimumY=source.modelOrigin.y+1;
    miss.supportMaximumY=source.modelOrigin.y+2;
    Require(world.CheckPlacement(miss).status==SpawnStatus::NoSupport,"missing support accepted");
    std::cout << "retail-drum unit=" << source.key.name << " occurrence=" << source.key.occurrence
              << " authored_y=" << source.modelOrigin.y << " accepted_y=" << origin.y
              << " max_drum_gap_m=" << worstGap << " surface=" << spawn.surface << '\n';
  }
  Require(guides==1 && parked==3,"mission Roller roster differs");
  const auto initial=world.Capture();
  std::vector<Point3> starts;
  for (UnitId id=2;id<=1+guides+parked;++id) {
    BodyState state;
    Require(world.Read(world.Find(id),state),"resting machine missing");
    starts.push_back(state.pose.position);
  }
  const auto settle=[&] {
    for (unsigned i=0;i<80;++i) {
      world.Tick();
      for (unsigned j=0;j<starts.size();++j) {
        BodyState state;
        Require(world.Read(world.Find(2+j),state) && Length(Sub(starts[j],state.pose.position))<.02,
            "released Roller moved more than 2 cm at rest");
      }
    }
  };
  settle();
  const auto expected=world.Capture();
  Require(world.Restore(initial),"mission spawn restore failed");
  settle();
  Require(world.SamePhysicalState(expected),"mission spawn replay diverged");
  if (drive) {
    Require(guideSource!=nullptr,"S22 mission guide unavailable");
    DriveGuideDrums(world,*guideSource,guideId,guideCom);
  }
  if (patrol) {
    Require(world.Restore(initial),"S22 pre-departure restore failed");
    CheckRetailRollerPatrol(world,definition,guideId,guideCom,*patrol,wait);
  }
}
void CheckJeepSpawn(const std::shared_ptr<const WorldDefinition>& definition,
    const std::vector<LegacyUnitProfile>& sources) {
  const auto guide=std::find_if(sources.begin(),sources.end(),[](const auto& p) {
    return p.key.name=="m.unit.ms25.jp00";
  });
  Require(guide!=sources.end() && !guide->notCreated,"expected active S25 guide");
  const auto profile=PrepareLegacyJeepPlacement(*g_super.m_context,*guide,1);
  PhysicsWorld world(definition);
  const auto request=GroundSpawnForLegacyModel(*guide,profile,guide->modelOrigin.y-3,guide->modelOrigin.y+.25);
  const auto spawned=world.Spawn(request);
  Require(spawned.status==SpawnStatus::Created,"S25 Jeep placement status "+std::to_string(int(spawned.status)));
  BodyState state;
  Require(world.Read(spawned.body,state),"S25 Jeep body missing");
  const auto start=state.pose.position;
  const auto model=LegacyModelPlacement(state.pose,profile.modelCOM);
  const auto origin=TransformPoint(model,{0,0,0});
  double maxGap=0;
  for (const auto& axle:profile.body.chassis.axles) for (double side:{-1.,1.}) {
    const auto bottom=TransformPoint(model,{side*axle.attachment.x,0,profile.modelCOM.z-axle.attachment.z});
    double height=0;
    Require(SampleTerrainHeight(definition->terrain,bottom.x,bottom.z,height),"Jeep tyre outside terrain");
    maxGap=(std::max)(maxGap,std::abs(bottom.y-height));
  }
  Require(maxGap<.005 && std::abs(guide->modelOrigin.y-origin.y-2)<.005,"S25 visual rest tyres off terrain");
  SpawnRequest probe;
  probe.mode=SpawnMode::Airborne;
  probe.body.unit=2;
  probe.body.dimensions={.04,.04,.04};
  probe.pose.position=TransformPoint(model,{0,4.1,1.48});
  Require(world.CheckPlacement(probe).status==SpawnStatus::Occupied,"Jeep turret has no collision");
  probe.pose.position=TransformPoint(model,{.75,4.1,1.48});
  Require(world.CheckPlacement(probe).status==SpawnStatus::Created,"Jeep turret is a full hull-width box");
  probe.pose.position=TransformPoint(model,{1.31,.83,1.62});
  Require(world.CheckPlacement(probe).status==SpawnStatus::Occupied,"Jeep tyre has no collision at spawn");
  const auto initial=world.Capture();
  const auto run=[&] {
    const auto body=world.Find(1);
    for (unsigned tick=0;tick<80;++tick) {
      world.Tick();
      Require(world.Read(body,state) && Length(Sub(state.pose.position,start))<.02,"S25 Jeep drifts at rest");
      std::vector<WheelState> wheels;
      Require(world.ReadWheels(body,wheels) && wheels.size()==4 &&
          std::all_of(wheels.begin(),wheels.end(),[](const auto& w){return w.contact;}),
          "S25 Jeep missing resting wheel contact");
    }
    Require(world.Drive(body,5,0),"S25 Jeep drive intent refused");
    for (unsigned tick=0;tick<100;++tick) world.Tick();
    Require(world.Read(body,state),"S25 Jeep lost after drive");
    const auto travel=Sub(state.pose.position,start);
    Require(Dot(travel,guide->forward)>7,"S25 Jeep failed to leave its actual marker under power");
    return Dot(travel,guide->forward);
  };
  const double distance=run();
  const auto end=world.Capture();
  Require(world.Restore(initial),"S25 Jeep spawn restore failed");
  run();
  Require(world.SamePhysicalState(end),"S25 Jeep replay diverged");
  std::cout<<"retail-jeep-spawn PASS authored_y="<<guide->modelOrigin.y<<" accepted_y="<<origin.y
           <<" max_tyre_gap_m="<<maxGap<<" forward_m="<<distance<<" rest_ticks=80 drive_ticks=100 replay=exact\n";
}
struct PatrolCourse {
  const char* mode;
  const char* label;
  const char* actor;
  const char* motionSource;
  std::size_t nodes;
  unsigned tickLimit;
  bool air;
  unsigned occurrence=0;
  const char* center=nullptr;
  const char* project=nullptr;
  bool shallowSegment=false;
  bool closeLoop=false;
};
constexpr std::array<PatrolCourse,27> patrolCourses{{
    {"--runtime-deck-patrol","03N joined road slabs","r.unit.rb51.1","People.ON_OBJ",25,18000,false},
    {"--runtime-courtyard-patrol","03N courtyard","r.unit.rb50","People.ON_OBJ",11,16000,false},
    {"--runtime-actek-escort","04D Actek escort","A.Unit.pm0","People.ON_OBJ",38,30000,false,0,"A.Recr0","ProjectG0"},
    {"--runtime-actek-submarine-patrol","G0 submarine","C.Unit.0G.sm0","People.ON_WATER",32,50000,false,0,"A.Recr0","ProjectG0",false,true},
    {"--runtime-biped-slope-patrol","03N biped hillside","r.unit.rb07","People.ON_OBJ",14,7000,false},
    {"--runtime-rubble-patrol","03N rubble passage","r.unit.rb21","People.ON_OBJ",15,10000,false},
    {"--runtime-robot-third-patrol","03N two-legged robot","r.unit.rb24","People.ON_OBJ",24,16000,false},
    {"--runtime-four-legged-wall","03N confined robot","r.unit.rb37.1","People.ON_OBJ",56,32000,false},
    {"--runtime-oncoming-patrol","03N oncoming robot","r.unit.rb38.1","People.ON_OBJ",62,32000,false},
    {"--runtime-four-legged-corner","03N robot corner","r.unit.rb45.1","People.ON_OBJ",6,3000,false},
    {"--runtime-four-legged-patrol","03N four-legged robot","r.unit.rb45.1","People.ON_OBJ",38,24000,false},
    {"--runtime-king-patrol","king","k.unit.ma20.00","People.ON_OBJ",15,16000,false,0,"Magician.Recruit.0","ProjectDSCM"},
    {"--runtime-crystal-guide","crystal","E.Unit.01G.prov1","People.NO_LAND",21,18000,true,0,"Our.Recruit.0","Miss_Part1"},
    {"--runtime-submarine-shoal","submarine-shoal","Peop.Auto","People.ON_WATER",7,18000,false,61,nullptr,nullptr,true},
    {"--runtime-dragonfly-patrol","dragonfly","r.unit.ma30.df01","People.NO_LAND",9,9000,true,0,"Civilians.Recruit.0","ProjectA30"},
    {"--runtime-turtle-patrol","turtle","r.unit.ma30.tr02","People.ON_WATER",9,14000,false,0,"Civilians.Recruit.0","ProjectA30"},
    {"--runtime-wagon-patrol","wagon","Train.00","People.NO_LAND",157,90000,true},
    {"--runtime-island-walk","islander","Peop.Auto","People.ON_OBJ",12,10000,false,56},
    {"--runtime-submarine-patrol","submarine","Peop.Auto","People.ON_WATER",204,145000,false,61},
    {"--runtime-lorry-patrol","lorry","Peop.Auto","People.ON_OBJ",37,19000,false,19},
    {"--runtime-river-road-patrol","04D river road","Peop.Auto","People.ON_OBJ",52,42000,false,6},
    {"--runtime-knight-patrol","knight","MP.42","People.ON_OBJ",7,6000,false},
    {"--runtime-air-patrol","air","E.Unit.05G.fly4","People.NO_LAND",19,7200,true},
    {"--runtime-walker-patrol","walker","E.Unit.01G.robt0","People.ON_OBJ",4,2000,false},
    {"--runtime-crawler-patrol","crawler","E.Unit.1G.msl0","People.ON_LAND",5,4800,false},
    {"--runtime-ring-crawler-patrol","ring crawler","E.Unit.1G.cpil1","People.ON_LAND",40,24000,false},
    {"--runtime-ship-patrol","ship","k.unit.mdef.sh00","People.ON_WATER",50,40000,false}
}};
void CheckPatrol(SimulationContext& context,const PatrolCourse& course,const std::filesystem::path& directory,
    const std::filesystem::path& previewFile,bool movementOnly,const LegacyBodyTemplates& profiles) {
  if (course.center) StageMission(course.center,course.project);
  const LegacyUnitKey key{LegacyUnitFamily::People,course.actor,course.occurrence};
  const auto source=ExtractLegacyUnitProfile(context,key);
  const auto route=ReadLegacyPeopleRoute(context,key);
  Require(source.motionSource==course.motionSource && route.nodes.size()==course.nodes && route.previous==0,"expected the original patrol");
  if (course.closeLoop) Require(route.repeatFrom==0u,"expected the original return to the first marker");
  const KR_ObjectID id(source.liveOwner,source.liveSlot);
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  Point3 previous=source.subjectOrigin;
  int last=0;
  bool observed=false;
  double lastTrim=0,transitionStart=0,deepest=0;
  const auto& profile=profiles.at(source.attribute).movement;
  const auto com=profile.modelCOM;
  const bool dryRoad=profile.body.motion==MotionKind::Wheeled && !profile.body.swim.enabled;
  const bool checkFooting=dryRoad || profile.body.chassis.articulatedPads;
  const auto& world=movement.PhysicsSession().World();
  const auto water=world.Definition()->scene.waterHeight;
  double minimumUp=1;
  unsigned airborne=0,longestAirborne=0;
  const bool traceFeet=std::getenv("RR2NW_FOOT_TRACE")!=nullptr;
  const bool traceTraffic=std::getenv("RR2NW_TRAFFIC_TRACE")!=nullptr;
  std::vector<WheelState> feet;
  const double subjectOffset=source.modelOrigin.y-source.subjectOrigin.y;
  Point3 lastMovingPosition=previous;
  unsigned lastMovingTick=0;
  double nearestWingMarker=std::numeric_limits<double>::infinity();
  double minimumWingUp=1;
  const auto preview=[&] {
    if (previewFile.empty()) return;
    const auto terrain=LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    CaptureGuideView(ExtractLegacyUnitProfile(context,key),previewFile,false,&terrain);
  };
  for (unsigned tick=1;tick<=course.tickLimit;++tick) {
    if (movementOnly && last>0) movement.Tick(movement.NextTickTime());
    else if (!RecoveredGameServices_RunScheduledPresentation(kTick)) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    if (!movement.Owns(id)) {
      if (observed) {
        const auto* person=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
        std::ostringstream reason;
        reason<<course.label<<" lost its body at tick "<<tick<<" after node "<<last;
        if (person) reason<<" health="<<person->m_damage<<" kill_state="<<person->m_killed;
        throw std::runtime_error(reason.str());
      }
      continue;
    }
    auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
    BodyHandle body; BodyState state;
    Require(actor && movement.ReadBody(id,body,state),"patrol lost its native body");
    if (course.air && (profile.body.flight.liftingRotor || profile.body.motion==MotionKind::Plane)) {
      BodyContacts contacts;
      Require(movement.ReadContacts(id,contacts),"airborne patrol lost contact telemetry");
      if (!contacts.surfaces.empty() || !contacts.units.empty()) {
        std::ostringstream error;
        error<<"air patrol contact at tick "<<tick<<" on leg "<<last<<" towards "<<actor->m_curNode
             <<" position="<<state.pose.position.x<<','<<state.pose.position.y<<','<<state.pose.position.z
             <<" speed="<<Length(state.linearVelocity)<<" surface="<<(contacts.surfaces.empty()?0:contacts.surfaces.front())
             <<" unit="<<(contacts.units.empty()?0:contacts.units.front());
        throw std::runtime_error(error.str());
      }
    }
    if (traceTraffic && !observed) {
      for (const auto& unit:BuildLegacyUnitProfiles(context)) {
        BodyHandle bound; BodyState at;
        if (!movement.ReadBody(KR_ObjectID(unit.liveOwner,unit.liveSlot),bound,at)) continue;
        std::cout<<"traffic-body unit="<<bound.unit<<" actor="<<unit.key.name<<" attribute="<<unit.attribute<<" position=";
        PrintPoint(at.pose.position);
        std::cout<<'\n';
      }
    }
    if (traceTraffic && tick%400==0) {
      for (const auto& other:movement.ObserveRoutes()) {
        if (Length(Sub(other.center,state.pose.position))>30) continue;
        std::cout<<"patrol-traffic tick="<<tick<<" actor="<<context.searchObject(other.owner)<<" unit="<<other.unit
            <<" node="<<other.next<<" position=";
        PrintPoint(other.center);
        std::cout<<" blocked="<<other.blocked<<" by="<<other.blocker<<" yielding="<<other.yielding<<'\n';
      }
    }
    const bool inspectFeet=traceFeet && tick%5==0;
    if (checkFooting) {
      Require(world.ReadWheels(body,feet),"patrol lost ground contact telemetry");
      minimumUp=(std::min)(minimumUp,RotateVector(state.pose.rotation,{0,1,0}).y);
      airborne=std::any_of(feet.begin(),feet.end(),[](const auto& foot){return foot.bearing;}) ? 0 : airborne+1;
      longestAirborne=(std::max)(longestAirborne,airborne);
      if (minimumUp<=.5 || (dryRoad && water && state.pose.position.y<*water)) {
        std::ostringstream failure;
        failure<<course.label<<" lost ground footing on the way to node "<<actor->m_curNode
               <<" at tick "<<tick<<" up_y="<<minimumUp<<" body_y="<<state.pose.position.y;
        throw std::runtime_error(failure.str());
      }
    }
    if (inspectFeet && (checkFooting || world.ReadWheels(body,feet))) {
      const auto up=RotateVector(state.pose.rotation,{0,1,0});
      std::cout<<"foot-trace tick="<<tick<<" previous="<<last<<" center="; PrintPoint(state.pose.position);
      std::cout<<" up="; PrintPoint(up);
      std::cout<<" velocity="; PrintPoint(state.linearVelocity);
      std::cout<<" health="<<actor->m_damage;
      std::cout<<" minimum_floor_up="<<std::cos(profile.body.chassis.slopeRadians);
      for (const auto& foot:feet) {
        std::cout<<" foot="<<foot.surface<<','<<foot.bearing<<','<<foot.contactPoint.y<<','<<foot.suspensionLength<<','<<foot.steering<<','<<foot.angularVelocity;
        if (foot.contact) {
          std::cout<<" contact="; PrintPoint(foot.contactPoint);
          std::cout<<" normal="; PrintPoint(foot.contactNormal);
          std::cout<<" terrain="<<world.IsTerrainSurface(foot.surface);
        }
      }
      std::cout<<'\n';
    }
    const auto v=actor->getPosition();
    const Point3 p{v.x,v.y,v.z};
    if (profile.body.motion==MotionKind::Plane && course.air) {
      minimumWingUp=(std::min)(minimumWingUp,RotateVector(state.pose.rotation,{0,1,0}).y);
      if (!observed || (std::getenv("RR2NW_WING_TRACE") && tick%40==0)) {
        std::cout<<"wing tick="<<tick<<" node="<<actor->m_curNode<<" position="; PrintPoint(p);
        std::cout<<" velocity="; PrintPoint(state.linearVelocity);
        std::cout<<" heading="; PrintPoint(RotateVector(state.pose.rotation,{0,0,1}));
        std::cout<<std::endl;
      }
      const auto goal=route.nodes.at(actor->m_curNode);
      const double distance=Length(Sub(p,goal));
      if (actor->m_previousRouteNode!=last) nearestWingMarker=distance;
      nearestWingMarker=(std::min)(nearestWingMarker,distance);
      if (nearestWingMarker<profile.body.flight.speed && distance>nearestWingMarker+profile.body.flight.speed*2)
        throw std::runtime_error("plane flew past node "+std::to_string(actor->m_curNode)+
            " closest_m="+std::to_string(nearestWingMarker)+" speed_mps="+std::to_string(Length(state.linearVelocity)));
    }
    if (!observed && profile.body.motion==MotionKind::Character) {
      CharacterSupport foot;
      Require(world.ReadCharacterSupport(body,foot) && foot.grounded,"walking patrol started without physical support");
      std::cout<<course.label<<" spawn foot_y="<<foot.point.y<<" surface="<<foot.surface
          <<" marker_y="<<route.nodes.front().y<<std::endl;
      const auto center=state.pose.position;
      double ground=0;
      if (source.motionSource=="People.ON_OBJ" && world.SampleWalkingFloor(center.x,center.z,world.WorldBounds().minimum.y,
          route.nodes.front().y+profile.body.character.stepUp,profile.body.character.slopeRadians,ground)) {
        const double acrossFoot=profile.body.dimensions.x*std::tan(profile.body.character.slopeRadians);
        Require(std::abs(foot.point.y-ground)<=acrossFoot+.05,"walking patrol spawned on a different floor from its first marker");
      }
    }
    if (profile.fixedGuideway) {
      if (Length(Sub(p,lastMovingPosition))>.25) { lastMovingPosition=p; lastMovingTick=tick; }
      if (tick-lastMovingTick>2400) {
        BodyContacts contacts;
        Require(movement.ReadContacts(id,contacts),"wagon lost contact telemetry");
        std::cout<<"guideway stopped at tick "<<tick;
        PrintGuidewayPose(state);
        std::cout<<" surfaces";
        for (const auto surface:contacts.surfaces) std::cout<<' '<<surface;
        std::cout<<" units";
        for (const auto unit:contacts.units) std::cout<<' '<<unit;
        std::cout<<std::endl;
        break;
      }
    }
    if (observed || course.air) Require(Length(Sub(p,previous))<(course.air ? 1.1 : .5),"patrol position jumped");
    const auto model=LegacyModelPlacement(state.pose,com);
    const Point3 published{model.transform[0][3],model.transform[1][3]-subjectOffset,model.transform[2][3]};
    Require(Length(Sub(published,p))<.001,"patrol publication diverged from its body");
    if (profile.body.motion==MotionKind::Boat) {
      BoatTrim trim;
      Require(movement.ReadBoatTrim(id,trim),"ship lost its trim telemetry");
      const double depth=ZAV_Scene()->GetTerrain()->Waterline()-p.y;
      if (trim.target!=lastTrim) { lastTrim=trim.target; transitionStart=trim.immersion; }
      if (std::abs(trim.immersion-trim.target)<.10) transitionStart=trim.target;
      deepest=(std::max)(deepest,depth);
      const double up=RotateVector(state.pose.rotation,{0,1,0}).y;
      if (depth<(std::min)(transitionStart,lastTrim)-.25 || depth>(std::max)(transitionStart,lastTrim)+.25 || up<=.98) {
        BodyContacts contacts;
        Require(movement.ReadContacts(id,contacts),"could not inspect the physical contacts");
        std::cerr<<"contact surfaces";
        for (const auto surface:contacts.surfaces) std::cerr<<' '<<surface;
        std::cerr<<" units";
        for (const auto unit:contacts.units) std::cerr<<' '<<unit;
        std::cerr<<'\n';
        std::cerr<<"ship next_node="<<actor->m_curNode<<" tick="<<tick<<" depth_m="<<depth<<" commanded_m="<<lastTrim
                 <<" up_y="<<up<<" published="<<p.x<<','<<p.y<<','<<p.z<<'\n';
        throw std::runtime_error("ship lost its waterline or stable attitude");
      }
    }
    observed=true;
    previous=p;
    if (actor->m_previousRouteNode==last) continue;
    const bool closing=course.closeLoop && last+1==int(route.nodes.size());
    last=closing ? 0 : last+1;
    Require(actor->m_previousRouteNode==last,"patrol skipped an authored node");
    if (movementOnly && last==1) std::cout<<"switching to movement-only ticks after the first marker at tick "<<tick<<'\n';
    const auto delta=Sub(route.nodes[last],p);
    const double miss=course.air ? Length(delta) : Horizontal(delta);
    std::cout<<course.label<<" patrol node="<<last<<" tick="<<tick<<" miss_m="<<miss<<" altitude="<<p.y;
    if (profile.body.motion==MotionKind::Plane) {
      const double speed=Length(state.linearVelocity);
      std::cout<<" speed_mps="<<speed<<" up_y="<<RotateVector(state.pose.rotation,{0,1,0}).y;
      Require(speed>=profile.body.flight.minimumFlyingSpeed,"fixed-wing patrol reached a marker below flying speed");
    }
    if (profile.body.motion==MotionKind::Character) {
      CharacterSupport foot;
      Require(world.ReadCharacterSupport(body,foot) && foot.grounded,"walking patrol reported arrival without ground contact");
      std::cout<<" foot_surface="<<foot.surface;
    }
    if (profile.fixedGuideway) PrintGuidewayPose(state);
    std::cout<<std::endl;
    const double allowed=profile.fixedGuideway ? .55 : course.air ? .8 : profile.body.chassis.articulatedPads ? 1.001 : 1.5;
    Require(miss<allowed,"patrol advanced away from authored node");
    if (course.air && last==3) preview();
    if (course.closeLoop ? closing : last+1==int(route.nodes.size())) {
      if (profile.body.boat.submersible && !course.shallowSegment && !course.closeLoop) {
        Require(deepest>1 && lastTrim==0 && std::abs(p.y-ZAV_Scene()->GetTerrain()->Waterline())<.25,
            "submarine did not dive and return to the surface");
        std::cout<<"submarine deepest_m="<<deepest<<'\n';
      }
      if (!course.air) preview();
      if (checkFooting) std::cout<<(dryRoad ? "road" : "stance")<<" minimum_up_y="<<minimumUp
          <<" longest_airborne_ticks="<<longestAirborne<<'\n';
      if (profile.body.motion==MotionKind::Plane) std::cout<<"wing minimum_up_y="<<minimumWingUp<<'\n';
      std::cout<<(movementOnly ? "movement-only-" : "game-")<<course.label<<"-patrol PASS legs="
               <<(closing ? route.nodes.size() : std::size_t(last))<<" ticks="<<tick<<'\n';
      return;
    }
  }
  const auto stopped=ExtractLegacyUnitProfile(context,key);
  preview();
  const auto next=std::size_t(last+1)<route.nodes.size() ? std::size_t(last+1) : route.repeatFrom.value();
  const auto delta=Sub(stopped.subjectOrigin,route.nodes.at(next));
  throw std::runtime_error(std::string(course.label)+" patrol unfinished at tick "+std::to_string(course.tickLimit)+
      "; last node="+std::to_string(last)+" next node="+std::to_string(next)+
      " horizontal miss_m="+std::to_string(Horizontal(delta)));
}
LegacyUnitProfile PatrolActor(SimulationContext& context,const std::vector<LegacyUnitProfile>& actors,
    const LegacyBodyTemplates& profiles,const std::string& name,bool air,
    const std::string& owner={}) {
  for (const auto& actor:actors) {
    if (actor.key.family!=LegacyUnitFamily::People || actor.dead || (!owner.empty() && actor.key.name!=owner)) continue;
    const KR_ObjectID id(actor.liveOwner,actor.liveSlot);
    auto* person=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
    const auto* routeName=person ? context.searchObject(person->m_routeID) : nullptr;
    if (!routeName || name!=routeName) continue;
    const auto profile=profiles.find(actor.attribute);
    if (profile==profiles.end()) continue;
    // Retail also labels highway cars NO_LAND. Select the physical drive
    // actually used by the campaign for this attribute.
    const auto kind=profile->second.movement.body.motion;
    const bool compatible=air ? IsFlight(kind) :
        IsChassis(kind) || kind==MotionKind::Character || kind==MotionKind::Drum;
    if (compatible) return actor;
  }
  throw std::runtime_error(std::string("no ")+(air ? "air" : "ground")+" patrol on route "+name);
}
void CheckNamedPatrol(SimulationContext& context,const std::string& name,const std::filesystem::path& directory,
    const std::filesystem::path& previewFile,bool movementOnly,bool air,const std::string& owner,
    unsigned tickLimit,const LegacyBodyTemplates& profiles) {
  const auto actor=PatrolActor(context,BuildLegacyUnitProfiles(context),profiles,name,air,owner);
  if (actor.notCreated) {
    const KR_ObjectID id(actor.liveOwner,actor.liveSlot);
    auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
    for (unsigned tick=0;tick<4800 && !movement.Owns(id);++tick)
      if (!RecoveredGameServices_RunScheduledPresentation(kTick))
        throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    Require(movement.Owns(id),"scheduled patrol did not become active within two minutes");
  }
  const auto route=ReadLegacyPeopleRoute(context,actor.key);
  std::cout<<"observing "<<actor.key.name<<" occurrence="<<actor.key.occurrence<<" attribute="<<actor.attribute<<" route="<<name<<std::endl;
  PatrolCourse course{nullptr,name.c_str(),actor.key.name.c_str(),actor.motionSource.c_str(),route.nodes.size(),tickLimit,air,actor.key.occurrence};
  course.closeLoop=route.repeatFrom==0u;
  CheckPatrol(context,course,directory,previewFile,movementOnly,profiles);
}
void CheckGroundTemplates(const LegacyBodyTemplates& profiles) {
  auto floor=std::make_shared<WorldDefinition>();
  floor->identity="mission-chassis-flat";
  floor->bounds={{-100,-20,-100},{100,100,100}};
  floor->boxSurfaces.push_back({{{0,-2,0},{}},{95,2,95}});
  PhysicsWorld world(floor);
  unsigned checked=0,failed=0;
  for (const auto& [attribute,source]:profiles) {
    const auto& body=source.movement.body;
    if (!IsChassis(body.motion) && body.motion!=MotionKind::Rigid && body.motion!=MotionKind::Fixed) continue;
    SpawnRequest request;
    request.body=body;
    request.mode=SpawnMode::Grounded;
    request.supportMinimumY=-1; request.supportMaximumY=1;
    Require(world.SelectGroundLayer(request,false),"could not select the floor for "+attribute);
    const auto placed=world.Spawn(request);
    if (placed.status!=SpawnStatus::Created) {
      std::cout<<"ground-template "<<attribute<<" refused="<<int(placed.status)<<'\n';
      ++failed; continue;
    }
    BodyState start,atRest,end;
    Require(world.Read(placed.body,start),"lost initial template pose");
    if (body.motion==MotionKind::Fixed)
      Require(!world.ApplyImpulse(placed.body,{body.mass,0,0}) && !world.Drive(placed.body,1,0),
          "mounted emplacement accepted a drive command or impact impulse");
    for (unsigned i=0;i<80;++i) world.Tick();
    Require(world.Read(placed.body,atRest),"lost resting template pose");
    const double drift=Length(Sub(atRest.pose.position,start.pose.position));
    const bool mobile=IsChassis(body.motion);
    if (mobile) Require(world.Drive(placed.body,(std::min)(body.chassis.speed,4.),0),"template drive rejected");
    for (unsigned i=0;i<120;++i) world.Tick();
    Require(world.Read(placed.body,end),"lost driven template pose");
    const double forward=end.pose.position.z-atRest.pose.position.z;
    const double up=RotateVector(end.pose.rotation,{0,1,0}).y;
    std::cout<<"ground-template "<<attribute<<" drift_m="<<drift<<" forward_m="<<forward<<" up_y="<<up<<'\n';
    const bool heldOrAdvanced=mobile ? forward>=2 : Length(Sub(end.pose.position,start.pose.position))<=.15;
    if (drift>.15 || up<.95 || !heldOrAdvanced) ++failed;
    if (body.motion==MotionKind::Fixed) {
      const auto initial=RotateVector(end.pose.rotation,{0,0,1});
      for (unsigned i=0;i<40;++i) {
        Require(world.TurnFixedMount(placed.body,.6),"fixed gun refused the traverse command");
        world.Tick();
      }
      Require(world.Read(placed.body,end),"lost fixed gun after traversing");
      const auto heading=RotateVector(end.pose.rotation,{0,0,1});
      const double turned=std::atan2(heading.x*initial.z-heading.z*initial.x,heading.x*initial.x+heading.z*initial.z);
      Require(turned>.5 && turned<.65 && Length(Sub(end.pose.position,start.pose.position))<.002,
          "gun traverse moved the mount or failed to rotate it");
    }
    if (body.chassis.trailingSupportAxles) {
      Require(world.Drive(placed.body,4.,1.),"template steering rejected");
      const auto heading=RotateVector(end.pose.rotation,{0,0,1});
      for (unsigned i=0;i<120;++i) world.Tick();
      BodyState turn;
      Require(world.Read(placed.body,turn),"lost steering template pose");
      const auto turned=RotateVector(turn.pose.rotation,{0,0,1});
      std::vector<WheelState> wheels;
      Require(world.ReadWheels(placed.body,wheels),"lost steering contacts");
      const double yaw=std::atan2(turned.x*heading.z-turned.z*heading.x,turned.x*heading.x+turned.z*heading.z);
      const double travel=Length(Sub(turn.pose.position,end.pose.position));
      const double radius=body.chassis.MinimumTurnRadius();
      if (travel<2 || yaw<.5*travel/radius ||
          !std::all_of(wheels.begin(),wheels.end(),[](const WheelState& w){return w.bearing;})) ++failed;
      std::cout<<"ground-steering "<<attribute<<" yaw_rad="<<yaw<<" travel_m="<<travel<<" radius_m="<<radius<<'\n';
    }
    Require(world.Remove(placed.body),"could not release template");
    ++checked;
  }
  std::cout<<"ground-templates checked="<<checked<<" failed="<<failed<<std::endl;
  Require(!failed,"ground template did not hold its stance or move under power");
}
void InspectGroundRoute(const PhysicsWorld& world,SimulationContext& context,const LegacyUnitProfile& source,
    const LegacyMovementProfile& profile) {
  const auto route=ReadLegacyPeopleRoute(context,source.key);
  Require(route.nodes.size()>1,"ground actor has no patrol");
  auto candidate=source;
  std::vector<double> radii{0.,.25,.5,.75,.95,1.};
  for (double d=1.25;d<=8.;d+=.25) radii.push_back(d);
  for (std::size_t node=0;node<route.nodes.size();++node) {
    const auto marker=route.nodes[node];
    bool found=false;
    std::set<UnitId> blockers;
    // Beyond the arrival tolerance report the nearest sampled fit for map
    // authors. The live patrol still has to visit every accepted marker.
    for (const double miss:radii) {
      const int offsets=miss ? 16 : 1;
      for (int i=0;i<offsets && !found;++i) {
        const double angle=2*3.141592653589793*i/offsets;
        for (int j=0;j<32 && !found;++j) {
          const double yaw=2*3.141592653589793*j/32;
          candidate.modelOrigin={marker.x+miss*std::cos(angle),marker.y,marker.z+miss*std::sin(angle)};
          candidate.subjectOrigin={candidate.modelOrigin.x,marker.y,candidate.modelOrigin.z};
          candidate.forward={std::sin(yaw),0,std::cos(yaw)};
          const auto request=GroundSpawnAtLegacyMarker(world,candidate,profile);
          if (!request) continue;
          const auto placement=world.CheckPlacement(*request);
          if (placement.status!=SpawnStatus::Created) {
            if (miss<=1. && placement.blockingUnit) blockers.insert(placement.blockingUnit);
            continue;
          }
          std::cout<<(miss>1. ? "route-fit outside tolerance node=" : "route-fit node=")
              <<node<<" miss_m="<<miss<<" yaw_deg="<<360.*j/32<<" x="<<candidate.modelOrigin.x
              <<" z="<<candidate.modelOrigin.z<<'\n';
          found=true;
        }
      }
      if (found) break;
    }
    if (!found) std::cout<<"route-fit node="<<node<<" no sampled placement within 8 m\n";
    if (!blockers.empty()) {
      std::cout<<"route-fit occupancy node="<<node<<" units";
      for (auto id:blockers) std::cout<<' '<<id;
      std::cout<<'\n';
    }
  }
}
struct FootingCourse {
  const char* mode;
  const char* firstAttribute;
  const char* secondAttribute;
  decltype(&PrepareLegacyWalkerPlacement) profile;
  unsigned count,nightCount;
  LegacyUnitFamily family=LegacyUnitFamily::People;
};
constexpr FootingCourse footingCourses[]={
    {"--walker-footing","Peop.Attr.vhl_robt","",PrepareLegacyWalkerPlacement,5,5},
    {"--robot-third-footing","peop.attr.war_t05","",PrepareLegacyWalkerPlacement,59,59},
    {"--jeep-footing","Peop.Attr.vhl_jeep","",PrepareLegacyJeepPlacement,7,7},
    {"--crawler-footing","Peop.Attr.msl_torp","Peop.Attr.vhl_cpil",PrepareLegacyCrawlerPlacement,48,48},
    {"--dozer-footing","Peop.Attr.Car.Buldoser","",PrepareLegacyHighwayGroundPlacement,5,5},
    {"--city-walker-footing","Peop.Attr.Robot.Huge.Land","",PrepareLegacyWalkerPlacement,7,6},
    {"--city-traffic-footing","Peop.Attr.Car.Small","Peop.Attr.Car.SmallSpeed",PrepareLegacyTrackedPlacement,12,12},
    {"--city-tank-footing","Peop.Attr.Tank.Havy","Peop.Attr.Tank.Medium",PrepareLegacyHighwayGroundPlacement,14,11},
    {"--cart-footing","Peop.Attr.vhl_ml","Peop.Attr.vhl_wag",PrepareLegacyCartPlacement,44,44},
    {"--armour-footing","Taxi.Attr.cln_f03","Taxi.Attr.cln_f05",PrepareLegacyParkedProfile,6,6,LegacyUnitFamily::Taxi},
    {"--amphibian-footing","taxi.attr.srg_ghop","taxi.attr.wtr_t06",PrepareLegacyParkedProfile,31,31,LegacyUnitFamily::Taxi},
    {"--mount-footing","Taxi.Attr.anl_00","Taxi.Attr.anl_01",PrepareLegacyParkedProfile,15,15,LegacyUnitFamily::Taxi}};
} // namespace

int main(int argc,char** argv) {
  const std::string mode=argc>=3 ? argv[2] : "";
  const bool population=mode=="--population-s22" || mode=="--population-s25";
  const std::string archiveWritePrefix="--physics-archive-write=",archiveReadPrefix="--physics-archive-read=";
  const bool archiveWrite=mode.rfind(archiveWritePrefix,0)==0;
  const bool physicsArchive=archiveWrite || mode.rfind(archiveReadPrefix,0)==0;
  const std::string ownerWrite="--owner-archive-write=",ownerRead="--owner-archive-read=",driverWrite="--driver-archive-write=";
  const bool saveDriver=mode.rfind(driverWrite,0)==0;
  const bool saveGuide=mode.rfind("--s22-archive-write=",0)==0;
  const bool resumeEscort=mode.rfind("--runtime-actek-support-from=",0)==0;
  const bool readMovement=resumeEscort || mode.rfind("--movement-archive-read=",0)==0;
  const bool cannonMovement=mode.rfind("--movement-actek-shot-archive-write=",0)==0;
  const bool actekMovement=mode.rfind("--movement-actek-archive-write=",0)==0;
  const bool jeepMovement=mode.rfind("--movement-s25-archive-write=",0)==0;
  const bool footInput=mode.rfind("--movement-s22-foot-archive-write=",0)==0;
  const bool heldInput=footInput || mode.rfind("--movement-s22-input-archive-write=",0)==0;
  const bool guideMovement=jeepMovement || mode.rfind("--movement-s22-archive-write=",0)==0;
  const bool saveMovement=readMovement || guideMovement || actekMovement || cannonMovement || heldInput ||
      mode.rfind("--movement-archive-write=",0)==0;
  const bool savePosition=mode.rfind("--save-position-check=",0)==0;
  const bool saveOwners=savePosition || saveMovement || saveDriver || saveGuide || mode.rfind(ownerWrite,0)==0 || mode.rfind(ownerRead,0)==0;
  const bool parkedDetour=mode=="--runtime-patrol-s25-parked";
  const bool longPatrol=mode=="--runtime-patrol-s22" || mode=="--runtime-patrol-s25" || parkedDetour;
  const bool soldierDetour=mode=="--runtime-detour-soldier";
  const bool detour=mode=="--runtime-detour-s25" || soldierDetour;
  const bool runSpeedCheck=mode=="--runtime-run";
  const bool walk=mode=="--runtime-walk" || runSpeedCheck;
  const bool actek=mode=="--runtime-actek-departure" || mode=="--runtime-actek-support" ||
      mode=="--runtime-actek-tanks" || mode=="--runtime-actek-group-orders" || mode=="--movement-only-actek-group-patrol" ||
      mode=="--movement-only-actek-formation" || mode=="--runtime-actek-bridge" ||
      mode=="--runtime-actek-cannon-open" || mode=="--runtime-actek-cannon-covered" || mode=="--runtime-actek-relations";
  const bool death=mode=="--runtime-death";
  const bool arenaBattle=mode=="--runtime-s25-arena";
  const bool gunSight=mode=="--runtime-s25-gun" || mode=="--runtime-s25-gun-covered";
  const bool arenaApproach=mode=="--runtime-s25-approach";
  const bool spaceportLayers=mode=="--runtime-spaceport-layers";
  const bool portalWalk=mode=="--movement-only-portal-walk";
  const bool portalApproach=portalWalk || mode=="--runtime-portal-approach";
  const bool levelStart=mode=="--runtime-level-start";
  const std::string auditPrefix="--runtime-route-audit";
  const bool cookWalk=mode.rfind("--cook-walk=",0)==0;
  const std::string soloPrefix=cookWalk ? "--cook-walk=" : "--solo-patrol=";
  const bool solo=mode.rfind(soloPrefix,0)==0 && mode.size()>soloPrefix.size();
  const std::string turnPrefix="--cook-patrol-turns=";
  const bool cookTurns=mode.rfind(turnPrefix,0)==0 && mode.size()>turnPrefix.size();
  const bool routeAudit=mode==auditPrefix || mode.rfind(auditPrefix+"=",0)==0;
  const bool missionCatalog=mode=="--mission-catalog";
  const bool sharedStart=mode=="--runtime-shared-start";
  const std::string motionPrefix="--movement-only-";
  const bool movementOnly=mode.rfind(motionPrefix,0)==0;
  const auto patrolMode=movementOnly ? "--runtime-"+mode.substr(motionPrefix.size()) : mode;
  const auto course=std::find_if(patrolCourses.begin(),patrolCourses.end(),
      [&](const PatrolCourse& patrol) { return patrolMode==patrol.mode; });
  const std::string groundPatrolPrefix="--runtime-ground-patrol=";
  const std::string airPatrolPrefix="--runtime-air-patrol=";
  const bool namedAir=patrolMode.rfind(airPatrolPrefix,0)==0 && patrolMode.size()>airPatrolPrefix.size();
  const bool namedPatrol=namedAir || (patrolMode.rfind(groundPatrolPrefix,0)==0 && patrolMode.size()>groundPatrolPrefix.size());
  const bool nativePatrol=course!=patrolCourses.end() || namedPatrol;
  const bool infantryFooting=mode=="--infantry-footing";
  const bool shipCourse=mode=="--ship-course";
  const bool aircraftFooting=mode=="--aircraft-footing";
  const bool waterFooting=mode=="--water-footing";
  const bool shore=mode=="--mount-shore";
  const bool parkedFooting=mode=="--taxi-footing" || aircraftFooting || waterFooting;
  const bool bakeGuideway=mode=="--guideway-bake" || mode=="--guideway-bake-leg";
  const bool overlapGuideway=mode=="--guideway-overlaps",cookPoses=mode=="--guideway-cook-poses";
  const bool driveGuideway=cookPoses || mode=="--guideway-drive";
  const bool planLeg=mode=="--guideway-plan-leg";
  const bool traceCourse=mode=="--guideway-trace-from";
  const bool guidewayCourse=traceCourse || planLeg || mode=="--guideway-course" || mode=="--guideway-course-from" || mode=="--guideway-leg" || bakeGuideway;
  const bool guideway=guidewayCourse || overlapGuideway || driveGuideway || mode=="--guideway-placement" || mode=="--guideway-sweep";
  const auto footing=std::find_if(std::begin(footingCourses),std::end(footingCourses),
      [&](const FootingCourse& c){return mode==c.mode;});
  const bool roadCourse=mode=="--road-footing";
  const bool groundCourse=roadCourse || footing!=std::end(footingCourses);
  const bool mountedJump=mode=="--runtime-jump-tower-jeep" || mode=="--runtime-jump-dinosaur" ||
      mode=="--runtime-jump-chicken" || mode=="--runtime-jump-grasshopper" || mode=="--runtime-jump-turtle";
  const bool board=mode=="--runtime-board-plane" || mode.rfind("--runtime-board-plane=",0)==0 ||
      mode=="--runtime-board-rotor" || mode.rfind("--runtime-board-rotor=",0)==0 ||
      mode=="--runtime-board-rotor-pad" || mode.rfind("--runtime-board-rotor-pad=",0)==0 ||
      mode=="--runtime-board-boat" || mode=="--runtime-board-jeep" || mode=="--runtime-board-tower-jeep" || mountedJump || mode=="--runtime-board-tank" || mode=="--runtime-board-damaged-tank" ||
      mode=="--runtime-board-roller" || mode=="--runtime-board-hover" || mode=="--runtime-eject-jeep" ||
      mode=="--runtime-eject-hover" || mode=="--runtime-bail-hover";
  const std::string occupiedFitPrefix="--runtime-ground-route-fit=";
  const bool occupiedFit=mode.rfind(occupiedFitPrefix,0)==0 && mode.size()>occupiedFitPrefix.size();
  const std::string runTaxiPrefix="--runtime-run-to-taxi=";
  const bool runToTaxi=mode.rfind(runTaxiPrefix,0)==0 && mode.size()>runTaxiPrefix.size();
  const std::string centrePrefix="--runtime-walk-to-centre=";
  const bool walkToCentre=mode.rfind(centrePrefix,0)==0 && mode.size()>centrePrefix.size();
  const std::string pointPrefix="--runtime-point-order=";
  const bool pointOrder=mode.rfind(pointPrefix,0)==0 && mode.size()>pointPrefix.size();
  // Keep the existing map, overlay and recording arguments usable together.
  const std::string trainPrefix="--runtime-train=";
  const bool trainTrace=mode.rfind(trainPrefix,0)==0 && mode.size()>trainPrefix.size();
  const std::string groundFitPrefix="--ground-route-fit=";
  const bool groundRouteFit=mode.rfind(groundFitPrefix,0)==0 && mode.size()>groundFitPrefix.size();
  const bool requestedMission=argc>=6 && std::string_view(argv[argc-3])=="--mission" &&
      (runToTaxi || routeAudit || occupiedFit || groundRouteFit || namedPatrol || solo || pointOrder || trainTrace ||
       (saveMovement && !readMovement && !heldInput));
  std::vector<std::pair<std::string,std::string>> missions;
  if (requestedMission) {
    do {
      missions.emplace_back(argv[argc-2],argv[argc-1]);
      argc-=3;
    } while (argc>=6 && std::string_view(argv[argc-3])=="--mission");
    std::reverse(missions.begin(),missions.end());
  }
  const bool boundedPatrol=(namedPatrol || solo) && argc>=5 && std::string_view(argv[argc-2])=="--max-ticks";
  const std::string_view patrolLimit=boundedPatrol ? argv[argc-1] : "160000";
  if (boundedPatrol) argc-=2;
  const bool runtime=runToTaxi || trainTrace || physicsArchive || saveOwners || mode=="--runtime-s22" || mode=="--runtime-s25" || longPatrol || detour || walk || board || actek || death || levelStart || sharedStart || nativePatrol || routeAudit || solo || cookTurns || occupiedFit || walkToCentre || pointOrder || arenaApproach || arenaBattle || gunSight || spaceportLayers || portalApproach;
  const bool templates=mode=="--people-templates" || mode=="--taxi-templates" || mode=="--tank-templates" || mode=="--ground-templates" || mode=="--train-profiles";
  const bool missionFooting=mode=="--mission-footing";
  const std::string fitPrefix="--walker-route-fit=";
  const bool walkerRouteFit=mode.rfind(fitPrefix,0)==0 && mode.size()>fitPrefix.size();
  const bool columns=mode=="--ground-columns";
  const std::string fleetPrefix="--fleet-mobility=",radiusPrefix="--fleet-reference=",stancePrefix="--crest-stance=";
  const std::string routePrefix="--fleet-routes=",descentPrefix="--fleet-descent=",parkPrefix="--fleet-park=";
  const bool fleetRoutes=mode.rfind(routePrefix,0)==0;
  const bool fleetPark=mode.rfind(parkPrefix,0)==0;
  const bool fleetGrade=fleetPark || mode.rfind(descentPrefix,0)==0;
  const bool fleet=fleetRoutes || fleetGrade || mode=="--fleet-reference" ||
      mode.rfind(radiusPrefix,0)==0 || mode.rfind(fleetPrefix,0)==0;
  const bool withPack=(argc==5 || argc==7) && (fleet || mode.rfind(stancePrefix,0)==0 ||
      mode=="--parked-ground" || templates || missionFooting || missionCatalog || walkerRouteFit || groundRouteFit ||
      columns || population || runtime || parkedFooting || infantryFooting || groundCourse || guideway || shipCourse || shore) &&
      std::string(argv[3])=="--mod-dir";
  const int previewArg=withPack ? 5 : 3;
  const bool recordPoint=(pointOrder || solo) && argc==previewArg+2 && std::string(argv[previewArg])=="--record";
  const bool patrolOwner=namedPatrol && argc==previewArg+2 && std::string(argv[previewArg])=="--patrol-owner";
  const bool atTick=saveMovement && !readMovement && argc==previewArg+2 && std::string(argv[previewArg])=="--at-tick";
  const bool preview=argc==previewArg+2 && runtime && !walk && !death && !levelStart && !routeAudit && !physicsArchive && !saveOwners && std::string(argv[previewArg])=="--preview";
  if ((solo && !recordPoint) || (movementOnly && !nativePatrol && !actek && !portalWalk) || (argc!=3 && !(argc==5 && withPack) && !preview && !atTick && !recordPoint && !patrolOwner)) {
    std::cerr << "expected a Level directory followed by a CSV path or a mode:\n"
              << "  --fleet-mobility=<seed> [--mod-dir path] drives the level's mobile ground and water profiles on shared surveyed courses\n"
              << "  --fleet-routes=<seed> [--mod-dir path] plans and follows each surveyed dry course with ground vehicles and pedestrians\n"
              << "  --fleet-reference[=radius_m] [--mod-dir path] drives the level's ground profiles on an empty deck, ramp and two turns\n"
              << "  --fleet-descent=<percent> [--mod-dir path] tests wheeled stops downhill in both gears at a 1..100 percent grade\n"
              << "  --fleet-park=<percent> [--mod-dir path] checks one minute of braked rest at eight headings\n"
              << "  --crest-stance=attribute [--mod-dir path] checks grounded placement at a chassis's measured parking position\n"
              << "  --chassis-order=attribute reads start XYZ, yaw radians, support min/max Y, target XYZ, cruise m/s, tick limit and optional 'hold'\n"
              << "  --chassis-stop=attribute reads start XYZ, yaw radians, support min/max Y, acceleration ticks and maximum tilt degrees\n"
              << "  --rotor-reference compares parked and flown landings with original aircraft on generated slopes\n"
              << "  --mission-catalog [--mod-dir path] lists projects and eligibility at each loaded recruitment centre\n"
              << "  --runtime-train=<actor> [--mod-dir path] [--mission center project] samples train poses and player mission counts at ticks from stdin\n"
              << "  --train-profiles [--mod-dir path] lists train attributes loaded by the level script\n"
              << "  --solo-patrol=name[@occurrence] [--mod-dir path] --record file [--max-ticks ticks] records the isolated driver\n"
              << "  --cook-walk=name[@occurrence] [--mod-dir path] --record file [--max-ticks ticks] prepares static walking coverage\n"
              << "  --cook-patrol-turns=directory [--mod-dir path] prepares static wheeled patrol approaches\n"
              << "  --runtime-route-audit[=ticks] [--mod-dir path] [--mission center project]\n"
              << "  Repeat --mission for runtime route audits, patrols, point orders or occupied fits to hand in preceding kill-only contracts without a centre reward.\n"
              << "  --runtime-point-order=<actor> [--mod-dir path] [--record file] [--mission center project] reads world X Y Z radius from stdin\n"
              << "  --runtime-spaceport-layers checks both heights under the night spaceport approach\n"
              << "  --runtime-portal-approach plans from the physical player start to the level's portal perimeter\n"
              << "  --movement-only-portal-walk also walks into and out of the empty portal with physical controls\n"
              << "  --runtime-run-to-taxi=<attribute> [--mod-dir path] [--mission center project] sprints to a parked taxi and drives away\n"
              << "  --runtime-walk-to-centre=<name> walks from the level start and verifies admission at the named centre\n"
              << "  --save-position-check=<directory> checks slot preservation and recovery after a split player pose\n"
              << "  --runtime-{ground,air}-patrol=<route name> [--mod-dir path] [--patrol-owner name | --preview file.png] [--max-ticks N] [--mission center project] follows an actor through every marker\n"
              << "  --ground-route-fit=<route name> [--mod-dir path] [--mission center project] inspects marker fit against static geometry\n"
              << "  --runtime-ground-route-fit=<route name> [--mod-dir path] [--preview image.png] [--mission center project] inspects marker fit on the occupied map\n"
              << "  --ground-columns reads X Z minimumY maximumY rows and prints surface heights and normals\n"
              << "  --runtime-actek-escort [--mod-dir path] includes the mission's combat and scheduler\n"
              << "  --runtime-actek-departure [--mod-dir path] walks to the original 04D briefing and boards its steam vehicle\n"
              << "  --runtime-actek-cannon-{open,covered}, --movement-actek-shot-archive-write=file verify group gunnery\n"
              << "  --runtime-actek-bridge crosses the 04D deck with the issued walker\n"
              << "  --runtime-actek-tanks [--mod-dir path] checks all five G0 command-group bodies for 800 ticks\n"
              << "  --runtime-actek-group-orders checks actual commander arrivals; --movement-only-actek-{group-patrol,formation} exercises the complete course and a two-member order\n"
              << "  --runtime-actek-support, --runtime-actek-support-from=file defend the G0 escort from boarding or after a verified load\n"
              << "  --movement-only-<patrol> runs the physical population after the first marker, e.g. --movement-only-actek-escort\n"
              << "  --raw-parking-refusal, --player-start, --{walker,robot-third,crawler,jeep,taxi,aircraft,water,road,armour,amphibian,dozer,city-walker,city-traffic,city-tank,mount,cart,infantry}-footing, --mount-shore, --guideway-{placement,course,course-from,trace-from,leg,sweep,overlaps,drive,bake,bake-leg,cook-poses,plan-leg}, --mission-spawn, --roller-drive, --roller-patrol, --roller-road-edge, --roller-crest-sweep, --roller-station-brake, --jeep-spawn, --jeep-route, --jeep-patrol\n"
              << "  --physics-archive-{write,read}=file, --owner-archive-{write,read}=file, --{driver,s22}-archive-write=file [--mod-dir path]\n"
              << "  --movement-archive-{write,read}=file, --movement-{s22,s25}-archive-write=file [--mod-dir path] [--at-tick N for writers] [--mission center project for writers]\n"
              << "  --movement-actek-archive-write=file [--mod-dir path] records after the original G0 briefing and boarding\n"
              << "  --movement-s22-{foot,input}-archive-write=file [--mod-dir path] [--at-tick N] saves held input on foot or aboard\n"
              << "  --people-templates, --taxi-templates, --tank-templates, --ground-templates, --mission-footing, --parked-ground, --population-s22, --population-s25, --runtime-level-start, --runtime-shared-start, --runtime-island-walk, --runtime-crystal-guide, --runtime-submarine-shoal, --runtime-{air,walker,four-legged,crawler,ship,submarine,actek-submarine,lorry,river-road,wagon,knight,king,dragonfly,turtle}-patrol, --runtime-walk, --runtime-run, --runtime-death, --runtime-s22, --runtime-s25,\n"
              << "  --runtime-{robot-third,rubble,biped-slope}-patrol, --walker-route-fit=<People name>, --runtime-four-legged-{corner,wall}, --runtime-oncoming-patrol, --runtime-patrol-s22, --runtime-patrol-s25, --runtime-patrol-s25-parked, --runtime-s25-approach, --runtime-s25-arena, --runtime-s25-gun[-covered], --runtime-detour-{s25,soldier}, --runtime-board-{jeep,tower-jeep,roller,tank,damaged-tank,hover,boat,plane,rotor,rotor-pad},\n"
              << "  --runtime-eject-{jeep,hover}, --runtime-jump-{tower-jeep,dinosaur,chicken,grasshopper,turtle}, --runtime-bail-hover [--mod-dir path] [--preview file.png]\n";
    return 1;
  }
  struct Lifetime {
    ~Lifetime() {
      RecoveredGameServices_Release();
      ZAV_Deinit();
      RecoveredModRuntime_Release();
    }
  } lifetime;
  try {
    const auto duration=[](std::string_view value) {
      unsigned ticks=0;
      const auto end=value.data()+value.size();
      const auto parsed=std::from_chars(value.data(),end,ticks);
      Require(parsed.ec==std::errc{} && parsed.ptr==end && ticks>0 && ticks<std::numeric_limits<unsigned>::max(),
          "expected a positive duration in fixed ticks");
      return ticks;
    };
    const unsigned patrolTicks=(namedPatrol || solo) ? duration(patrolLimit) : 0;
    Require(missions.size()<2 || (routeAudit || occupiedFit || nativePatrol || solo || pointOrder),
        "mission chains require a runtime route audit, patrol, point order or occupied fit");
    unsigned auditTicks=2400;
    if (routeAudit && mode.size()>auditPrefix.size()) {
      auditTicks=duration(std::string_view(mode).substr(auditPrefix.size()+1));
    }
    // Legacy level initialization changes the process working directory.
    // Resolve caller paths first so diagnostics never land in retail assets.
    auto directory=std::filesystem::absolute(argv[1]).lexically_normal();
    if (!directory.has_filename()) directory=directory.parent_path();
    const auto turnOutput=cookTurns ? std::filesystem::absolute(mode.substr(turnPrefix.size())) : std::filesystem::path{};
    const auto previewFile=preview ? std::filesystem::absolute(argv[previewArg+1]) : std::filesystem::path{};
    const auto pointRecord=recordPoint ? std::filesystem::absolute(argv[previewArg+1]) : std::filesystem::path{};
    std::filesystem::path archivePath;
    if (physicsArchive || saveOwners) {
      const auto name=mode.substr(mode.find('=')+1);
      Require(!name.empty(),"physics archive requires a file path");
      archivePath=std::filesystem::absolute(name);
    }
    const auto pack=withPack ? std::filesystem::absolute(argv[4]).string() : std::string{};
    auto activeDirectory=directory.string();
    if (saveOwners || actek || withPack || RecoveredModRuntime_HasCampaignInstall()) {
      // Direct overlay reads work after Configure, but enumerating the level's
      // prepared navigation files also needs the active level, as in the client.
      if (!RecoveredModRuntime_Configure(directory.parent_path().string().c_str(),pack.c_str()))
        throw std::runtime_error(std::string("could not mount placement data pack: ")+RecoveredModRuntime_LastError());
      char physical[4096]{};
      if (!RecoveredModRuntime_ActivateLevel(directory.filename().string().c_str(),physical,sizeof(physical)))
        throw std::runtime_error(RecoveredModRuntime_LastError());
      activeDirectory=physical;
    }
    const bool patrol=std::string(argv[2])=="--jeep-patrol";
    const bool jeepRoute=std::string(argv[2])=="--jeep-route" || patrol;
    const bool jeepSpawn=std::string(argv[2])=="--jeep-spawn" || jeepRoute;
    const bool rollerDrive=std::string(argv[2])=="--roller-drive";
    const bool rollerPatrol=std::string(argv[2])=="--roller-patrol";
    const bool parkedGround=std::string(argv[2])=="--parked-ground";
    const bool rawRefusal=std::string(argv[2])=="--raw-parking-refusal";
    const bool missionSpawn=std::string(argv[2])=="--mission-spawn" || rollerDrive || rollerPatrol || jeepSpawn;
    const auto csv=missionSpawn || parkedGround || rawRefusal || population || runtime ? std::filesystem::path{} : std::filesystem::absolute(argv[2]);
    std::cout << std::setprecision(17);
    RecoveredGameServices_UseRuntime(false,runtime);
    Require(ZAV_InitGraph(nullptr) && ZAV_InitLevel(activeDirectory.c_str()),"Level initialization failed");
    PIN_InitEverything(); SUA_InitEverything(); ZAV_BeginLoop();
    Require(RecoveredGameServices_IsReady() && g_super.m_context,
        std::string("services not ready: ")+RecoveredGameServices_LastFrameFailure()+
        " arena="+RecoveredArenaSeance_LastError());
    if (mode=="--train-profiles") {
      std::vector<KR_ObjectID> ids;
      TrainAttributes().userFind([](KR_ObjectID id,void* out) {
        static_cast<std::vector<KR_ObjectID>*>(out)->push_back(id);
        return true;
      },&ids);
      for (const auto id:ids) {
        const auto* profile=FindTrainAttribute(id);
        const char* name=g_super.m_context->searchObject(id);
        Require(name && profile && profile->skinName[0] && std::isfinite(profile->speed) && profile->speed>0,
            "unresolved train profile");
        std::cout<<"train-profile name="<<name<<" skin="<<profile->skinName<<" speed="<<profile->speed
            <<" height_offset="<<profile->yOffset<<" pitch="<<profile->rotateVertical
            <<" damage="<<profile->initialDamage<<" sound="<<profile->soundName<<" corpse="<<profile->corpseAttrName<<'\n';
      }
      std::cout<<"train-profiles count="<<ids.size()<<std::endl;
      return 0;
    }
    if (missionCatalog) {
      std::vector<RecruitCenterProject> projects;
      Require(RecruitCenterSubjectState_ListProjects(g_super.m_context,projects),"could not read recruitment projects");
      for (const auto& entry:projects)
        std::cout<<"mission-entry center="<<std::quoted(entry.center)<<" project="<<std::quoted(entry.project)
                 <<" required="<<entry.requiredMissionCount<<" available="<<entry.available<<'\n';
      std::cout<<"mission-catalog entries="<<projects.size()<<std::endl;
      return 0;
    }
    if (requestedMission) {
      const auto name=pointOrder ? mode.substr(pointPrefix.size()) : "";
      Require(name.rfind("s22:",0)!=0 && name.rfind("s25:",0)!=0 && name.rfind("g0:",0)!=0,
          "select a mission with the actor prefix or with --mission, not both");
      for (std::size_t i=0;i<missions.size();++i) {
        const auto& [center,project]=missions[i];
        RecruitCenterMissionProbeSummary mission{};
        bool staged=false;
        if (!RecruitCenterSubjectState_StageMissionExecutionProbeForProject(g_super.m_context,Session::m_viewTime,
            center.c_str(),project.c_str(),&staged,&mission) || !staged)
          throw std::runtime_error("mission setup failed for "+project+": "+RecruitCenterSubjectState_LastError());
        Require(center==mission.centerName && project==mission.projectName,"unexpected mission selected");
        if (!RecruitCenterSubjectState_EjectPlayerForCenter(g_super.m_context,Session::m_viewTime,center.c_str()))
          throw std::runtime_error(std::string("mission exit failed: ")+RecruitCenterSubjectState_LastError());
        std::cout<<"mission-start center="<<center<<" project="<<project
                 <<" created_objects="<<mission.createdMissionObjects<<std::endl;
        if (i+1<missions.size()) {
          AdvanceRetailTicks(1);
          RecruitCenterMissionNoRewardResultProbeSummary result{};
          if (!RecruitCenterSubjectState_CompleteNoRewardMissionProbeForCenter(g_super.m_context,Session::m_viewTime+.1,
              center.c_str(),&result,{}))
            throw std::runtime_error("mission hand-in failed for "+project+": "+RecruitCenterSubjectState_LastError());
          Require(project==result.completedProjectName && result.conditionsRemoved>0,"unexpected preceding mission result");
          std::cout<<"mission-hand-in project="<<project<<" controlled_kills="<<result.conditionsRemoved<<std::endl;
        }
      }
    }
    if (trainTrace) {
      auto& context=*g_super.m_context;
      const auto name=mode.substr(trainPrefix.size());
      std::vector<KR_ObjectID> trains;
      auto& table=TrainSubjects();
      for (auto* item=table.findFirstSubject(); item; item=table.findNextSubject(item)) {
        const auto id=item->getObjectID();
        if (name=="*" || name==context.searchObject(id)) trains.push_back(id);
      }
      Require(!trains.empty() && (name=="*" || trains.size()==1),"missing or ambiguous train "+name);
      unsigned previous=0, tick=0, samples=0;
      while (std::cin>>tick) {
        Require(tick>=previous && tick<=360000,"sample ticks must be ascending and within 360000 ticks");
        AdvanceRetailTicks(tick-previous);
        if (requestedMission) {
          RecruitCenterObjectiveStateSummary objectives{};
          if (!RecruitCenterSubjectState_ObjectiveState(&context,&objectives))
            throw std::runtime_error(RecruitCenterSubjectState_LastError());
          std::cout<<"mission-sample tick="<<tick<<" missions="<<objectives.missions
              <<" first_project="<<std::quoted(objectives.firstProjectName)<<" active="<<objectives.inProcessMissions
              <<" succeeded="<<objectives.successMissions<<" failed="<<objectives.failedMissions
              <<" surrendered="<<objectives.surrenderMissions<<'\n';
        }
        for (const auto id:trains) {
          auto* actor=static_cast<IDynamicObject*>(context.queryInterface(id,IDynamicObjectIID));
          auto* unit=static_cast<IUnit*>(context.queryInterface(id,IUnitIID));
          Require(actor && unit,"train no longer has a live body: "+name);
          const auto position=actor->GetDir().Offset();
          const auto center=actor->getPos();
          const auto direction=actor->getMoveDir();
          std::cout<<"train-sample name="<<context.searchObject(id)<<" tick="<<tick<<" seconds="<<tick*kTick
              <<" origin="<<position.x<<','<<position.y<<','<<position.z
              <<" direction="<<direction.x<<','<<direction.y<<','<<direction.z
              <<" radius="<<actor->getRadius()<<" speed="<<actor->getMoveSpeed()
              <<" health="<<unit->getDamage()<<" center="<<center.x<<','<<center.y<<','<<center.z<<std::endl;
        }
        previous=tick;
        ++samples;
      }
      Require(std::cin.eof() && samples>0,"expected fixed sample ticks on stdin");
      if (preview) {
        Require(trains.size()==1,"select one train for a frame preview");
        auto* actor=static_cast<IDynamicObject*>(context.queryInterface(trains.front(),IDynamicObjectIID));
        const auto p=actor->getPos();
        const Point3 focus{p.x,p.y,p.z};
        const auto f=actor->getMoveDir();
        const double radius=actor->getRadius();
        const CFVector3 side=actor->GetDir().Column(0);
        const Point3 eye=Add(focus,Scale({2.7*side.x+.65*f.x,.85,2.7*side.z+.65*f.z},radius));
        CaptureWorldView(focus,eye,previewFile);
      }
      return 0;
    }
    if (physicsArchive || saveOwners) {
      auto& context=*g_super.m_context;
      const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
      if (saveDriver && directory.filename()=="Level.01N") StageMission("Recruit.Outsider","Mission");
      if (saveGuide || guideMovement) StageGuideMission(jeepMovement);
      if (savePosition) CheckRetailSavePosition(archivePath);
      else if (saveMovement) {
        if (actekMovement) CheckRetailActekDeparture(context);
        if (cannonMovement) {
          StageMission("A.Recr0","ProjectG0",true);
          AdvanceRetailTicks(1);
          CheckRetailActekGunnery(context,false,true);
        }
        unsigned tick=(actekMovement || cannonMovement) ? 0 : guideMovement ? 900 : 60;
        if (heldInput) tick=footInput ? 90 : 180;
        if (atTick) {
          const std::string value=argv[previewArg+1];
          Require(!value.empty() && value.find_first_not_of("0123456789")==std::string::npos,"invalid checkpoint tick");
          tick=std::stoul(value);
          Require(tick>0,"checkpoint must follow a completed tick");
        }
        if (heldInput) {
          std::vector<KR_ObjectID> previous;
          Require(TaxiSubjectState_ObjectIDs(&context,&previous),"could not inspect taxis before S22");
          StageGuideMission(false);
          Require(RecruitCenterSubjectState_EjectPlayerForCenter(&context,Session::m_viewTime,"Inhabitants.Recruit.0"),
              "could not leave the S22 briefing");
          rr2nw::StageS22HeldInput(context,footInput ? nullptr : &previous,tick,[]{AdvanceRetailTicks(1);});
          tick=0;
        }
        CheckRetailMovementArchive(context,directory.filename().string(),archivePath,
            readMovement ? BindingArchiveMode::Read : BindingArchiveMode::Write,tick);
        if (resumeEscort) CheckRetailActekSupport(context);
      }
      else if (saveOwners) CheckRetailBindingArchive(context,movement.PhysicsSession(),directory.filename().string(),archivePath,
          saveDriver ? BindingArchiveMode::Driver : saveGuide ? BindingArchiveMode::Guide :
          mode.rfind(ownerRead,0)==0 ? BindingArchiveMode::Read : BindingArchiveMode::Write);
      else CheckRetailPhysicsArchive(archivePath,archiveWrite,movement.PhysicsSession());
      return 0;
    }
    if (mode=="--rotor-reference") {
      CheckRetailRotorSlopes(*g_super.m_context);
      return 0;
    }
    if (templates) {
      auto& context=*g_super.m_context;
      const auto people=BuildLegacyPeopleArchetypes(context),taxis=BuildLegacyTaxiArchetypes(context);
      const auto tanks=BuildLegacyTankArchetypes(context);
      const auto profiles=BuildLegacyBodyTemplates(context,people,taxis,tanks);
      if (mode=="--ground-templates") { CheckGroundTemplates(profiles); return 0; }
      const auto& roster=mode=="--tank-templates" ? tanks : mode=="--taxi-templates" ? taxis : people;
      unsigned missing=0;
      for (const auto& source:roster) {
        if (profiles.count(source.attribute)) continue;
        std::cout<<"missing-template "<<source.attribute<<" "<<source.model<<" "<<source.motionSource
            <<" vertices_hash="<<source.bounds.vertexFingerprint<<" bodies="<<source.bounds.firstBaseBodies
            <<" bounds="<<source.bounds.minimum.x<<','<<source.bounds.minimum.y<<','<<source.bounds.minimum.z
            <<".."<<source.bounds.maximum.x<<','<<source.bounds.maximum.y<<','<<source.bounds.maximum.z
            <<'\n';
        ++missing;
      }
      std::cout<<mode.substr(2)<<" total="<<roster.size()<<" missing="<<missing<<std::endl;
      return missing ? 1 : 0;
    }
    if (actek) {
      if (mode=="--runtime-actek-relations") {
        StageMission("A.Recr0","ProjectG0",true);
        CheckRetailActekRelations(*g_super.m_context);
        return 0;
      }
      if (mode=="--runtime-actek-bridge") { CheckRetailActekBridge(*g_super.m_context); return 0; }
      if (mode=="--runtime-actek-cannon-open" || mode=="--runtime-actek-cannon-covered") {
        StageMission("A.Recr0","ProjectG0",true);
        AdvanceRetailTicks(1);
        CheckRetailActekGunnery(*g_super.m_context,mode=="--runtime-actek-cannon-covered");
        return 0;
      }
      if (mode=="--runtime-actek-tanks" || mode=="--runtime-actek-group-orders" || movementOnly) {
        StageMission("A.Recr0","ProjectG0");
        if (mode=="--runtime-actek-tanks") CheckRetailActekTanks(*g_super.m_context);
        else if (mode=="--movement-only-actek-formation") CheckRetailActekFormation(*g_super.m_context);
        else CheckRetailActekGroupOrders(*g_super.m_context,movementOnly);
        return 0;
      }
      CheckRetailActekDeparture(*g_super.m_context);
      if (mode=="--runtime-actek-support") CheckRetailActekSupport(*g_super.m_context);
      return 0;
    }
    if (runToTaxi) {
      AdvanceRetailTicks(4);
      rr2nw::RunToParkedTaxi(*g_super.m_context,mode.substr(runTaxiPrefix.size()),[]{AdvanceRetailTicks(1);},std::cout);
      if (preview) SaveFramePreview(previewFile);
      return 0;
    }
    if (walkToCentre) {
      AdvanceRetailTicks(40);
      const auto name=mode.substr(centrePrefix.size());
      const auto ticks=rr2nw::WalkToRecruitment(*g_super.m_context,name.c_str(),[]{AdvanceRetailTicks(1);},&std::cout);
      RecruitCenterMissionProbeSummary mission{};
      Require(RecruitCenterSubjectState_LastMissionSummary(&mission) && name==mission.centerName,
          "walk did not result in admission at the requested centre");
      std::cout<<"walk-to-centre PASS name="<<name<<" ticks="<<ticks<<'\n';
      return 0;
    }
    if (occupiedFit) {
      auto& context=*g_super.m_context;
      const auto profiles=BuildLegacyBodyTemplates(context,BuildLegacyPeopleArchetypes(context),BuildLegacyTaxiArchetypes(context));
      const auto source=PatrolActor(context,BuildLegacyUnitProfiles(context),profiles,mode.substr(occupiedFitPrefix.size()),false);
      auto profile=profiles.at(source.attribute).movement;
      AdvanceRetailTicks(40);
      const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
      BodyHandle own; BodyState pose;
      Require(movement.ReadBody(KR_ObjectID(source.liveOwner,source.liveSlot),own,pose),"route fit lost its physical owner");
      profile.body.unit=own.unit;
      const auto& world=movement.PhysicsSession().World();
      InspectGroundRoute(world,context,source,profile);
      if (preview)
        CaptureGuideView(ExtractLegacyUnitProfile(context,source.key),previewFile,false,&world.Definition()->terrain);
      return 0;
    }
    if (solo) {
      rr2nw::lab::RecordSoloPatrol(*g_super.m_context,mode.substr(soloPrefix.size()),pointRecord,patrolTicks,cookWalk);
      return 0;
    }
    if (pointOrder) {
      auto actor=mode.substr(pointPrefix.size());
      if (actor.rfind("s22:",0)==0 || actor.rfind("s25:",0)==0) {
        Require(directory.filename()=="Level.03N","guide point orders require Level.03N");
        StageGuideMission(actor.rfind("s25:",0)==0);
        actor.erase(0,4);
      }
      if (actor.rfind("g0:",0)==0) {
        Require(directory.filename()=="Level.04D","G0 point orders require Level.04D");
        StageMission("A.Recr0","ProjectG0");
        actor.erase(0,3);
      }
      CheckRetailPointOrder(*g_super.m_context,actor,directory.filename().string(),pointRecord);
      return 0;
    }
    if (nativePatrol) {
      auto& context=*g_super.m_context;
      // Later patrol owners can appear after several seconds. Capture rest
      // geometry before running the scheduler or animating any shared skin.
      const auto profiles=BuildLegacyBodyTemplates(context,BuildLegacyPeopleArchetypes(context),BuildLegacyTaxiArchetypes(context));
      if (namedPatrol) CheckNamedPatrol(*g_super.m_context,patrolMode.substr(namedAir ? airPatrolPrefix.size() : groundPatrolPrefix.size()),
          directory,previewFile,movementOnly,namedAir,patrolOwner ? argv[previewArg+1] : "",patrolTicks,profiles);
      else CheckPatrol(context,*course,directory,previewFile,movementOnly,profiles);
      return 0;
    }
    if (cookTurns) {
      AdvanceRetailTicks(25);
      rr2nw::lab::CookPatrolTurns(dynamic_cast<const LegacyLevelMovement&>(*g_super.m_context->movement),
          turnOutput);
      return 0;
    }
    if (routeAudit) {
      rr2nw::AuditRetailRoutes(*g_super.m_context,auditTicks,[]{AdvanceRetailTicks(1);},std::cout);
      if (requestedMission) {
        RecruitCenterObjectiveStateSummary objectives{};
        if (!RecruitCenterSubjectState_ObjectiveState(g_super.m_context,&objectives))
          throw std::runtime_error(RecruitCenterSubjectState_LastError());
        std::cout<<"route-audit requested_project="<<missions.back().second<<" missions="<<objectives.missions
                 <<" active="<<objectives.inProcessMissions<<" won="<<objectives.successMissions
                 <<" failed="<<objectives.failedMissions<<" surrendered="<<objectives.surrenderMissions
                 <<" scheduled_checks="<<objectives.scheduledChecks<<std::endl;
      }
      return 0;
    }
    if (portalApproach) {
      CheckPortalApproach(*g_super.m_context,portalWalk);
      return 0;
    }
    if (spaceportLayers) {
      CheckSpaceportLayers(*g_super.m_context);
      return 0;
    }
    if (arenaBattle) {
      std::vector<KR_ObjectID> parked;
      for (const auto& unit:BuildLegacyUnitProfiles(*g_super.m_context))
        if (unit.key.family==LegacyUnitFamily::Taxi) parked.emplace_back(unit.liveOwner,unit.liveSlot);
      StageMission("Marauders.Recruit.0","ProjectS25",true);
      rr2nw::PlayS25Arena(*g_super.m_context,parked,"taxi.attr.war_t07",[]{AdvanceRetailTicks(1);},std::cout);
      return 0;
    }
    if (gunSight) {
      StageMission("Marauders.Recruit.0","ProjectS25",true);
      AdvanceRetailTicks(24);
      CheckRetailGunSight(*g_super.m_context,mode=="--runtime-s25-gun-covered");
      return 0;
    }
    if (arenaApproach) {
      CheckArenaApproaches(*g_super.m_context);
      return 0;
    }
    if (levelStart) {
      auto& context=*g_super.m_context;
      Require(context.movement && context.movement->Owns(context.searchObject("Vehicle.Default")),"player has no physical owner");
      for (unsigned tick=0;tick<40;++tick)
        if (!RecoveredGameServices_RunScheduledPresentation(kTick)) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
      unsigned active=0,hidden=0;
      for (const auto& unit:BuildLegacyUnitProfiles(context)) {
        if (unit.dead || unit.notCreated) { ++hidden; continue; }
        Require(context.movement->Owns(KR_ObjectID(unit.liveOwner,unit.liveSlot)),"unbound actor "+unit.key.name+" "+unit.attribute);
        ++active;
      }
      Require(active>0,"empty physical level");
      std::cout<<"game-level-start PASS level="<<directory.filename().string()<<" ticks=40 active="<<active<<" inactive="<<hidden<<'\n';
      return 0;
    }
    if (sharedStart) {
      auto& context=*g_super.m_context;
      const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
      const auto cartID=context.searchObject("WP.30"),knightID=context.searchObject("KP.139");
      auto* cart=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(cartID,IUnknownIID)));
      auto* knight=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(knightID,IUnknownIID)));
      Require(cart && knight && Abs(cart->getPosition()-knight->getPosition())<.01,"missing overlapping retail starts");
      const auto origin=knight->getPosition();
      unsigned wait=0,both=0;
      for (unsigned tick=1;tick<=1200;++tick) {
        if (!RecoveredGameServices_RunScheduledPresentation(kTick)) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
        const bool a=movement.Owns(cartID),b=movement.Owns(knightID);
        Require(a==!cart->m_isNotCreate && b==!knight->m_isNotCreate,"visible actor without its native body");
        if (a!=b) {
          const auto& waiting=*(a ? knight : cart);
          Require(Abs(waiting.getPosition()-origin)<.01,"hidden actor moved off the shared marker");
          ++wait;
        }
        if (a && b) {
          if (!both) both=tick;
          if (Abs(cart->getPosition()-origin)>6 && Abs(knight->getPosition()-origin)>6) {
            Require(wait>2,"both actors bypassed the occupied marker");
            // A wagon can carry a pedestrian trapped between its shafts
            // past the distance threshold without either actor separating.
            BodyHandle vehicle,walker;
            BodyState driving,walking;
            GroundObstacle obstacle;
            Require(movement.ReadBody(cartID,vehicle,driving) && movement.ReadBody(knightID,walker,walking) &&
                movement.PhysicsSession().World().ReadObstacle(vehicle,obstacle),"missing shared start bodies");
            const auto box=obstacle.Envelope();
            const auto p=walking.pose.position;
            Require(p.x<box.minimum.x || p.x>box.maximum.x || p.z<box.minimum.z || p.z>box.maximum.z,
                "departing pedestrian stayed inside the wagon envelope");
            std::cout<<"game-shared-start PASS waiting_ticks="<<wait<<" both_visible_tick="<<both<<" departed_tick="<<tick<<'\n';
            return 0;
          }
        }
      }
      throw std::runtime_error("shared start failed to clear, waiting ticks="+std::to_string(wait)+" both="+std::to_string(both));
    }
    if (death) {
      auto& context=*g_super.m_context;
      const auto player=context.searchObject("Vehicle.Default");
      Require(context.movement && context.movement->Owns(player),"walking player missing before death");
      Require(RecoveredGameServices_RunScheduledPresentation(kTick) && VehicleRuntimeState_DebugKill(&context,Session::m_viewTime),
          "ordinary player death rejected");
      Require(!context.movement->Owns(player),"corpse retained the living player's collider");
      SRecoveredVehicleCameraTelemetry camera{};
      const unsigned limit=unsigned(std::ceil((CViewFigure::HazeMin()+CViewFigure::HazeMax())/(8*kTick)))+10;
      unsigned ticks=0;
      while (ticks<limit && !camera.deathCompletions) {
        Require(RecoveredGameServices_RunScheduledPresentation(kTick),RecoveredGameServices_LastFrameFailure());
        Require(VehicleRuntimeState_InspectCamera(&context,&camera) && !context.movement->Owns(player),
            "lost death camera or resurrected collider");
        ++ticks;
      }
      Require(camera.deathFrames && camera.deathCompletions==1,"death camera failed to complete");
      std::cout<<"game-death PASS ticks="<<ticks<<" completions="<<camera.deathCompletions<<'\n';
      return 0;
    }
    if (board) {
      if (mode=="--runtime-board-damaged-tank") StageMission("Recruit.Outsider","Mission");
      bool pending=preview;
      const auto capture=[&] {
        if (pending) SaveFramePreview(previewFile);
        pending=false;
      };
      CheckRetailBoarding(*g_super.m_context,mode,capture);
      capture();
      return 0;
    }
    if (walk) {
      auto& context=*g_super.m_context;
      const auto player=context.searchObject("Vehicle.Default");
      Require(context.movement && context.movement->Owns(player),"physical owner does not control the player");
      const auto read=[&] {
        SRecoveredVehicleRuntimeState state{};
        Require(VehicleRuntimeState_Inspect(&context,player,&state) && state.active,"lost player");
        return state;
      };
      double largestStep=0;
      const auto run=[&](unsigned count) {
        auto previous=read();
        for (unsigned i=0;i<count;++i) {
          if (!RecoveredGameServices_RunScheduledPresentation(kTick))
            throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
          const auto current=read();
          largestStep=(std::max)(largestStep,Abs(current.position-previous.position));
          Require(Abs(current.position-current.subjectPosition)<.001,"player eye disagrees with published position");
          previous=current;
        }
      };
      run(10);
      if (runSpeedCheck) {
        Require(VehicleRuntimeState_ApplyControl(&context,MOVE_FORWARD,1),"walk input failed");
        run(12);
        const auto pace=[&] { const auto v=read().speed; return std::hypot(v.x,v.z); };
        const double walkSpeed=pace();
        Require(VehicleRuntimeState_ApplyControl(&context,FORCEAGE,1),"run input failed");
        run(16);
        const double runSpeed=pace();
        SLevelContinuationSummary saved{};
        std::vector<unsigned char> bytes;
        Require(RecoveredGameServices_CaptureLevelContinuation(&bytes,&saved) && saved.ready,"could not save while running");
        Require(VehicleRuntimeState_ApplyControl(&context,FORCEAGE,0),"run release failed");
        run(12);
        const double releaseSpeed=pace();
        Require(RecoveredGameServices_RestoreLevelContinuation(bytes,&saved) && saved.worldMatches,"could not reload running player");
        run(12);
        const double restoredSpeed=pace();
        std::cout<<"game-run walk_mps="<<walkSpeed<<" run_mps="<<runSpeed
                 <<" released_mps="<<releaseSpeed<<" restored_mps="<<restoredSpeed<<std::endl;
        Require(std::abs(walkSpeed-10)<.2 && std::abs(runSpeed-20)<.2 &&
            std::abs(releaseSpeed-10)<.2 && std::abs(restoredSpeed-20)<.2,"walking and running speeds differ from the retail Walk0 profile");
        return 0;
      }
      const auto start=read();
      Require(VehicleRuntimeState_ApplyControl(&context,MOVE_FORWARD,1),"forward control failed");
      run(30);
      Require(VehicleRuntimeState_ApplyControl(&context,MOVE_FORWARD,0),"release control failed");
      run(90);
      const auto stop=read();
      const double distance=std::hypot(stop.position.x-start.position.x,stop.position.z-start.position.z);
      const double descent=start.position.y-stop.position.y;
      Require(distance>4 && distance<9 && descent>.8 && descent<1.5 && largestStep<.35 &&
          stop.touchingGround && Abs(stop.speed)<.05,"failed to walk down the step and stop");
      std::cout<<"game-player PASS forward_m="<<distance<<" descent_m="<<descent
               <<" largest_tick_m="<<largestStep<<std::endl;
      // Use the same patch of terrain for a tap and a charged jump. Press
      // again during flight to catch accidental relaunches without support.
      const auto jump=[&](unsigned hold,bool pressInAir) {
        const double floor=read().position.y;
        double peak=0,crouch=0;
        unsigned takeoff=0,landing=0;
        Require(VehicleRuntimeState_ApplyControl(&context,JUMP,1),"jump press failed");
        for (unsigned tick=1;tick<=140;++tick) {
          if (tick==hold+1)
            Require(VehicleRuntimeState_ApplyControl(&context,JUMP,0),"jump release failed");
          if (pressInAir && takeoff && tick==takeoff+3)
            Require(VehicleRuntimeState_ApplyControl(&context,JUMP,1),"midair press failed");
          if (pressInAir && takeoff && tick==takeoff+11)
            Require(VehicleRuntimeState_ApplyControl(&context,JUMP,0),"midair release failed");
          run(1);
          const auto state=read();
          const double height=state.position.y-floor;
          if (!takeoff && !state.touchingGround) takeoff=tick;
          if (!takeoff) crouch=(std::min)(crouch,height);
          if (takeoff && !landing && state.touchingGround) landing=tick;
          if (landing) Require(state.touchingGround,"unexpected second takeoff");
          peak=(std::max)(peak,height);
        }
        Require(takeoff && landing>takeoff && crouch<-.12 && std::abs(read().position.y-floor)<.02,
                "jump did not crouch, leave support and land on the original floor");
        return std::make_pair(peak,landing-takeoff);
      };
      const auto tap=jump(1,false),full=jump(8,false),repeat=jump(8,true);
      Require(tap.first>0 && tap.first<1 && full.first>2.3 && full.first<2.65,
              "jump height does not match the 03N walking profile");
      Require(std::abs(full.first-repeat.first)<.001 && full.second==repeat.second,
              "midair button changed the full jump");
      std::cout<<"game-jump PASS tap_m="<<tap.first<<" charged_m="<<full.first
               <<" airborne_ticks="<<full.second<<std::endl;
      return 0;
    }
    if (runtime) {
      const bool jeep=mode=="--runtime-s25" || mode=="--runtime-patrol-s25" || parkedDetour || detour;
      auto& context=*g_super.m_context;
      Require(context.movement!=nullptr,"normal game loop lacks its physical owner");
      const LegacyUnitKey guide{LegacyUnitFamily::People,soldierDetour ? "i.unit.ms25.mn00" :
          jeep ? "m.unit.ms25.jp00" : "i.unit.ms22.rl00",0};
      StageGuideMission(jeep);
      const double origin=Session::m_viewTime;
      Point3 start{};
      double distance=0;
      const unsigned ticks=longPatrol ? 18000 : detour ? 6000 : jeep ? 1680 : 960;
      unsigned lastVisits=0,completed=0,lastAdvance=0,idleSamples=0;
      int lastNode=-1;
      bool crossedWall=false,visitedDetourGoal=false;
      Point3 previous{};
      KR_ObjectID guideId=KR_ObjectID::NUL();
      KR_ObjectID tankId=KR_ObjectID::NUL();
      Point3 tankCenter{};
      double tankCoreRadius=0;
      const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
      for (unsigned tick=1;tick<=ticks;++tick) {
        if (!RecoveredGameServices_RunScheduledPresentation(kTick))
          throw std::runtime_error("scheduled presentation "+std::to_string(tick)+": "+RecoveredGameServices_LastFrameFailure());
        Require(std::abs(Session::m_viewTime-origin-tick*kTick)<1e-7,"presentation lost simulation time");
        completed=tick;
        if (mode=="--runtime-s22" && tick<=120) {
          auto id=context.searchObject(guide.name.c_str());
          auto* roller=id.isNUL() ? nullptr : dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
          if (roller && !roller->m_isNotCreate) {
            CheckRetailRollerAtRest(movement.PhysicsSession(),*roller);
            ++idleSamples;
          } else {
            Require(!idleSamples && tick<40,"idle Roller missing after activation");
          }
          if (tick==120) std::cout<<"Roller arrival PASS visible_ticks="<<idleSamples<<'\n';
        }
        if (tick==40) {
          unsigned active=0;
          for (const auto& unit:BuildLegacyUnitProfiles(context)) {
            if (unit.dead || unit.notCreated) continue;
            Require(context.movement->Owns(KR_ObjectID(unit.liveOwner,unit.liveSlot)),"unbound actor "+unit.key.name+"/"+std::to_string(unit.key.occurrence)+" "+unit.attribute);
            ++active;
          }
          Require(active==(jeep ? 172u : 166u),"incomplete active population");
          const auto profile=ExtractLegacyUnitProfile(context,guide);
          start=profile.subjectOrigin;
          if (parkedDetour) {
            const auto route=ReadLegacyPeopleRoute(context,guide);
            const auto tank=ExtractLegacyUnitProfile(context,{LegacyUnitFamily::Taxi,"Taxi.Obj",0});
            Require(route.nodes.size()==34 && tank.attribute=="taxi.attr.war_t00" &&
                std::hypot(tank.modelOrigin.x-2764.125,tank.modelOrigin.z+2650.930)<.1,
                "expected the parked tank across the unchanged S25 route");
            const auto chassis=PrepareLegacyTrackedPlacement(context,tank,1).body;
            const auto& stations=chassis.chassis.axles;
            tankCoreRadius=std::min({stations.front().attachment.x,-stations.front().attachment.z,stations.back().attachment.z});
            Require(tankCoreRadius>1,"parked tank is missing its track footprint");
            tankId=KR_ObjectID(tank.liveOwner,tank.liveSlot);
            BodyHandle handle; BodyState state;
            Require(movement.ReadBody(tankId,handle,state),"parked tank lost its body at startup");
            tankCenter=state.pose.position;
          }
          if (detour) {
            const auto route=ReadLegacyPeopleRoute(context,guide);
            const double startX=soldierDetour ? 718 : 714.666667;
            Require(route.nodes.size()==3 && std::hypot(route.nodes[0].x-startX,route.nodes[0].z+2324.904762)<.001 &&
                std::hypot(start.x-startX,start.z+2324.904762)<(soldierDetour ? 4 : 1),
                "expected the staged 03N guide detour overlay");
            previous=start;
          }
          guideId=KR_ObjectID(profile.liveOwner,profile.liveSlot);
          std::cout<<"runtime mission roster="<<active<<" guide_at_start="; PrintPoint(start); std::cout<<std::endl;
        }
        if (guideId.isNUL()) continue;
        auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(guideId,IUnknownIID)));
        if (!actor || !context.movement->Owns(guideId)) {
          std::ostringstream detail;
          detail<<"lost guide on tick "<<tick<<" after node "<<lastNode;
          if (actor) detail<<" damage="<<actor->m_damage<<" killed="<<actor->m_killed<<" hidden="<<actor->m_isNotCreate;
          else detail<<" (removed from Arena)";
          throw std::runtime_error(detail.str());
        }
        if (actor->m_previousRouteNode!=lastNode) {
          lastNode=actor->m_previousRouteNode;
          lastAdvance=tick;
          if (lastNode==(jeep ? 33 : 14)) ++lastVisits;
          std::cout<<"runtime guide node="<<lastNode<<" tick="<<tick<<std::endl;
        }
        if (parkedDetour && lastNode<=1) {
          BodyHandle handle;
          BodyState tank,car;
          Require(movement.ReadBody(tankId,handle,tank) && movement.ReadBody(guideId,handle,car),
              "the guide and its obstacle must both remain physical");
          Require(Horizontal(Sub(tank.pose.position,tankCenter))<.25,"guide displaced parked tank");
          Require(Horizontal(Sub(car.pose.position,tank.pose.position))>tankCoreRadius,"guide crossed the parked hull");
          if (lastNode==1) Require(movement.RouteDetours(guideId)>0,"guide reached node 1 without a bypass");
        }
        if (longPatrol && tick-lastAdvance>=800 && (tick-lastAdvance)%400==0) {
          const auto p=actor->getPosition();
          std::cout<<"runtime guide waiting tick="<<tick<<" target="<<actor->m_curNode<<" position="
              <<p.x<<","<<p.y<<","<<p.z<<" detours="
              <<dynamic_cast<LegacyLevelMovement&>(*context.movement).RouteDetours(guideId)<<std::endl;
        }
        if (detour) {
          const auto position=actor->getPosition();
          if (tick%400==0)
            std::cout<<"detour tick="<<tick<<" target="<<actor->m_curNode<<" x="<<position.x<<" z="<<position.z<<std::endl;
          constexpr double wallZ=-2334.904761904762;
          if (previous.z>wallZ && position.z<=wallZ) {
            const double t=(wallZ-previous.z)/(position.z-previous.z);
            const double x=previous.x+t*(position.x-previous.x);
            Require(x<708 || x>728,"guide passed through the imported wall");
            crossedWall=true;
            std::cout<<"detour wall cross x="<<x<<" tick="<<tick<<std::endl;
            if (preview) CaptureGuideView(ExtractLegacyUnitProfile(context,guide),previewFile,true);
          }
          previous={position.x,position.y,position.z};
          if (lastNode==1) {
            Require(crossedWall,"guide advanced mission node before clearing the wall");
            visitedDetourGoal=true;
          }
          if (lastNode==2 && visitedDetourGoal) break;
        }
        if (longPatrol && lastVisits==3) break;
      }
      const auto end=ExtractLegacyUnitProfile(context,guide);
      distance=Horizontal(Sub(end.subjectOrigin,start));
      Require(!longPatrol || lastVisits==3,"guide did not complete the authored patrol");
      Require(!detour || (crossedWall && visitedDetourGoal && lastNode==2),"guide did not complete the staged wall detour");
      if (detour) {
        const auto plans=dynamic_cast<LegacyLevelMovement&>(*context.movement).RouteDetours(guideId);
        Require(plans>0,"staged course completed without requesting a new path");
        std::cout<<"completed staged detour with "<<plans<<" planned bypasses"<<std::endl;
      }
      Require(distance>5,"guide did not depart in the scheduled game loop");
      if (preview && !detour) CaptureGuideView(end,previewFile);
      RecoveredGameServices_Release();
      Require(!g_super.m_context && !RecoveredGameServices_LoopReady(),"physical Arena did not close cleanly");
      std::cout<<"game-movement PASS mode="<<mode<<" ticks="<<completed<<" last_visits="<<lastVisits<<" guide_displacement_m="<<distance<<'\n';
      return 0;
    }
    if (missionSpawn) {
      StageGuideMission(jeepSpawn);
      const double start=Session::m_viewTime;
      for (unsigned tick=1;tick<=40;++tick)
        Require(RecoveredGameServices_RunFrameAt(start+tick*kTick),"mission frame failed");
    }
    const auto before=Continuation();
    const auto sources=BuildLegacyUnitProfiles(*g_super.m_context);
    struct Plan { LegacyMovementProfile profile; Course strip,wall; };
    std::vector<Plan> plans;
    std::set<std::uint32_t> selected;
    auto& scene=*RecoveredDrawableScene_Get();
    LegacyAnimatedGeometry animation(scene);
    auto exported=ExportLegacyAnimatedWorld(scene,animation,Session::m_viewTime,
        LegacyFlagSheetPolicy::DecorativeNonColliding);
    auto definition=std::make_shared<WorldDefinition>();
    definition->scene=std::move(exported.scene);
    definition->boxSurfaces=std::move(exported.boxSurfaces);
    definition->terrain=LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    definition->identity=directory.string()+"/real-unit-lab-frozen-authored-pose";
    definition->bounds={{0,-4096,-double(definition->terrain.height)*definition->terrain.cellSize},
        {definition->terrain.width*definition->terrain.cellSize,4096,0}};
    const std::string stopPrefix="--chassis-stop=";
    if (mode.rfind(stopPrefix,0)==0) {
      CheckRetailChassisStop(*g_super.m_context,definition,mode.substr(stopPrefix.size()));
      return 0;
    }
    const std::string chassisOrderPrefix="--chassis-order=";
    if (mode.rfind(chassisOrderPrefix,0)==0) {
      CheckRetailChassisOrder(*g_super.m_context,definition,mode.substr(chassisOrderPrefix.size()));
      return 0;
    }
    if (mode.rfind(stancePrefix,0)==0) {
      CheckRetailCrestStance(*g_super.m_context,mode.substr(stancePrefix.size()));
      return 0;
    }
    if (fleet) {
      const bool survey=fleetRoutes || mode.rfind(fleetPrefix,0)==0;
      std::uint32_t value=32;
      const auto end=mode.data()+mode.size();
      if (mode!="--fleet-reference") {
        // Each accepted numeric fleet option has a single '=' before its value.
        const auto parsed=std::from_chars(mode.data()+mode.find('=')+1,end,value);
        Require(parsed.ec==std::errc{} && parsed.ptr==end,"fleet course requires an unsigned integer");
      }
      if (fleetGrade) {
        Require(value>=1 && value<=100,"grade must be 1..100 percent");
        CheckRetailFleetGrade(*g_super.m_context,value,fleetPark);
        return 0;
      }
      Require(survey || (value>=1 && value<=1000),"reference turn radius must be 1..1000 metres");
      if (survey) CheckRetailFleetMobility(*g_super.m_context,definition,value,32,fleetRoutes);
      else CheckRetailFleetMobility(*g_super.m_context,definition,std::nullopt,value);
      return 0;
    }
    if (columns) {
      PhysicsWorld world(definition);
      std::cin.tie(nullptr);
      double x,z,low,high;
      while (std::cin>>x) {
        Require(bool(std::cin>>z>>low>>high) && std::isfinite(x) && std::isfinite(z) &&
            std::isfinite(low) && std::isfinite(high) && low<high,"invalid ground column");
        double y,up;
        SurfaceId surface;
        while (world.SampleDriveSurface(x,z,low,high,y,&surface)) {
          double top=0;
          if (world.SampleDriveSurface(x,z,low,high,top,nullptr,surface,false,0,&up))
            std::cout<<"ground "<<x<<' '<<z<<' '<<y<<' '<<up<<' '<<surface<<'\n';
          high=y-.01;
        }
      }
      Require(std::cin.eof(),"invalid ground column input");
      return 0;
    }
    if (walkerRouteFit || groundRouteFit) {
      auto& context=*g_super.m_context;
      const auto profiles=BuildLegacyBodyTemplates(context,BuildLegacyPeopleArchetypes(context),BuildLegacyTaxiArchetypes(context));
      const auto source=groundRouteFit ? PatrolActor(context,sources,profiles,mode.substr(groundFitPrefix.size()),false) :
          ExtractLegacyUnitProfile(context,{LegacyUnitFamily::People,mode.substr(fitPrefix.size()),0});
      const PhysicsWorld empty(definition);
      InspectGroundRoute(empty,context,source,profiles.at(source.attribute).movement);
      return 0;
    }
    if (missionFooting) { CheckMissionFooting(definition); return 0; }
    if (shore) {
      std::vector<BodyDefinition> profiles;
      for (const auto* attribute:{"taxi.attr.srg_ghop","taxi.attr.wtr_t06"}) {
        const auto found=std::find_if(sources.begin(),sources.end(),[&](const LegacyUnitProfile& p){return p.attribute==attribute;});
        Require(found!=sources.end(),"missing amphibious mount");
        profiles.push_back(PrepareLegacyParkedProfile(*g_super.m_context,*found,1).body);
      }
      RunRetailAmphibians(definition,std::move(profiles));
      return 0;
    }
    if (shipCourse) {
      const bool submarine=directory.filename()=="Level.04D";
      const LegacyUnitKey key=submarine ? LegacyUnitKey{LegacyUnitFamily::People,"Peop.Auto",61} :
          LegacyUnitKey{LegacyUnitFamily::People,"k.unit.mdef.sh00",0};
      const auto source=ExtractLegacyUnitProfile(*g_super.m_context,key);
      const auto route=ReadLegacyPeopleRoute(*g_super.m_context,key);
      const auto profile=PrepareLegacyShipPlacement(*g_super.m_context,source,1);
      PhysicsWorld world(definition);
      SpawnRequest request;
      request.mode=SpawnMode::Waterborne; request.body=profile.body;
      request.pose=PhysicsPoseForLegacyModel(source,profile.modelCOM);
      const auto boat=world.Spawn(request);
      Require(boat.status==SpawnStatus::Created,"ship spawn failed");
      for (unsigned i=0;i<120;++i) world.Tick();
      BodyState state;
      rr2nw::navigation::WaterFollower pilot;
      const auto local=LegacyModelToPhysicsLocal(profile.modelCOM);
      for (std::size_t node=1;node<route.nodes.size();++node) {
        const auto marker=route.nodes[node],from=route.nodes[node-1];
        const double yaw=std::atan2(marker.x-from.x,marker.z-from.z);
        const auto offset=RotateVector({0,std::sin(.5*yaw),0,std::cos(.5*yaw)},local);
        rr2nw::navigation::VehiclePathPoint goal{Add(marker,offset),.65,.8};
        goal.marker=rr2nw::navigation::VehicleRouteMarker{marker,local};
        unsigned ticks=0;
        bool arrived=false;
        double maxHeight=0,minUp=1,maxTrim=0,astern=0;
        while (!arrived && ticks<3000) {
          const auto status=pilot.Update(world,boat.body,goal,profile.body.boat.speed);
          if (status==rr2nw::navigation::VehicleFollowStatus::Stalled) {
            Require(world.Read(boat.body,state),"lost stalled ship");
            const auto p=state.pose.position,f=RotateVector(state.pose.rotation,{0,0,1});
            const double initial=std::atan2(f.x,f.z);
            std::cout<<"water stall pose="; PrintPoint(p);
            std::cout<<" yaw="<<initial<<" target="; PrintPoint(goal.center);
            std::cout<<std::endl;
            throw std::runtime_error("no physical water passage to node "+std::to_string(node));
          }
          Require(status!=rr2nw::navigation::VehicleFollowStatus::Invalid,"ship drive failed");
          world.Tick();
          ++ticks;
          Require(world.Read(boat.body,state),"lost ship");
          BoatTrim trim;
          Require(world.ReadBoatTrim(boat.body,trim),"lost boat trim");
          maxTrim=(std::max)(maxTrim,trim.target);
          const auto nose=RotateVector(state.pose.rotation,{0,0,1});
          astern=(std::max)(astern,-(nose.x*state.linearVelocity.x+nose.z*state.linearVelocity.z));
          auto actual=request;
          actual.mode=SpawnMode::Airborne;
          actual.pose=state.pose;
          Require(world.PlacementClearOfLevel(actual),"floating hull intersected level geometry");
          const auto placement=LegacyModelPlacement(state.pose,profile.modelCOM);
          const double heightError=placement.transform[1][3]-(source.modelOrigin.y-source.subjectOrigin.y)-*definition->scene.waterHeight;
          if (std::abs(heightError)>std::abs(maxHeight)) maxHeight=heightError;
          minUp=(std::min)(minUp,RotateVector(state.pose.rotation,{0,1,0}).y);
          // Arena publishes the arrival after the same physical tick as
          // the braking command, including its residual linear momentum.
          arrived=status==rr2nw::navigation::VehicleFollowStatus::Arrived;
        }
        Require(world.Read(boat.body,state),"lost ship");
        const auto model=LegacyModelPlacement(state.pose,profile.modelCOM);
        const auto forward=RotateVector(state.pose.rotation,{0,0,1});
        const double miss=std::hypot(model.transform[0][3]-marker.x,model.transform[2][3]-marker.z);
        std::cout<<"ship-course node="<<node<<" ticks="<<ticks<<" miss_m="<<miss<<" heading="<<std::atan2(forward.x,forward.z)
                 <<" waterline_offset_m="<<maxHeight<<" commanded_immersion_m="<<maxTrim<<" min_up_y="<<minUp
                 <<" astern_mps="<<astern<<" at="; PrintPoint(state.pose.position); std::cout<<std::endl;
        Require(arrived && miss<.66,"ship did not arrive at its authored marker");
      }
      std::cout<<"ship-course PASS legs="<<route.nodes.size()-1<<std::endl;
      return 0;
    }
    if (infantryFooting) {
      PhysicsWorld world(definition);
      unsigned examined=0,accepted=0;
      for (const auto& source:sources) {
        const auto profile=SelectLegacyMovementProfile(source,1);
        if (!profile) continue;
        ++examined;
        const auto request=GroundSpawnAtLegacyMarker(world,source,*profile);
        const auto placed=request ? world.Spawn(*request) : SpawnResult{SpawnStatus::NoSupport};
        CharacterSupport contact;
        if (placed.status==SpawnStatus::Created) {
          for (unsigned tick=0;tick<40;++tick) world.Tick();
          Require(world.ReadCharacterSupport(placed.body,contact),"lost character support");
          Require(world.Remove(placed.body),"character teardown failed");
          if (contact.grounded) { ++accepted; continue; }
        }
        std::cout<<"infantry "<<source.key.name<<" marker "; PrintPoint(source.modelOrigin);
        std::cout<<" status "<<int(placed.status)<<" floor "<<(request ? request->centerSupportY.value_or(0) : 0);
        double terrain=0,top=0;
        if (SampleTerrainHeight(definition->terrain,source.modelOrigin.x,source.modelOrigin.z,terrain))
          std::cout<<" terrain "<<terrain;
        if (world.SampleDriveSurface(source.modelOrigin.x,source.modelOrigin.z,
            definition->bounds.minimum.y,definition->bounds.maximum.y,top)) std::cout<<" top "<<top;
        ReportClearNeighbor(world,source,*profile); std::cout<<std::endl;
      }
      std::cout<<"infantry grounded "<<accepted<<" of "<<examined<<std::endl;
      Require(examined && accepted==examined,"incomplete infantry placement");
      return 0;
    }
    if (parkedFooting) {
      PhysicsWorld world(definition);
      unsigned examined=0,parked=0;
      if (waterFooting) for (const auto& source:BuildLegacyPeopleArchetypes(*g_super.m_context)) {
        if (source.motionSource!="People.ON_WATER") continue;
        std::cout<<"water archetype "<<source.model<<" geometry "<<source.bounds.vertexFingerprint<<' '<<std::flush;
        const auto profile=PrepareLegacyShipPlacement(*g_super.m_context,source,1);
        std::cout<<"displacement_kg "<<profile.body.mass<<" draft_m "<<profile.body.boat.draft<<std::endl;
      }
      for (const auto& source:sources) {
        const bool missionShip=source.key.family==LegacyUnitFamily::People && source.motionSource=="People.ON_WATER";
        if (waterFooting) {
          if (!missionShip && source.attribute!="taxi.attr.wtr_boat") continue;
        } else if (source.key.family!=LegacyUnitFamily::Taxi || source.dead || source.notCreated) continue;
        if (aircraftFooting && source.motionSource.find("Vehicle.CVesselEmv.")==std::string::npos) continue;
        ++examined;
        const auto profile=missionShip ? PrepareLegacyShipPlacement(*g_super.m_context,source,1) :
            PrepareLegacyParkedProfile(*g_super.m_context,source,1);
        const bool boat=profile.body.motion==MotionKind::Boat;
        const auto origin=source.modelOrigin;
        const auto request=boat ? WaterSpawnForLegacyModel(source,profile) : GroundSpawnAtLegacyMarker(world,source,profile);
        const auto placed=request ? world.Spawn(*request) : SpawnResult{SpawnStatus::NoSupport};
        std::cout<<source.key.name<<'/'<<source.key.occurrence<<' '<<source.attribute<<" marker "; PrintPoint(origin);
        if (boat) std::cout<<" draft_m "<<profile.body.boat.draft<<" mass_kg "<<profile.body.mass;
        std::cout<<" status "<<int(placed.status);
        if (placed.status==SpawnStatus::Created) {
          BodyState initial,settled;
          Require(world.Read(placed.body,initial),"missing parked vehicle");
          for (unsigned tick=0;tick<60;++tick) world.Tick();
          bool bearing=false;
          Require(world.Read(placed.body,settled) && world.ReadVehicleGrounded(placed.body,bearing),"lost parked vehicle");
          const auto drift=Length(Sub(settled.pose.position,initial.pose.position));
          bool supported=bearing;
          if (boat) {
            const auto model=LegacyModelPlacement(settled.pose,profile.modelCOM);
            const double line=model.transform[1][3]+source.bounds.minimum.y+profile.body.boat.draft;
            const auto up=RotateVector(settled.pose.rotation,{0,1,0});
            supported=definition->scene.waterHeight && std::abs(line-*definition->scene.waterHeight)<.1 && up.y>.99;
            std::cout<<" afloat "<<supported;
          } else std::cout<<" grounded "<<bearing;
          if (supported && drift<.1) ++parked;
          std::cout<<" drift_m "<<drift;
          Require(world.Remove(placed.body),"parked vehicle removal failed");
        } else if (placed.status==SpawnStatus::Occupied || placed.status==SpawnStatus::NoSupport) {
          ReportClearNeighbor(world,source,profile);
        }
        std::cout<<std::endl;
      }
      Require(examined && parked==examined,"incomplete parked vehicle placements");
      std::cout<<mode.substr(2)<<" PASS markers="<<parked<<'\n';
      return 0;
    }
    if (guideway) {
      const LegacyUnitKey key{LegacyUnitFamily::People,"Train.00",0};
      const auto source=ExtractLegacyUnitProfile(*g_super.m_context,key);
      const auto profile=SelectLegacyHoverPlacement(*g_super.m_context,source,1).value();
      PhysicsWorld world(definition);
      SpawnRequest request;
      request.body=profile.body;
      request.mode=SpawnMode::Airborne;
      request.pose=PhysicsPoseForLegacyModel(source,profile.modelCOM);
      const auto pos=request.pose.position;
      const auto start=world.CheckPlacement(request);
      std::cout<<"guideway marker "; PrintPoint(source.subjectOrigin);
      std::cout<<" body "; PrintPoint(pos);
      std::cout<<" status "<<int(start.status)<<std::endl;
      const auto route=ReadLegacyPeopleRoute(*g_super.m_context,key);
      const double renderY=source.modelOrigin.y-source.subjectOrigin.y;
      if (mode=="--guideway-sweep" || driveGuideway || overlapGuideway) {
        const auto readPose=[](Pose& pose) {
          double yaw,pitch;
          if (!(std::cin>>pose.position.x)) { Require(std::cin.eof(),"invalid COM coordinate"); return false; }
          Require(bool(std::cin>>pose.position.y>>pose.position.z>>yaw>>pitch),"expected com_x com_y com_z yaw pitch");
          Require(std::isfinite(yaw) && std::isfinite(pitch),"invalid guideway attitude");
          pose.rotation=rr2nw::navigation::GuidewayAttitude(yaw,pitch);
          return true;
        };
        std::size_t marker=0;
        double clearance=0;
        if (driveGuideway) {
          Require(bool(std::cin>>marker) && marker<route.nodes.size(),"expected original marker index");
          Require(readPose(request.pose),"missing guideway start pose");
        } else if (!overlapGuideway) {
          Require(bool(std::cin>>clearance) && std::isfinite(clearance) && clearance>=0,
              "expected sweep clearance in metres before pose pairs");
        }
        const auto vehicle=world.Spawn(request);
        Require(vehicle.status==SpawnStatus::Created,"guideway probe needs a clear starting pose");
        rr2nw::navigation::GuidewayRecording recording{request.pose,{}};
        std::cin.tie(nullptr);
        Pose a,b;
        unsigned legs=0;
        while (readPose(a)) {
          if (overlapGuideway) {
            std::vector<HullOverlap> hits;
            Require(world.InspectHullOverlaps(vehicle.body,a,hits),"could not inspect guideway pose");
            std::sort(hits.begin(),hits.end(),[](const auto& a,const auto& b) { return a.depth>b.depth; });
            std::set<std::pair<SurfaceId,UnitId>> reported;
            std::cout<<"pose "<<legs<<" overlaps "<<hits.size()<<std::endl;
            for (const auto& hit:hits) if (reported.emplace(hit.surface,hit.unit).second) {
              std::cout<<"surface "<<hit.surface<<" terrain "<<world.IsTerrainSurface(hit.surface);
              if (hit.unit) std::cout<<" unit "<<hit.unit;
              else for (std::size_t i=0;i<definition->scene.placements.size();++i)
                if (world.SurfaceForPlacement(i)==hit.surface) {
                  const auto& placement=definition->scene.placements[i];
                  std::cout<<" placement "<<i<<" model "<<placement.model<<" origin ";
                  PrintPoint(TransformPoint(placement,{0,0,0})); break;
                }
              std::cout<<" depth_m "<<hit.depth<<" at "; PrintPoint(hit.point); std::cout<<std::endl;
            }
          } else if (driveGuideway) {
            Require(!cookPoses || recording.stops.size()<64,"guideway recording exceeds the format limit");
            const auto speed=LegacySourceValue(source,"m_speed");
            const auto actual=DriveGuidewayStop(world,vehicle.body,a,speed);
            Require(actual.has_value(),"guideway drive stopped before pose "+std::to_string(legs+1));
            std::cout<<"guideway pose leg="<<legs+1; PrintGuidewayPose(*actual); std::cout<<std::endl;
            if (cookPoses) recording.stops.push_back(a);
          } else {
            Require(readPose(b),"incomplete guideway sweep pair");
            std::cout<<world.ClearHoverMotion(vehicle.body,a,b,clearance)<<'\n';
          }
          ++legs;
        }
        Require(legs>0,"no guideway segments supplied");
        if (driveGuideway) {
          BodyState state;
          Require(world.Read(vehicle.body,state),"lost wagon at final marker");
          const auto center=Add(Add(route.nodes[marker],{0,renderY,0}),
              RotateVector(state.pose.rotation,LegacyModelToPhysicsLocal(profile.modelCOM)));
          const double miss=Length(Sub(state.pose.position,center));
          Require(miss<.55,"driven path missed the original route marker");
          if (cookPoses) {
            using namespace rr2nw::navigation;
            const GroundTileArchive archive(definition,GroundTileArchive::UserDirectory());
            PublishGuideway(archive.Directory(),recording,Add(route.nodes[marker],{0,renderY,0}),
                LegacyModelToPhysicsLocal(profile.modelCOM),state);
          }
          std::cout<<mode.substr(2)<<" PASS legs="<<legs<<" node="<<marker<<" ticks="<<world.TickNumber()<<" miss_m="<<miss<<std::endl;
        }
        return 0;
      }
      if (guidewayCourse) {
        const bool single=planLeg || mode=="--guideway-leg" || mode=="--guideway-bake-leg";
        std::size_t node=1;
        if (single || traceCourse || mode=="--guideway-course-from") {
          auto& p=request.pose.position; auto& q=request.pose.rotation;
          Require(bool(std::cin>>node>>p.x>>p.y>>p.z>>q.x>>q.y>>q.z>>q.w) && node>0 && node<route.nodes.size(),
              "expected next_node com_x com_y com_z qx qy qz qw on stdin");
        }
        const auto stop=single ? node+1 : route.nodes.size();
        const auto first=node;
        const auto spawned=world.Spawn(request);
        Require(spawned.status==SpawnStatus::Created,"failed to spawn wagon");
        auto handle=spawned.body;
        Require(route.nodes.size()>1,"wagon has no route legs");
        rr2nw::navigation::HoverFollower pilot;
        using rr2nw::navigation::GroundTileArchive;
        GroundTileArchive archive(definition,GroundTileArchive::UserDirectory());
        Require(!bakeGuideway || !archive.Directory().empty(),"guideway bake needs a writable navigation cache");
        const auto packagedFile=LevelNavigationFiles(directory);
        pilot.SetPassageDirectory(traceCourse ? std::filesystem::path{} : archive.Directory(),bakeGuideway,[&](const std::filesystem::path& name) {
          const auto file=packagedFile(name);
          if (mode=="--guideway-leg" && !file.empty() && std::filesystem::is_regular_file(file))
            std::cout<<"guideway packaged candidate "<<name.string()<<'\n';
          return file;
        });
        const auto speed=LegacySourceValue(source,"m_speed");
        Require(profile.modelCOM.x==0 && profile.modelCOM.z==0,"expected a centred wagon");
        if (planLeg) {
          using namespace rr2nw::navigation;
          const auto marker=Add(route.nodes[node],{0,renderY,0});
          const auto offset=LegacyModelToPhysicsLocal(profile.modelCOM);
          Require(!archive.Directory().empty(),"guideway bake needs a writable navigation cache");
          const auto packaged=LevelNavigationFiles(directory);
          std::vector<Pose> withdrawal,knownPassage;
          std::size_t previousNode=0;
          if (std::cin>>previousNode) {
            Pose prior;
            auto& p=prior.position; auto& q=prior.rotation;
            Require(previousNode+1==node && bool(std::cin>>p.x>>p.y>>p.z>>q.x>>q.y>>q.z>>q.w),
                "expected preceding leg and departure pose");
            GuidewayRecording ingress;
            if (ReadGuidewayRecording(archive.Directory(),Add(Add(route.nodes[previousNode],{0,renderY,0}),offset),
                prior,ingress,packaged)) {
              for (auto it=ingress.stops.rbegin()+1;it!=ingress.stops.rend();++it) withdrawal.push_back(*it);
              withdrawal.push_back(ingress.approach);
            }
          } else Require(std::cin.eof(),"invalid preceding leg");
          const auto q=request.pose.rotation;
          const Pose opposite{request.pose.position,{-q.z,q.w,q.x,-q.y}};
          GuidewayRecording alternative;
          if (ReadGuidewayRecording(archive.Directory(),Add(marker,offset),opposite,alternative,packaged))
            knownPassage=std::move(alternative.stops);
          unsigned attempts=0;
          const auto reset=[&] {
            Require(world.Remove(handle),"could not reset trial vehicle");
            const auto replacement=world.Spawn(request);
            Require(replacement.status==SpawnStatus::Created,"could not restart trial vehicle");
            handle=replacement.body;
            return false;
          };
          const auto drive=[&](const std::vector<Pose>& stops) {
            if (stops.empty() || stops.size()>64) return false;
            const auto miss=[&](Pose pose){return Length(Sub(pose.position,Add(marker,RotateVector(pose.rotation,offset))));};
            if (miss(stops.back())>=GuidewayRecording::GoalTolerance) return false;
            const auto begin=world.TickNumber();
            std::optional<BodyState> actual;
            ++attempts;
            for (std::size_t i=0;i<stops.size();++i) {
              actual=DriveGuidewayStop(world,handle,stops[i],speed);
              if (actual) continue;
              if (attempts<=4) std::cout<<"guideway drive refused candidate="<<attempts<<" leg="<<i+1
                  <<" of="<<stops.size()<<std::endl;
              // This laboratory contains one vehicle and static level geometry.
              // Every physical trial starts from the original approach at rest.
              return reset();
            }
            if (miss(actual->pose)>=.55) return reset();
            PublishGuideway(archive.Directory(),{request.pose,stops},marker,offset,*actual);
            std::cout<<"guideway-plan-leg PASS node="<<node<<" stops="<<stops.size()<<" attempts="<<attempts
                <<" ticks="<<world.TickNumber()-begin<<" miss_m="
                <<miss(actual->pose)<<std::endl;
            return true;
          };
          Require(PlanGuidewayRecording(world,handle,request.pose,marker,offset,drive,withdrawal,knownPassage),
              "offline guideway search exhausted its samples");
          return 0;
        }
        unsigned idle=0;
        BodyState state;
        Require(world.Read(handle,state),"lost wagon at departure");
        rr2nw::navigation::GuidewayRecording trace{state.pose,{}};
        unsigned traced=0;
        if (traceCourse) Require(!archive.Directory().empty(),"guideway trace needs an output cache");
        std::cout<<"guideway start node="<<node; PrintGuidewayPose(state); std::cout<<std::endl;
        std::vector<double> pilotMilliseconds;
        auto lastMotion=request.pose.position;
        for (unsigned tick=1;node<stop && tick<=130000;++tick) {
          const auto goal=Add(route.nodes[node],{0,renderY+profile.modelCOM.y,0});
          const auto marker=Add(route.nodes[node],{0,renderY,0});
          const auto offset=LegacyModelToPhysicsLocal(profile.modelCOM);
          const auto pilotStart=std::chrono::steady_clock::now();
          const auto command=pilot.Update(world,handle,marker,speed,true,offset);
          pilotMilliseconds.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-pilotStart).count());
          Require(command!=rr2nw::navigation::HoverStatus::Invalid,"invalid guideway intent");
          world.Tick();
          Require(world.Read(handle,state),"lost wagon body");
          if (Length(Sub(state.pose.position,lastMotion))>.2) { lastMotion=state.pose.position; idle=0; }
          else ++idle;
          if (idle>600) {
            std::cout<<"guideway stopped node="<<node; PrintGuidewayPose(state);
            std::cout<<" angular_velocity "; PrintPoint(state.angularVelocity);
            std::cout<<" goal "; PrintPoint(goal); std::cout<<std::endl;
            break;
          }
          if (command==rr2nw::navigation::HoverStatus::Arrived) {
            Require(Length(Sub(state.pose.position,Add(marker,RotateVector(state.pose.rotation,offset))))<.55,"guideway advanced outside the marker");
            if (traceCourse) {
              const double miss=Length(Sub(state.pose.position,Add(marker,RotateVector(state.pose.rotation,offset))));
              if (miss<rr2nw::navigation::GuidewayRecording::GoalTolerance && trace.Simplify(world,handle,state.pose)) {
                PublishGuideway(archive.Directory(),trace,marker,offset,state);
                ++traced;
              } else std::cout<<"guideway trace omitted node="<<node<<std::endl;
              trace={state.pose,{}};
            }
            std::cout<<"guideway node="<<node<<" tick="<<tick;
            PrintGuidewayPose(state); std::cout<<std::endl;
            ++node; idle=0;
          } else if (traceCourse) trace.Observe(state.pose);
        }
        if (!pilotMilliseconds.empty()) {
          const auto slowTick=1+std::distance(pilotMilliseconds.begin(),std::max_element(pilotMilliseconds.begin(),pilotMilliseconds.end()));
          std::sort(pilotMilliseconds.begin(),pilotMilliseconds.end());
          std::cout<<"guideway pilot_ms p99="<<pilotMilliseconds[(pilotMilliseconds.size()-1)*99/100]
              <<" max="<<pilotMilliseconds.back()<<" slowest_tick="<<slowTick<<std::endl;
        }
        Require(node==stop,"incomplete guideway course");
        if (traceCourse) {
          std::cout<<"guideway traced "<<traced<<" of "<<node-first<<" legs\n";
          Require(traced==node-first,"incomplete guideway recording");
        }
        std::cout<<mode.substr(2)<<" PASS legs="<<node-first<<" baked="<<pilot.BakedPassages()
            <<" loaded="<<pilot.LoadedPassages()<<std::endl;
        return 0;
      }
      unsigned clear=0;
      std::vector<std::size_t> unavailable;
      for (std::size_t i=0;i<route.nodes.size();++i) {
        const auto marker=route.nodes[i];
        const auto direction=i+1<route.nodes.size() ? Sub(route.nodes[i+1],marker) : Sub(marker,route.nodes[i-1]);
        if (Horizontal(direction)<1e-6) continue;
        const auto fits=[&](double yaw) {
          auto probe=request;
          probe.pose.rotation={0,std::sin(.5*yaw),0,std::cos(.5*yaw)};
          probe.pose.position=Add(marker,RotateVector(probe.pose.rotation,LegacyModelToPhysicsLocal(profile.modelCOM)));
          probe.pose.position.y+=renderY;
          return world.CheckPlacement(probe).status==SpawnStatus::Created;
        };
        if (fits(std::atan2(direction.x,direction.z))) { ++clear; continue; }
        int degrees=0;
        while (degrees<360 && !fits(degrees*3.14159265358979323846/180)) degrees+=2;
        if (degrees==360) unavailable.push_back(i);
      }
      std::cout<<"guideway placements at route nodes render_offset "<<renderY<<" clear "<<clear<<" total "<<route.nodes.size()<<std::endl;
      std::cout<<"guideway no upright fit at sampled headings (authored or 2 degree grid): "<<unavailable.size()<<" nodes";
      for (const auto i:unavailable) std::cout<<' '<<i;
      std::cout<<std::endl;
      Require(start.status==SpawnStatus::Created,"original wagon hull overlaps at station");
      return 0;
    }
    if (groundCourse) {
      const bool walker=mode=="--walker-footing";
      PhysicsWorld world(definition);
      std::set<unsigned> testedSlopes;
      unsigned placed=0,examined=0;
      for (const auto& source:sources) {
        if (!roadCourse && (source.key.family!=footing->family || (source.attribute!=footing->firstAttribute &&
            source.attribute!=footing->secondAttribute))) continue;
        const std::optional<LegacyMovementProfile> movement=roadCourse ?
            SelectLegacyRoadVehicle(*g_super.m_context,source,1) : footing->profile(*g_super.m_context,source,1);
        if (!movement) continue;
        const auto& profile=*movement;
        if (mode=="--mount-footing" && testedSlopes.insert(profile.body.profile).second) CheckRetailMountSlope(profile);
        if (mode=="--cart-footing" && testedSlopes.insert(profile.body.profile).second) CheckRetailCartSlope(profile);
        const auto origin=source.modelOrigin;
        const bool parked=source.key.family==LegacyUnitFamily::Taxi;
        const auto grounded=GroundSpawnAtLegacyMarker(world,source,profile);
        ++examined;
        if (!grounded) {
          std::cout<<"ground marker="<<source.key.name<<"/"<<source.key.occurrence<<" has no support layer at ";
          PrintPoint(origin); ReportClearNeighbor(world,source,profile); std::cout<<std::endl;
          continue;
        }
        const auto& request=*grounded;
        double floor=0;
        SurfaceId layer=0;
        const bool hasFloor=world.SampleDriveSurface(request.pose.position.x,request.pose.position.z,
            definition->bounds.minimum.y,request.supportMaximumY,floor,&layer);
        const auto placement=world.Spawn(request);
        double left=0,right=0,front=0,back=0;
        const auto p=request.pose.position;
        SampleTerrainHeight(definition->terrain,p.x-.5,p.z,left);
        SampleTerrainHeight(definition->terrain,p.x+.5,p.z,right);
        SampleTerrainHeight(definition->terrain,p.x,p.z+.5,front);
        SampleTerrainHeight(definition->terrain,p.x,p.z-.5,back);
        std::cout<<"ground marker="<<source.key.name<<"/"<<source.key.occurrence<<" y="<<origin.y<<" floor="<<floor<<" has_floor="<<hasFloor
                 <<" layer="<<layer<<" slope_deg="<<std::atan(std::hypot(right-left,front-back))*57.29578
                 <<" status="<<int(placement.status)<<std::endl;
        if (placement.status!=SpawnStatus::Created) {
          std::cout<<"  support_window ["<<request.supportMinimumY<<", "<<request.supportMaximumY<<"] slope_limit "
                   <<request.maximumSlopeRadians<<std::endl;
          if (parked) {
            auto anchored=request;
            if (world.SelectGroundLayer(anchored,false)) {
              const auto wider=world.CheckPlacement(anchored);
              anchored.supportMinimumY=request.supportMinimumY;
              anchored.supportMaximumY=request.supportMaximumY;
              std::cout<<"  centre_layer "<<anchored.centerSupportY.value_or(0)<<" wide_status "<<int(wider.status)
                       <<" authored_window_status "<<int(world.CheckPlacement(anchored).status)<<std::endl;
            }
          }
          double markerFloor=0,highest=0;
          if (world.SampleDriveSurface(origin.x,origin.z,definition->bounds.minimum.y,origin.y+2,markerFloor) &&
              world.SampleDriveSurface(origin.x,origin.z,definition->bounds.minimum.y,definition->bounds.maximum.y,highest))
            std::cout<<"  authored floor "<<markerFloor<<" highest "<<highest<<'\n';
          for (const auto& axle:profile.body.chassis.axles) {
            std::cout<<"  axle_z "<<axle.attachment.z<<" floor_left_right";
            for (const double side:{-1.,1.}) {
              auto site=axle.attachment;
              site.x*=side;
              site=Add(p,RotateVector(request.pose.rotation,site));
              double height=0;
              if (world.SampleDriveSurface(site.x,site.z,request.supportMinimumY,request.supportMaximumY,height)) std::cout<<' '<<height;
              else std::cout<<" missing";
            }
            std::cout<<'\n';
          }
          ReportClearNeighbor(world,source,profile); std::cout<<std::endl;
          if (parked) continue;
          const auto authoredRoute=ReadLegacyPeopleRoute(*g_super.m_context,source.key);
          const auto leg=Sub(authoredRoute.nodes.at(authoredRoute.next),authoredRoute.nodes.at(authoredRoute.previous));
          const double length=Horizontal(leg);
          for (double distance=.25;distance<length && distance<=40;distance+=.25) {
            const auto shift=Scale(leg,distance/length);
            auto candidate=request;
            candidate.pose.position=Add(candidate.pose.position,shift);
            candidate.supportMaximumY=origin.y+shift.y+2;
            if (!world.SelectGroundLayer(candidate,source.motionSource=="People.ON_LAND") ||
                world.CheckPlacement(candidate).status!=SpawnStatus::Created) continue;
            std::cout<<"first clear point along route distance_m "<<distance<<" marker ";
            PrintPoint(Add(origin,shift)); std::cout<<std::endl;
            break;
          }
          continue;
        }
        BodyState start,end;
        Require(world.Read(placement.body,start),"missing body at placement");
        double drift=0;
        for (unsigned tick=0;tick<60;++tick) {
          world.Tick();
          Require(world.Read(placement.body,end),"ground body lost during settling");
          drift=(std::max)(drift,Length(Sub(end.pose.position,start.pose.position)));
        }
        std::vector<WheelState> feet;
        Require(world.ReadWheels(placement.body,feet) && feet.size()==2*profile.body.chassis.axles.size(),"missing ground contact stations");
        bool sideBearing[2]={};
        for (std::size_t i=0;i<feet.size();++i) if (feet[i].bearing && feet[i].surface)
          sideBearing[i%2]=true;
        const bool bearing=sideBearing[0] && sideBearing[1] &&
            (!walker || ((feet[4].contact || feet[6].contact) && (feet[5].contact || feet[7].contact)));
        const auto settled=end.pose.position;
        if (drift>=.12) {
          std::cout<<"unsettled "<<source.key.name<<" delta_m "; PrintPoint(Sub(settled,start.pose.position));
          std::cout<<" velocity_m_s "; PrintPoint(end.linearVelocity);
          std::cout<<" initial_up "; PrintPoint(RotateVector(start.pose.rotation,{0,1,0}));
          std::cout<<" final_up "; PrintPoint(RotateVector(end.pose.rotation,{0,1,0})); std::cout<<'\n';
        }
        double forwardSpace=8,reverseSpace=8;
        const bool checkObstruction=roadCourse || mode=="--amphibian-footing";
        if (checkObstruction) {
          Require(world.ChassisHullClearance(placement.body,8,profile.body.chassis.slopeRadians,forwardSpace) &&
              world.ChassisHullClearance(placement.body,-8,profile.body.chassis.slopeRadians,reverseSpace),"missing clearance");
          std::cout<<"straight clearance forward_m="<<forwardSpace<<" reverse_m="<<reverseSpace<<std::endl;
        }
        // A garage can face a wall. Depart through its open side, selected
        // before motion from the complete hull at its resting attitude.
        const bool reverse=checkObstruction && forwardSpace<=4 && reverseSpace>5;
        const double direction=reverse ? -1. : 1.;
        Require(world.Drive(placement.body,direction*3,0),"ground drive refused");
        for (unsigned tick=0;tick<100;++tick) world.Tick();
        Require(world.Read(placement.body,end),"ground body lost while driving");
        const double progress=Dot(Sub(end.pose.position,settled),source.forward);
        const bool travelled=direction*progress>4;
        if (!travelled) {
          double clearance=0;
          UnitId obstacle=0;
          SurfaceId surface=0;
          world.ChassisHullClearance(placement.body,direction*8,profile.body.chassis.slopeRadians,
              clearance,&obstacle,&surface);
          std::cout<<"short departure position "; PrintPoint(end.pose.position);
          std::cout<<" settled "; PrintPoint(settled);
          std::cout<<" forward "; PrintPoint(source.forward);
          std::cout<<" end_forward "; PrintPoint(RotateVector(end.pose.rotation,{0,0,1}));
          std::cout<<" speed "; PrintPoint(end.linearVelocity);
          std::cout<<" clearance_m="<<clearance<<" obstacle="<<obstacle<<" surface="<<surface<<std::endl;
        }
        Require(world.Remove(placement.body),"ground teardown failed");
        if (bearing && drift<.12 && travelled) ++placed;
        std::cout<<"footing "<<source.key.name<<" bearing="<<bearing<<" max_rest_drift_m="<<drift<<" drive_m="<<progress<<std::endl;
      }
      const auto level=directory.filename();
      const auto expected=roadCourse ? (level=="Level.04D" ? 32u : level=="Level.05D" ? 50u : 0u) :
          level=="Level.01N" ? footing->nightCount : footing->count;
      Require(expected && examined==expected && placed==examined,"incomplete ground placements");
      std::cout<<mode<<" PASS markers="<<placed<<std::endl;
      return 0;
    }
    if (mode=="--player-start" || mode=="--station-departure") {
      const auto player=std::find_if(sources.begin(),sources.end(),[](const auto& unit){return unit.key.family==LegacyUnitFamily::Vehicle;});
      Require(player!=sources.end() && player->wheelSphere,"missing original walking player");
      PhysicsWorld world(definition);
      const auto request=LegacyPlayerSpawn(*player,1,world);
      if (mode=="--station-departure") {
        const auto taxi=std::find_if(sources.begin(),sources.end(),[](const auto& source){return source.model=="sk.taxi.vhl_roll";});
        Require(taxi!=sources.end(),"missing retail Roller at the station");
        const auto roller=PrepareLegacyRollerPlacement(*g_super.m_context,*taxi,2);
        CheckRetailStationDeparture(definition,request,roller.body);
        return 0;
      }
      const auto marker=player->wheelSphere->center;
      const auto spawn=world.Spawn(request);
      Require(spawn.status==SpawnStatus::Created,"viewpoint placement refused: "+std::to_string(int(spawn.status)));
      BodyState start;
      Require(world.Read(spawn.body,start),"missing spawned body");
      const double shift=std::hypot(start.pose.position.x-marker.x,start.pose.position.z-marker.z);
      Require(shift<=player->wheelSphere->radius+.00001 && spawn.surface==request.requiredSurface,"player changed start layer or exceeded its footprint");
      for(unsigned i=0;i<40;++i) world.Tick();
      BodyState end; CharacterSupport support;
      Require(world.Read(spawn.body,end) && world.ReadCharacterSupport(spawn.body,support) && support.grounded &&
          support.surface==spawn.surface && std::abs(end.pose.position.y-start.pose.position.y)<.05,"fresh player did not stay supported on the start platform");
      std::cout<<"player-start PASS level="<<directory.filename().string()<<" marker_y="<<marker.y<<" body_y="<<start.pose.position.y
          <<" horizontal_shift="<<shift<<" native_support="<<support.surface<<" settle_dy="<<end.pose.position.y-start.pose.position.y<<'\n';
      return 0;
    }
    if (mode=="--roller-road-edge" || mode=="--roller-station-brake" || mode=="--roller-crest-sweep") {
      const auto model=std::find_if(sources.begin(),sources.end(),[](const auto& source){return source.model=="sk.taxi.vhl_roll";});
      Require(model!=sources.end(),"missing retail roller model");
      const auto profile=PrepareLegacyRollerPlacement(*g_super.m_context,*model,1);
      if (mode=="--roller-road-edge") CheckRetailRollerRoadEdge(definition,profile.body);
      else if (mode=="--roller-crest-sweep") MeasureRetailRollerCrests(profile.body);
      else CheckRetailRollerStation(definition,profile.body);
      return 0;
    }
    if (population) {
      CheckPopulation(definition,mode=="--population-s25",sources);
      return 0;
    }
    if (rawRefusal) {
      try {
        LegacyPhysicsSession session(definition,*g_super.m_context);
      } catch (const LegacySpawnFailure& refusal) {
        Require(refusal.owner.family==LegacyUnitFamily::Taxi && refusal.owner.occurrence==42 &&
            refusal.status==SpawnStatus::Occupied,"unexpected first raw marker refusal: "+std::string(refusal.what()));
        Require(Continuation()==before,"failed startup mutated live campaign continuation");
        std::cout<<"raw-parking-refusal PASS "<<refusal.what()<<" continuation=unchanged\n";
        return 0;
      }
      throw std::runtime_error("initial physics session unexpectedly accepted the overlapping raw aircraft");
    }
    if (parkedGround) {
      CheckRetailParkedGround(definition,*g_super.m_context,sources);
      Require(Continuation()==before,"parked vehicle admission mutated campaign continuation");
      return 0;
    }
    if (missionSpawn) {
      auto expected=before;
      if (jeepRoute) {
        const auto guide=ExtractLegacyUnitProfile(*g_super.m_context,{LegacyUnitFamily::People,"m.unit.ms25.jp00",0});
        const auto route=ReadLegacyPeopleRoute(*g_super.m_context,guide.key);
        std::optional<unsigned> wait;
        if (patrol) {
          Require(Continuation()==before,"route preflight mutated mission continuation");
          wait=WaitForGuideStart(guide,route,35);
          expected=Continuation();
        }
        CheckRetailJeepRoute(definition,*g_super.m_context,guide,route,wait);
      }
      else if (rollerPatrol) {
        const auto guide=ExtractLegacyUnitProfile(*g_super.m_context,{LegacyUnitFamily::People,"i.unit.ms22.rl00",0});
        const auto route=ReadLegacyPeopleRoute(*g_super.m_context,guide.key);
        Require(Continuation()==before,"S22 route preflight mutated mission continuation");
        const auto wait=WaitForGuideStart(guide,route,17);
        expected=Continuation();
        CheckMissionSpawn(definition,sources,false,&route,wait);
      }
      else if (jeepSpawn) CheckJeepSpawn(definition,sources);
      else CheckMissionSpawn(definition,sources,rollerDrive);
      Require(Continuation()==expected,"physics admission mutated mission continuation");
      std::cout << "retail-mission-spawn PASS legacy="<<((patrol || rollerPatrol) ? "unchanged-after-start" : "unchanged")<<'\n';
      return 0;
    }
    {
      PhysicsWorld preflight(definition);
      for (const auto& source:sources) {
        if (source.attribute!="peop.attr.man_hc" && source.attribute!="peop.attr.war_t05") continue;
        auto profile=SelectLegacyMovementProfile(source,10000+selected.size());
        if (!profile || selected.count(profile->body.profile)) continue;
        CheckRoundtrip(source,*profile);
        auto altered=source;
        altered.bounds.vertexFingerprint^=1;
        bool driftRejected=false;
        try { (void)SelectLegacyMovementProfile(altered,profile->body.unit); }
        catch (const std::runtime_error&) { driftRejected=true; }
        Require(driftRejected,"changed known geometry was silently accepted");
        altered=source;
        altered.model+=".unexpected_model";
        bool changedModelRejected=false;
        try { (void)SelectLegacyMovementProfile(altered,profile->body.unit); }
        catch (const std::runtime_error&) { changedModelRejected=true; }
        Require(changedModelRejected,"known attribute with changed model was silently ignored or accepted");
        altered=source;
        altered.motionSource="People.ON_WATER";
        bool changedMotionRejected=false;
        try { (void)SelectLegacyMovementProfile(altered,profile->body.unit); }
        catch (const std::runtime_error&) { changedMotionRejected=true; }
        Require(changedMotionRejected,"known attribute with changed motion class was silently accepted");
        std::cout << "source profile=" << profile->name << " owner=" << std::quoted(source.key.name)
                  << " occurrence=" << source.key.occurrence << " attribute=" << source.attribute << " model=" << source.model
                  << " fingerprint=" << source.bounds.vertexFingerprint << " not_created=" << source.notCreated
                  << " dead=" << source.dead << " lab_copy_only=1 model_origin="; PrintPoint(source.modelOrigin);
        std::cout << " source_forward="; PrintPoint(source.forward);
        std::cout << " model_com="; PrintPoint(profile->modelCOM);
        std::cout << " dimensions="; PrintPoint(profile->body.dimensions);
        std::cout << " mass=" << profile->body.mass << " speed=" << profile->body.character.speed
                  << " acceleration=" << profile->body.character.acceleration << " step_up=" << profile->body.character.stepUp
                  << " step_down=" << profile->body.character.stepDown << " friction=" << profile->body.friction
                  << " slope_rad=" << profile->body.character.slopeRadians << " owner_skin=.001"
                  << " penetration_epsilon=" << PenetrationEpsilon(*profile) << '\n';
        const auto strip=SelectStrip(preflight,*definition,*profile);
        const auto wall=SelectWall(preflight,*definition,*profile);
        PrintCourse(profile->name,"straight",strip); PrintCourse(profile->name,"collision",wall);
        plans.push_back({*profile,strip,wall}); selected.insert(profile->body.profile);
      }
    }
    Require(plans.size()==2,"Level must supply both exact real soldier and walker baseline profiles");
    Require(before==Continuation(),"profile/geometry preflight changed live continuation");
    std::cout << "fixtures_frozen=1 preflight=sampled_fixture_selection continuous_clearance_proof=0"
                 " reselection_after_motion=forbidden animated_geometry=frozen_at_authored_start\n" << std::flush;
    if (!csv.parent_path().empty()) std::filesystem::create_directories(csv.parent_path());
    Trace trace(csv,definition->terrain);
    for (const auto& plan:plans) {
      PhysicsWorld world(definition);
      Straight(world,plan.profile,plan.strip,trace);
      Collision(world,plan.profile,plan.wall,trace);
      std::cout << "real-unit PASS profile=" << plan.profile.name
                << " roundtrip=source+4_cardinals drive=pass stop=pass imported_wall=pass restore=exact\n";
    }
    trace.output.flush(); Require(bool(trace.output),"trace flush failed");
    Require(before==Continuation(),"lab copies changed live campaign continuation");
    std::cout << "retail-unit-movement PASS profiles=2 live_state=unchanged trace=" << std::quoted(csv.string())
              << " scope=lab_copies_not_campaign_navigation_or_visual_animation_acceptance\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "retail-unit-movement FAIL " << error.what() << '\n';
    return 1;
  }
}
