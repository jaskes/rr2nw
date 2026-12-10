#include "LegacyPhysicsSession.h"
#include "PhysicsFingerprint.h"
#include "i/route.i"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include "obase/people/People.h"
#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace rr2nw::physics {
static std::optional<LegacyMovementProfile> PrepareLegacyPeopleTemplate(SimulationContext& context,const LegacyUnitProfile& source) {
  if (source.model=="sk.peop.kozly") return PrepareLegacyRaceBarrier(context,source,1);
  if (source.attribute=="peop.attr.vhl_roll") return PrepareLegacyRollerPlacement(context,source,1);
  if (source.attribute=="peop.attr.war_t07" || source.attribute=="peop.attr.Jeep.P1" ||
      source.attribute=="Peop.Attr.vhl_jeep")
    return PrepareLegacyJeepPlacement(context,source,1);
  if (source.attribute=="peop.attr.war_t04" || source.attribute=="peop.attr.Robot.P2" ||
      source.model=="sk.htk.robot.small" || source.model=="sk.peop.war_t02" || source.model=="sk.peop.war_t05" ||
      source.attribute=="Peop.Attr.vhl_robt" || source.attribute=="Peop.Attr.Robot.Huge.Land")
    return PrepareLegacyWalkerPlacement(context,source,1);
  if (source.attribute=="Peop.Attr.msl_torp" || source.attribute=="Peop.Attr.vhl_cpil")
    return PrepareLegacyCrawlerPlacement(context,source,1);
  if (source.attribute=="Peop.Attr.vhl_ml" || source.attribute=="Peop.Attr.vhl_wag")
    return PrepareLegacyCartPlacement(context,source,1);
  if (source.motionSource=="People.ON_WATER")
    return PrepareLegacyShipPlacement(context,source,1);
  if (source.attribute=="Peop.Attr.Car.Small" || source.attribute=="Peop.Attr.Car.SmallSpeed")
    return PrepareLegacyTrackedPlacement(context,source,1);
  if (source.motionSource=="People.NO_LAND")
    return SelectLegacyHoverPlacement(context,source,1);
  if (source.attribute=="Peop.Attr.Robot.Medium" || source.attribute=="Peop.Attr.Tank.Havy" ||
      source.attribute=="Peop.Attr.Tank.Medium" || source.attribute=="Peop.Attr.Tank.Medium.Guide" ||
      source.attribute=="Peop.Attr.Car.Buldoser")
    return PrepareLegacyHighwayGroundPlacement(context,source,1);
  if (auto road=SelectLegacyRoadVehicle(context,source,1)) return road;
  return SelectLegacyMovementProfile(source,1);
}

LegacyBodyTemplates BuildLegacyBodyTemplates(SimulationContext& context,const std::vector<LegacyUnitProfile>& people,
    const std::vector<LegacyUnitProfile>& taxis,const std::vector<LegacyUnitProfile>& tanks) {
  LegacyBodyTemplates result;
  std::vector<const LegacyUnitProfile*> chassis,unresolved;
  const auto insert=[&](const LegacyUnitProfile& source,LegacyMovementProfile profile) {
    if (!result.emplace(source.attribute,LegacyModelTemplate{source.key.family,source.model,source.motionSource,std::move(profile)}).second)
      throw std::runtime_error("duplicate physical template: "+source.attribute);
  };
  for (const auto* roster:{&people,&taxis}) for (const auto& source:*roster) {
    auto profile=source.key.family==LegacyUnitFamily::Taxi ? SelectLegacyParkedProfile(context,source,1) :
        PrepareLegacyPeopleTemplate(context,source);
    if (profile) {
      if (IsChassis(profile->body.motion)) chassis.push_back(&source);
      insert(source,std::move(*profile));
    } else unresolved.push_back(&source);
  }
  for (const auto& source:tanks) {
    if (LegacySourceValue(source,"m_isCannon") && LegacySourceValue(source,"maxSpeed")==0)
      insert(source,PrepareLegacyFixedGun(context,source,1));
    else unresolved.push_back(&source);
  }
  for (const auto* source:unresolved) for (const auto* donor:chassis) {
    if (auto shared=ShareLegacyChassis(context,*source,*donor,result.at(donor->attribute).movement)) {
      insert(*source,std::move(*shared));
      break;
    }
  }
  return result;
}

static std::string SpawnFailureMessage(const LegacyUnitProfile& source,SpawnStatus reason,
    const SpawnRequest* request,bool clearOfLevel) {
  std::ostringstream message;
  message.precision(8);
  const auto p=source.modelOrigin;
  message<<"physics spawn refused "<<source.key.name<<'/'<<source.key.occurrence<<" ("<<source.attribute
         <<"), status="<<int(reason);
  if (reason==SpawnStatus::Occupied) message<<(clearOfLevel ? " blocked by unit" : " blocked by level");
  message<<" pose=("<<p.x<<','<<p.y<<','<<p.z<<')';
  if (source.requestedParking) {
    const auto marker=*source.requestedParking;
    message<<" input=("<<marker.x<<','<<marker.y<<','<<marker.z<<')';
  }
  if (!request) message<<" no ground layer";
  else if (request->mode==SpawnMode::Grounded) {
    message<<" floor=["<<request->supportMinimumY<<','<<request->supportMaximumY<<"] surface="<<request->requiredSurface;
    if (request->centerSupportY) message<<" centerY="<<*request->centerSupportY;
  }
  return message.str();
}
LegacySpawnFailure::LegacySpawnFailure(const LegacyUnitProfile& source,SpawnStatus reason,
    const SpawnRequest* request,bool clearOfLevel)
    :std::runtime_error(SpawnFailureMessage(source,reason,request,clearOfLevel)),owner(source.key),status(reason) {}

LegacyPhysicsSession::LegacyPhysicsSession(std::shared_ptr<const WorldDefinition> definition,SimulationContext& context)
    :world_(std::move(definition)),context_(context) {
  templates_=BuildLegacyBodyTemplates(context,BuildLegacyPeopleArchetypes(context),BuildLegacyTaxiArchetypes(context),
      BuildLegacyTankArchetypes(context));
  for (const auto& source:BuildLegacyUnitProfiles(context)) {
    if (!source.dead && !source.notCreated) Activate(source);
  }
}

PhysicsWorld::BodyProfileLookup LegacyPhysicsSession::ProfilesForRestore() const {
  std::map<std::pair<std::uint32_t,std::uint64_t>,BodyDefinition> profiles;
  const auto add=[&](const BodyDefinition& body) {
    profiles.try_emplace(std::make_pair(body.profile,BodyProfileFingerprint(body)),body);
  };
  add(walkingBody_);
  for (const auto& [attribute,model]:templates_) add(model.movement.body);
  return [profiles=std::move(profiles)](std::uint32_t profile,std::uint64_t fingerprint)->std::optional<BodyDefinition> {
    const auto it=profiles.find({profile,fingerprint});
    if (it==profiles.end()) return {};
    return it->second;
  };
}

static bool AtPatrolStart(SimulationContext& context,People& actor,Point3 position) {
  if (actor.m_routeID.isNUL()) return false;
  auto* route=static_cast<IRouteObject*>(context.queryInterface(actor.m_routeID,IRouteObjectIID));
  const int node=actor.m_previousRouteNode;
  if (!route || node<0 || node>=route->GetNodeCnt()) return false;
  const auto start=route->GetNode(node);
  return position.x==start.x && position.y==start.y && position.z==start.z;
}

bool LegacyPhysicsSession::Activate(const LegacyUnitProfile& source,bool waitForActor) {
  if (source.liveOwner==-1 || source.liveSlot<0 || source.liveAttribute==-1 || source.dead || source.notCreated || !nextUnit_)
    throw std::runtime_error("invalid physical owner activation: "+source.key.name);
  LegacyBodyBinding binding{nextUnit_,source.key.family};
  binding.slot=source.liveSlot;
  binding.attribute=source.liveAttribute;
  auto& owner=ResolveOwner(source.liveOwner,binding);
  SpawnRequest request;
  if (binding.family==LegacyUnitFamily::Vehicle) {
    request=LegacyPlayerSpawn(source,binding.unit,world_);
    walkingBody_=request.body;
    const auto eye=source.vesselOrigin,center=source.wheelSphere->center;
    binding.viewOffset={eye.x-center.x,eye.y-center.y,eye.z-center.z};
    standingViewOffset_=binding.viewOffset;
  } else {
    const auto it=templates_.find(source.attribute);
    if (it==templates_.end() || it->second.family!=binding.family || it->second.model!=source.model ||
        it->second.motion!=source.motionSource)
      throw std::runtime_error("missing physical template for "+source.key.name+"/"+source.attribute);
    const auto& profile=it->second.movement;
    if (profile.body.motion==MotionKind::Drum && binding.family==LegacyUnitFamily::People)
      BindDrumSkin(source.liveOwner,binding);
    binding.modelCOM=profile.modelCOM;
    binding.fixedGuideway=profile.fixedGuideway;
    binding.soleY=profile.soleY;
    binding.subjectToModelY=source.modelOrigin.y-source.subjectOrigin.y;
    if (binding.family==LegacyUnitFamily::Taxi) binding.seatHeight=LegacySourceValue(source,"m_bornY");
    if (binding.family==LegacyUnitFamily::People) {
      binding.headingOffset=LegacySourceValue(source,"m_addRoll");
      binding.turnRate=LegacySourceValue(source,"m_rollSpeed");
      BindGunMount(source.liveOwner,binding);
    }
    if (profile.body.motion==MotionKind::Boat) {
      request=WaterSpawnForLegacyModel(source,profile);
    } else if (IsFlight(profile.body.motion) && source.motionSource=="People.NO_LAND") {
      request.mode=SpawnMode::Airborne;
      request.body=profile.body;
      request.pose=PhysicsPoseForLegacyModel(source,profile.modelCOM);
      if (profile.body.motion==MotionKind::Hover && !profile.fixedGuideway)
        request.pose.position=world_.FitHoverMarkerAboveTerrain(profile.body,request.pose.position,LegacyAirMarkerRadius);
    } else {
      // Ground actors can have markers several metres above their support.
      const auto ground=GroundSpawnAtLegacyMarker(world_,source,profile);
      if (!ground) throw LegacySpawnFailure(source,SpawnStatus::NoSupport,nullptr,false);
      request=*ground;
      binding.terrainOnly=source.motionSource=="People.ON_LAND";
    }
    request.body.unit=binding.unit;
  }
  const auto inserted=bindings_.emplace(source.liveOwner,binding);
  if (!inserted.second) throw std::runtime_error("duplicate physical owner activation: "+source.key.name);
  try {
    auto result=world_.Spawn(request);
    const auto bay=result.status==SpawnStatus::Occupied ? world_.CheckLevelPlacement(request) : PlacementResult{};
    bool actorBlocked=bay.status==SpawnStatus::Created;
    std::optional<SpawnRequest> fitted;
    if (result.status==SpawnStatus::Occupied && source.freeParkingHeading && request.mode==SpawnMode::Grounded) {
      fitted=FindParkingHeading(world_,request,source.modelOrigin,actorBlocked ? bay.surface : result.surface);
      if (!fitted && actorBlocked) fitted=FindAdjacentParking(world_,request,bay.surface);
    } else if (waitForActor && binding.family==LegacyUnitFamily::People &&
        (IsChassis(request.body.motion) || request.body.motion==MotionKind::Character) &&
        (result.status==SpawnStatus::NoSupport || (result.status==SpawnStatus::Occupied && !actorBlocked)) &&
        AtPatrolStart(context_,static_cast<People&>(owner),source.subjectOrigin))
      fitted=FitPatrolStart(world_,request,source.subjectOrigin,binding.modelCOM);
    if (fitted) {
      request=*fitted;
      result=world_.Spawn(request);
      actorBlocked=result.status==SpawnStatus::Occupied && world_.PlacementClearOfLevel(request);
      BodyState state;
      if (result.status==SpawnStatus::Created && world_.Read(result.body,state)) {
        const auto model=LegacyModelPlacement(state.pose,binding.modelCOM);
        const auto forward=RotateVector(state.pose.rotation,{0,0,1});
        echo("Movement spawn fit %s slot %d (%s) at %.3f %.3f, model %.3f %.3f, heading %.3f, surface %u",
            source.key.name.c_str(),binding.slot,source.attribute.c_str(),source.modelOrigin.x,source.modelOrigin.z,
            model.transform[0][3],model.transform[2][3],std::atan2(forward.x,forward.z),result.surface);
      }
    }
    if (result.status!=SpawnStatus::Created) {
      if (waitForActor && actorBlocked) {
        bindings_.erase(inserted.first);
        return false;
      }
      throw LegacySpawnFailure(source,result.status,&request,actorBlocked);
    }
  } catch (...) { bindings_.erase(inserted.first); throw; }
  ++nextUnit_;
  return true;
}

bool LegacyPhysicsSession::Remove(std::int32_t liveOwner) {
  const auto it=bindings_.find(liveOwner);
  if (it==bindings_.end() || !world_.Remove(world_.Find(it->second.unit))) return false;
  if (it->second.parkedAttribute) drivenBody_.reset();
  ReleaseSkin(liveOwner,it->second);
  bindings_.erase(it);
  return true;
}

const LegacyBodyBinding* LegacyPhysicsSession::Binding(std::int32_t liveOwner) const {
  const auto found=bindings_.find(liveOwner);
  return found==bindings_.end() ? nullptr : &found->second;
}
bool LegacyPhysicsSession::ReadPlayerView(std::int32_t liveOwner,Point3& view) const {
  const auto* binding=Binding(liveOwner);
  BodyState state;
  if (!binding || binding->family!=LegacyUnitFamily::Vehicle || !world_.Read(world_.Find(binding->unit),state))
    return false;
  const auto p=state.pose.position,d=binding->viewOffset;
  view={p.x+d.x,p.y+d.y,p.z+d.z};
  return true;
}
}
