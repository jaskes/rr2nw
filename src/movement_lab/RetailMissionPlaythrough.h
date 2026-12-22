#pragma once
#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

class SimulationContext;
class KR_ObjectID;
class CFVector3;
namespace rr2nw {
namespace physics { struct BodyHandle; struct Point3; }
void IssueUnitRoutine(SimulationContext& context,const KR_ObjectID& recipient,const char* label,const std::string& payload,double when=0);
void IssuePointRoutine(SimulationContext& context,const KR_ObjectID& recipient,const char* label,int sequence,
    const CFVector3& goal,double radius,double when=0);
KR_ObjectID WaitForPointOrderActor(SimulationContext& context,const std::string& actor,const std::function<void()>& advance);
// Observe the ordinary patrols without issuing commands. The caller owns each tick.
void AuditRetailRoutes(SimulationContext& context,unsigned ticks,const std::function<void()>& advance,
    std::ostream& report);
void PlayMissionPointOrder(SimulationContext& context,const std::string& actor,const CFVector3& goal,double radius,
    const std::function<void()>& advance,std::ostream& report);
void PlayUnitFollowing(SimulationContext& context,const KR_ObjectID& leader,const CFVector3& post,double radius,
    const std::function<void()>& advance,const std::function<void()>& checkpoint,std::ostream& report);
// The caller advances one ordinary game tick and owns the presentation loop.
unsigned WalkToRecruitment(SimulationContext& context,const char* name,const std::function<void()>& advance,std::ostream* report=nullptr);
unsigned WalkThroughPortal(SimulationContext& context,bool full,const std::function<void()>& advance);
unsigned WalkToMissionObjective(SimulationContext& context,const KR_ObjectID& player,KR_ObjectID mapRoute,
    double x,double z,double radius,const std::function<void()>& advance);
void RunToParkedTaxi(SimulationContext& context,const std::string& taxi,const std::function<void()>& advance,std::ostream& report,bool boost=false);
void TurnIssuedTurret(SimulationContext& context,const std::vector<KR_ObjectID>& previousTaxis,const std::string& taxi,
    const std::function<void()>& advance,std::ostream& report);
void PlayS25Arena(SimulationContext& context,const std::vector<KR_ObjectID>& previousTaxis,const std::string& taxi,
    const std::function<void()>& advance,std::ostream& report);
void LandPlayerRotor(SimulationContext& context,const physics::BodyHandle& aircraft,const physics::Point3* pad,
    const std::function<void()>& advance,std::ostream& report);
void FlyIssuedRotor(SimulationContext& context,const std::vector<KR_ObjectID>& previousTaxis,const std::string& taxiAttribute,bool land,
    const std::function<void()>& advance,std::ostream& report);
void PlayActekBoarding(SimulationContext& context,const std::function<void()>& tick,std::ostream& log);
void PlayActekEscort(SimulationContext& context,const std::function<void()>& advance,std::ostream& log,
    bool loaded=false,const std::function<void()>& save={});
void StageS22HeldInput(SimulationContext& context,const std::vector<KR_ObjectID>* previousTaxis,
    unsigned checkpoint,const std::function<void()>& tick);
void PlayS22Sortie(SimulationContext& context,const std::vector<KR_ObjectID>* previousTaxis,
    const std::function<void()>& advance,const std::function<void()>& save,std::ostream& log);
}
