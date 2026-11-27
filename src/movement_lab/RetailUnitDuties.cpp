#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "RecoveredLegacyScriptHost.h"
#include "RecoveredLegacyScriptRunner.h"
#include "kernel/h/context.h"
#include "storage/h/subject.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>

namespace {
using namespace rr2nw::physics;
LegacyRouteObservation Observe(LegacyLevelMovement& movement,UnitId unit) {
  for (const auto& r:movement.ObserveRoutes()) if (r.unit==unit) return r;
  throw std::runtime_error("unit lost its assignment");
}

// Use the same compiler, link table and event queue as a mission script.
void Issue(SimulationContext& context,const KR_ObjectID& recipient,const char* label,const std::string& payload,double when=0) {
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
  AdvanceRetailTicks(1);
}

LegacyRouteObservation AssignGuide(SimulationContext& context,LegacyLevelMovement& movement,BodyHandle companion,
    const char* name,Point3 start,Point3 destination) {
  const auto& world=movement.PhysicsSession().World();
  double nearest=std::numeric_limits<double>::infinity();
  std::optional<LegacyRouteObservation> guide;
  GuideSpacing spacing{};
  for (const auto& r:movement.ObserveRoutes()) {
    if (r.unit==companion.unit || r.finished || r.blocked || r.yielding ||
        (r.routine!=UnitRoutine::Patrol && r.routine!=UnitRoutine::FollowRoute)) continue;
    BodyState state;
    if (!world.Read(world.Find(r.unit),state) || std::hypot(state.linearVelocity.x,state.linearVelocity.z)<.5) continue;
    const auto p=state.pose.position;
    const auto before=std::hypot(p.x-start.x,p.y-start.y,p.z-start.z);
    const auto after=std::hypot(p.x-destination.x,p.y-destination.y,p.z-destination.z);
    const double gain=before-after;
    if (gain<8 || after>=nearest) continue;
    nearest=after; guide=r; spacing={after+.35*gain,after+.75*gain};
  }
  if (!guide || movement.LeadAlongRoute(guide->owner,guide->owner,spacing))
    throw std::runtime_error("invalid guide setup");
  std::ostringstream payload;
  payload<<std::fixed<<std::setprecision(8)<<"s_WriteFloat(ev,"<<spacing.resumeWithin<<"); s_WriteFloat(ev,"
      <<spacing.waitBeyond<<"); s_WriteStr(ev,"<<std::quoted(name)<<");\n";
  Issue(context,guide->owner,"unit_EV_LEAD_ROUTE",payload.str());
  const auto held=Observe(movement,guide->unit);
  AdvanceRetailTicks(80);
  const auto settled=Observe(movement,guide->unit);
  AdvanceRetailTicks(20);
  const auto waiting=Observe(movement,guide->unit);
  if (held.routine!=UnitRoutine::LeadAlongRoute || held.guideStatus!=GuideStatus::Waiting ||
      waiting.guideStatus!=GuideStatus::Waiting || waiting.next!=held.next || waiting.previous!=held.previous ||
      std::hypot(waiting.center.x-settled.center.x,waiting.center.z-settled.center.z)>.15)
    throw std::runtime_error("guide did not stop and retain its patrol cursor");
  return waiting;
}
}

void CheckRetailUnitDuties(SimulationContext& context,const KR_ObjectID& id,const CFVector3& post,double radius,
    const std::string& level,const std::filesystem::path& record) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  BodyHandle handle; BodyState state; BodyDefinition body;
  if (!movement.ReadBody(id,handle,state) || !world.ReadDefinition(handle,body)) throw std::runtime_error("no duty owner");
  const auto start=state.pose.position;
  const std::string name=context.searchObject(id);
  const auto waiting=AssignGuide(context,movement,handle,name.c_str(),start,{post.x,post.y,post.z});
  const auto assignPost=[&](int sequence,double when) {
    std::ostringstream payload;
    payload<<std::fixed<<std::setprecision(8)<<"s_WriteInt(ev,"<<sequence<<"); s_WriteFloat(ev,"<<post.x
        <<"); s_WriteFloat(ev,"<<post.y<<"); s_WriteFloat(ev,"<<post.z<<"); s_WriteFloat(ev,"<<radius<<");\n";
    Issue(context,id,"unit_EV_GUARD_POST",payload.str(),when);
  };
  assignPost(2,0);
  if (Observe(movement,handle.unit).routine!=UnitRoutine::GuardPost || movement.MoveTo(id,2,post,radius)!=PointMotion::Rejected)
    throw std::runtime_error("guard event did not install a distinct order");
  if (!record.empty()) {
    // Save with a pending command and let it dispatch during the replay.
    assignPost(3,movement.NextTickTime()+.5);
    CheckRetailMovementArchive(context,level,record,BindingArchiveMode::Write,8);
    if (movement.MoveTo(id,2,post,radius,PointDuty::GuardPost)!=PointMotion::Rejected)
      throw std::runtime_error("scheduled replacement did not supersede the saved guard order");
  }
  bool resumed=false;
  for (unsigned tick=0;tick<24000;tick+=8) {
    const auto guide=Observe(movement,waiting.unit);
    if (guide.guideStatus==GuideStatus::Leading && std::hypot(guide.center.x-waiting.center.x,guide.center.z-waiting.center.z)>1.)
      resumed=true;
    if (Observe(movement,handle.unit).finished) break;
    AdvanceRetailTicks(8);
  }
  if (!resumed || !Observe(movement,handle.unit).finished || !world.Read(handle,state) ||
      std::hypot(post.x-state.pose.position.x,post.z-state.pose.position.z)>radius)
    throw std::runtime_error("guard failed to reach the post or guide failed to resume");
  // Apply an external physical disturbance through the read-only observation
  // interface of this lab. No further orders are issued during recovery.
  const auto dx=start.x-state.pose.position.x,dz=start.z-state.pose.position.z;
  const auto scale=body.mass*6./std::hypot(dx,dz);
  if (!const_cast<PhysicsWorld&>(world).ApplyImpulse(handle,{dx*scale,0,dz*scale})) throw std::runtime_error("guard impulse failed");
  double excursion=0;
  for (unsigned n=0;n<1200;++n) {
    AdvanceRetailTicks(1);
    if (!world.Read(handle,state)) throw std::runtime_error("guard disappeared");
    const double gap=std::hypot(post.x-state.pose.position.x,post.z-state.pose.position.z);
    excursion=(std::max)(excursion,gap);
    if (excursion>radius+.1 && gap<=radius && Observe(movement,handle.unit).finished) {
      std::cout<<"unit-routines PASS guide="<<waiting.name<<" waited_ticks=100 resumed=1 guard="<<name
          <<" max_post_error="<<excursion<<" return_error="<<gap<<" radius="<<radius<<std::endl;
      return;
    }
  }
  throw std::runtime_error("guard failed to recover its post, excursion "+std::to_string(excursion));
}
