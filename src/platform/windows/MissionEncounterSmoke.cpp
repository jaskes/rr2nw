#include "MissionEncounterSmoke.h"
#ifdef RR2NW_GAME_MOVEMENT
#include "RetailMissionPlaythrough.h"
#endif
#include "RecoveredGameServicesRuntime.h"
#include "obase/people/People.h"
#include "obase/people/PeopleSubjectState.h"
#include "message/peopmsg.h"
#include "i/route.i"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "obase/Vehicle/VehicleRuntimeState.h"
#include "obase/Taxi/TaxiSubjectState.h"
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

void AdvanceEncounterFrame(SimulationContext& context,const std::function<bool()>& runFrame) {
  const auto before=Session::m_simulationTick;
  if (!runFrame()) {
    std::ostringstream error;
    error<<"encounter frame failed after tick "<<before<<" ("<<RecoveredGameServices_LastFrameFailure()<<')';
    if (g_super.m_context==&context && g_vehicle) {
      const auto& hit=g_vehicle->lastDamageHit;
      const char* source=context.searchObject(hit.source);
      error<<" last_hit="<<(source ? source : "<none>")<<" health="<<hit.healthBefore<<"->"<<hit.healthAfter;
    }
    throw std::runtime_error(error.str());
  }
  Require(g_super.m_context==&context && Session::m_simulationTick==before+1,
      "expected one full simulation tick on the encounter level");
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
// Observe the real projectiles and health owner, including whichever patrol member lands the final shot.
std::string ObserveLethalFire(SimulationContext& context,const KR_ObjectID& player,const std::function<void()>& advance,
    std::ostream& report) {
  SRecoveredVehicleRuntimeState state{};
  Require(VehicleRuntimeState_Inspect(&context,player,&state) && !state.dead && state.damage>0 &&
      state.attribute==context.searchObject("Vehicle.Attr.default"),"lethal encounter requires a live player on foot");
  const double initial=state.damage;
  double previousHit=g_vehicle->lastDamageHit.time;
  unsigned hitTicks=0;
  for (unsigned tick=1;tick<=800;++tick) {
    advance();
    Require(VehicleRuntimeState_Inspect(&context,player,&state),"lost player during lethal encounter");
    const auto& hit=g_vehicle->lastDamageHit;
    if (hit.time<=previousHit) {
      Require(!state.dead,"player died without an observed impact");
      continue;
    }
    previousHit=hit.time;
    const char* source=context.searchObject(hit.source);
    const std::string shooter=source ? source : "";
    const bool patrol=shooter=="r.unit.ms22.rb00" || shooter=="r.unit.ms22.rb01" ||
        shooter=="r.unit.ms22.rb02" || shooter=="r.unit.ms22.rb03";
    BulletRuntimeTelemetry weapon{};
    Require(patrol && hit.healthAfter<hit.healthBefore &&
        BulletSubjectState_OwnerRuntimeTelemetry(&context,shooter.c_str(),&weapon) && weapon.playerImpacts>0,
        "could not attribute player damage to a mission patrol projectile");
    ++hitTicks;
    report<<"impact tick="<<tick<<" source="<<shooter<<" health="<<hit.healthBefore<<"->"<<hit.healthAfter
        <<" dead="<<state.dead<<std::endl;
    if (state.dead) {
      Require(hit.healthBefore>0 && hit.healthAfter<=0,"invalid fatal health transition");
      std::ostringstream result;
      result<<"lethal death_tick="<<tick<<" lethal_owner="<<shooter<<" initial_health="<<initial
          <<" final_health="<<hit.healthAfter<<" damaged_ticks="<<hitTicks<<" on_foot_death=1";
      return result.str();
    }
  }
  throw std::runtime_error("exposed player survived 800 ticks");
}

}

RecruitmentBaseline BeginPhysicalEncounter(SimulationContext& context,bool runInitialFrame,const std::function<bool()>& runFrame) {
  const RecruitmentBaseline baseline{RecruitCenterSubjectState_AdmissionCount(),RecruitCenterSubjectState_StagedMissionCount()};
  // Keep the initial simulation frame that preceded the paused map display.
  // The player can already meet a recruiter during that frame.
  if (runInitialFrame) AdvanceEncounterFrame(context,runFrame);
  return baseline;
}

std::string RunRecruitmentWalkSmoke(SimulationContext& context,const std::string& centre,const std::string& taxi,IssuedTaxiCheck check,
    const std::string& unitOrder,RecruitmentBaseline initial,const std::function<bool()>& runFrame,std::ostream& report) {
#ifdef RR2NW_GAME_MOVEMENT
  std::string actor;
  CFVector3 goal;
  double radius=0;
  if (!unitOrder.empty()) {
    std::istringstream input(unitOrder);
    std::string extra;
    if (!(input>>actor>>goal.x>>goal.y>>goal.z>>radius) || (input>>extra) || !std::isfinite(goal.x) ||
        !std::isfinite(goal.y) || !std::isfinite(goal.z) || !std::isfinite(radius) || radius<=0)
      throw std::runtime_error("expected an actor, finite world X Y Z and positive arrival radius");
  }
  const auto player=context.searchObject("Vehicle.Default");
  Require(context.movement && context.movement->Owns(player),"centre walk requires the physical player");
  const auto advance=[&]{AdvanceEncounterFrame(context,runFrame);};
  for (unsigned tick=0;tick<40;++tick) advance();
  if (centre.empty()) {
    Require(!actor.empty(),"expected a point order for a live level actor");
    PlayMissionPointOrder(context,actor,goal,radius,advance,report);
    return "success arrived="+actor;
  }
  SRecoveredVehicleRuntimeState foot{};
  Require(VehicleRuntimeState_Inspect(&context,player,&foot) && !foot.dead && foot.touchingGround &&
      foot.attribute==context.searchObject("Vehicle.Attr.default"),"centre walk requires a grounded player on foot");
  report<<"start x="<<foot.position.x<<" y="<<foot.position.y<<" z="<<foot.position.z<<std::endl;
  std::vector<KR_ObjectID> previousTaxis;
  if (!taxi.empty())
    Require(TaxiSubjectState_ObjectIDs(&context,&previousTaxis),"could not record parked vehicles before the briefing");
  const auto visits=RecruitCenterSubjectState_AdmissionCount(),exits=RecruitCenterSubjectState_EjectionCount();
  // Some levels start inside the centre. The walk then tests a return to the
  // active mission. A stale summary alone cannot prove either kind of visit.
  const auto staged=RecruitCenterSubjectState_StagedMissionCount();
  const auto existing=RecruitCenterSubjectState_ExistingMissionVisitCount();
  const bool assignedAtStart=visits==initial.visits+1 && staged==initial.staged+1;
  Require(assignedAtStart || (visits==initial.visits && staged==initial.staged),
      "unexpected recruitment during initial movement");
  const auto ticks=WalkToRecruitment(context,centre.c_str(),advance,&report);
  Require(RecruitCenterSubjectState_StagedMissionCount()==initial.staged+1 &&
      RecruitCenterSubjectState_ExistingMissionVisitCount()==existing+(assignedAtStart ? 1 : 0),
      "expected one mission and a matching recruitment visit");
  RecruitCenterMissionProbeSummary mission{};
  Require(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
      RecruitCenterSubjectState_LastMissionSummary(&mission) && centre==mission.centerName &&
      mission.stagedMissions==1 && mission.projectName[0] && mission.presentedBriefings==mission.briefingCommands &&
      mission.centerPresentationAttempts==1 && !mission.centerPresentationFailures &&
      mission.presentedCenterFlicks+mission.presentedHostilityBriefings+mission.omittedCenterVideos==1,
      "centre walk did not present a mission and release the player");
  auto result="success centre="+centre+" project="+mission.projectName+" walk_ticks="+std::to_string(ticks);
  if (assignedAtStart) result+=" assigned_at_start=1 revisit=1";
  report<<result<<std::endl;
  if (!actor.empty()) {
    PlayMissionPointOrder(context,actor,goal,radius,advance,report);
    result+=" arrived="+actor;
  }
  if (!taxi.empty()) {
    if (check==IssuedTaxiCheck::S25Arena) {
      Require(std::string(mission.projectName)=="ProjectS25","arena encounter requires the S25 briefing");
      PlayS25Arena(context,previousTaxis,taxi,advance,report);
      result+=" won=ProjectS25";
    } else if (check==IssuedTaxiCheck::TurnTurret) {
      TurnIssuedTurret(context,previousTaxis,taxi,advance,report);
      result+=" turret_checked="+taxi;
    } else {
      const bool land=check==IssuedTaxiCheck::LandRotor;
      FlyIssuedRotor(context,previousTaxis,taxi,land,advance,report);
      result+=(land ? " landed_and_exited=" : " airborne=")+taxi;
    }
  }
  return result;
#else
  throw std::runtime_error("centre walk requires a build with movement enabled");
#endif
}

unsigned RunPortalWalkSmoke(SimulationContext& context,bool full,const std::function<bool()>& runFrame) {
#ifdef RR2NW_GAME_MOVEMENT
  return WalkThroughPortal(context,full,[&]{AdvanceEncounterFrame(context,runFrame);});
#else
  throw std::runtime_error("walking through a portal requires a build with movement enabled");
#endif
}
std::string RunBoostedTaxiSmoke(SimulationContext& context,const std::string& taxi,const std::function<bool()>& runFrame) {
#ifdef RR2NW_GAME_MOVEMENT
  std::ostringstream report;
  RunToParkedTaxi(context,taxi,[&]{AdvanceEncounterFrame(context,runFrame);},report,true);
  return report.str();
#else
  throw std::runtime_error("driving a parked vehicle requires a build with movement enabled");
#endif
}
void RunPatrolAudit(SimulationContext& context,unsigned ticks,const std::function<bool()>& runFrame,std::ostream& report) {
#ifdef RR2NW_GAME_MOVEMENT
  report.precision(17);
  AuditRetailRoutes(context,ticks,[&]{AdvanceEncounterFrame(context,runFrame);},report);
#else
  throw std::runtime_error("patrol audit requires a build with movement enabled");
#endif
}

void RunFollowUnitSmoke(SimulationContext& context,const std::function<bool()>& runFrame,std::ostream& report) {
#ifdef RR2NW_GAME_MOVEMENT
  Require(context.movement && context.isExist("Patrol.Peop.37"),"follow check requires populated 04D");
  const auto advance=[&]{AdvanceEncounterFrame(context,runFrame);};
  for (unsigned tick=0;tick<40;++tick) advance();
  PlayUnitFollowing(context,context.searchObject("Patrol.Peop.37"),CFVector3(4235,42.5,-3093),.35,advance,{},report);
#else
  throw std::runtime_error("follow check requires a build with movement enabled");
#endif
}

void RunActekEscortSmoke(SimulationContext& context,const std::function<bool()>& runFrame,bool loaded,
    const std::function<void()>& save,std::ostream& report) {
#ifdef RR2NW_GAME_MOVEMENT
  Require(context.movement!=nullptr,"G0 escort requires the physical movement owner");
  const auto advance=[&]{AdvanceEncounterFrame(context,runFrame);};
  if (!loaded) PlayActekBoarding(context,advance,report);
  PlayActekEscort(context,advance,report,loaded,save);
#else
  throw std::runtime_error("G0 escort requires a build with movement enabled");
#endif
}

std::string RunS22EncounterSmoke(SimulationContext& context,S22Encounter scenario,const std::function<bool()>& runFrame,
    bool loaded,const std::function<void()>& save,std::ostream& report) {
  RecruitCenterMissionProbeSummary mission{};
  const auto player=context.searchObject("Vehicle.Default");
  Require(context.movement!=nullptr,"encounter requires the physical movement owner");
  unsigned backgroundTicks=0;
  // Background presentation may draw without advancing the Arena clock.
  // Each observation, including one that opens a briefing, owns one physical step.
  const auto advance=[&] {
    AdvanceEncounterFrame(context,runFrame);
    if (!RecoveredGameServices_VehicleApplicationActive()) ++backgroundTicks;
  };
  const bool sortie=scenario==S22Encounter::Sortie;
  // Commit the initial vehicle clock before the first simulated keypress.
  if (sortie && RecoveredGameServices_VehicleFrameCount()==0) advance();
#ifdef RR2NW_GAME_MOVEMENT
  if (sortie && loaded) {
    PlayS22Sortie(context,nullptr,advance,{},report);
    return "success project=ProjectS22 restored=1 reward=Artifact";
  }
#endif
  std::vector<KR_ObjectID> previousTaxis;
  if (sortie) Require(TaxiSubjectState_ObjectIDs(&context,&previousTaxis),"could not inspect taxis before S22");
  const unsigned entryTick=WalkIntoCenter(context,player,scenario==S22Encounter::Exit || sortie,advance,mission);
  Require(std::string(mission.projectName)=="ProjectS22","expected the Inhabitants' first assignment");
  if (sortie) {
#ifdef RR2NW_GAME_MOVEMENT
    PlayS22Sortie(context,&previousTaxis,advance,save,report);
    return "success project=ProjectS22 reward=Artifact walk_ticks="+std::to_string(entryTick);
#else
    throw std::runtime_error("S22 sortie requires a build with movement enabled");
#endif
  }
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
  const bool beforePatrol=scenario==S22Encounter::Guard;
  auto* playerObject=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
  Require(playerObject!=nullptr,"missing player after S22 briefing");
  const auto exit=playerObject->getPos();
  if (std::hypot(exit.x-(covered ? 2119.09 : 1995.),exit.z+(covered ? 2550.7 : 2616.))>.25) {
    std::ostringstream failure;
    failure<<"wrong encounter exit ("<<exit.x<<','<<exit.y<<','<<exit.z<<")";
    throw std::runtime_error(failure.str());
  }
  if (scenario==S22Encounter::Lethal) return ObserveLethalFire(context,player,advance,report);
  struct Sight {
    std::string name;
    unsigned observations=0,firstClear=0,firstTarget=0,firstShot=0,unanswered=0,launches=0;
    double range=0;
    BulletRuntimeTelemetry weapon{};
  };
  std::vector<Sight> patrol(covered ? 1 : 4);
  for (std::size_t i=0;i<patrol.size();++i) {
    auto& watch=patrol[i];
    watch.name="r.unit.ms22.rb0"+std::to_string(i);
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,watch.name.c_str(),&watch.weapon),
        "could not inspect mission shooter");
  }
  SRecoveredVehicleRuntimeState playerState{};
  Require(VehicleRuntimeState_Inspect(&context,player,&playerState) && playerState.damage>0,"expected a live player");
  for (unsigned tick=1;tick<=800;++tick) {
    const double previousHit=g_vehicle->lastDamageHit.time;
    advance();
    Require(VehicleRuntimeState_Inspect(&context,player,&playerState),"lost player telemetry");
    auto* playerUnit=static_cast<IUnit*>(context.queryInterface(player,IUnitIID));
    for (auto& w:patrol) {
      const auto previous=w.weapon.acceptedStarts;
      Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,w.name.c_str(),&w.weapon),"lost mission shooter telemetry");
      w.launches+=w.weapon.acceptedStarts-previous;
      if (!playerUnit) continue;
      const auto shooter=context.searchObject(w.name.c_str());
      auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(shooter,IUnknownIID)));
      if (!actor || !context.movement->Owns(shooter)) continue;
      Require(actor->isShooter() && !playerUnit->isFriend(actor->m_commanderID),"expected a hostile armed S22 robot");
      if (beforePatrol) {
        KR_Event pending[2];
        Require(context.copyEvents(pe_EVC_MOVE,shooter,pending,2)==0 &&
            context.copyEvents(pe_EV_STARTMOVE,shooter,pending,2)==1 && pending[0].timeStamp>Session::m_moment,
            "guard fired or moved after its patrol had started");
      }
      const auto eye=playerObject->getPos();
      if (covered) Require(Abs(eye-actor->getPosition())<120,"covered shooter left the authored sight radius");
      CFVector3 muzzle,facing;
      const bool clear=actor->physicalWeaponSight(player,eye,muzzle,facing);
      const bool targeted=actor->getEnemyID()==player;
      ++w.observations;
      if (clear && !w.firstClear) w.firstClear=tick;
      if (targeted && !w.firstTarget) w.firstTarget=tick;
      // A shooter already fighting another visible enemy need not change targets.
      w.unanswered=clear && !w.firstTarget && actor->getState()==pe_STATE_DEFAULT ? w.unanswered+1 : 0;
      Require(w.unanswered<=4,"idle S22 shooter missed a full sensor period of visibility");
      if (covered) Require(!clear && !targeted,"covered S22 shooter acquired the hidden player");
      if (!w.firstShot && targeted && w.weapon.acceptedStarts>previous) {
        Require(clear,"first aimed shot traversed an obstruction");
        w.range=Abs(eye-muzzle);
        w.firstShot=tick;
      }
    }
    const auto& hit=g_vehicle->lastDamageHit;
    if (!covered && hit.time>previousHit && hit.healthAfter<hit.healthBefore) {
      const auto* name=context.searchObject(hit.source);
      const auto attacker=std::find_if(patrol.begin(),patrol.end(),[&](const Sight& w){return name && w.name==name;});
      Require(attacker!=patrol.end(),"damage came from outside the mission patrol");
      if (attacker->firstShot) {
        const auto& w=*attacker;
        report<<"damage source="<<w.name<<" first_clear="<<w.firstClear<<" first_target="<<w.firstTarget
            <<" first_shot="<<w.firstShot<<" range="<<w.range<<" damage_tick="<<tick<<" impacts="
            <<w.weapon.dynamicImpacts<<'/'<<w.weapon.sceneImpacts<<std::endl;
        Require(w.firstClear && w.firstTarget && w.range>35 && w.firstShot-w.firstTarget<=80 &&
            (w.weapon.dynamicImpacts || w.weapon.sceneImpacts),"damaging attack lacks a timely ranged shot and impact");
        std::ostringstream result;
        result<<(beforePatrol ? "guard" : "open")<<" walk_ticks="<<entryTick<<" shooter="<<w.name<<" first_clear_tick="<<w.firstClear
              <<" first_target_tick="<<w.firstTarget<<" first_ranged_shot_tick="<<w.firstShot<<" muzzle_range_m="<<w.range
              <<" damage_tick="<<tick<<" damage_owner="<<w.name<<" direct_player_impacts="<<w.weapon.playerImpacts
              <<" health_before="<<hit.healthBefore<<" health_after="<<(std::max)(0.,hit.healthAfter)
              <<" dead="<<playerState.dead<<" background_ticks="<<backgroundTicks;
        return result.str();
      }
    }
    if (!playerUnit) throw std::runtime_error("S22 player lost before a verified ranged hit at tick "+std::to_string(tick));
  }
  for (const auto& w:patrol) report<<w.name<<" observations="<<w.observations<<" first_clear="<<w.firstClear
      <<" first_target="<<w.firstTarget<<" first_shot="<<w.firstShot<<" launches="<<w.launches<<std::endl;
  const auto& guard=patrol.front();
  Require(covered && guard.observations>=720 && guard.launches==0,"S22 encounter lacked a verified attack or cover");
  return "covered walk_ticks="+std::to_string(entryTick)+" shooter="+guard.name+" observed_ticks="+std::to_string(guard.observations)+
      " total_launches="+std::to_string(guard.launches)+" background_ticks="+std::to_string(backgroundTicks);
}

std::string ObserveMissionArrival(SimulationContext& context,KR_ObjectID actor,KR_ObjectID mapRoute,double x,double z,double radius,
    const std::function<bool()>& runFrame) {
  const char* registered=context.searchObject(actor);
  Require(registered && context.movement,"missing physical mission actor");
  const std::string name=registered;
#ifdef RR2NW_GAME_MOVEMENT
  if (g_vehicle && actor==g_vehicle->getObjectID()) {
    const auto start=g_vehicle->getPosition();
    auto lastPosition=start;
    try {
      const auto ticks=WalkToMissionObjective(context,actor,mapRoute,x,z,radius,
          [&] {
            lastPosition=g_vehicle->getPosition();
            AdvanceEncounterFrame(context,runFrame);
          });
      const auto pos=g_vehicle->getPosition();
      return name+" ticks="+std::to_string(ticks)+" start_m="+std::to_string(std::hypot(start.x-x,start.z-z))+
          " distance_m="+std::to_string(std::hypot(pos.x-x,pos.z-z))+" radius_m="+std::to_string(radius);
    } catch (const std::exception& error) {
      if (g_super.m_context!=&context || !g_vehicle || g_vehicle->getObjectID()!=actor) throw;
      for (int action:{STRAFE_RIGHT,MOVE_FORWARD,STRAFE_UP}) VehicleRuntimeState_ApplyControl(&context,action,0.);
      const auto& hit=g_vehicle->lastDamageHit;
      const auto source=context.searchObject(hit.source);
      std::ostringstream failure;
      failure<<error.what()<<" last_step_from="<<lastPosition.x<<','<<lastPosition.y<<','<<lastPosition.z
          <<" distance_m="<<std::hypot(lastPosition.x-x,lastPosition.z-z);
      if (source) failure<<" last_hit="<<source<<" health_after="<<hit.healthAfter;
      throw std::runtime_error(failure.str());
    }
  }
#endif
  double initial=-1,distance=0,health=-1;
  int lastNode=-1;
  constexpr unsigned limit=24000;
  for (unsigned tick=0;tick<=limit;++tick) {
    if (context.movement->Owns(actor)) {
      auto* subject=static_cast<IDynamicObject*>(context.queryInterface(actor,IDynamicObjectIID));
      Require(subject!=nullptr,"physical mission actor lost its gameplay position");
      const auto center=subject->getPos();
      if (const auto* person=dynamic_cast<const People*>(subject)) {
        health=person->m_damage;
        lastNode=person->m_previousRouteNode;
      }
      distance=std::hypot(center.x-x,center.z-z);
      Require(std::isfinite(distance),"physical mission position is not finite");
      if (initial<0) {
        Require(distance>radius,"physical mission actor already inside its objective");
        initial=distance;
      }
      if (distance<=radius) return name+" ticks="+std::to_string(tick)+" start_m="+std::to_string(initial)+
          " distance_m="+std::to_string(distance)+" radius_m="+std::to_string(radius);
    } else if (initial>=0 || !context.isExist(actor)) {
      const auto* person=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(actor,IUnknownIID)));
      std::ostringstream failure;
      failure<<name<<" lost its physical body at tick "<<tick<<" after node "<<lastNode
             <<" remaining_m="<<distance-radius<<" last_health="<<health;
      if (person) failure<<" health="<<person->m_damage<<" kill_state="<<person->m_killed;
      throw std::runtime_error(failure.str());
    }
    if (tick<limit) AdvanceEncounterFrame(context,runFrame);
  }
  if (initial<0) throw std::runtime_error(name+" never acquired a physical body");
  throw std::runtime_error(name+" did not enter the mission radius, remaining_m="+std::to_string(distance-radius));
}

std::string ObserveMissionGuideDeparture(SimulationContext& context,const std::vector<KR_ObjectID>& previousPeople,
    const std::string& project,const std::function<bool()>& runFrame) {
  std::vector<KR_ObjectID> people;
  Require(PeopleSubjectState_ObjectIDs(&context,&people),"could not inspect mission actors");
  KR_ObjectID guide=KR_ObjectID::NUL();
  double departure=0;
  for (const auto id:people) {
    if (std::find(previousPeople.begin(),previousPeople.end(),id)!=previousPeople.end()) continue;
    const auto* candidate=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
    if (!candidate || candidate->m_startMoveDelay<=0) continue;
    KR_Event pending[2];
    const auto count=context.copyEvents(pe_EV_STARTMOVE,id,pending,2);
    Require(count>=0 && count<=1,"invalid delayed movement schedule");
    if (count && pending[0].timeStamp>Session::m_viewTime && (guide.isNUL() || id.id>guide.id)) {
      guide=id;
      departure=pending[0].timeStamp;
    }
  }
  const bool rollerMission=project=="ProjectS22";
  if (guide.isNUL()) {
    Require(!rollerMission,"S22 did not schedule its roller");
    return "no delayed mission actor";
  }
  const auto* registeredName=context.searchObject(guide);
  Require(registeredName!=nullptr,"mission guide lost its registered name");
  const std::string name=registeredName;
  Require(!rollerMission || name=="i.unit.ms22.rl00","S22 delayed actor is not its roller");
  auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(guide,IUnknownIID)));
  Require(actor && actor->m_startMoveDelay>0 && std::isfinite(departure),"invalid delayed mission actor");
  const auto route=static_cast<IRouteObject*>(context.queryInterface(actor->m_routeID,IRouteObjectIID));
  Require(route && actor->m_curNode>=0 && actor->m_curNode<route->GetNodeCnt(),"missing first route target");
  const auto target=route->GetNode(actor->m_curNode);
  const auto horizontal=[](CFVector3 a,CFVector3 b){return std::hypot(a.x-b.x,a.z-b.z);};
  const double start=Session::m_viewTime,speed=actor->movementSpeed();
  const auto registered=actor->getPosition();
  auto initial=registered;
  auto previous=initial;
  double waitingDrift=0,dispatchedAt=0;
  bool published=context.movement->Owns(guide);
  unsigned firstVisibleTick=0;
  Require(published==!actor->m_isNotCreate,"guide visibility disagrees with its physical owner");
  bool seenWaiting=false;
  for (unsigned tick=1;Session::m_viewTime<departure+8;++tick) {
    const double before=Session::m_viewTime;
    AdvanceEncounterFrame(context,runFrame);
    Require(context.queryInterface(guide,IUnknownIID)==static_cast<KR_Object*>(actor),"lost mission guide while observing departure");
    const auto position=actor->getPosition();
    const bool owned=context.movement->Owns(guide);
    Require(owned==!actor->m_isNotCreate,"guide visibility disagrees with its physical owner");
    if (owned && !published) {
      initial=previous=position;
      firstVisibleTick=tick;
      published=true;
    }
    Require(!published || owned,"guide lost its body after appearing");
    const double moved=horizontal(initial,position);
    Require(std::isfinite(moved),"mission guide published a non-finite position");
    KR_Event pending[2];
    const auto count=context.copyEvents(pe_EV_STARTMOVE,guide,pending,2);
    if (Session::m_viewTime+1.e-8<departure) {
      Require(count==1 && pending[0].timeStamp==departure,"guide started before its scheduled departure");
      if (owned) waitingDrift=(std::max)(waitingDrift,moved);
      Require(waitingDrift<.35,"guide moved before its scheduled departure");
      seenWaiting|=owned;
    } else if (count==0) {
      Require(owned && seenWaiting,"guide lost physical ownership at departure");
      if (!dispatchedAt) {
        dispatchedAt=Session::m_viewTime;
        Require(dispatchedAt-departure<=Session::m_viewTime-before+1.e-8,"guide missed its scheduled departure");
      }
      Require(horizontal(previous,position)<=2*speed*(Session::m_viewTime-before)+.05,"guide jumped at departure");
      if (horizontal(initial,target)-horizontal(position,target)>=1.) {
        std::ostringstream report;
        report<<"actor="<<name<<" delay_s="<<actor->m_startMoveDelay<<" event_time="<<departure<<" dispatch_time="<<dispatchedAt
              <<" observed_s="<<Session::m_viewTime-start<<" ticks="<<tick<<" waiting_drift_m="<<waitingDrift
              <<" displacement_m="<<moved<<" first_visible_tick="<<firstVisibleTick
              <<" initial_placement_m="<<horizontal(registered,initial);
        return report.str();
      }
    }
    previous=position;
  }
  throw std::runtime_error("mission guide failed to progress toward its first waypoint: "+name);
}
}
