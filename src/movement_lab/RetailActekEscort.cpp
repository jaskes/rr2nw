#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "LegacyPhysicsSession.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "obase/bullet/BulletSubjectState.h"
#include "obase/group/group.h"
#include "obase/people/People.h"
#include "obase/tank/Tank.h"
#include "i/route.i"
#include "obase/vehicle/VehicleRuntimeState.h"
#include "hardware.h"
class CGRPanel;
#include "h/vehicle.h"
#include "h/super.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>

using namespace rr2nw::physics;
namespace {
void Check(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
void Frame(SimulationContext& context) {
  AdvanceRetailTicks(1);
  Check(g_super.m_context==&context,"G0 changed level before the escort finished");
}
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
template<class Arrived> unsigned Walk(SimulationContext& context,KR_ObjectID player,const CFVector3& target,double radius,Arrived arrived) {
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
    Frame(context);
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
void CheckRetailActekDeparture(SimulationContext& context) {
  const auto player=context.searchObject("Vehicle.Default");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  auto* center=static_cast<IDynamicObject*>(context.queryInterface(context.searchObject("A.Recr0"),IDynamicObjectIID));
  Check(center!=nullptr,"04D Actek recruitment centre is missing");
  for (unsigned i=0;i<40;++i) Frame(context);
  const auto start=Inspect(context,player).position;
  Check(std::hypot(start.x-2514.982,start.z+2296.926)<.25,"G0 walk did not start at the original 04D portal");
  std::set<int> initialTaxis;
  for (const auto& unit:BuildLegacyUnitProfiles(context))
    if (unit.key.family==LegacyUnitFamily::Taxi) initialTaxis.insert(unit.liveOwner);
  const auto visits=RecruitCenterSubjectState_AdmissionCount(),exits=RecruitCenterSubjectState_EjectionCount();
  // Leave the portal plateau at the bend above the lower city.
  const CFVector3 bend(2496.,70.1,-2432.);
  const auto downhill=Walk(context,player,bend,0.,[&] {
    const auto p=Inspect(context,player).position;
    return std::hypot(p.x-bend.x,p.z-bend.z)<.4;
  });
  const auto entry=downhill+Walk(context,player,center->getPos(),11.,[&]{return RecruitCenterSubjectState_AdmissionCount()>visits;});
  RecruitCenterMissionProbeSummary mission{};
  Check(RecruitCenterSubjectState_AdmissionCount()==visits+1 && RecruitCenterSubjectState_EjectionCount()==exits+1 &&
      RecruitCenterSubjectState_LastMissionSummary(&mission) && std::string(mission.projectName)=="ProjectG0" &&
      std::string(mission.centerName)=="A.Recr0" && mission.presentedBriefings==1,"04D approach did not produce the G0 briefing and exit");
  Frame(context);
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
  const auto toTaxi=Walk(context,player,{pos.x,pos.y,pos.z},8.,[&]{return context.movement->CanBoard(*g_vehicle,taxi);});
  ApplyInput(context,CHANGE_VEHICLE,1);
  ApplyInput(context,CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(taxi);++i) Frame(context);
  BodyHandle occupied;
  BodyState state;
  Check(!context.isExist(taxi) && movement.ReadBody(player,occupied,state) && selected.unit==occupied.unit &&
      selected.generation==occupied.generation && std::string(VehicleRuntimeState_AttributeName(&context,player))=="Vehicle.Attr.f03",
      "04D player did not take the mission steam walker");
  std::cout<<"actek-departure PASS entry_ticks="<<entry<<" approach_ticks="<<toTaxi<<" vehicle_unit="<<selected.unit<<std::endl;
}

void CheckRetailActekSupport(SimulationContext& context) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  auto& world=movement.PhysicsSession().World();
  const auto player=context.searchObject("Vehicle.Default");
  const auto escort=context.searchObject("A.Unit.pm0");
  const auto path=ReadLegacyPeopleRoute(context,{LegacyUnitFamily::People,"A.Unit.pm0",0});
  Check(path.nodes.size()==38,"missing authored G0 escort route");
  std::size_t next=3;
  struct Target { std::string name; KR_ObjectID id; double radius; };
  std::vector<Target> enemies;
  constexpr std::size_t riverApproach=28;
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
        enemies.push_back({context.searchObject(id),id,radius});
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
    double closest=225.;
    double angularTolerance=.035;
    for (const auto& [name,id,radius]:enemies) {
      BodyHandle other; BodyState tank;
      if (!movement.ReadBody(id,other,tank)) continue;
      const auto at=tank.pose.position;
      const CFVector3 aim(at.x-muzzle.x,at.y-muzzle.y,at.z-muzzle.z);
      const double distance=Abs(aim);
      if (distance>=closest || !world.ClearFireLine(own,other,{muzzle.x,muzzle.y,muzzle.z},at)) continue;
      closest=distance;
      selected=name.c_str();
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
    const bool hold=parked || (selected && closest<35.);
    ApplyInput(context,MOVE_FORWARD,hold ? 0. : (travel*forward)/travelScale);
    ApplyInput(context,STRAFE_RIGHT,hold ? 0. : (travel*right)/travelScale);
    ApplyInput(context,FIRE_PRIMARY,fire ? 1. : 0.);
    Frame(context);
    if (tick%200==0) {
      const auto* pusher=dynamic_cast<const People*>(static_cast<KR_Object*>(context.queryInterface(escort,IUnknownIID)));
      Check(pusher!=nullptr,"G0 escort lost its mission actor");
      BulletRuntimeTelemetry bullets{};
      Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,"Vehicle.Default",&bullets),"missing player projectile telemetry");
      std::cout<<"escort player tick="<<tick<<" waypoint="<<next<<" x="<<p.x<<" y="<<p.y<<" z="<<p.z
          <<" threat="<<(selected ? selected : "-")<<" range="<<closest<<" yaw="<<yaw<<" pitch="<<pitch
          <<" shots="<<bullets.acceptedStarts<<" hits="<<bullets.dynamicImpacts<<" health="<<driver.damage
          <<" escort_node="<<pusher->m_previousRouteNode<<" escort_health="<<pusher->m_damage<<std::endl;
      RecruitCenterObjectiveStateSummary mission{};
      Check(RecruitCenterSubjectState_ObjectiveState(&context,&mission) && !mission.failedMissions,"G0 mission failed");
      if (mission.successMissions==1) {
        const auto e=protectedPose.pose.position;
        Check(mission.missions==1 && std::hypot(e.x-1390,e.z+3180)<=100 && bullets.dynamicImpacts>0,
            "G0 victory lacks a physical arrival or player projectile impact");
        std::cout<<"actek-support PASS ticks="<<tick<<" shots="<<bullets.acceptedStarts<<" hits="<<bullets.dynamicImpacts<<std::endl;
        return;
      }
    }
  }
  throw std::runtime_error("G0 escort did not finish in 24000 ticks");
}

void CheckRetailActekGunnery(SimulationContext& context,bool covered,bool checkpoint) {
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto& world=movement.PhysicsSession().World();
  const char* name="C.Unit.m0g2";
  auto shooter=context.searchObject(name),player=context.searchObject("Vehicle.Default");
  auto* unit=dynamic_cast<Tank*>(static_cast<KR_Object*>(context.queryInterface(shooter,IUnknownIID)));
  BodyHandle gun,foot; BodyState gunState,footState;
  Check(unit && movement.ReadBody(shooter,gun,gunState) && movement.ReadBody(player,foot,footState),"missing G0 shooter or player");
  auto* target=static_cast<IUnit*>(context.queryInterface(player,IUnitIID));
  Check(target && !target->isFriend(unit->m_commander),"G0 shooter regards player as friendly");
  const auto& physical=movement.PhysicsSession();
  const auto* seat=physical.Binding(player.id);
  SpawnRequest request;
  Check(seat && world.ReadDefinition(foot,request.body),"missing G0 player footing");
  Check(unit->m_cannons.getCount()>0,"G0 shooter has no gun");
  auto* weapon=static_cast<ICannon*>(context.queryInterface(unit->m_cannons[0],ICannonIID));
  Check(weapon!=nullptr,"G0 gun has no cannon interface");
  CFMatrix3x4 mount;
  unit->getMatrix(mount);
  const auto muzzle=mount*weapon->LocalMuzzle(mount);
  const auto at=gunState.pose.position;
  bool placed=false;
  for (unsigned ring=0;ring<3 && !placed;++ring) for (unsigned i=0;i<32 && !placed;++i) {
    const double a=i*.19634954084936207,range=90.+15.*ring;
    const double x=at.x+range*std::cos(a),z=at.z+range*std::sin(a);
    double floor=0;
    if (!world.SampleDriveSurface(x,z,at.y-35.,at.y+30.,floor)) continue;
    request.pose.position={x,floor+2.,z};
    request.supportMaximumY=floor+2.;
    if (!world.SelectGroundLayer(request,false)) continue;
    const auto stand=world.CheckPlacement(request);
    if (stand.status!=SpawnStatus::Created ||
        world.ClearFireLine(gun,foot,{muzzle.x,muzzle.y,muzzle.z},stand.pose.position)==covered) continue;
    const auto d=seat->viewOffset;
    placed=movement.PlaceAtExit(*g_vehicle,{x+d.x,floor+2.+d.y,z+d.z});
  }
  Check(placed,"no admitted position for the G0 firing lane");
  unsigned lastShot=0,visibleTicks=0,lockedTicks=0;
  double firstRange=0;
  for (unsigned tick=1;tick<=400;++tick) {
    CFVector3 origin,aim;
    const bool visible=movement.TankWeaponSight(shooter,player,weapon,200.,origin,aim);
    if (visible) ++visibleTicks;
    const bool locked=unit->m_attackedEnemy==player;
    if (locked) ++lockedTicks;
    if (checkpoint && visible && locked && (unit->m_currentState==Tank::TurnToFireMoving ||
        unit->m_currentState==Tank::TurnToFireStationary) &&
        std::abs(std::remainder(unit->m_angle-unit->save_hAngle,2*M_PI))<.5) {
      std::cout<<"G0 aiming checkpoint tick="<<tick<<" state="<<unit->m_currentState<<std::endl;
      return;
    }
    const auto previousHit=g_vehicle->lastDamageHit.time;
    Frame(context);
    BulletRuntimeTelemetry shots{};
    Check(BulletSubjectState_OwnerRuntimeTelemetry(&context,name,&shots),"missing G0 cannon telemetry");
    if (shots.acceptedStarts!=lastShot) {
      std::cout<<"G0 cannon tick="<<tick<<" visible="<<visible<<" locked="<<(unit->m_attackedEnemy==player)
               <<" range="<<Abs(aim-origin)<<" shots="<<shots.acceptedStarts<<std::endl;
      if (visible && locked && !firstRange) firstRange=Abs(aim-origin);
    }
    lastShot=shots.acceptedStarts;
    const auto& hit=g_vehicle->lastDamageHit;
    if (!covered && !checkpoint && firstRange>40. && hit.time>previousHit && hit.source==shooter && hit.healthAfter<hit.healthBefore) {
      std::cout<<"G0 open cannon PASS tick="<<tick<<" first_range="<<firstRange<<" damage="<<hit.healthBefore-hit.healthAfter<<std::endl;
      return;
    }
    Check(!g_vehicle->m_dead,"player died before the specified G0 cannon hit was observed");
  }
  std::cout<<"G0 cannon observation visible_ticks="<<visibleTicks<<" locked_ticks="<<lockedTicks<<" shots="<<lastShot<<std::endl;
  Check(covered && visibleTicks==0 && lockedTicks==0 && lastShot==0,"G0 firing lane did not meet the selected condition");
}

void CheckRetailActekRelations(SimulationContext& context) {
  auto& player=g_vehicle->player();
  const auto enemy=context.searchObject("Colony"),ally=context.searchObject("Actek");
  Check(player.isRenegat(enemy) && !player.isRenegat(ally),"briefing did not establish G0 sides");
  player.attackUnit(enemy,.01);
  Check(player.isRenegat(enemy) && !player.isRenegat(ally),"damaging an enemy cancelled the hostility declared at briefing");
  player.BetrayFor(enemy);
  player.SetHostility(enemy);
  Check(!player.isRenegat(enemy) && player.isRenegat(ally),"changing sides did not switch the G0 factions");
  player.attackUnit(ally,.01);
  Check(!player.isRenegat(enemy) && player.isRenegat(ally),"first hit after changing sides made the player's new allies hostile");
}

void CheckRetailActekBridge(SimulationContext& context) {
  const auto& session=dynamic_cast<const LegacyLevelMovement&>(*context.movement).PhysicsSession();
  PhysicsWorld world(session.World().Definition());
  const auto roster=BuildLegacyTaxiArchetypes(context);
  const auto it=std::find_if(roster.begin(),roster.end(),[](const auto& s){return s.attribute=="Taxi.Attr.cln_f03";});
  Check(it!=roster.end(),"missing issued steam walker");
  auto source=*it;
  const auto model=SelectLegacyParkedProfile(context,source,1);
  Check(model.has_value(),"missing walker chassis");
  source.forward={-1,0,0}; source.modelOriginKnown=true;
  source.modelOrigin={1607.5,44.,-3215.};
  auto request=GroundSpawnForLegacyModel(source,*model,30,48);
  Check(world.SelectGroundLayer(request,false),"no G0 bridge approach");
  const auto spawn=world.Spawn(request);
  Check(spawn.status==SpawnStatus::Created,"G0 bridge start refused, status="+std::to_string(int(spawn.status)));
  for (unsigned tick=0;tick<2600;++tick) {
    BodyState before;
    Check(world.Read(spawn.body,before),"lost bridge walker");
    const auto f=RotateVector(before.pose.rotation,{0,0,1});
    const auto r=RotateVector(before.pose.rotation,{1,0,0});
    const double yaw=std::atan2(-r.x,-f.x);
    const double vz=std::clamp(2*(-3215.-before.pose.position.z),-2.,2.);
    const double vx=-4.;
    Check(world.Drive(spawn.body,vx*f.x+vz*f.z,std::clamp(3*yaw,-1.,1.),vx*r.x+vz*r.z),"G0 bridge drive refused");
    world.Tick();
    BodyState state;
    Check(world.Read(spawn.body,state),"lost bridge walker");
    const auto p=state.pose.position;
    Check(std::abs(p.z+3215.)<.6,"walker drifted into the G0 bridge railing");
    if (p.x<=1420.) {
      std::cout<<"steam walker bridge PASS tick="<<tick<<std::endl;
      return;
    }
  }
  throw std::runtime_error("issued steam walker did not reach the west bank");
}

void CheckRetailActekTanks(SimulationContext& context) {
  const auto& movement=dynamic_cast<const LegacyLevelMovement&>(*context.movement);
  const auto& session=movement.PhysicsSession();
  const auto& world=session.World();
  struct Sample {
    KR_ObjectID id;
    BodyHandle handle;
    Point3 start,last;
    double travelled=0;
    unsigned supported=0;
  };
  std::vector<Sample> samples;
  const char* names[]={"A.Unit.m0g0","C.Unit.m0g1","C.Unit.m0g2","C.Unit.m0g3","C.Unit.m0g4"};
  AdvanceRetailTicks(1);
  for (const auto name:names) {
    auto id=context.searchObject(name);
    BodyHandle handle;
    BodyState state;
    Check(!id.isNUL() && movement.ReadBody(id,handle,state),std::string("missing physical Tank ")+name);
    samples.push_back({id,handle,state.pose.position,state.pose.position});
  }
  for (unsigned tick=0;tick<800;++tick) {
    AdvanceRetailTicks(1);
    for (auto& sample:samples) {
      BodyState state;
      Check(world.Read(sample.handle,state),"mission Tank lost its original body");
      const auto p=state.pose.position;
      const auto& binding=*session.Binding(sample.id.id);
      auto* actor=static_cast<IDynamicObject*>(context.queryInterface(sample.id,IDynamicObjectIID));
      CFMatrix3x4 published;
      actor->getMatrix(published);
      const auto model=LegacyModelPlacement(state.pose,binding.modelCOM);
      const auto offset=published.Offset();
      Check(std::hypot(offset.x-model.transform[0][3],offset.y-model.transform[1][3],offset.z-model.transform[2][3])<.001,
          "Tank model diverged from its physical body");
      for (unsigned r=0;r<3;++r) for (unsigned c=0;c<3;++c)
        Check(std::abs(published.m[r][c]-model.transform[r][c])<.001,
            "Tank orientation diverged from its physical body");
      Check(std::hypot(p.x-sample.last.x,p.y-sample.last.y,p.z-sample.last.z)<1.,"mission Tank jumped between ticks");
      sample.travelled=(std::max)(sample.travelled,std::hypot(p.x-sample.start.x,p.z-sample.start.z));
      sample.last=p;
      std::vector<WheelState> wheels;
      Check(world.ReadWheels(sample.handle,wheels),"missing mission Tank suspension");
      if (std::any_of(wheels.begin(),wheels.end(),[](const WheelState& w){return w.bearing && w.surface;})) ++sample.supported;
    }
  }
  for (const auto& sample:samples) {
    std::cout<<"mission Tank "<<context.searchObject(sample.id)<<" metres="<<sample.travelled<<" supported="<<sample.supported<<std::endl;
    Check(sample.travelled>4.,"G0 group orders never moved a physical Tank");
    Check(sample.supported>760,"mission Tank did not stay on its supports");
  }
}

void CheckRetailActekGroupOrders(SimulationContext& context,bool movementOnly) {
  const auto groupId=context.searchObject("A.Group.m0g0"),member=context.searchObject("A.Unit.m0g0");
  auto* group=dynamic_cast<TankGroup*>(static_cast<KR_Object*>(context.queryInterface(groupId,IUnknownIID)));
  auto* actor=static_cast<IDynamicObject*>(context.queryInterface(member,IDynamicObjectIID));
  Check(actor && group && group->m_members.getCount()==1 && group->m_members[0]==member,"missing single-vehicle G0 group");
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  auto* route=static_cast<IRouteObject*>(context.queryInterface(context.searchObject("m1.route.g0"),IRouteObjectIID));
  Check(route && route->GetNodeCnt()==23,"missing G0 commander's approach route");
  const unsigned required=movementOnly ? unsigned(route->GetNodeCnt()-1) : 3;
  unsigned arrived=0,lastProgress=0;
  auto lastPosition=actor->getPos();
  for (unsigned tick=0;tick<required*1600;++tick) {
    Check(context.isExist(groupId) && context.isExist(member),"G0 group or vehicle left the scene");
    const bool commandActive=group->m_currentState==1;
    const auto goal=movementOnly ? route->GetNode(arrived+1) : group->d_mov.m_crd;
    const auto position=actor->getPos();
    bool reached=false;
    if (movementOnly) {
      const bool newOrder=tick==0 || Abs(group->d_mov.m_crd-goal)>.01;
      group->d_mov.m_crd=goal;
      const auto status=movement.MoveGroup(*group,newOrder);
      Check(status!=GroupMotion::Legacy,"G0 tank lost physical navigation");
      reached=status==GroupMotion::Arrived;
      movement.Tick(movement.NextTickTime());
    } else {
      Frame(context);
      Check(context.isExist(groupId) && context.isExist(member),"G0 unit was removed before the requested group arrivals");
      reached=commandActive && (group->m_currentState!=1 || Abs(group->d_mov.m_crd-goal)>.01);
    }
    if (reached) {
      const double distance=std::hypot(position.x-goal.x,position.z-goal.z);
      std::cout<<"G0 group arrival "<<arrived+1<<" tick="<<tick<<" destination="<<goal.x<<','<<goal.z
               <<" remaining="<<distance<<" tolerance="<<group->m_attr->m_reachedDelta<<std::endl;
      Check(distance<=group->m_attr->m_reachedDelta+.001,"commander advanced before the physical vehicle reached its waypoint");
      lastProgress=tick;
      if (++arrived==required) {
        std::cout<<(movementOnly ? "movement-only" : "game")<<"-actek-group PASS legs="<<arrived<<std::endl;
        return;
      }
    }
    if (Abs(position-lastPosition)>2.) { lastProgress=tick; lastPosition=position; }
    if (tick-lastProgress>=1600) {
      auto* tank=dynamic_cast<Tank*>(static_cast<KR_Object*>(context.queryInterface(member,IUnknownIID)));
      std::ostringstream error;
      error<<"G0 group stationary for 40 seconds after "<<arrived<<" waypoints, at "<<position.x<<','<<position.z
           <<" toward "<<goal.x<<','<<goal.z;
      if (tank) error<<" state="<<tank->m_currentState<<" heading="<<tank->m_angle<<" requested="<<tank->m_needAng;
      throw std::runtime_error(error.str());
    }
  }
  throw std::runtime_error("G0 physical group stopped after "+std::to_string(arrived)+" confirmed waypoints");
}

void CheckRetailActekFormation(SimulationContext& context) {
  AdvanceRetailTicks(1);
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  const auto groupId=context.searchObject("A.Group.m0g0");
  auto* group=dynamic_cast<TankGroup*>(static_cast<KR_Object*>(context.queryInterface(groupId,IUnknownIID)));
  Check(group && group->m_members.getCount()==1,"missing G0 formation leader");
  const auto first=group->m_members[0],second=context.searchObject("C.Unit.m0g2");
  auto tank=[&](KR_ObjectID id) {
    auto* vehicle=dynamic_cast<Tank*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
    Check(vehicle && movement.Owns(id),"missing G0 formation vehicle");
    return vehicle;
  };
  auto* leader=tank(first);
  auto* wing=tank(second);
  // Exercise a two-member order with real bodies. Only the movement clock
  // advances while the fixture borrows a tank from another mission group.
  movement.Place(*leader,{1640.,60.,-3125.},movement.NextTickTime());
  movement.Place(*wing,{1660.,60.,-3125.},movement.NextTickTime());
  group->m_members.add(second);
  group->d_mov.m_crd={1650.,60.,-3145.};
  const auto goal=group->d_mov.m_crd;
  const auto miss=[&](CFVector3 position){return std::hypot(position.x-goal.x,position.z-goal.z);};
  const auto settle=[&](bool newOrder) {
    for (unsigned tick=0;tick<2400;++tick) {
      const auto motion=movement.MoveGroup(*group,newOrder && tick==0);
      Check(motion!=GroupMotion::Legacy,"formation lost physical navigation");
      if (motion==GroupMotion::Arrived) return tick;
      movement.Tick(movement.NextTickTime());
    }
    throw std::runtime_error("formation did not reach its places");
  };
  const auto formed=settle(true);
  const auto a=leader->getPos(),b=wing->getPos();
  Check(miss((a+b)*.5)<=group->m_attr->m_reachedDelta && std::hypot(a.x-b.x,a.z-b.z)>5.,
      "two tanks did not form around the commander's destination");
  context.removeObject(second);
  const auto regrouped=settle(false);
  std::cout<<"formation pair_ticks="<<formed<<" survivor_ticks="<<regrouped<<" miss_m="<<miss(leader->getPos())<<std::endl;
  Check(miss(leader->getPos())<=group->m_attr->m_reachedDelta,"surviving tank kept the removed member's formation offset");
}
