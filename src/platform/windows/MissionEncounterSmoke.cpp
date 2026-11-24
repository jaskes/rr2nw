#include "MissionEncounterSmoke.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/people/People.h"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "obase/Vehicle/VehicleRuntimeState.h"
#include "hardware.h"
class CGRPanel;
#include "h/vehicle.h"
#include "h/super.h"
#include "kernel/h/context.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace rr2nw {
namespace {
void Require(bool value,const char* reason) {
  if (!value) throw std::runtime_error(reason);
}

// Input route from the original 03N viewpoint, around the buildings and onto
// the street outside the centre. The avatar keeps its retail starting heading.
unsigned WalkToEntrance(SimulationContext& context,IDynamicObject& player,const std::function<void()>& tick) {
  constexpr double route[][2]={{2464,-2638.5},{2462.25,-2640.75},{2452,-2648.25},{2440.75,-2648.25},
      {2406,-2646.25},{2404.5,-2645.5},{2390,-2635.25},{2386.25,-2634.75},
      {2304,-2624},{2288.5,-2624},{2197,-2631}};
  unsigned elapsed=0;
  for (const auto& point:route) {
    for (;;) {
      const auto pos=player.getPos();
      const double dx=point[0]-pos.x,dz=point[1]-pos.z;
      const double distance=std::hypot(dx,dz);
      if (distance<.45) break;
      if (elapsed>=2400) {
        std::ostringstream reason;
        reason<<"03N walk stalled at "<<pos.x<<','<<pos.y<<','<<pos.z<<" on the way to "<<point[0]<<','<<point[1];
        throw std::runtime_error(reason.str());
      }
      const auto scale=(std::max)(1.5,distance);
      Require(VehicleRuntimeState_ApplyControl(&context,STRAFE_RIGHT,dx/scale) &&
          VehicleRuntimeState_ApplyControl(&context,MOVE_FORWARD,-dz/scale),"could not walk to entrance");
      tick();
      ++elapsed;
    }
  }
  Require(VehicleRuntimeState_ApplyControl(&context,STRAFE_RIGHT,0) &&
      VehicleRuntimeState_ApplyControl(&context,MOVE_FORWARD,0),"could not release walking controls");
  return elapsed;
}

unsigned WalkIntoCenter(SimulationContext& context,KR_ObjectID player,bool retailStart,const std::function<void()>& tick,
    RecruitCenterMissionProbeSummary& mission) {
  auto* eye=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
  const auto id=context.searchObject("Inhabitants.Recruit.0");
  auto* center=static_cast<IDynamicObject*>(context.queryInterface(id,IDynamicObjectIID));
  Require(eye && center,"missing player or Inhabitants' centre");
  const auto start=eye->getPos();
  const auto distance=[&]{return Abs(eye->getPos()-center->getPos());};
  const auto threshold=eye->getRadius()+center->getRadius();
  Require(retailStart ? std::hypot(start.x-2462.448,start.z+2635.833)<.25 : distance()>threshold+1 && distance()<16,
      "unexpected starting position for the recruitment approach");
  const int visits=RecruitCenterSubjectState_AdmissionCount(),exits=RecruitCenterSubjectState_EjectionCount();
  unsigned elapsed=retailStart ? WalkToEntrance(context,*eye,tick) : 0;
  Require(VehicleRuntimeState_ApplyControl(&context,STRAFE_LEFT,1),"could not press strafe");
  double nearest=distance();
  const unsigned limit=elapsed+180;
  while (elapsed<limit) {
    tick();
    ++elapsed;
    nearest=(std::min)(nearest,distance());
    if (RecruitCenterSubjectState_AdmissionCount()==visits) continue;
    Require(VehicleRuntimeState_ApplyControl(&context,STRAFE_LEFT,0),"could not release strafe");
    Require(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
        RecruitCenterSubjectState_LastMissionSummary(&mission) && mission.presentedBriefings==1 &&
        std::string(mission.centerName)=="Inhabitants.Recruit.0","centre entry failed to present and commit one assignment");
    Require(nearest<=threshold+.3,"admission occurred before the player walked to the centre");
    return elapsed;
  }
  const auto end=eye->getPos();
  std::ostringstream failure;
  failure<<"centre approach from ("<<start.x<<','<<start.y<<','<<start.z<<") ended at ("
         <<end.x<<','<<end.y<<','<<end.z<<") nearest_m="<<nearest<<" trigger_radius_m="<<threshold;
  throw std::runtime_error(failure.str());
}
}

std::string RunS22EncounterSmoke(SimulationContext& context,S22Encounter scenario,const std::function<bool()>& runFrame) {
  RecruitCenterMissionProbeSummary mission{};
  const auto player=context.searchObject("Vehicle.Default");
  Require(context.movement!=nullptr,"encounter requires the physical movement owner");
  unsigned backgroundTicks=0;
  // Background presentation may draw without advancing the Arena clock.
  // Each observation, including one that opens a briefing, owns one physical step.
  const auto advance=[&] {
    const auto before=Session::m_simulationTick;
    if (!runFrame()) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    Require(g_super.m_context==&context && Session::m_simulationTick==before+1,
        "expected one full simulation tick on the encounter level");
    if (!RecoveredGameServices_VehicleApplicationActive()) ++backgroundTicks;
  };
  const unsigned entryTick=WalkIntoCenter(context,player,scenario==S22Encounter::Exit,advance,mission);
  Require(std::string(mission.projectName)=="ProjectS22","expected the Inhabitants' first assignment");
  constexpr auto shooterName="r.unit.ms22.rb00";
  if (scenario==S22Encounter::Exit || scenario==S22Encounter::Entry) {
    const int visits=RecruitCenterSubjectState_AdmissionCount();
    double maximumMiss=0;
    for (unsigned tick=0;tick<=40;++tick) {
      if (tick) advance();
      auto* actor=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
      Require(actor!=nullptr,"missing player at the recruitment exit");
      const auto eye=actor->getPos();
      const auto miss=std::hypot(eye.x-2197.,eye.z+2631.);
      if (miss>.25) {
        std::ostringstream failure;
        failure<<"S22 exit tick="<<tick<<" eye=("<<eye.x<<','<<eye.y<<','<<eye.z<<") horizontal_miss_m="<<miss;
        throw std::runtime_error(failure.str());
      }
      maximumMiss=(std::max)(maximumMiss,miss);
    }
    Require(RecruitCenterSubjectState_AdmissionCount()==visits,"one approach caused more than one admission");
    SRecoveredVehicleRuntimeState settled{};
    Require(VehicleRuntimeState_Inspect(&context,player,&settled) && settled.touchingGround &&
        Abs(settled.position-settled.subjectPosition)<.001,"player lost the floor or camera at the recruitment exit");
    const std::string method=scenario==S22Encounter::Exit ? "exit" : "entry";
    return method+" walk_ticks="+std::to_string(entryTick)+" level=03N grounded=1 observed_ticks=40 maximum_horizontal_miss_m="+std::to_string(maximumMiss)+
        " background_ticks="+std::to_string(backgroundTicks);
  }
  const bool covered=scenario==S22Encounter::Covered;
  auto* playerObject=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
  Require(playerObject!=nullptr,"missing player after S22 briefing");
  const auto exit=playerObject->getPos();
  if (std::hypot(exit.x-(covered ? 2119.09 : 2004.09),exit.z+(covered ? 2550.7 : 2540.7))>.25) {
    std::ostringstream failure;
    failure<<"wrong encounter exit ("<<exit.x<<','<<exit.y<<','<<exit.z<<")";
    throw std::runtime_error(failure.str());
  }
  unsigned firstTarget=0,firstShot=0,observations=0,clearTicks=0,launches=0;
  double firstRange=0;
  SRecoveredVehicleRuntimeState playerState{};
  Require(VehicleRuntimeState_Inspect(&context,player,&playerState) && playerState.damage>0,"expected a live player");
  const double initialHealth=playerState.damage;
  CFVector3 lastEye(0,0,0),lastMuzzle(0,0,0);
  for (unsigned tick=1;tick<=800;++tick) {
    BulletRuntimeTelemetry before{},after{};
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,shooterName,&before),"could not inspect mission shooter");
    const double previousHit=g_vehicle->lastDamageHit.time;
    advance();
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,shooterName,&after) &&
        VehicleRuntimeState_Inspect(&context,player,&playerState),"lost projectile or player telemetry");
    launches+=after.acceptedStarts-before.acceptedStarts;
    const auto& hit=g_vehicle->lastDamageHit;
    if (!covered && firstShot && hit.time>previousHit && hit.healthAfter<hit.healthBefore) {
      const auto* name=context.searchObject(hit.source);
      const std::string source=name ? name : "";
      Require(source=="r.unit.ms22.rb00" || source=="r.unit.ms22.rb01" || source=="r.unit.ms22.rb02" ||
          source=="r.unit.ms22.rb03","damage came from outside the mission patrol");
      BulletRuntimeTelemetry weapon{};
      Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,name,&weapon) && weapon.acceptedStarts &&
          (weapon.dynamicImpacts || weapon.sceneImpacts),"damage owner has no recorded projectile impact");
      std::ostringstream report;
      report<<"open walk_ticks="<<entryTick<<" shooter="<<shooterName<<" first_target_tick="<<firstTarget
            <<" first_ranged_shot_tick="<<firstShot<<" muzzle_range_m="<<firstRange<<" damage_tick="<<tick
            <<" damage_owner="<<source<<" direct_player_impacts="<<weapon.playerImpacts
            <<" health_before="<<hit.healthBefore<<" health_after="<<(std::max)(0.,hit.healthAfter)
            <<" dead="<<playerState.dead<<" background_ticks="<<backgroundTicks;
      return report.str();
    }
    const auto shooter=context.searchObject(shooterName);
    auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(shooter,IUnknownIID)));
    if (!actor || !context.movement->Owns(shooter)) continue;
    auto* playerUnit=static_cast<IUnit*>(context.queryInterface(player,IUnitIID));
    Require(playerUnit && actor->isShooter() && !playerUnit->isFriend(actor->m_commanderID),
        "expected an armed S22 robot hostile to the live player");
    const auto eye=playerObject->getPos();
    Require(Abs(eye-actor->getPosition())<120,"encounter fixture left the authored sight radius");
    CFVector3 muzzle(0,0,0),facing(0,0,0);
    const bool clear=actor->physicalWeaponSight(player,eye,muzzle,facing);
    if (clear) ++clearTicks;
    lastEye=eye;
    lastMuzzle=muzzle;
    const bool targeted=actor->getEnemyID()==player;
    if (targeted && !firstTarget) firstTarget=tick;
    ++observations;
    if (covered) {
      Require(!clear && !targeted,"covered S22 encounter acquired a sight line or selected the hidden player");
    } else if (!firstShot && targeted && after.acceptedStarts>before.acceptedStarts) {
      Require(clear,"first shot traversed an obstruction");
      firstRange=Abs(eye-muzzle);
      firstShot=tick;
      Require(firstRange>35 && tick-firstTarget<=80,"first shot was close or late");
    }
  }
  if (!covered || observations<720 || launches) {
    std::ostringstream failure;
    failure<<"S22 shot check: observations="<<observations<<" clear_ticks="<<clearTicks<<" first_target="<<firstTarget
           <<" launches="<<launches<<" health="<<initialHealth<<"->"<<playerState.damage
           <<" player=("<<lastEye.x<<','<<lastEye.y<<','<<lastEye.z
           <<") muzzle=("<<lastMuzzle.x<<','<<lastMuzzle.y<<','<<lastMuzzle.z<<")";
    throw std::runtime_error(failure.str());
  }
  return "covered walk_ticks="+std::to_string(entryTick)+" shooter="+shooterName+" observed_ticks="+std::to_string(observations)+
      " total_launches="+std::to_string(launches)+" background_ticks="+std::to_string(backgroundTicks);
}
}
