#include "MissionEncounterSmoke.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/people/People.h"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "h/super.h"
#include "kernel/h/context.h"

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace rr2nw {
namespace {
void Require(bool value,const char* reason) {
  if (!value) throw std::runtime_error(reason);
}
}

std::string RunS22EncounterSmoke(SimulationContext& context,bool covered,const std::function<bool(double)>& present) {
  RecruitCenterMissionProbeSummary mission{};
  bool staged=false;
  if (!RecruitCenterSubjectState_StageMissionPresentationProbeForCenter(&context,(std::max)(.1,Session::m_viewTime+.1),
      "Inhabitants.Recruit.0",&staged,&mission) || !staged)
    throw std::runtime_error(std::string("S22 encounter admission failed: ")+RecruitCenterSubjectState_LastError());
  Require(std::string(mission.projectName)=="ProjectS22","expected the Inhabitants' first assignment");
  constexpr auto shooterName="r.unit.ms22.rb00";
  const auto player=context.searchObject("Vehicle.Default");
  Require(context.movement!=nullptr,"encounter requires the physical movement owner");
  unsigned firstTarget=0,observations=0,launches=0;
  for (unsigned tick=1;tick<=800;++tick) {
    BulletRuntimeTelemetry before{},after{};
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,shooterName,&before),"could not inspect mission shooter");
    if (!present(.025)) throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    Require(g_super.m_context==&context,"campaign left the encounter level");
    const auto shooter=context.searchObject(shooterName);
    auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(shooter,IUnknownIID)));
    if (!actor || !context.movement->Owns(shooter)) continue;
    auto* playerUnit=static_cast<IUnit*>(context.queryInterface(player,IUnitIID));
    auto* playerObject=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
    Require(playerUnit && playerObject && actor->isShooter() && !playerUnit->isFriend(actor->m_commanderID),
        "expected an armed S22 robot hostile to the live player");
    const auto eye=playerObject->getPos();
    Require(Abs(eye-actor->getPosition())<120,"encounter fixture left the authored sight radius");
    CFVector3 muzzle,facing;
    const bool clear=actor->physicalWeaponSight(player,eye,muzzle,facing);
    const bool targeted=actor->getEnemyID()==player;
    if (targeted && !firstTarget) firstTarget=tick;
    ++observations;
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,shooterName,&after),"lost projectile telemetry");
    launches+=after.acceptedStarts-before.acceptedStarts;
    if (covered) {
      Require(!clear && !targeted,"covered S22 encounter acquired a sight line or selected the hidden player");
    } else if (targeted && after.acceptedStarts>before.acceptedStarts) {
      Require(clear,"first shot traversed an obstruction");
      const double range=Abs(eye-muzzle);
      Require(range>35 && tick-firstTarget<=80,"first shot was close or late");
      std::ostringstream report;
      report<<"open shooter="<<shooterName<<" first_target_tick="<<firstTarget
               <<" first_ranged_shot_tick="<<tick<<" muzzle_range_m="<<range;
      return report.str();
    }
  }
  Require(covered && observations>=720,"missing ranged shot or insufficient observation of the covered patrol");
  return std::string("covered shooter=")+shooterName+" observed_ticks="+std::to_string(observations)+
      " total_launches="+std::to_string(launches);
}
}
