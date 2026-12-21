#include "RetailMissionPlaythrough.h"
#include "MissionWalkTiming.h"
#include "MovementTickTiming.h"
#include "RecoveredGameServicesRuntime.h"
#include "LegacyLevelMovement.h"
#include "GroundVehicleFollower.h"
#include "LegacyPhysicsSession.h"
#include "LegacyPeopleMovement.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/bullet/BulletAttributeState.h"
#include "obase/people/People.h"
#include "obase/vehicle/VehicleRuntimeState.h"
#include "obase/vehicle/VehicleActiveWorldState.h"
#include "obase/Taxi/TaxiSubjectState.h"
#include "obase/Artefact/ArtefactActiveWorldState.h"
#include "kernel/h/Session.h"
#include "message/peopmsg.h"
#include "message/vehicleMsg.h"
#include "i/route.i"
#include "obase/Portal/PortalActiveWorldState.h"
#include "i/portal.i"
#include "hardware.h"
class CGRPanel;
#include "h/vehicle.h"
#include "h/super.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace rr2nw {
using namespace physics;
namespace {
void Check(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
SRecoveredVehicleRuntimeState Inspect(SimulationContext& context,KR_ObjectID player) {
  SRecoveredVehicleRuntimeState s{};
  Check(VehicleRuntimeState_Inspect(&context,player,&s) && !s.dead && s.active,"mission player is unavailable");
  return s;
}
std::pair<double,double> WeaponSpeeds(SimulationContext& context) {
  const auto shotSpeed=[&](int index) {
    AttributeBullet* round=nullptr;
    Check(BulletAttributeState_ResolveEncodedIndex(&context,index,&round) && round && round->m_startSpeed>0,
        "issued vehicle has no usable weapon profile");
    return round->m_startSpeed;
  };
  const auto& weapons=g_vehicle->CurrentAttribute();
  return {shotSpeed(weapons.m_bulletAttrIndex),shotSpeed(weapons.m_bulletSecAttrIndex)};
}
void ApplyInput(SimulationContext& context,int action,double value) {
  if (!VehicleRuntimeState_ApplyControl(&context,action,std::clamp(value,-1.,1.))) {
    std::ostringstream error;
    error<<"player control "<<action<<" rejected input "<<value;
    throw std::runtime_error(error.str());
  }
}
bool MissingWalkingPath(navigation::GroundReason reason) {
  using navigation::GroundReason;
  return reason==GroundReason::UnknownCoverage || reason==GroundReason::TileCapacity ||
      reason==GroundReason::NoPolygon || reason==GroundReason::NoSupport || reason==GroundReason::AmbiguousLayer;
}
template<class Arrived> unsigned Walk(SimulationContext& context,KR_ObjectID player,const CFVector3& target,double radius,const std::function<void()>& advance,Arrived arrived,std::ostream* report=nullptr,const CFVector3* approach=nullptr,bool followMapBearing=false) {
  unsigned tick=0;
  auto last=Inspect(context,player).position;
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto plan=[&](const CFVector3* obstruction=nullptr) {
    try { return movement.GroundApproach(player,target,radius,obstruction); }
    catch (const navigation::GroundNavigationError& error) {
      using navigation::GroundReason;
      const auto reason=error.Reason();
      // The minimap describes a bearing across a 2D map. A player can walk
      // off a ledge even when the pedestrian mesh has no connection there.
      if (followMapBearing && !obstruction && MissingWalkingPath(reason))
        return std::vector<CFVector3>{};
      if (!approach || (reason!=GroundReason::AmbiguousLayer && reason!=GroundReason::NoPolygon &&
          reason!=GroundReason::NoSupport && reason!=GroundReason::Occupied && reason!=GroundReason::UnknownCoverage)) throw;
    }
    // An indoor trigger may lie beyond the baked mesh. Approach its
    // exterior doorway and let the normal controls cover the final metres.
    auto route=movement.GroundApproach(player,*approach,g_vehicle->getRadius(),obstruction);
    route.push_back(*approach);
    return route;
  };
  auto corners=plan();
  const double tickLimit=MissionWalkTickLimit(movement,player,last,corners,target,3200.);
  std::size_t next=0;
  unsigned stalled=0,replans=0;
  unsigned swimmingTicks=0;
  for (;tick<tickLimit && !arrived();++tick) {
    const auto state=Inspect(context,player);
    while (next<corners.size() && std::hypot(corners[next].x-state.position.x,corners[next].z-state.position.z)<.35) ++next;
    const auto& toward=next<corners.size() ? corners[next] : target;
    const double dx=toward.x-state.position.x,dz=toward.z-state.position.z;
    const double scale=(std::max)(1.5,std::hypot(dx,dz));
    const auto right=state.direction.Row(0),back=state.direction.Row(2);
    ApplyInput(context,STRAFE_RIGHT,(dx*right.x+dz*right.z)/scale);
    ApplyInput(context,MOVE_FORWARD,-(dx*back.x+dz*back.z)/scale);
    bool swimming=false;
    ApplyInput(context,STRAFE_UP,MissionSwimInput(movement,player,&swimming));
    if (swimming) ++swimmingTicks;
    advance();
    if (std::hypot(last.x-state.position.x,last.z-state.position.z)>.5) { last=state.position; stalled=0; }
    else if (++stalled>=65) {
      if (report) {
        BodyHandle body;
        BodyState pose;
        if (movement.ReadBody(player,body,pose)) {
          const auto p=pose.pose.position,v=pose.linearVelocity;
          *report<<"approach tick="<<tick<<" body="<<p.x<<','<<p.y<<','<<p.z<<" velocity="<<v.x<<','<<v.y<<','<<v.z
              <<" corner="<<next<<'/'<<corners.size()<<" at="<<toward.x<<','<<toward.y<<','<<toward.z
              <<" swimming="<<swimming<<" swimming_ticks="<<swimmingTicks<<std::endl;
        }
      }
      if (replans==3) break;
      corners=plan(&toward);
      next=0; stalled=0; ++replans;
    }
  }
  ApplyInput(context,STRAFE_RIGHT,0);
  ApplyInput(context,MOVE_FORWARD,0);
  ApplyInput(context,STRAFE_UP,0);
  if (!arrived()) {
    const auto p=Inspect(context,player).position;
    std::ostringstream reason;
    const auto waypoint=next<corners.size() ? corners[next] : target;
    reason<<"mission approach stopped at "<<p.x<<','<<p.y<<','<<p.z<<" toward "<<target.x<<','<<target.y<<','<<target.z
        <<" after "<<tick<<" ticks, corner "<<next<<'/'<<corners.size()<<" at "<<waypoint.x<<','<<waypoint.y<<','<<waypoint.z;
    BodyContacts contacts;
    if (movement.ReadContacts(player,contacts)) {
      for (auto surface:contacts.surfaces) reason<<" surface="<<surface;
      for (auto unit:contacts.units) reason<<" unit="<<unit;
    }
    throw std::runtime_error(reason.str());
  }
  if (report) *report<<"approach_ticks="<<tick<<" swimming_ticks="<<swimmingTicks<<std::endl;
  return tick;
}
struct BoardedTaxi { unsigned approachTicks; BodyHandle body; };
BoardedTaxi BoardIssuedTaxi(SimulationContext& context,const std::vector<KR_ObjectID>& previous,
    const char* taxiAttribute,const char* vehicleAttribute,const std::function<void()>& tick) {
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  tick();
  const auto nearestTo=Inspect(context,player).position;
  KR_ObjectID taxi=KR_ObjectID::NUL();
  double nearest=std::numeric_limits<double>::infinity();
  BodyHandle selected;
  BodyState parked;
  std::string linkedAttribute;
  for (const auto& unit:BuildLegacyUnitProfiles(context)) {
    if (unit.key.family!=LegacyUnitFamily::Taxi || unit.attribute!=taxiAttribute) continue;
    const KR_ObjectID id(unit.liveOwner,unit.liveSlot);
    if (std::find(previous.begin(),previous.end(),id)!=previous.end()) continue;
    BodyState state;
    BodyHandle handle;
    if (!movement.ReadBody(id,handle,state)) continue;
    const auto at=state.pose.position;
    const double distance=std::hypot(at.x-nearestTo.x,at.z-nearestTo.z);
    if (distance<nearest) {
      nearest=distance; taxi=id; selected=handle; parked=state;
      linkedAttribute=unit.linkedVehicleAttribute;
    }
  }
  Check(!taxi.isNUL(),"briefing did not issue "+std::string(taxiAttribute));
  const auto pos=parked.pose.position;
  const auto toTaxi=Walk(context,player,{pos.x,pos.y,pos.z},8.,tick,[&]{
    return g_vehicle->nearestBoardableTaxi()==taxi;
  });
  ApplyInput(context,CHANGE_VEHICLE,1);
  ApplyInput(context,CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(taxi);++i) tick();
  BodyHandle occupied;
  BodyState state;
  const auto attribute=VehicleRuntimeState_AttributeName(&context,player);
  const std::string expected=vehicleAttribute ? vehicleAttribute : linkedAttribute;
  if (!movement.ReadBody(player,occupied,state) || context.isExist(taxi) || selected.unit!=occupied.unit ||
      selected.generation!=occupied.generation || !attribute || expected.empty() || attribute!=expected) {
    std::ostringstream reason;
    reason<<"boarding "<<expected<<": issued unit "<<selected.unit
        <<", occupied unit "<<occupied.unit<<", vehicle "<<(attribute ? attribute : "missing");
    throw std::runtime_error(reason.str());
  }
  return {toTaxi,occupied};
}
}
void RunToParkedTaxi(SimulationContext& context,const std::string& taxi,const std::function<void()>& advance,std::ostream& report,bool boost) {
  ApplyInput(context,FORCEAGE,1);
  const auto ride=BoardIssuedTaxi(context,{},taxi.c_str(),nullptr,advance);
  ApplyInput(context,FORCEAGE,0);
  const auto player=context.searchObject("Vehicle.Default");
  const auto start=Inspect(context,player).position;
  ApplyInput(context,MOVE_FORWARD,1);
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  if (boost) {
    BodyDefinition body;
    const auto& world=movement.PhysicsSession().World();
    Check(world.ReadDefinition(ride.body,body) && IsChassis(body.motion) && body.chassis.boostFactor>1.,
        "selected vehicle has no powered chassis boost");
    ApplyInput(context,FORCEAGE,1);
    for (unsigned i=0;i<200;++i) advance();
    BodyState state;
    Check(world.Read(ride.body,state),"lost the chassis during acceleration");
    const auto forward=RotateVector(state.pose.rotation,{0,0,1});
    const auto v=state.linearVelocity;
    const auto speed=v.x*forward.x+v.y*forward.y+v.z*forward.z;
    Point3 command;
    Check(world.ReadChassisTravel(ride.body,command) && command.z==body.chassis.speed*body.chassis.boostFactor &&
        speed>body.chassis.speed,"vehicle did not exceed its normal road speed under boost");
    ApplyInput(context,FORCEAGE,0);
    advance();
    Check(world.ReadChassisTravel(ride.body,command) && command.z==body.chassis.speed,"boost release did not restore nominal drive");
    report<<"boost_factor="<<body.chassis.boostFactor<<" speed_m_s="<<speed
          <<" release_target_m_s="<<command.z<<" health="<<Inspect(context,player).damage<<std::endl;
  } else {
    for (unsigned i=0;i<48;++i) advance();
  }
  BodyHandle endBody; BodyState endState;
  Check(movement.ReadBody(player,endBody,endState) && endBody.unit==ride.body.unit && endBody.generation==ride.body.generation,
      "driver lost the boarded vehicle on departure");
  ApplyInput(context,MOVE_FORWARD,0);
  const auto finish=Inspect(context,player).position;
  const auto distance=std::hypot(finish.x-start.x,finish.z-start.z);
  Check(distance>1.,"boarded vehicle did not drive away");
  report<<"taxi-departure taxi="<<taxi<<" approach_ticks="<<ride.approachTicks
        <<" occupied_unit="<<ride.body.unit<<" driven_m="<<distance<<std::endl;
}
void TurnIssuedTurret(SimulationContext& context,const std::vector<KR_ObjectID>& previousTaxis,const std::string& taxi,
    const std::function<void()>& advance,std::ostream& report) {
  const auto ride=BoardIssuedTaxi(context,previousTaxis,taxi.c_str(),nullptr,advance);
  BodyState hull;
  const auto aim=[&] {
    const auto player=context.searchObject("Vehicle.Default");
    BodyHandle current;
    Check(dynamic_cast<LegacyLevelMovement&>(*context.movement).ReadBody(player,current,hull) &&
        current.unit==ride.body.unit,"player lost the issued chassis during turret check");
    const auto back=Inspect(context,player).direction.Row(2);
    const auto q=hull.pose.rotation;
    const auto local=RotateVector({-q.x,-q.y,-q.z,q.w},{-back.x,-back.y,-back.z});
    // The legacy model's right points along the physical chassis's -X.
    return std::atan2(-local.x,local.z);
  };
  const auto step=[&](unsigned ticks){ while (ticks--) advance(); };
  const double initial=aim();
  ApplyInput(context,STRAFE_RIGHT,1);
  step(24);
  ApplyInput(context,STRAFE_RIGHT,0);
  advance();
  const double saved=aim();
  std::vector<std::uint8_t> checkpoint;
  SLevelContinuationSummary continuation;
  Check(RecoveredGameServices_CaptureLevelContinuation(&checkpoint,&continuation) && continuation.ready,
      "could not save player while turret was braking");
  std::array<double,4> braking;
  for (auto& angle:braking) { advance(); angle=aim(); }
  Check(braking.back()-saved>.01,"turret was stationary at the save boundary");
  Check(RecoveredGameServices_RestoreLevelContinuation(checkpoint,&continuation) && continuation.worldMatches,
      "could not restore player while turret was braking");
  double replayError=std::abs(aim()-saved);
  for (auto expected:braking) {
    advance();
    replayError=(std::max)(replayError,std::abs(aim()-expected));
  }
  report<<"turret saved_rad="<<saved<<" stopped_rad="<<braking.back()<<" replay_error_rad="<<replayError<<std::endl;
  Check(replayError<1.e-7,"restored turret took a different path to rest");
  step(35);
  const double right=aim();
  report<<"turret taxi="<<taxi<<" unit="<<ride.body.unit<<" walk_ticks="<<ride.approachTicks
        <<" initial_rad="<<initial<<" right_rad="<<right<<std::endl;
  Check(right-initial>.1,"right input did not turn the gun right relative to the chassis");

  // Reconstruct the original one-vehicle wire layout from this real aimed
  // jeep. Its unextended record ends before the four doubles and mode flag.
  std::vector<unsigned char> legacy;
  const std::array<unsigned char,12> header{'V','E','H','1',2,0,0,0,1,0,0,0};
  constexpr std::size_t controls=4*sizeof(double)+sizeof(std::uint32_t);
  Check(VehicleActiveWorldState_CaptureStable(&context,&legacy) && legacy.size()>header.size()+controls &&
      std::equal(header.begin(),header.end(),legacy.begin()),"expected an aimed version 2 vehicle record");
  legacy[4]=1;
  legacy.resize(legacy.size()-controls);
  Check(VehicleActiveWorldState_ApplyStableReferences(&context,legacy) &&
      VehicleActiveWorldState_MatchesStable(&context,legacy),"could not migrate an aimed version 1 jeep");
  advance();
  const double legacyError=std::abs(aim()-right);
  report<<"turret legacy_vehicle_error_rad="<<legacyError<<std::endl;
  Check(legacyError<1.e-7,"legacy jeep lost its aim on the next physics tick");

  BulletRuntimeTelemetry before{},after{};
  Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&before),"missing player shot counters");
  ApplyInput(context,FIRE_PRIMARY,1);
  step(16);
  ApplyInput(context,FIRE_PRIMARY,0);
  Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&after) && after.acceptedStarts>before.acceptedStarts,
      "primary weapon did not fire with the turret turned");
  Check(std::abs(aim()-right)<.01,"released turret kept turning");

  const auto start=hull.pose.position;
  ApplyInput(context,MOVE_FORWARD,1);
  ApplyInput(context,STRAFE_LEFT,1);
  step(24);
  ApplyInput(context,STRAFE_LEFT,0);
  step(40);
  ApplyInput(context,MOVE_FORWARD,0);
  const double returned=aim();
  const auto end=hull.pose.position;
  const double travel=std::hypot(end.x-start.x,end.z-start.z);
  report<<"turret returned_rad="<<returned<<" drive_m="<<travel
        <<" player_shots="<<after.acceptedStarts-before.acceptedStarts<<std::endl;
  Check(std::abs(returned-initial)<.05 && travel>1,"turret did not return to centre while driving");
}
void PlayS25Arena(SimulationContext& context,const std::vector<KR_ObjectID>& previousTaxis,const std::string& taxi,
    const std::function<void()>& advance,std::ostream& log) {
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  const std::array<const char*,3> objectives{"i.unit.ms25.jp00","i.unit.ms25.jp01","i.unit.ms25.jp02"};
  std::array<KR_ObjectID,3> rivals;
  std::array<double,3> aimRadii{};
  advance();
  double lastShow=Session::m_viewTime;
  for (unsigned i=0;i<rivals.size();++i) {
    rivals[i]=context.searchObject(objectives[i]);
    Check(!rivals[i].isNUL(),std::string("S25 briefing did not create ")+objectives[i]);
    KR_Event pending;
    if (context.copyEvents(pe_EV_STARTSHOW,rivals[i],&pending,1)==1) {
      lastShow=(std::max)(lastShow,pending.timeStamp);
      log<<"S25 pending show "<<objectives[i]<<" time="<<pending.timeStamp<<" now="<<Session::m_viewTime<<std::endl;
    }
  }
  // People start events stagger presentation even when the mission requests zero delay.
  while (Session::m_viewTime<=lastShow) advance();
  for (unsigned i=0;i<rivals.size();++i) {
    BodyHandle handle;
    BodyState state;
    Check(movement.ReadBody(rivals[i],handle,state),std::string("S25 objective has no body after scheduled show: ")+objectives[i]);
    const auto p=state.pose.position;
    BodyDefinition body;
    Check(world.ReadDefinition(handle,body),"S25 target lost its shape");
    const auto bounds=GroundVehicleBounds(body);
    Check(bounds.has_value(),"S25 target has no chassis bounds");
    aimRadii[i]=.4*(std::min)(bounds->maximum.x-bounds->minimum.x,bounds->maximum.y-bounds->minimum.y);
    log<<"S25 fielded "<<objectives[i]<<" unit="<<handle.unit<<" pos="<<p.x<<','<<p.y<<','<<p.z<<std::endl;
  }
  ApplyInput(context,FORCEAGE,1);
  const auto ride=BoardIssuedTaxi(context,previousTaxis,taxi.c_str(),nullptr,advance);
  ApplyInput(context,FORCEAGE,0);
  log<<"S25 boarded "<<taxi<<" unit="<<ride.body.unit<<" walk_ticks="<<ride.approachTicks<<std::endl;
  const auto [primarySpeed,secondarySpeed]=WeaponSpeeds(context);
  struct EnemyObservation {
    unsigned playerVisible=0,playerSelected=0,otherSelected=0;
    double bestPlayerAngle=180.,maximumPlayerRange=0.;
  };
  std::array<EnemyObservation,3> observations{};
  auto* playerObject=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
  Check(playerObject!=nullptr,"S25 missing player subject");
  BodyDefinition vehicle;
  Check(world.ReadDefinition(ride.body,vehicle),"S25 issued jeep lost its drive profile");
  const auto* binding=movement.PhysicsSession().Binding(player.id);
  const double rideHeight=binding->modelCOM.y-binding->soleY;
  navigation::VehicleDriveDemand controls;
  std::unique_ptr<navigation::GroundVehicleFollower> course;
  std::optional<CFVector3> obstruction;
  int drivingTo=-1;
  CFVector3 routeGoal(0,0,0);
  double lastHealth=0.;
  const auto remaining=[&] {
    return std::count_if(rivals.begin(),rivals.end(),[&](KR_ObjectID id) {
      const auto actor=static_cast<IUnit*>(context.queryInterface(id,IUnitIID));
      return actor && actor->getDamage()>0.;
    });
  };
  constexpr unsigned battleLimit=12000;
  for (unsigned tick=0;tick<battleLimit;++tick) {
    BodyState chassis;
    Check(world.Read(ride.body,chassis),"the player's issued S25 jeep was destroyed");
    const auto driver=Inspect(context,player);
    if (driver.damage+.05<lastHealth) {
      const auto source=g_vehicle->lastDamageHit.source;
      const char* name=context.searchObject(source);
      log<<"S25 incoming tick="<<tick<<" source="<<(name ? name : "unknown")<<" hp="<<driver.damage<<std::endl;
    }
    lastHealth=driver.damage;
    const auto p=chassis.pose.position;
    const auto right=driver.direction.Row(0), up=driver.direction.Row(1), forward=-driver.direction.Row(2);
    const auto muzzle=driver.position-.7*up;
    int target=-1;
    bool visible=false,threatened=false;
    double nearest=std::numeric_limits<double>::infinity();
    CFVector3 at(0,0,0);
    CFVector3 velocity(0,0,0);
    for (unsigned i=0;i<rivals.size();++i) {
      auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(rivals[i],IUnknownIID)));
      if (!actor || actor->getDamage()<=0.) continue;
      const auto eye=playerObject->getPos();
      CFVector3 enemyMuzzle,enemyForward;
      const bool enemySeesPlayer=actor->physicalWeaponSight(player,eye,enemyMuzzle,enemyForward);
      const bool engaging=enemySeesPlayer && actor->getState()==pe_STATE_ATTACK && actor->getEnemyID()==player;
      if (enemySeesPlayer) {
        auto& sight=observations[i];
        ++sight.playerVisible;
        if (actor->getState()==pe_STATE_ATTACK) {
          if (actor->getEnemyID()==player) {
            ++sight.playerSelected;
            const auto to=eye-enemyMuzzle;
            const double angle=std::atan2(std::abs(enemyForward.x*to.z-enemyForward.z*to.x),
                enemyForward.x*to.x+enemyForward.z*to.z);
            sight.bestPlayerAngle=(std::min)(sight.bestPlayerAngle,angle*180./3.141592653589793);
            sight.maximumPlayerRange=(std::max)(sight.maximumPlayerRange,Abs(to));
          } else ++sight.otherSelected;
        }
      }
      BodyHandle other;
      BodyState rival;
      if (!movement.ReadBody(rivals[i],other,rival)) continue;
      const auto pos=rival.pose.position;
      CFVector3 point(pos.x,pos.y,pos.z);
      const Point3 origin{muzzle.x,muzzle.y,muzzle.z};
      bool sight=world.ClearFireLine(ride.body,other,origin,pos);
      if (!sight && enemySeesPlayer && world.ClearFireLine(ride.body,other,origin,{enemyMuzzle.x,enemyMuzzle.y,enemyMuzzle.z})) {
        point=enemyMuzzle; sight=true;
      }
      const double range=Abs(point-muzzle);
      const bool threat=sight && engaging;
      if (std::tuple{sight,threat,-range}<=std::tuple{visible,threatened,-nearest}) continue;
      target=int(i); at=point; nearest=range; visible=sight; threatened=threat;
      velocity={rival.linearVelocity.x,rival.linearVelocity.y,rival.linearVelocity.z};
    }
    const auto aimAngles=[&](double speed) {
      CFVector3 delta;
      if (visible) {
        const double flight=Abs(at+velocity*(nearest/speed)-muzzle)/speed;
        delta=at+velocity*flight+CFVector3(0,4.9*flight*flight,0)-muzzle;
      } else {
        // Return the gun to the nose while rounding cover. Holding the
        // last shot's bearing can cost the next firing window.
        const auto nose=RotateVector(chassis.pose.rotation,{0,0,1});
        delta={nose.x,nose.y,nose.z};
      }
      return std::pair{std::atan2(delta*right,delta*forward),std::atan2(delta*up,std::hypot(delta*right,delta*forward))};
    };
    const auto [yaw,pitch]=aimAngles(primarySpeed);
    ApplyInput(context,STRAFE_RIGHT,3*yaw);
    ApplyInput(context,LOOK_DOWN,3*pitch);
    const double tolerance=visible ? std::atan2(aimRadii[target],nearest) : 0.;
    ApplyInput(context,FIRE_PRIMARY,visible && std::hypot(yaw,pitch)<tolerance ? 1. : 0.);
    const auto [secondaryYaw,secondaryPitch]=aimAngles(secondarySpeed);
    ApplyInput(context,FIRE_SECONDARY,visible && driver.secondaryBulletCount>0 && std::hypot(secondaryYaw,secondaryPitch)<tolerance ? 1. : 0.);
    const bool approach=target>=0 && !visible;
    double drive=0.,turn=0.;
    if (approach) {
      if (!course || drivingTo!=target || (std::hypot(p.x-routeGoal.x,p.z-routeGoal.z)<20. &&
          std::hypot(at.x-routeGoal.x,at.z-routeGoal.z)>18.)) {
        course.reset();
        const auto route=movement.GroundApproach(player,at,6.,obstruction ? &*obstruction : nullptr);
        Check(!route.empty(),"no driving route to the arena objective");
        std::vector<navigation::VehiclePathPoint> points;
        for (const auto& node:route) {
          points.push_back({{node.x,node.y+rideHeight,node.z},1.5,2.});
          points.back().use=navigation::VehiclePathUse::Transit;
        }
        points.back().use=navigation::VehiclePathUse::Destination;
        course=std::make_unique<navigation::GroundVehicleFollower>(world,ride.body,std::move(points),
            vehicle.chassis.speed,navigation::VehiclePathTraversal{},controls);
        routeGoal=at; drivingTo=target; obstruction.reset();
      }
      const auto status=course->Update();
      Check(status!=navigation::VehicleFollowStatus::Invalid,"invalid arena driving course");
      if (status==navigation::VehicleFollowStatus::Stalled) {
        const auto node=course->Path().at(course->Next()).center;
        obstruction=CFVector3(node.x,node.y,node.z);
        log<<"S25 road blocked toward "<<node.x<<','<<node.y<<','<<node.z<<std::endl;
      }
      if (status!=navigation::VehicleFollowStatus::Driving) course.reset();
      drive=controls.speed/(controls.speed<0 ? vehicle.chassis.reverseSpeed : vehicle.chassis.speed);
      turn=-controls.steering;
    } else {
      course.reset(); obstruction.reset(); drivingTo=-1;
      if (threatened) {
        // Keep driving across the firing line while the independent gun tracks the opponent.
        const auto f=RotateVector(chassis.pose.rotation,{0,0,1});
        const double dx=at.x-p.x,dz=at.z-p.z;
        const double side=f.x*dz-f.z*dx>=0 ? 1. : -1.;
        const double tx=side*dz-.4*dx,tz=-side*dx-.4*dz;
        const double angle=std::atan2(f.x*tz-f.z*tx,f.x*tx+f.z*tz);
        turn=2*angle;
        drive=1.;
      }
    }
    ApplyInput(context,TURN_RIGHT,turn);
    ApplyInput(context,MOVE_FORWARD,drive);
    advance();
    // Infantry may still be firing after the last objective falls. Leave
    // a stationary jeep on the ground while the script processes the result.
    bool parked=false;
    if (target<0) {
      Check(world.Read(ride.body,chassis),"S25 jeep destroyed before dismount");
      const auto v=chassis.linearVelocity;
      bool grounded=false;
      parked=std::hypot(v.x,v.y,v.z)<.25 && world.ReadVehicleGrounded(ride.body,grounded) && grounded;
    }
    if (tick%100 && !parked) continue;
    RecruitCenterObjectiveStateSummary mission{};
    BulletRuntimeTelemetry shots{};
    Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && mission.missions==1 &&
        !mission.failedMissions && BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&shots),
        "S25 mission or player telemetry lost");
    const auto alive=remaining();
    unsigned rivalShots=0,rivalHits=0;
    for (unsigned i=0;i<rivals.size();++i) {
      BulletRuntimeTelemetry rival{};
      Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,objectives[i],&rival),"S25 lost a rival's shot counters");
      rivalShots+=rival.acceptedStarts;
      rivalHits+=rival.playerImpacts;
      if (parked) {
        const auto& sight=observations[i];
        log<<"S25 rival="<<objectives[i]<<" shots="<<rival.acceptedStarts<<" direct_player_hits="<<rival.playerImpacts
           <<" player_visible_ticks="<<sight.playerVisible<<" selected_player_ticks="<<sight.playerSelected
           <<" selected_other_ticks="<<sight.otherSelected<<" closest_aim_deg="<<sight.bestPlayerAngle
           <<" farthest_selected_m="<<sight.maximumPlayerRange<<std::endl;
      }
    }
    log<<"S25 tick="<<tick<<" pos="<<p.x<<','<<p.y<<','<<p.z<<" target="<<target<<" range="<<nearest
       <<" visible="<<visible<<" yaw="<<yaw<<" pitch="<<pitch<<" alive="<<alive<<" hp="<<driver.damage
       <<" shots="<<shots.acceptedStarts<<" hits="<<shots.dynamicImpacts<<" secondary_left="<<driver.secondaryBulletCount<<" rival_shots="<<rivalShots
       <<" rival_player_hits="<<rivalHits<<" success="<<mission.successMissions<<std::endl;
    Check(!mission.successMissions || !alive,"S25 victory with surviving objectives");
    if (alive || !parked) continue;
    Check(shots.dynamicImpacts>0,"S25 requires player impacts");
    for (int action:{FIRE_PRIMARY,FIRE_SECONDARY,STRAFE_RIGHT,LOOK_DOWN,TURN_RIGHT,MOVE_FORWARD}) ApplyInput(context,action,0.);
    log<<"S25 parked tick="<<tick<<" hp="<<Inspect(context,player).damage<<std::endl;
    ApplyInput(context,CHANGE_VEHICLE,1); ApplyInput(context,CHANGE_VEHICLE,0);
    constexpr unsigned dismountTicks=4;
    for (unsigned i=0;i<dismountTicks;++i) advance();
    BodyHandle foot;
    BodyState walker;
    CharacterSupport support;
    Check(movement.ReadBody(player,foot,walker) && foot.unit!=ride.body.unit &&
        world.ReadCharacterSupport(foot,support) && support.grounded,"S25 player could not dismount on the arena");
    unsigned verdictTick=tick+dismountTicks;
    for (;verdictTick<battleLimit;++verdictTick) {
      Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && mission.missions==1 &&
          !mission.failedMissions,"lost S25 verdict after dismount");
      if (mission.successMissions) break;
      advance();
    }
    Check(verdictTick<battleLimit,"S25 script did not confirm victory");
    Check(world.Read(ride.body,chassis),"S25 jeep destroyed before victory");
    const auto survivors=remaining();
    Check(!survivors,"S25 objectives returned after dismount");
    log<<"S25 victory tick="<<verdictTick<<" alive="<<survivors<<" success="<<mission.successMissions
       <<" on_foot_hp="<<Inspect(context,player).damage<<std::endl;
    const auto visits=RecruitCenterSubjectState_AdmissionCount(), exits=RecruitCenterSubjectState_EjectionCount();
    const auto returning=WalkToRecruitment(context,"Marauders.Recruit.0",advance,&log);
    RecruitCenterMissionProbeSummary briefing{};
    Check(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
        RecruitCenterSubjectState_LastMissionSummary(&briefing) && std::string(briefing.centerName)=="Marauders.Recruit.0" &&
        briefing.stagedMissions==1 && briefing.presentedBriefings==1 && !briefing.centerPresentationFailures &&
        briefing.projectName[0] && std::string(briefing.projectName)!="ProjectS25","S25 return did not present the next Marauder mission");
    Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && mission.missions==1 &&
        mission.inProcessMissions==1,"S25 successor is missing from the player's journal");
    log<<"S25 reported return_ticks="<<returning<<" next_project="<<briefing.projectName<<std::endl;
    return;
  }
  throw std::runtime_error("S25 arena battle timed out");
}

void LandPlayerRotor(SimulationContext& context,const BodyHandle& aircraft,const Point3* pad,
    const std::function<void()>& advance,std::ostream& report) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  const auto player=context.searchObject("Vehicle.Default");
  const auto readAircraft=[&] {
    BodyHandle handle;
    BodyState state;
    Check(movement.ReadBody(player,handle,state) && handle.unit==aircraft.unit &&
        handle.generation==aircraft.generation,"pilot lost the rotorcraft on landing");
    return state;
  };
  const auto distance=[](Point3 a,Point3 b) {return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);};
  const auto approach=readAircraft().pose.position;
  ApplyInput(context,STRAFE_DOWN,1);
  bool grounded=false;
  std::optional<double> impactSpeed;
  unsigned firstContactTick=0;
  unsigned bearingTicks=0;
  for (unsigned i=0;i<420 && bearingTicks<20;++i) {
    const double down=-readAircraft().linearVelocity.y;
    advance();
    const auto ground=world.ReadRotorGround(aircraft);
    Check(ground.has_value(),"lost rotor landing support");
    if (!impactSpeed && *ground!=FlightGround::Airborne) { impactSpeed=down; firstContactTick=i; }
    grounded=*ground==FlightGround::Supported;
    bearingTicks=grounded ? bearingTicks+1 : 0;
    if (impactSpeed && (bearingTicks==1 || (i-firstContactTick)%20==0)) {
      const auto current=readAircraft();
      report<<"rotor approach tick="<<i<<" ground="<<int(*ground)<<" height="<<current.pose.position.y
               <<" up="<<RotateVector(current.pose.rotation,{0,1,0}).y<<" speed_xz="<<std::hypot(current.linearVelocity.x,current.linearVelocity.z)
               <<" drift="<<std::hypot(current.pose.position.x-approach.x,current.pose.position.z-approach.z)<<'\n';
    }
  }
  const auto landed=readAircraft();
  ApplyInput(context,STRAFE_DOWN,0);
  const auto driftOnDescent=std::hypot(approach.x-landed.pose.position.x,approach.z-landed.pose.position.z);
  const auto upright=RotateVector(landed.pose.rotation,{0,1,0}).y;
  Check(world.ReadVehicleGrounded(aircraft,grounded),"rotor landing support unavailable");
  report<<"rotor landing drop_m="<<approach.y-landed.pose.position.y<<" touchdown_mps="<<impactSpeed.value_or(0.)
           <<" grounded="<<grounded<<" vertical_mps="<<landed.linearVelocity.y<<" lateral_m="<<driftOnDescent
           <<" upright="<<upright<<std::endl;
  const auto center=landed.pose.position;
  double floor=0,normalY=0;
  SurfaceId surface=0;
  if (world.SampleDriveSurface(center.x,center.z,world.WorldBounds().minimum.y,center.y+PhysicsWorld::ContactSkin,
      floor,&surface,0,false,0,&normalY))
    report<<"rotor under center surface="<<surface<<" floor_y="<<floor
             <<" slope_deg="<<std::acos(std::clamp(normalY,0.,1.))*180/std::acos(-1.)<<std::endl;
  Check(bearingTicks==20 && grounded && impactSpeed && *impactSpeed>0 && *impactSpeed<2.5 && approach.y-landed.pose.position.y>2 &&
      std::abs(landed.linearVelocity.y)<.5 && driftOnDescent<2 && upright>.85,"rotor failed stable vertical touchdown");
  if (pad) {
    const auto error=distance(landed.pose.position,*pad);
    report<<"rotor landing pad_error_m="<<error<<std::endl;
    Check(error<2,"vertical flight did not return to original pad");
  }
  ApplyInput(context,CHANGE_VEHICLE,1); ApplyInput(context,CHANGE_VEHICLE,0);
  for (unsigned i=0;i<8;++i) advance();
  BodyHandle foot;
  BodyState walker,parked;
  CharacterSupport support;
  Check(movement.ReadBody(player,foot,walker),"lost the pilot during dismount");
  Check(foot.unit!=aircraft.unit,"pilot stayed in the rotorcraft after the exit command");
  Check(world.ReadCharacterSupport(foot,support) && support.grounded,"dismounted pilot did not find footing");
  Check(world.Read(aircraft,parked),"dismount removed the rotorcraft");
  const double travel=distance(parked.pose.position,landed.pose.position);
  report<<"rotor after dismount travel_m="<<travel<<std::endl;
  Check(travel<.3,"parked rotorcraft moved during dismount");
  for (unsigned i=0;i<40;++i) advance();
  Check(world.Read(aircraft,parked) && world.ReadRotorGround(aircraft)==FlightGround::Supported,
      "parked rotorcraft lost support after exit");
  const double restSpeed=std::hypot(parked.linearVelocity.x,parked.linearVelocity.y,parked.linearVelocity.z);
  const double restTravel=distance(parked.pose.position,landed.pose.position);
  report<<"rotor parked one second travel_m="<<restTravel<<" speed_mps="<<restSpeed<<std::endl;
  Check(restTravel<.3 && restSpeed<.1,"parked rotorcraft kept sliding after exit");
  BodyHandle current;
  Check(movement.ReadBody(player,current,walker) && current.unit==foot.unit && current.generation==foot.generation &&
      world.ReadCharacterSupport(foot,support) && support.grounded,"pilot lost footing after dismount");
  report<<"pilot on foot unit="<<foot.unit<<" support="<<support.surface<<" parked_unit="<<aircraft.unit<<std::endl;
}
void FlyIssuedRotor(SimulationContext& context,const std::vector<KR_ObjectID>& before,const std::string& taxi,bool land,
    const std::function<void()>& advance,std::ostream& report) {
  const auto ride=BoardIssuedTaxi(context,before,taxi.c_str(),nullptr,advance);
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  BodyState parked;
  Check(world.Read(ride.body,parked) && world.ReadRotorGround(ride.body)==FlightGround::Supported,
      "issued rotorcraft needs ground support before takeoff");
  report<<"boarded "<<taxi<<" unit="<<ride.body.unit<<" walk_ticks="<<ride.approachTicks
      <<" ground_y="<<parked.pose.position.y<<std::endl;
  ApplyInput(context,STRAFE_UP,1);
  BodyState airborne=parked;
  unsigned climb=0;
  while (climb<240 && airborne.pose.position.y<parked.pose.position.y+12) {
    advance();
    ++climb;
    Check(world.Read(ride.body,airborne),"lost the rotorcraft during takeoff");
  }
  ApplyInput(context,STRAFE_UP,0);
  for (unsigned i=0;i<120;++i) {
    advance();
    Check(world.ReadRotorGround(ride.body)==FlightGround::Airborne,"rotorcraft lost its hover");
  }
  const auto player=context.searchObject("Vehicle.Default");
  BodyHandle occupied;
  Check(movement.ReadBody(player,occupied,airborne) && occupied.unit==ride.body.unit &&
      occupied.generation==ride.body.generation,"player lost the issued rotorcraft");
  const auto rise=airborne.pose.position.y-parked.pose.position.y;
  const auto drift=std::hypot(airborne.pose.position.x-parked.pose.position.x,airborne.pose.position.z-parked.pose.position.z);
  report<<"hover rise_m="<<rise<<" drift_m="<<drift
      <<" vertical_mps="<<airborne.linearVelocity.y<<" climb_ticks="<<climb<<std::endl;
  Check(rise>=12 && rise<26 && drift<2 && std::abs(airborne.linearVelocity.y)<.25,
      "issued rotorcraft did not settle into a controlled hover");
  if (land) LandPlayerRotor(context,ride.body,&parked.pose.position,advance,report);
}
unsigned WalkToRecruitment(SimulationContext& context,const char* name,const std::function<void()>& advance,std::ostream* report) {
  const auto player=context.searchObject("Vehicle.Default");
  auto* center=static_cast<IDynamicObject*>(context.queryInterface(context.searchObject(name),IDynamicObjectIID));
  Check(center!=nullptr,"missing recruitment centre "+std::string(name));
  const auto admissions=[&]{return RecruitCenterSubjectState_AdmissionCountForCenter(&context,name);};
  const int visits=admissions();
  CFVector3 outside;
  Check(visits>=0 && RecruitCenterSubjectState_ReadEjectionPosition(&context,name,outside),"missing recruiter's exit");
  return Walk(context,player,center->getPos(),center->getRadius(),advance,[&]{return admissions()>visits;},report,&outside);
}
unsigned WalkThroughPortal(SimulationContext& context,bool full,const std::function<void()>& advance) {
  const auto id=context.searchObject("PortalObj"),player=context.searchObject("Vehicle.Default");
  auto* portal=static_cast<IPortal*>(context.queryInterface(id,IPortalIID));
  auto* sensor=static_cast<IDynamicObject*>(context.queryInterface(id,IPlayerContactSphereIID));
  Check(portal && sensor && portal->portalGetSlotCnt()>0 &&
      (full ? portal->portalGetOccupiedSlot()==portal->portalGetSlotCnt() : portal->portalGetOccupiedSlot()==0),
      "missing physical portal or unexpected number of artefacts");
  const auto trigger=sensor->getPos();
  const double radius=g_vehicle->getRadius()+sensor->getRadius();
  const auto range=[&] { return Abs(g_vehicle->getPos()-trigger); };
  auto direction=g_vehicle->getPos()-trigger;
  if (std::hypot(direction.x,direction.z)<radius+1.) direction=trigger-portal->portalGetCoord();
  direction.y=0;
  Check(Abs(direction)>.001,"portal has no outward approach");
  const auto outside=trigger+direction*((radius+2.)/Abs(direction));
  unsigned ticks=0;
  auto last=g_vehicle->getPos();
  const auto step=[&] { last=g_vehicle->getPos(); advance(); ++ticks; };
  const auto walk=[&](const CFVector3& target,double approachRadius,const auto& arrived) {
    try { Walk(context,player,target,approachRadius,step,arrived,nullptr,nullptr,true); }
    catch (const std::exception& error) {
      std::ostringstream failure;
      failure<<error.what()<<" after "<<ticks<<" portal ticks at "<<last.x<<','<<last.y<<','<<last.z
          <<", distance to trigger "<<Abs(last-trigger);
      throw std::runtime_error(failure.str());
    }
  };
  const auto leave=[&] {
    walk(outside,0.,[&]{return range()>radius+.5;});
  };
  if (range()<=radius+.5) leave();
  Check(!PortalActiveWorldState_TransitionPending(),"portal requested a transition before entry");
  walk(trigger,radius,[&]{return range()<=radius;});
  // Physical contact is queued after movement and dispatched on the next tick.
  step();
  Check(PortalActiveWorldState_TransitionPending()==full,"portal readiness and physical crossing disagreed");
  if (!full) leave();
  return ticks;
}
unsigned WalkToMissionObjective(SimulationContext& context,const KR_ObjectID& player,KR_ObjectID mapRoute,
    double x,double z,double radius,const std::function<void()>& advance) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& terrain=movement.PhysicsSession().World().Definition()->terrain;
  const auto distance=[&](double toX,double toZ) {
    const auto position=Inspect(context,player).position;
    return std::hypot(position.x-toX,position.z-toZ);
  };
  Check(distance(x,z)>radius,"player started inside the mission objective");
  unsigned ticks=0;
  const auto step=[&] { advance(); ++ticks; };
  const auto walkLeg=[&](CFVector3 target,double tolerance,bool useBearing) {
    if (distance(target.x,target.z)<=tolerance || distance(x,z)<=radius) return;
    // The map specifies X/Z. Terrain is a height hint for ground navigation.
    // The original objective only measures horizontal distance.
    Check(SampleTerrainHeight(terrain,target.x,target.z,target.y),"mission map point is outside the terrain");
    Walk(context,player,target,0.,step,[&] {
      const auto position=Inspect(context,player).position;
      return std::hypot(position.x-x,position.z-z)<=radius ||
          std::hypot(position.x-target.x,position.z-target.z)<=tolerance;
    },nullptr,nullptr,useBearing);
  };
  const CFVector3 goal(x,0,z);
  try {
    walkLeg(goal,radius,mapRoute.isNUL());
    return ticks;
  } catch (const navigation::GroundNavigationError& error) {
    if (ticks || mapRoute.isNUL() || !MissingWalkingPath(error.Reason())) throw;
  }
  auto* route=static_cast<IRouteObject*>(context.queryInterface(mapRoute,IRouteObjectIID));
  Check(route,"mission map route is missing");
  std::vector<CFVector3> points;
  for (int i=0;i<route->GetNodeCnt();++i) points.push_back(route->GetNode(i));
  for (const auto& point:points) walkLeg(point,4.,true);
  walkLeg(goal,radius,true);
  return ticks;
}
void PlayActekBoarding(SimulationContext& context,const std::function<void()>& tick,std::ostream& log) {
  const auto player=context.searchObject("Vehicle.Default");
  for (unsigned i=0;i<40;++i) tick();
  const auto start=Inspect(context,player).position;
  Check(std::hypot(start.x-2514.982,start.z+2296.926)<.25,"G0 walk did not start at the original 04D portal");
  std::vector<KR_ObjectID> initialTaxis;
  Check(TaxiSubjectState_ObjectIDs(&context,&initialTaxis),"could not inspect parked taxis before the briefing");
  const auto visits=RecruitCenterSubjectState_AdmissionCount(),exits=RecruitCenterSubjectState_EjectionCount();
  // Leave the portal plateau at the bend above the lower city.
  const CFVector3 bend(2496.,70.1,-2432.);
  const auto downhill=Walk(context,player,bend,0.,tick,[&] {
    const auto p=Inspect(context,player).position;
    return std::hypot(p.x-bend.x,p.z-bend.z)<.4;
  });
  const auto entry=downhill+WalkToRecruitment(context,"A.Recr0",tick);
  RecruitCenterMissionProbeSummary mission{};
  Check(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
      RecruitCenterSubjectState_LastMissionSummary(&mission) && std::string(mission.projectName)=="ProjectG0" &&
      std::string(mission.centerName)=="A.Recr0" && mission.presentedBriefings==1,"04D approach did not produce the G0 briefing and exit");
  const auto ride=BoardIssuedTaxi(context,initialTaxis,"Taxi.Attr.cln_f03","Vehicle.Attr.f03",tick);
  log<<"actek-departure PASS entry_ticks="<<entry<<" approach_ticks="<<ride.approachTicks<<" vehicle_unit="<<ride.body.unit<<std::endl;
}

void PlayActekEscort(SimulationContext& context,const std::function<void()>& runFrame,std::ostream& log,
    bool loaded,const std::function<void()>& save) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  MovementTickTiming timing;
  const auto advance=[&]{timing.Measure(movement,runFrame);};
  auto& world=movement.PhysicsSession().World();
  const auto player=context.searchObject("Vehicle.Default");
  const auto escort=context.searchObject("A.Unit.pm0");
  const auto path=ReadLegacyPeopleRoute(context,{LegacyUnitFamily::People,"A.Unit.pm0",0});
  Check(path.nodes.size()==38,"missing authored G0 escort route");
  std::size_t next=3;
  struct Target { std::string name; KR_ObjectID id; double radius; bool armoured; };
  std::vector<Target> enemies;
  constexpr std::size_t riverApproach=28;
  constexpr double watchRadius=225.,closeRange=35.,standOff=145.;
  const auto [primarySpeed,secondarySpeed]=WeaponSpeeds(context);
  log<<"escort projectile speeds primary="<<primarySpeed<<" secondary="<<secondarySpeed<<std::endl;
  const auto meetTraffic=[&](UnitId driver,Point3 at) {
    std::optional<LegacyRouteObservation> nearby;
    for (const auto& order:movement.ObserveRoutes()) {
      if (!order.blocked || order.blocker!=driver || order.finished) continue;
      if (order.yielding) return std::optional<LegacyRouteObservation>{order};
      if (nearby || std::hypot(order.center.x-at.x,order.center.z-at.z)>20.) continue;
      auto* actor=static_cast<IUnit*>(context.queryInterface(order.owner,IUnitIID));
      BodyDefinition body;
      if (actor && g_vehicle->isFriend(actor->getCommander()) && world.ReadDefinition(world.Find(order.unit),body) &&
          (body.motion==MotionKind::Character || body.chassis.articulatedPads)) nearby=order;
    }
    return nearby;
  };
  bool saved=false;
  unsigned lastReportNode=0;
  UnitId watching=0;
  unsigned lastTurn=0;
  double bestAngle=0;
  for (unsigned tick=0;tick<24000;++tick) {
    const auto driver=Inspect(context,player);
    BodyHandle own; BodyState pose;
    Check(movement.ReadBody(player,own,pose) && std::string(VehicleRuntimeState_AttributeName(&context,player))=="Vehicle.Attr.f03",
        "player lost the G0 walker");
    BodyHandle protectedBody; BodyState protectedPose;
    Check(movement.ReadBody(escort,protectedBody,protectedPose),"G0 escort was destroyed");
    const auto p=driver.position;
    const auto meeting=(!tick && loaded) || (save && !saved) ? meetTraffic(own.unit,pose.pose.position) : std::nullopt;
    if (!tick && loaded) {
      Check(meeting && meeting->yielding,"G0 slot did not restore a unit giving way to the player");
      const auto* pusher=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(escort,IUnknownIID)));
      Check(pusher && pusher->m_previousRouteNode>=0,"G0 slot lost the escort route");
      // The external test driver rejoins the road from the saved player's position.
      next=std::clamp(std::size_t(pusher->m_previousRouteNode),next,riverApproach);
      const auto range=[&](Point3 q){return std::hypot(q.x-p.x,q.z-p.z);};
      next=std::min_element(path.nodes.begin()+next,path.nodes.begin()+riverApproach+1,
          [&](Point3 a,Point3 b){return range(a)<range(b);})-path.nodes.begin();
      log<<"G0 restored yield tick="<<world.TickNumber()<<" yielding_unit="<<meeting->unit<<" driver="<<own.unit
          <<" road_node="<<next<<std::endl;
    }
    if (save && !saved && meeting && meeting->yielding) {
      log<<"G0 saving yield tick="<<world.TickNumber()<<" yielding_unit="<<meeting->unit<<" driver="<<own.unit<<std::endl;
      save();
      saved=true;
      continue;
    }
    // Query the live Arena grid. Mission actors can enter the level after boarding.
    if (tick%20==0) {
      enemies.clear();
      ct_SubjectFindData nearby;
      g_arena.findFirstSubject(nearby,p.x-watchRadius,p.z-watchRadius,p.x+watchRadius,p.z+watchRadius);
      for (int i=0;i<nearby.getCount();++i) {
        const KR_ObjectID id=nearby[i];
        auto* actor=static_cast<IUnit*>(context.queryInterface(id,IUnitIID));
        if (!actor || actor->getCommander().isNUL() || g_vehicle->isFriend(actor->getCommander()) || actor->getDamage()<=0) continue;
        BodyHandle other; BodyState state; BodyDefinition body;
        if (!movement.ReadBody(id,other,state) || !world.ReadDefinition(other,body)) continue;
        const auto hull=GroundVehicleBounds(body);
        const double radius=hull ? .4*(std::min)(hull->maximum.x-hull->minimum.x,hull->maximum.y-hull->minimum.y) :
            .8*body.dimensions.x;
        enemies.push_back({context.searchObject(id),id,radius,bool(hull)});
      }
    }
    const auto up=driver.direction.Row(1),forward=-driver.direction.Row(2),right=driver.direction.Row(0);
    const auto muzzle=p-up*.7;
    while (next<riverApproach) {
      if (std::hypot(path.nodes[next].x-p.x,path.nodes[next].z-p.z)>=6.) break;
      ++next;
    }
    auto waypoint=path.nodes[next];
    // The hill east of the road overlooks the water and leaves the bridge
    // approach free for the convoy. Keep watch while the escort crosses.
    const bool covering=next==riverApproach;
    if (covering) {
      waypoint.x=1647.;
      waypoint.z=-3125.;
    }
    const CFVector3 travel(waypoint.x-p.x,0,waypoint.z-p.z);
    CFVector3 delta=travel;
    const char* selected=nullptr;
    UnitId target=0;
    bool armoured=false,secondary=false;
    double closest=watchRadius;
    double angularTolerance=.035;
    for (const auto& [name,id,radius,hasHull]:enemies) {
      BodyHandle other; BodyState tank;
      if (!movement.ReadBody(id,other,tank)) continue;
      const auto at=tank.pose.position;
      const CFVector3 aim(at.x-muzzle.x,at.y-muzzle.y,at.z-muzzle.z);
      const double distance=Abs(aim);
      // Keep the automated escort focused on a visible vehicle even
      // when a nearer pedestrian enters the road. Break ties by range.
      if (distance>=watchRadius || (selected && (hasHull==armoured ? distance>=closest : armoured)) ||
          !world.ClearFireLine(own,other,{muzzle.x,muzzle.y,muzzle.z},at)) continue;
      closest=distance;
      selected=name.c_str();
      target=other.unit;
      armoured=hasHull;
      // At short range the centre may lie outside the steering deadband
      // while the crosshair still covers the target's hull.
      angularTolerance=(std::max)(.035,std::atan2(radius,distance));
      // The issued walker has explosive barrels for nearby armour.
      // Keep clear of the blast and reserve them for the stand-off fight.
      secondary=armoured && driver.secondaryBulletCount>0 && distance>=closeRange && distance<standOff;
      const auto velocity=tank.linearVelocity;
      const double speed=secondary ? secondarySpeed : primarySpeed;
      double flight=distance/speed;
      // The slower round benefits from two more flight-time estimates
      // with target motion and Arena gravity included in the range.
      for (int i=0;i<(secondary ? 3 : 1);++i) {
        delta=aim+CFVector3(velocity.x,velocity.y+4.9*flight,velocity.z)*flight;
        flight=Abs(delta)/speed;
      }
    }
    const auto yaw=std::atan2(delta*right,delta*forward);
    const auto pitch=std::atan2(delta*up,std::hypot(delta*right,delta*forward));
    const double error=std::hypot(yaw,pitch);
    const bool fire=selected && error<angularTolerance;
    const bool parked=covering && Abs(travel)<1.;
    ApplyInput(context,TURN_RIGHT,parked && !selected ? 0. : std::clamp(3*yaw,-1.,1.));
    ApplyInput(context,LOOK_DOWN,selected ? std::clamp(3*pitch,-1.,1.) : 0.);
    // Stay within supporting distance on the road. At the river the walker
    // can leave the lane and cover the bridge from the hill.
    const auto convoy=protectedPose.pose.position;
    const double separation=std::hypot(p.x-convoy.x,p.z-convoy.z);
    const bool waitForEscort=!covering && next>=10 && separation>150.;
    // Stop to turn towards a nearby threat only while the view is
    // converging. At the limit of travel the driver must move to regain
    // an angle and leave space for the escort behind it.
    const bool close=selected && closest<closeRange;
    if (!close || target!=watching || fire || error+angularTolerance<bestAngle) {
      watching=close ? target : 0;
      lastTurn=tick;
      bestAngle=error;
    }
    const bool turning=close && tick-lastTurn<PhysicsWorld::TicksPerSecond;
    if (close && tick-lastTurn==PhysicsWorld::TicksPerSecond)
      log<<"escort reposition tick="<<tick<<" unit="<<target<<" error="<<error<<std::endl;
    const bool hold=parked || waitForEscort || turning;
    CFVector3 drive=hold ? CFVector3(0,0,0) : travel;
    // A walker can still make progress across an opponent's path.
    // Remove just the part of the road input that would close the gap.
    if (!hold && armoured && closest<standOff) {
      const CFVector3 approach(delta.x,0,delta.z);
      const double length2=approach*approach;
      if (length2>0 && drive*approach>0)
        drive=drive-approach*((drive*approach)/length2);
    }
    // In the slot-writing check the player actually requests the occupied
    // lane when a nearby ally is already waiting for this chassis.
    if (save && !saved && meeting)
      drive={meeting->center.x-pose.pose.position.x,0,meeting->center.z-pose.pose.position.z};
    const double travelScale=(std::max)(5.,Abs(drive));
    ApplyInput(context,MOVE_FORWARD,(drive*forward)/travelScale);
    ApplyInput(context,STRAFE_RIGHT,(drive*right)/travelScale);
    ApplyInput(context,FIRE_PRIMARY,fire && !secondary ? 1. : 0.);
    ApplyInput(context,FIRE_SECONDARY,fire && secondary ? 1. : 0.);
    advance();
    if (tick%200==0) {
      const auto* pusher=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(escort,IUnknownIID)));
      Check(pusher!=nullptr,"G0 escort lost its mission actor");
      BulletRuntimeTelemetry bullets{};
      Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&bullets),"missing player projectile telemetry");
      log<<"escort player tick="<<tick<<" waypoint="<<next<<" x="<<p.x<<" y="<<p.y<<" z="<<p.z
          <<" threat="<<(selected ? selected : "-")<<" range="<<closest<<" yaw="<<yaw<<" pitch="<<pitch
          <<" barrels="<<driver.secondaryBulletCount
          <<" shots="<<bullets.acceptedStarts<<" hits="<<bullets.dynamicImpacts<<" health="<<driver.damage
          <<" escort_node="<<pusher->m_previousRouteNode<<" separation="<<separation
          <<" escort_health="<<pusher->m_damage<<std::endl;
      if (tick%800==0 && static_cast<unsigned>(pusher->m_previousRouteNode)==lastReportNode) {
        const auto routes=movement.ObserveRoutes();
        const auto route=std::find_if(routes.begin(),routes.end(),[&](const auto& r){return r.unit==protectedBody.unit;});
        if (route!=routes.end() && route->blocker) {
          ct_SubjectFindData nearby;
          g_arena.findFirstSubject(nearby,convoy.x-30,convoy.z-30,convoy.x+30,convoy.z+30);
          for (int i=0;i<nearby.getCount();++i) {
            const KR_ObjectID id=nearby[i];
            BodyHandle other; BodyState state;
            if (!movement.ReadBody(id,other,state) || other.unit!=route->blocker) continue;
            const auto order=std::find_if(routes.begin(),routes.end(),[&](const auto& r){return r.unit==other.unit;});
            auto* actor=static_cast<IUnit*>(context.queryInterface(id,IUnitIID));
            const auto at=state.pose.position;
            double front=0,rear=0;
            UnitId frontUnit=0,rearUnit=0;
            BodyDefinition chassis;
            Check(world.ReadDefinition(protectedBody,chassis) &&
                world.ChassisHullClearance(protectedBody,8.,chassis.chassis.slopeRadians,front,&frontUnit) &&
                world.ChassisHullClearance(protectedBody,-8.,chassis.chassis.slopeRadians,rear,&rearUnit),
                "escort lost clearance telemetry");
            log<<"escort obstruction unit="<<other.unit<<" name="<<context.searchObject(id)
                <<" x="<<at.x<<" y="<<at.y<<" z="<<at.z<<" health="<<(actor ? actor->getDamage() : 0.)
                <<" friendly="<<(actor && g_vehicle->isFriend(actor->getCommander()))
                <<" order="<<(order==routes.end() ? "-" : order->name)<<" waiting_for="<<(order==routes.end() ? 0 : order->blocker)
                <<" yielding="<<(order!=routes.end() && order->yielding)<<" finished="<<(order!=routes.end() && order->finished)
                <<" escort_unit="<<protectedBody.unit<<" escort_blocked="<<route->blocked
                <<" front_m="<<front<<" front_unit="<<frontUnit<<" rear_m="<<rear<<" rear_unit="<<rearUnit<<std::endl;
          }
        }
      }
      if (tick%800==0) lastReportNode=pusher->m_previousRouteNode;
      RecruitCenterObjectiveStateSummary mission{};
      Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && !mission.failedMissions,"G0 mission failed");
      if (mission.successMissions==1) {
        Check(!save || saved,"G0 finished without the requested driver yield checkpoint");
        const auto e=protectedPose.pose.position;
        Check(mission.missions==1 && std::hypot(e.x-1390,e.z+3180)<=100 && bullets.dynamicImpacts>0,
            "G0 victory lacks a physical arrival or player projectile impact");
        log<<"actek-support PASS ticks="<<tick<<" shots="<<bullets.acceptedStarts<<" hits="<<bullets.dynamicImpacts<<std::endl;
        timing.Report(log,"G0");
        return;
      }
    }
  }
  throw std::runtime_error("G0 escort did not finish in 24000 ticks");
}

void StageS22HeldInput(SimulationContext& context,const std::vector<KR_ObjectID>* previousTaxis,
    unsigned checkpoint,const std::function<void()>& tick) {
  if (previousTaxis) BoardIssuedTaxi(context,*previousTaxis,"taxi.attr.vhl_roll","vehicle.attr.vhl_roll",tick);
  Check(Session::m_simulationTick<checkpoint,"S22 checkpoint must follow input setup");
  while (Session::m_simulationTick+1<checkpoint) tick();
  ApplyInput(context,FIRE_PRIMARY,1);
  tick();
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  BodyHandle handle;
  BodyState state;
  BodyDefinition body;
  Check(movement.ReadBody(player,handle,state) && movement.PhysicsSession().World().ReadDefinition(handle,body) &&
      body.motion==(previousTaxis ? MotionKind::Drum : MotionKind::Character),"wrong player body at S22 checkpoint");
  Check(context.copyEventsTo(EV_VEHICLE_FIRE,player,nullptr,0)==1,"expected a pending button repeat at the checkpoint");
}

void PlayS22Sortie(SimulationContext& context,const std::vector<KR_ObjectID>* previousTaxis,
    const std::function<void()>& runFrame,const std::function<void()>& save,std::ostream& log) {
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  MovementTickTiming timing;
  const auto advance=[&]{timing.Measure(movement,runFrame);};
  auto& world=movement.PhysicsSession().World();
  const auto guide=ReadLegacyPeopleRoute(context,{LegacyUnitFamily::People,"i.unit.ms22.rl00",0});
  Check(guide.nodes.size()==15,"S22 guide road is missing");
  std::array<KR_ObjectID,4> robots;
  for (unsigned i=0;i<robots.size();++i) {
    robots[i]=context.searchObject(("r.unit.ms22.rb0"+std::to_string(i)).c_str());
    if (previousTaxis) Check(!robots[i].isNUL(),"S22 did not issue four robot objectives");
  }
  std::size_t next=1,patrol=0;
  BodyHandle roller;
  if (previousTaxis) {
    const auto ride=BoardIssuedTaxi(context,*previousTaxis,"taxi.attr.vhl_roll","vehicle.attr.vhl_roll",advance);
    roller=ride.body;
    log<<"S22 boarded unit="<<roller.unit<<" approach_ticks="<<ride.approachTicks<<std::endl;
  } else {
    BodyState restored;
    RecruitCenterObjectiveStateSummary mission{};
    const auto attribute=VehicleRuntimeState_AttributeName(&context,player);
    Check(attribute && std::string(attribute)=="vehicle.attr.vhl_roll" && movement.ReadBody(player,roller,restored) &&
        RecruitCenterSubjectState_ObjectiveState(&context,&mission) && mission.inProcessMissions==1 &&
        std::string(mission.firstProjectName)=="ProjectS22","expected an active S22 slot with the occupied roller");
    const auto range=[&](Point3 node){return std::hypot(node.x-restored.pose.position.x,node.z-restored.pose.position.z);};
    next=std::min_element(guide.nodes.begin(),guide.nodes.end(),
        [&](Point3 a,Point3 b){return range(a)<range(b);})-guide.nodes.begin();
    log<<"S22 restored unit="<<roller.unit<<" nearest_road_node="<<next<<std::endl;
  }
  bool saved=false;
  // Diagnostic client only. Keep the normal two-objective checkpoint
  // unless a replay test requests a particular frame of the sortie.
  std::uint64_t saveTick=0;
  if (save) {
    if (const char* value=std::getenv("RR2NW_S22_SAVE_TICK")) {
      const std::string text=value;
      const auto end=text.data()+text.size();
      const auto parsed=std::from_chars(text.data(),end,saveTick);
      Check(parsed.ec==std::errc{} && parsed.ptr==end && saveTick>world.TickNumber(),"invalid S22 save tick");
    }
  }
  std::vector<CFVector3> streetPath;
  std::size_t corner=0;
  unsigned stalled=0;
  unsigned stoppedOnSide=0;
  unsigned previousSupport=0;
  CFVector3 lastProgress=Inspect(context,player).position;
  BodyDefinition profile;
  Check(world.ReadDefinition(roller,profile),"S22 lost the occupied roller profile");
  std::optional<Point3> reverseTo;
  // The guide enters the plateau by road. Search the streets shown in the briefing.
  const std::array<CFVector3,4> streets{{{2005,85,-2680},{1990,83,-2570},{1998,83,-2470},{2050,85,-2605}}};
  for (unsigned tick=0;tick<16000;++tick) {
    const auto driver=Inspect(context,player);
    const auto p=driver.position,up=driver.direction.Row(1),forward=-driver.direction.Row(2),right=driver.direction.Row(0);
    BodyState body;
    Check(world.Read(roller,body),"S22 lost the roller body");
    const auto center=body.pose.position;
    if (next<guide.nodes.size() && std::hypot(guide.nodes[next].x-p.x,guide.nodes[next].z-p.z)<4.) {
      ++next; streetPath.clear();
    }
    const bool onRoad=next<guide.nodes.size();
    CFVector3 waypoint=streets[patrol];
    if (onRoad) {
      const auto node=guide.nodes[next];
      waypoint={node.x,node.y,node.z};
    } else if (!streetPath.empty() && corner+1==streetPath.size() &&
        std::hypot(streetPath.back().x-center.x,streetPath.back().z-center.z)<2.) {
      patrol=(patrol+1)%streets.size();
      waypoint=streets[patrol];
      streetPath.clear();
    }
    if (reverseTo && (std::hypot(reverseTo->x-center.x,reverseTo->z-center.z)<.5 || stalled>=100)) {
      reverseTo.reset(); streetPath.clear(); stalled=0;
    }
    if (stalled>=100) {
      double gap=0; UnitId other=0; SurfaceId wall=0;
      if (world.ChassisHullClearance(roller,8.,profile.drum.slopeRadians,gap,&other,&wall)) {
        log<<"stalled at "<<center.x<<' '<<center.z<<" forward_gap="<<gap<<" unit="<<other<<" surface="<<wall<<std::endl;
        if (gap<.5) {
          const auto retreat=navigation::FindVehicleRetreat(world,roller,profile,body,{other,wall,false});
          if (retreat) {
            reverseTo=retreat->center;
            streetPath.clear(); stalled=0; lastProgress=p;
            log<<"backing to "<<reverseTo->x<<' '<<reverseTo->z<<std::endl;
          }
        }
      }
    }
    if (!reverseTo && (stalled>=100 || streetPath.empty())) {
      const auto obstruction=corner<streetPath.size() ? streetPath[corner] : waypoint;
      streetPath.clear();
      std::string pathFailure;
      // A district can include a raised platform without a vehicle ramp.
      // Look for a reachable street on its perimeter.
      for (double radius:{3.,12.,24.}) {
        if (onRoad && radius>3.) break;
        try { streetPath=movement.GroundApproach(player,waypoint,radius,stalled>=100 ? &obstruction : nullptr); }
        catch (const navigation::GroundNavigationError& error) {
          pathFailure=error.what();
          if (error.Reason()!=navigation::GroundReason::NoPolygon && error.Reason()!=navigation::GroundReason::NoSupport &&
              error.Reason()!=navigation::GroundReason::Occupied && error.Reason()!=navigation::GroundReason::UnknownCoverage &&
              error.Reason()!=navigation::GroundReason::None) throw;
        }
        if (!streetPath.empty()) break;
      }
      Check(!streetPath.empty(),"roller could not approach "+std::string(onRoad ? "road node " : "station street ")+
          std::to_string(onRoad ? next : patrol)+" ("+pathFailure+")");
      corner=0; stalled=0; lastProgress=p;
      log<<(onRoad ? "road node=" : "station street=")<<(onRoad ? next : patrol)<<" corners="<<streetPath.size()<<std::endl;
    }
    if (!streetPath.empty()) {
      while (corner+1<streetPath.size() && std::hypot(streetPath[corner].x-center.x,streetPath[corner].z-center.z)<1.5) ++corner;
      waypoint=streetPath[corner];
    }
    const CFVector3 muzzle=p-up*.7;
    CFVector3 aim(waypoint.x-center.x,0,waypoint.z-center.z);
    double nearest=160.;
    int selected=-1,alive=0;
    for (unsigned i=0;i<robots.size();++i) {
      if (robots[i].isNUL()) continue;
      auto* actor=static_cast<IUnit*>(context.queryInterface(robots[i],IUnitIID));
      if (!actor || actor->getDamage()<=0) continue;
      ++alive;
      BodyHandle other; BodyState target;
      if (!movement.ReadBody(robots[i],other,target)) continue;
      const auto at=target.pose.position;
      const CFVector3 delta(at.x-muzzle.x,at.y-muzzle.y,at.z-muzzle.z);
      const double distance=Abs(delta);
      if (distance>=nearest || !world.ClearFireLine(roller,other,{muzzle.x,muzzle.y,muzzle.z},at)) continue;
      selected=int(i); nearest=distance;
      const double flight=distance/150.; // Bullet.Laser.Red from the issued Roller.
      const auto v=target.linearVelocity;
      aim=delta+CFVector3(v.x,v.y+4.9*flight,v.z)*flight;
    }
    const double yaw=std::atan2(aim*right,aim*forward);
    const double pitch=std::atan2(aim*up,std::hypot(aim*right,aim*forward));
    const double turn=selected<0 && reverseTo ? 0. : std::clamp(3*yaw,-1.,1.);
    ApplyInput(context,TURN_RIGHT,turn);
    ApplyInput(context,LOOK_DOWN,selected>=0 ? 3*pitch : 0.);
    // A driver can roll into a turn when a wall prevents a stationary pivot.
    const double throttle=reverseTo ? -.45 : (std::max)(0.,1.-std::abs(yaw)/1.5707963267948966);
    const double drive=selected<0 ? throttle : 0.;
    ApplyInput(context,MOVE_FORWARD,drive);
    const auto vertical=RotateVector(body.pose.rotation,{0,1,0}).y;
    const auto v=body.linearVelocity;
    stoppedOnSide=vertical<.35 && std::hypot(v.x,v.y,v.z)<.25 ? stoppedOnSide+1 : 0;
    // A drum can lose and regain traction between two sampled poses.
    // Log each transition, including on level ground and after a restore.
    std::array<DrumSupport,2> drums;
    Check(world.ReadDrumSupports(roller,drums),"S22 lost drum supports");
    const unsigned support=(drums[0].lowestId ? 1u : 0u) | (drums[1].lowestId ? 2u : 0u);
    if (!tick || support!=previousSupport || (vertical<.9 && tick%10==0) || stoppedOnSide==80) {
      previousSupport=support;
      BodyContacts contacts;
      Check(world.ReadContacts(roller,contacts),"S22 lost chassis contacts");
      const auto q=body.pose.rotation;
      log<<"S22 chassis tick="<<tick<<" world_tick="<<world.TickNumber()<<" center="<<center.x<<','<<center.y<<','<<center.z
          <<" rotation_xyzw="<<q.x<<','<<q.y<<','<<q.z<<','<<q.w<<" velocity="<<v.x<<','<<v.y<<','<<v.z
          <<" up_y="<<vertical<<" drive="<<drive<<" turn_input="<<turn
          <<" rear="<<drums[0].lowestId<<','<<drums[0].highestId<<" front="<<drums[1].lowestId<<','<<drums[1].highestId;
      for (auto unit:contacts.units) log<<" unit="<<unit;
      for (auto surface:contacts.surfaces) log<<" surface="<<surface;
      log<<std::endl;
    }
    Check(stoppedOnSide<80,"S22 Roller remained on its side for two seconds (see chassis trace)");
    if (selected>=0 || std::hypot(p.x-lastProgress.x,p.z-lastProgress.z)>.5) { stalled=0; lastProgress=p; }
    else ++stalled;
    ApplyInput(context,FIRE_PRIMARY,selected>=0 && std::hypot(yaw,pitch)<.045 ? 1. : 0.);
    advance();
    if (saveTick && !saved && world.TickNumber()==saveTick) {
      const int pending=context.copyEventsTo(EV_VEHICLE_FIRE,player,nullptr,0);
      save();
      saved=true;
      log<<"S22 saved world_tick="<<world.TickNumber()<<" pending_repeats="<<pending<<std::endl;
    }
    if (tick%100!=0) continue;
    RecruitCenterObjectiveStateSummary mission{};
    BulletRuntimeTelemetry shots{};
    Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && mission.missions==1 &&
        !mission.failedMissions && BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&shots),
        "S22 mission or player telemetry lost");
    log<<"S22 tick="<<tick<<" road="<<next<<" x="<<p.x<<" y="<<p.y<<" z="<<p.z<<" target="<<selected
        <<" range_m="<<nearest<<" yaw="<<yaw<<" pitch="<<pitch<<" alive="<<alive<<" hp="<<driver.damage
        <<" shots="<<shots.acceptedStarts<<" hits="<<shots.dynamicImpacts
        <<" mission_checks="<<mission.scheduledChecks<<" bound_objectives="<<mission.boundConditionReferences<<std::endl;
    if (save && !saved && !saveTick && alive==2) {
      save();
      saved=true;
      log<<"S22 saved with two robots remaining"<<std::endl;
    }
    if (mission.successMissions!=1) continue;
    Check(!save || saved,"S22 finished without the requested checkpoint");
    Check(alive==0 && shots.dynamicImpacts>0,"S22 success lacks four defeated targets or projectile impacts");
    ApplyInput(context,FIRE_PRIMARY,0); ApplyInput(context,MOVE_FORWARD,0);
    ApplyInput(context,LOOK_DOWN,0); ApplyInput(context,TURN_RIGHT,0);
    log<<"S22 support end_tick="<<tick+1<<" world_tick="<<world.TickNumber()<<std::endl;
    log<<"S22 four robot objectives complete"<<std::endl;
    Check(!save || saved,"S22 ended without the requested mid-battle save");
    Check(!context.isExist("Artifact"),"S22 reward present before reporting to the centre");
    for (unsigned i=0;i<40;++i) advance();
    ApplyInput(context,CHANGE_VEHICLE,1); ApplyInput(context,CHANGE_VEHICLE,0);
    for (unsigned i=0;i<4;++i) advance();
    Check(g_vehicle->taxiChangeEnabled(),"could not leave the roller at the station");
    BodyHandle pedestrian;
    BodyState foot,parked;
    Check(movement.ReadBody(player,pedestrian,foot) && world.Read(world.Find(roller.unit),parked),
        "station exit lost the pedestrian or the parked Roller");
    const auto& location=parked.pose.position;
    const auto& rotation=parked.pose.rotation;
    const auto& at=foot.pose.position;
    log.precision(15);
    log<<"S22 dismount walker="<<at.x<<','<<at.y<<','<<at.z
        <<" roller="<<location.x<<','<<location.y<<','<<location.z
        <<" rotation_xyzw="<<rotation.x<<','<<rotation.y<<','<<rotation.z<<','<<rotation.w<<std::endl;
    const auto returning=WalkToRecruitment(context,"Inhabitants.Recruit.0",advance);
    auto reward=context.searchObject("Artifact");
    Check(!reward.isNUL() && ArtefactActiveWorldState_IsReady(&context,reward),"the centre did not issue the S22 artefact");
    log<<"S22 reward received return_ticks="<<returning<<std::endl;
    timing.Report(log,"S22");
    return;
  }
  throw std::runtime_error("the S22 sortie did not defeat the four robots");
}
}
