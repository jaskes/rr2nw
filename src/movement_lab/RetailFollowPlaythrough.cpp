#include "RetailMissionPlaythrough.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "RecoveredLegacyScriptHost.h"
#include "RecoveredLegacyScriptRunner.h"
#include "kernel/h/context.h"
#include "storage/h/subject.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <ostream>
#include <sstream>

namespace rr2nw {
using namespace physics;
namespace {
LegacyRouteObservation Observe(LegacyLevelMovement& movement,UnitId unit) {
  for (const auto& r:movement.ObserveRoutes()) if (r.unit==unit) return r;
  throw std::runtime_error("unit lost its assignment");
}

}
// Use the same compiler, link table and event queue as a mission script.
void IssueUnitRoutine(SimulationContext& context,const KR_ObjectID& recipient,const char* label,const std::string& payload,double when) {
  std::ostringstream script;
  script<<"const int "<<label<<" extern;\n"
      "func int s_OpenEventData(int style) extern;\n"
      "func void s_WriteInt(int ev,int value) extern;\n"
      "func void s_WriteFloat(int ev,float value) extern;\n"
      "func void s_WriteStr(int ev,str value) extern;\n"
      "func void s_CloseEventData(int ev) extern;\n"
      "func void s_IssueEvent(int ev,int label,float time,int id,int slot) extern;\n"
      "func void main() var int ev; { ev := s_OpenEventData(1);\n"
      <<payload<<"s_CloseEventData(ev); s_IssueEvent(ev,"<<label<<","<<std::fixed<<std::setprecision(8)<<when<<","<<recipient.id<<","
      <<recipient.getCachePos()<<"); }\n";
  RecoveredLegacyScriptHost host(&g_arena);
  SRecoveredLegacyScriptRunResult run{};
  if (!RecoveredLegacyScript_RunMemory(script.str().c_str(),"unit_duty",RecoveredLegacyScript_BootstrapProfile(),
      &context,host.CurrentTime(),&host,&run)) throw std::runtime_error(std::string("duty script: ")+run.error);
}

void PlayUnitFollowing(SimulationContext& context,const KR_ObjectID& leader,const CFVector3& post,double radius,
    const std::function<void()>& advance,const std::function<void()>& checkpoint,std::ostream& report) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  BodyHandle lead;
  BodyState initial;
  if (!movement.ReadBody(leader,lead,initial)) throw std::runtime_error("missing leader");
  const auto start=initial.pose.position;
  std::optional<LegacyRouteObservation> follower;
  double nearest=std::numeric_limits<double>::infinity();
  for (const auto& r:movement.ObserveRoutes()) {
    BodyDefinition body;
    if (r.unit==lead.unit || !world.ReadDefinition(world.Find(r.unit),body) || body.motion!=MotionKind::Character ||
        std::abs(r.center.y-start.y)>2.) continue;
    const double distance=std::hypot(r.center.x-start.x,r.center.z-start.z);
    if (distance<nearest) { follower=r; nearest=distance; }
  }
  if (!follower) throw std::runtime_error("no second walking unit");
  const auto self=world.Find(follower->unit);
  BodyDefinition leadingBody,trailingBody;
  if (!world.ReadDefinition(lead,leadingBody) || !world.ReadDefinition(self,trailingBody) ||
      leadingBody.shape!=ShapeKind::Capsule || trailingBody.shape!=ShapeKind::Capsule)
    throw std::runtime_error("two walking capsules required for the measured clearance");
  const double touch=leadingBody.dimensions.x+trailingBody.dimensions.x;
  double closest=nearest;
  const std::string leaderName=context.searchObject(leader);
  constexpr double clearance=2.;
  std::ostringstream payload;
  payload<<"s_WriteInt(ev,4); s_WriteFloat(ev,2.0); s_WriteStr(ev,"<<std::quoted(leaderName)<<");\n";
  IssueUnitRoutine(context,follower->owner,"unit_EV_FOLLOW_UNIT",payload.str());
  advance();
  if (Observe(movement,self.unit).routine!=UnitRoutine::FollowUnit ||
      !movement.FollowUnit(follower->owner,4,leader,clearance) || movement.FollowUnit(follower->owner,4,leader,3.) ||
      movement.FollowUnit(follower->owner,5,follower->owner,clearance))
    throw std::runtime_error("invalid follow dispatch or order identity");
  report<<"follow-unit leader="<<leaderName<<" follower="<<follower->name<<" initial_separation="<<nearest<<std::endl;
  const double dx=post.x-start.x,dz=post.z-start.z,length=std::hypot(dx,dz);
  if (length<15.) throw std::runtime_error("follow test requires room for two legs");
  std::array<double,2> separation{};
  const CFVector3 goals[]={CFVector3(start.x+12*dx/length,post.y,start.z+12*dz/length),
      CFVector3(start.x+12*(dx-dz)/length,post.y,start.z+12*(dz+dx)/length)};
  Point3 previous=follower->center;
  for (unsigned leg=0;leg<2;++leg) {
    if (movement.MoveTo(leader,leg+1,goals[leg],radius,PointDuty::GuardPost)!=PointMotion::Moving)
      throw std::runtime_error("leader could not start specified leg");
    if (!leg && checkpoint) checkpoint();
    unsigned stationary=0;
    Point3 stoppedAt{};
    unsigned brakingTicks=0;
    for (unsigned n=0;n<5000;++n) {
      advance();
      const auto a=Observe(movement,lead.unit),b=Observe(movement,self.unit);
      BodyContacts contacts;
      if (b.routine!=UnitRoutine::FollowUnit || !world.ReadContacts(self,contacts,false) ||
          std::find(contacts.units.begin(),contacts.units.end(),lead.unit)!=contacts.units.end())
        throw std::runtime_error("follower lost its order or ran into the leader");
      separation[leg]=std::hypot(a.center.x-b.center.x,a.center.z-b.center.z);
      closest=std::min(closest,separation[leg]);
      if (separation[leg]<=touch) throw std::runtime_error("walking capsules touched during follow");
      const double moved=std::hypot(b.center.x-previous.x,b.center.z-previous.z);
      BodyState physical;
      if (!world.Read(self,physical)) throw std::runtime_error("missing follower body");
      const bool arrived=a.finished && b.finished && separation[leg]>clearance && separation[leg]<clearance+2. && moved>3.;
      const double speed=std::hypot(physical.linearVelocity.x,physical.linearVelocity.z);
      if (arrived && speed>.1) {
        if (++brakingTicks>40) throw std::runtime_error("follower failed to brake within a second of arrival");
      }
      if (arrived && speed<=.1) {
        if (!stationary) stoppedAt=b.center;
        if (std::hypot(b.center.x-stoppedAt.x,b.center.z-stoppedAt.z)>.05)
          throw std::runtime_error("follower drifted after arrival");
        ++stationary;
      }
      else stationary=0;
      if (stationary==40) {
        report<<"follow-unit leg="<<leg+1<<" braking_ticks="<<brakingTicks<<" stationary_ticks="<<stationary
            <<" settled_drift="<<std::hypot(b.center.x-stoppedAt.x,b.center.z-stoppedAt.z)<<std::endl;
        previous=b.center; break;
      }
      if (n==4999) throw std::runtime_error("follow failed on leg "+std::to_string(leg+1)+" separation "+
          std::to_string(separation[leg])+" moved "+std::to_string(moved)+" leader_finished "+std::to_string(a.finished)+
          " follower finished/blocked "+std::to_string(b.finished)+"/"+std::to_string(b.blocked));
    }
  }
  report<<"follow-unit PASS leader="<<leaderName<<" follower="<<follower->name<<" turn_degrees=90 separation_first="
      <<separation[0]<<" separation_final="<<separation[1]<<" min_hull_gap="<<closest-touch
      <<" contact=0 stationary_ticks_per_leg=40"<<std::endl;
}
}
