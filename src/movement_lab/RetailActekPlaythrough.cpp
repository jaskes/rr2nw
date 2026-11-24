#include "RetailActekPlaythrough.h"
#include "LegacyLevelMovement.h"
#include "LegacyPhysicsSession.h"
#include "LegacyPeopleMovement.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/people/People.h"
#include "obase/vehicle/VehicleRuntimeState.h"
#include "hardware.h"
class CGRPanel;
#include "h/vehicle.h"
#include "h/super.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ostream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace rr2nw {
using namespace physics;
namespace {
void Check(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
SRecoveredVehicleRuntimeState Inspect(SimulationContext& context,KR_ObjectID player) {
  SRecoveredVehicleRuntimeState s{};
  Check(VehicleRuntimeState_Inspect(&context,player,&s) && !s.dead && s.active,"04D player is unavailable");
  return s;
}
void ApplyInput(SimulationContext& context,int action,double value) {
  if (!VehicleRuntimeState_ApplyControl(&context,action,std::clamp(value,-1.,1.))) {
    std::ostringstream error;
    error<<"04D player control "<<action<<" rejected input "<<value;
    throw std::runtime_error(error.str());
  }
}
template<class Arrived> unsigned Walk(SimulationContext& context,KR_ObjectID player,const CFVector3& target,double radius,const std::function<void()>& advance,Arrived arrived) {
  unsigned tick=0;
  auto last=Inspect(context,player).position;
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto corners=movement.WalkingApproach(player,target,radius);
  std::size_t next=0;
  unsigned stalled=0;
  for (;tick<3200 && !arrived();++tick) {
    const auto state=Inspect(context,player);
    while (next<corners.size() && std::hypot(corners[next].x-state.position.x,corners[next].z-state.position.z)<.35) ++next;
    const auto& toward=next<corners.size() ? corners[next] : target;
    const double dx=toward.x-state.position.x,dz=toward.z-state.position.z;
    const double scale=(std::max)(1.5,std::hypot(dx,dz));
    const auto right=state.direction.Row(0),back=state.direction.Row(2);
    ApplyInput(context,STRAFE_RIGHT,(dx*right.x+dz*right.z)/scale);
    ApplyInput(context,MOVE_FORWARD,-(dx*back.x+dz*back.z)/scale);
    advance();
    if (std::hypot(last.x-state.position.x,last.z-state.position.z)>.5) { last=state.position; stalled=0; }
    else if (++stalled>=65) break;
  }
  ApplyInput(context,STRAFE_RIGHT,0);
  ApplyInput(context,MOVE_FORWARD,0);
  if (!arrived()) {
    const auto p=Inspect(context,player).position;
    std::ostringstream reason;
    reason<<"04D approach stopped at "<<p.x<<','<<p.y<<','<<p.z<<" toward "<<target.x<<','<<target.y<<','<<target.z<<" after "<<tick<<" ticks corner "<<next<<'/'<<corners.size();
    throw std::runtime_error(reason.str());
  }
  return tick;
}
}
void PlayActekBoarding(SimulationContext& context,const std::function<void()>& tick,std::ostream& log) {
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  auto* center=static_cast<IDynamicObject*>(context.queryInterface(context.searchObject("A.Recr0"),IDynamicObjectIID));
  Check(center!=nullptr,"04D Actek recruitment centre is missing");
  for (unsigned i=0;i<40;++i) tick();
  const auto start=Inspect(context,player).position;
  Check(std::hypot(start.x-2514.982,start.z+2296.926)<.25,"G0 walk did not start at the original 04D portal");
  std::set<int> initialTaxis;
  for (const auto& unit:BuildLegacyUnitProfiles(context))
    if (unit.key.family==LegacyUnitFamily::Taxi) initialTaxis.insert(unit.liveOwner);
  const auto visits=RecruitCenterSubjectState_AdmissionCount(),exits=RecruitCenterSubjectState_EjectionCount();
  // Leave the portal plateau at the bend above the lower city.
  const CFVector3 bend(2496.,70.1,-2432.);
  const auto downhill=Walk(context,player,bend,0.,tick,[&] {
    const auto p=Inspect(context,player).position;
    return std::hypot(p.x-bend.x,p.z-bend.z)<.4;
  });
  const auto entry=downhill+Walk(context,player,center->getPos(),11.,tick,[&]{return RecruitCenterSubjectState_AdmissionCount()>visits;});
  RecruitCenterMissionProbeSummary mission{};
  Check(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
      RecruitCenterSubjectState_LastMissionSummary(&mission) && std::string(mission.projectName)=="ProjectG0" &&
      std::string(mission.centerName)=="A.Recr0" && mission.presentedBriefings==1,"04D approach did not produce the G0 briefing and exit");
  tick();
  const auto exit=Inspect(context,player).position;
  KR_ObjectID taxi=KR_ObjectID::NUL();
  double nearest=std::numeric_limits<double>::infinity();
  BodyHandle selected;
  BodyState parked;
  for (const auto& unit:BuildLegacyUnitProfiles(context)) {
    if (unit.key.family!=LegacyUnitFamily::Taxi || initialTaxis.count(unit.liveOwner) || unit.attribute!="Taxi.Attr.cln_f03") continue;
    const KR_ObjectID id(unit.liveOwner,unit.liveSlot);
    BodyState state;
    BodyHandle handle;
    if (!movement.ReadBody(id,handle,state)) continue;
    const auto at=state.pose.position;
    const double distance=std::hypot(at.x-exit.x,at.z-exit.z);
    if (distance<nearest) { nearest=distance; taxi=id; selected=handle; parked=state; }
  }
  Check(!taxi.isNUL(),"G0 briefing did not issue a parked steam walker");
  const auto pos=parked.pose.position;
  const auto toTaxi=Walk(context,player,{pos.x,pos.y,pos.z},8.,tick,[&]{return context.movement->CanBoard(*g_vehicle,taxi);});
  ApplyInput(context,CHANGE_VEHICLE,1);
  ApplyInput(context,CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(taxi);++i) tick();
  BodyHandle occupied;
  BodyState state;
  Check(!context.isExist(taxi) && movement.ReadBody(player,occupied,state) && selected.unit==occupied.unit &&
      selected.generation==occupied.generation && std::string(VehicleRuntimeState_AttributeName(&context,player))=="Vehicle.Attr.f03",
      "04D player did not take the mission steam walker");
  log<<"actek-departure PASS entry_ticks="<<entry<<" approach_ticks="<<toTaxi<<" vehicle_unit="<<selected.unit<<std::endl;
}

void PlayActekEscort(SimulationContext& context,const std::function<void()>& advance,std::ostream& log) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  auto& world=movement.PhysicsSession().World();
  const auto player=context.searchObject("Vehicle.Default");
  const auto escort=context.searchObject("A.Unit.pm0");
  const auto path=ReadLegacyPeopleRoute(context,{LegacyUnitFamily::People,"A.Unit.pm0",0});
  Check(path.nodes.size()==38,"missing authored G0 escort route");
  std::size_t next=3;
  struct Target { std::string name; KR_ObjectID id; double radius; bool armoured; };
  std::vector<Target> enemies;
  constexpr std::size_t riverApproach=28;
  unsigned lastReportNode=0;
  for (unsigned tick=0;tick<24000;++tick) {
    const auto driver=Inspect(context,player);
    BodyHandle own; BodyState pose;
    Check(movement.ReadBody(player,own,pose) && std::string(VehicleRuntimeState_AttributeName(&context,player))=="Vehicle.Attr.f03",
        "player lost the G0 walker");
    BodyHandle protectedBody; BodyState protectedPose;
    Check(movement.ReadBody(escort,protectedBody,protectedPose),"G0 escort was destroyed");
    const auto p=driver.position;
    // Query the live Arena grid. Mission actors can enter the level after boarding.
    if (tick%20==0) {
      enemies.clear();
      ct_SubjectFindData nearby;
      g_arena.findFirstSubject(nearby,p.x-225.,p.z-225.,p.x+225.,p.z+225.);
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
    bool armoured=false;
    double closest=225.;
    double angularTolerance=.035;
    for (const auto& [name,id,radius,hasHull]:enemies) {
      BodyHandle other; BodyState tank;
      if (!movement.ReadBody(id,other,tank)) continue;
      const auto at=tank.pose.position;
      const CFVector3 aim(at.x-muzzle.x,at.y-muzzle.y,at.z-muzzle.z);
      const double distance=Abs(aim);
      if (distance>=closest || !world.ClearFireLine(own,other,{muzzle.x,muzzle.y,muzzle.z},at)) continue;
      closest=distance;
      selected=name.c_str();
      armoured=hasHull;
      // At short range the centre may lie outside the steering deadband
      // while the crosshair still covers the target's hull.
      angularTolerance=(std::max)(.035,std::atan2(radius,distance));
      // The issued walker's primary round travels at 160 m/s in the
      // retail 04D script and follows the Arena projectile's gravity.
      const double flight=distance/160.;
      const auto velocity=tank.linearVelocity;
      delta=aim+CFVector3(velocity.x,velocity.y+4.9*flight,velocity.z)*flight;
    }
    const auto yaw=std::atan2(delta*right,delta*forward);
    const auto pitch=std::atan2(delta*up,std::hypot(delta*right,delta*forward));
    const bool fire=selected && std::hypot(yaw,pitch)<angularTolerance;
    const bool parked=covering && Abs(travel)<1.;
    ApplyInput(context,TURN_RIGHT,parked && !selected ? 0. : std::clamp(3*yaw,-1.,1.));
    ApplyInput(context,LOOK_DOWN,selected ? std::clamp(3*pitch,-1.,1.) : 0.);
    const double travelScale=(std::max)(5.,Abs(travel));
    // Stay within supporting distance on the road. At the river the walker
    // can leave the lane and cover the bridge from the hill.
    const auto convoy=protectedPose.pose.position;
    const double separation=std::hypot(p.x-convoy.x,p.z-convoy.z);
    const bool waitForEscort=!covering && next>=10 && separation>150.;
    // Once the cannon is in an open firing lane, engage from range before
    // driving the walker into the opposing vehicle.
    const bool hold=parked || waitForEscort || (selected && closest<(armoured ? 145. : 35.));
    ApplyInput(context,MOVE_FORWARD,hold ? 0. : (travel*forward)/travelScale);
    ApplyInput(context,STRAFE_RIGHT,hold ? 0. : (travel*right)/travelScale);
    ApplyInput(context,FIRE_PRIMARY,fire ? 1. : 0.);
    advance();
    if (tick%200==0) {
      const auto* pusher=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(escort,IUnknownIID)));
      Check(pusher!=nullptr,"G0 escort lost its mission actor");
      BulletRuntimeTelemetry bullets{};
      Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&bullets),"missing player projectile telemetry");
      log<<"escort player tick="<<tick<<" waypoint="<<next<<" x="<<p.x<<" y="<<p.y<<" z="<<p.z
          <<" threat="<<(selected ? selected : "-")<<" range="<<closest<<" yaw="<<yaw<<" pitch="<<pitch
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
        const auto e=protectedPose.pose.position;
        Check(mission.missions==1 && std::hypot(e.x-1390,e.z+3180)<=100 && bullets.dynamicImpacts>0,
            "G0 victory lacks a physical arrival or player projectile impact");
        log<<"actek-support PASS ticks="<<tick<<" shots="<<bullets.acceptedStarts<<" hits="<<bullets.dynamicImpacts<<std::endl;
        return;
      }
    }
  }
  throw std::runtime_error("G0 escort did not finish in 24000 ticks");
}
}
