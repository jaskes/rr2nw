#pragma once
#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

class SimulationContext;
class KR_ObjectID;
namespace rr2nw {
enum class S22Encounter { Open,Lethal,Guard,Covered,Entry,Exit,Sortie };
enum class IssuedTaxiCheck { FlyRotor, LandRotor, TurnTurret, S25Arena };
struct RecruitmentBaseline { int visits,staged; };
RecruitmentBaseline BeginPhysicalEncounter(SimulationContext& context,bool runInitialFrame,const std::function<bool()>& runFrame);
unsigned RunPortalWalkSmoke(SimulationContext& context,bool full,const std::function<bool()>& runFrame);
std::string RunRecruitmentWalkSmoke(SimulationContext& context,const std::string& centre,const std::string& taxi,IssuedTaxiCheck check,
    const std::string& unitOrder,RecruitmentBaseline initial,const std::function<bool()>& runFrame,std::ostream& report);
std::string RunS22EncounterSmoke(SimulationContext& context,S22Encounter scenario,const std::function<bool()>& runFrame,
    bool loaded,const std::function<void()>& save,std::ostream& report);
std::string RunBoostedTaxiSmoke(SimulationContext& context,const std::string& taxi,const std::function<bool()>& runFrame);
void RunPatrolAudit(SimulationContext& context,unsigned ticks,const std::function<bool()>& runFrame,std::ostream& report);
void RunFollowUnitSmoke(SimulationContext& context,const std::function<bool()>& runFrame,std::ostream& report);
void RunActekEscortSmoke(SimulationContext& context,const std::function<bool()>& runFrame,bool loaded,
    const std::function<void()>& save,std::ostream& report);
std::string ObserveMissionGuideDeparture(SimulationContext& context,const std::vector<KR_ObjectID>& previousPeople,
    const std::string& project,const std::function<bool()>& runFrame);
std::string ObserveMissionArrival(SimulationContext& context,KR_ObjectID actor,KR_ObjectID mapRoute,double x,double z,double radius,
    const std::function<bool()>& runFrame);
}
