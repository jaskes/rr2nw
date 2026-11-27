#include "RetailVehicleAdmission.h"
#include "RetailMissionPlaythrough.h"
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
#include <sstream>

using namespace rr2nw::physics;
namespace {
void Check(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
void Frame(SimulationContext& context) {
  AdvanceRetailTicks(1);
  Check(g_super.m_context==&context,"G0 changed level before the escort finished");
}
}
void CheckRetailActekDeparture(SimulationContext& context) {
  rr2nw::PlayActekBoarding(context,[&]{Frame(context);},std::cout);
}
void CheckRetailActekSupport(SimulationContext& context) {
  rr2nw::PlayActekEscort(context,[&]{Frame(context);},std::cout);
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
  Check(movement.FollowUnit(second,1,first,3.),"formation member refused its individual follow order");
  for (unsigned i=0;i<40;++i) {
    const auto status=movement.MoveGroup(*group,false);
    if (status!=GroupMotion::Moving)
      throw std::runtime_error("group poll "+std::to_string(i)+" returned "+std::to_string(int(status))+
          " during a member's individual duty");
    movement.Tick(movement.NextTickTime());
  }
  const auto routines=movement.ObserveRoutes();
  const auto owned=std::find_if(routines.begin(),routines.end(),[&](const auto& r){return r.owner==second;});
  Check(owned!=routines.end() && owned->routine==UnitRoutine::FollowUnit,"group polling replaced an individual duty");
  const auto reunited=settle(true);
  std::cout<<"formation individual-duty held_polls=40 reunited_ticks="<<reunited<<std::endl;
  context.removeObject(second);
  const auto regrouped=settle(false);
  std::cout<<"formation pair_ticks="<<formed<<" survivor_ticks="<<regrouped<<" miss_m="<<miss(leader->getPos())<<std::endl;
  Check(miss(leader->getPos())<=group->m_attr->m_reachedDelta,"surviving tank kept the removed member's formation offset");
}
