#include "LegacyLevelMovement.h"
#include "LegacyPhysicsSession.h"
#include "LegacyUnitProfiles.h"
#include "RetailVehicleAdmission.h"
#include "PhysicsWorld.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/people/People.h"
class CGRPanel;
#include "h/vehicle.h"
#include "h/super.h"
#include "hardware.h"
#include "obase/taxi/TaxiSubjectState.h"
#include "obase/orphan/OrphanSubjectState.h"
#include "obase/vehicle/VehicleRuntimeState.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <iostream>

using namespace rr2nw::physics;
namespace {
void Check(bool ok,const std::string& reason) { if (!ok) throw std::runtime_error(reason); }
double Distance(Point3 a,Point3 b) { return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z); }
void Frames(unsigned count) {
  for (unsigned i=0;i<count;++i)
    if (!RecoveredGameServices_RunScheduledPresentation(PhysicsWorld::TickSeconds))
      throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
}
struct Cockpit {
  SimulationContext& context;
  LegacyLevelMovement& movement;
  KR_ObjectID player;
  BodyHandle aircraft;
  void Key(int action,double value) const {
    Check(VehicleRuntimeState_ApplyControl(&context,action,value),"aircraft control refused");
  }
  BodyState Read() const {
    BodyHandle handle;
    BodyState state;
    Check(movement.ReadBody(player,handle,state) && handle.unit==aircraft.unit,"pilot lost aircraft");
    return state;
  }
};
Cockpit BoardParkedAircraft(SimulationContext& context,LegacyLevelMovement& movement,const std::string& selection,bool rotor) {
  // Let the campaign publish its initial player and dispatch the centre exit
  // before staging the pedestrian at the aircraft door.
  Frames(80);
  const auto& session=movement.PhysicsSession();
  const auto& world=session.World();
  const auto player=context.searchObject("Vehicle.Default");
  const auto* foot=session.Binding(player.id);
  BodyDefinition passenger;
  Check(foot && world.ReadDefinition(world.Find(foot->unit),passenger),"missing pilot at start");
  passenger.unit=(std::numeric_limits<UnitId>::max)(); // Probe an unoccupied dismount slot.
  BodyHandle aircraft;
  auto parking=KR_ObjectID::NUL();
  BodyState parked;
  unsigned index=0;
  for (const auto& source:BuildLegacyUnitProfiles(context)) {
    if (source.notCreated || source.dead) continue;
    if (rotor ? (source.attribute!="Taxi.Attr.vhl_hel" && source.attribute!="Taxi.Attr.cln_f04") :
        source.motionSource!="Taxi.parked/Vehicle.CVesselEmv.Plane") continue;
    if (std::to_string(index++)!=selection) continue;
    std::cout<<"cockpit aircraft="<<source.attribute<<" parking="<<selection<<std::endl;
    const KR_ObjectID taxi(source.liveOwner,source.liveSlot);
    const auto* bay=session.Binding(taxi.id);
    BodyHandle body;
    Check(bay && movement.ReadBody(taxi,body,parked),"parked aircraft has no physical body");
    // Stage only the pedestrian, on the same clear footing used for dismount.
    const auto offset=foot->viewOffset;
    const auto eye=PassengerCenterAtSeat(world,parked.pose,*bay,offset,passenger);
    SpawnRequest stand;
    const auto door=world.FindPassengerExit(body,passenger,eye,{1,0,0},stand);
    if (door!=SpawnStatus::Created) {
      double floor=0;
      std::cout<<"aircraft door center_y="<<eye.y<<" passenger_half_height="<<passenger.dimensions.y+passenger.dimensions.x
               <<" view_offset_y="<<offset.y<<" body_y="<<parked.pose.position.y;
      if (world.SampleDriveSurface(eye.x,eye.z,world.WorldBounds().minimum.y,parked.pose.position.y+1,floor))
        std::cout<<" floor_y="<<floor;
      std::cout<<std::endl;
    }
    Check(door==SpawnStatus::Created,"no clear footing at aircraft door, status="+std::to_string(int(door)));
    const auto at=stand.pose.position;
    Check(movement.PlaceAtExit(*g_vehicle,{at.x+offset.x,at.y+offset.y+.05,at.z+offset.z}),"could not stand at aircraft door");
    Check(movement.CanBoard(*g_vehicle,taxi),"cabin unreachable from door");
    aircraft=body;
    parking=taxi;
    break;
  }
  Check(aircraft.unit!=0,"no reachable selected aircraft cockpit");
  Check(g_vehicle->taxiChangeEnabled(),"boarding disabled for this player by the campaign");
  Check(g_vehicle->nearestBoardableTaxi()==parking,"selected aircraft is not the cockpit offered at this door");
  Cockpit cockpit{context,movement,player,aircraft};
  cockpit.Key(CHANGE_VEHICLE,1); cockpit.Key(CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(parking);++i) Frames(1);
  if (context.isExist(parking)) {
    SRecoveredVehicleRuntimeState pilot{};
    Check(VehicleRuntimeState_Inspect(&context,player,&pilot),"lost pilot during boarding");
    std::cout<<"boarding dead="<<pilot.dead<<" pending="<<pilot.takingTaxi<<" player="<<pilot.position.x<<','
             <<pilot.position.y<<','<<pilot.position.z<<" plane="<<parked.pose.position.x<<','
             <<parked.pose.position.y<<','<<parked.pose.position.z<<std::endl;
    throw std::runtime_error("aircraft boarding did not complete");
  }
  return cockpit;
}
void CheckRotorFlight(const Cockpit& cockpit,bool returnToPad,const std::function<void()>& preview) {
  const auto& world=cockpit.movement.PhysicsSession().World();
  const auto start=cockpit.Read();
  BodyDefinition body;
  Check(world.ReadDefinition(cockpit.aircraft,body) && body.flight.liftingRotor,"boarded rotor has another propulsion profile");
  cockpit.Key(STRAFE_UP,1);
  for (unsigned i=0;i<240 && cockpit.Read().pose.position.y<start.pose.position.y+12;++i) Frames(1);
  cockpit.Key(STRAFE_UP,0);
  const auto air=[&] {
    Frames(1);
    BodyContacts contacts;
    Check(cockpit.movement.ReadContacts(cockpit.player,contacts) && contacts.units.empty() && contacts.surfaces.empty(),
        "rotor contacted an obstacle while airborne");
    return cockpit.Read();
  };
  for (unsigned i=0;i<120;++i) air();
  const auto hover=cockpit.Read();
  const auto rise=hover.pose.position.y-start.pose.position.y;
  const auto drift=std::hypot(hover.pose.position.x-start.pose.position.x,hover.pose.position.z-start.pose.position.z);
  std::cout<<"rotor rise_m="<<rise<<" lateral_m="<<drift
           <<" horizontal_mps="<<std::hypot(hover.linearVelocity.x,hover.linearVelocity.z)<<std::endl;
  Check(rise>12 && rise<26 && drift<2 && std::abs(hover.linearVelocity.y)<.25,"vertical departure or hover failed");
  const auto nose=RotateVector(hover.pose.rotation,{0,0,1});
  if (!returnToPad) {
    double lean=0,brake=0;
    const auto tilt=[&](const BodyState& state) {
      const auto up=RotateVector(state.pose.rotation,{0,1,0});
      return up.x*nose.x+up.z*nose.z;
    };
    cockpit.Key(MOVE_FORWARD,1);
    for (unsigned i=0;i<100;++i) {
      lean=(std::max)(lean,tilt(air()));
      if (i==50) preview();
    }
    const auto moving=cockpit.Read();
    cockpit.Key(MOVE_FORWARD,0);
    for (unsigned i=0;i<360;++i) brake=(std::min)(brake,tilt(air()));
    const auto stop=cockpit.Read();
    const auto speed=moving.linearVelocity.x*nose.x+moving.linearVelocity.z*nose.z;
    std::cout<<"rotor forward_mps="<<speed<<" forward_tilt="<<lean<<" braking_tilt="<<brake
             <<" settled_mps="<<std::hypot(stop.linearVelocity.x,stop.linearVelocity.z)<<std::endl;
    Check(speed>3 && lean>.1 && brake<-.1 && std::hypot(stop.linearVelocity.x,stop.linearVelocity.z)<.4 &&
        std::abs(stop.pose.position.y-hover.pose.position.y)<1,"rotor failed forward acceleration or braking into hover");
  } else preview();
  const auto stop=cockpit.Read();
  cockpit.Key(TURN_RIGHT,1);
  for (unsigned i=0;i<50;++i) air();
  cockpit.Key(TURN_RIGHT,0);
  for (unsigned i=0;i<120;++i) air();
  const auto yaw=cockpit.Read();
  const auto heading=RotateVector(yaw.pose.rotation,{0,0,1});
  std::cout<<"rotor yaw drift_m="<<Distance(yaw.pose.position,stop.pose.position)
           <<" heading_dot="<<nose.x*heading.x+nose.z*heading.z<<std::endl;
  Check(nose.x*heading.x+nose.z*heading.z<.94 && Distance(yaw.pose.position,stop.pose.position)<1,
      "rotor failed to yaw in place");
  SpawnRequest site;
  site.body=body;
  const double bearing=std::atan2(heading.x,heading.z);
  site.pose={yaw.pose.position,{0,std::sin(bearing*.5),0,std::cos(bearing*.5)}};
  site.supportMaximumY=yaw.pose.position.y;
  if (world.SelectGroundLayer(site,false)) {
    const auto fitted=world.CheckPlacement(site);
    std::cout<<"rotor site status="<<int(fitted.status)<<" floor="<<*site.centerSupportY<<" surface="<<fitted.surface;
    if (fitted.status==SpawnStatus::Created || fitted.status==SpawnStatus::Occupied)
      std::cout<<" fitted_y="<<fitted.pose.position.y<<" fitted_up="<<RotateVector(fitted.pose.rotation,{0,1,0}).y;
    if (fitted.status==SpawnStatus::Created) {
      auto approach=fitted.pose;
      approach.position.y+=1;
      std::cout<<" approach_clear_to_1m="<<world.ClearHoverMotion(cockpit.aircraft,yaw.pose,approach,0);
    }
    std::cout<<std::endl;
  }
  cockpit.Key(STRAFE_DOWN,1);
  bool grounded=false;
  std::optional<double> impactSpeed;
  unsigned firstContactTick=0;
  unsigned bearingTicks=0;
  for (unsigned i=0;i<420 && bearingTicks<20;++i) {
    const double down=-cockpit.Read().linearVelocity.y;
    Frames(1);
    const auto ground=world.ReadRotorGround(cockpit.aircraft);
    Check(ground.has_value(),"lost rotor landing support");
    if (!impactSpeed && *ground!=FlightGround::Airborne) { impactSpeed=down; firstContactTick=i; }
    grounded=*ground==FlightGround::Supported;
    bearingTicks=grounded ? bearingTicks+1 : 0;
    if (impactSpeed && (bearingTicks==1 || (i-firstContactTick)%20==0)) {
      const auto current=cockpit.Read();
      std::cout<<"rotor approach tick="<<i<<" ground="<<int(*ground)<<" height="<<current.pose.position.y
               <<" up="<<RotateVector(current.pose.rotation,{0,1,0}).y<<" speed_xz="<<std::hypot(current.linearVelocity.x,current.linearVelocity.z)
               <<" drift="<<std::hypot(current.pose.position.x-yaw.pose.position.x,current.pose.position.z-yaw.pose.position.z)<<'\n';
    }
  }
  const auto landed=cockpit.Read();
  cockpit.Key(STRAFE_DOWN,0);
  const auto driftOnDescent=std::hypot(yaw.pose.position.x-landed.pose.position.x,yaw.pose.position.z-landed.pose.position.z);
  const auto upright=RotateVector(landed.pose.rotation,{0,1,0}).y;
  Check(world.ReadVehicleGrounded(cockpit.aircraft,grounded),"rotor landing support unavailable");
  std::cout<<"rotor landing drop_m="<<yaw.pose.position.y-landed.pose.position.y<<" touchdown_mps="<<impactSpeed.value_or(0.)
           <<" grounded="<<grounded<<" vertical_mps="<<landed.linearVelocity.y<<" lateral_m="<<driftOnDescent
           <<" upright="<<upright<<std::endl;
  const auto center=landed.pose.position;
  double floor=0,normalY=0;
  SurfaceId surface=0;
  if (world.SampleDriveSurface(center.x,center.z,world.WorldBounds().minimum.y,center.y+PhysicsWorld::ContactSkin,
      floor,&surface,0,false,0,&normalY))
    std::cout<<"rotor under center surface="<<surface<<" floor_y="<<floor
             <<" slope_deg="<<std::acos(std::clamp(normalY,0.,1.))*180/std::acos(-1.)<<std::endl;
  Check(bearingTicks==20 && grounded && impactSpeed && *impactSpeed>0 && *impactSpeed<2.5 && yaw.pose.position.y-landed.pose.position.y>2 &&
      std::abs(landed.linearVelocity.y)<.5 && driftOnDescent<2 && upright>.85,"rotor failed stable vertical touchdown");
  if (returnToPad)
    Check(Distance(landed.pose.position,start.pose.position)<2,"vertical flight did not return to original pad");
  cockpit.Key(CHANGE_VEHICLE,1); cockpit.Key(CHANGE_VEHICLE,0); Frames(8);
  BodyHandle foot;
  BodyState walker,parked;
  CharacterSupport support;
  Check(cockpit.movement.ReadBody(cockpit.player,foot,walker),"lost the pilot during dismount");
  Check(foot.unit!=cockpit.aircraft.unit,"pilot stayed in the rotorcraft after the exit command");
  Check(world.ReadCharacterSupport(foot,support) && support.grounded,"dismounted pilot did not find footing");
  Check(world.Read(cockpit.aircraft,parked),"dismount removed the rotorcraft");
  const double travel=Distance(parked.pose.position,landed.pose.position);
  std::cout<<"rotor after dismount travel_m="<<travel<<std::endl;
  Check(travel<.3,"parked rotorcraft moved during dismount");
  Frames(40);
  Check(world.Read(cockpit.aircraft,parked) && world.ReadRotorGround(cockpit.aircraft)==FlightGround::Supported,
      "parked rotorcraft lost support after exit");
  const double restSpeed=std::hypot(parked.linearVelocity.x,parked.linearVelocity.y,parked.linearVelocity.z);
  const double restTravel=Distance(parked.pose.position,landed.pose.position);
  std::cout<<"rotor parked one second travel_m="<<restTravel<<" speed_mps="<<restSpeed<<std::endl;
  Check(restTravel<.3 && restSpeed<.1,"parked rotorcraft kept sliding after exit");
}
void CheckPlaneFlight(const Cockpit& cockpit) {
  const auto& world=cockpit.movement.PhysicsSession().World();
  const auto start=cockpit.Read();
  cockpit.Key(STRAFE_UP,1); Frames(40);
  Check(std::abs(cockpit.Read().pose.position.y-start.pose.position.y)<.2,"stationary plane lifted vertically");
  cockpit.Key(MOVE_FORWARD,1);
  unsigned takeoffTicks=0;
  for (;takeoffTicks<400;++takeoffTicks) {
    Frames(1);
    const auto state=cockpit.Read();
    const auto nose=RotateVector(state.pose.rotation,{0,0,1});
    const auto v=state.linearVelocity;
    bool grounded=false;
    Check(world.ReadVehicleGrounded(cockpit.aircraft,grounded),"lost takeoff contact state");
    if (!grounded && state.pose.position.y>start.pose.position.y+12 && v.y>0 &&
        v.x*nose.x+v.y*nose.y+v.z*nose.z>15 && std::hypot(v.x,v.z)>15) break;
  }
  cockpit.Key(STRAFE_UP,0);
  const auto airborne=cockpit.Read();
  const auto height=airborne.pose.position.y-start.pose.position.y;
  const auto run=std::hypot(airborne.pose.position.x-start.pose.position.x,airborne.pose.position.z-start.pose.position.z);
  std::cout<<"cockpit takeoff ticks="<<takeoffTicks<<" rise_m="<<height<<" run_m="<<run
           <<" velocity="<<airborne.linearVelocity.x<<','<<airborne.linearVelocity.y<<','<<airborne.linearVelocity.z<<std::endl;
  Check(takeoffTicks<400 && run>15,"plane did not take off from its parking");
  SRecoveredVehicleRuntimeState panel{};
  Check(VehicleRuntimeState_Inspect(&cockpit.context,cockpit.player,&panel),"lost cockpit before turn");
  const auto v=airborne.linearVelocity;
  const double speed=std::hypot(v.x,v.z);
  const auto runway=RotateVector(start.pose.rotation,{0,0,1});
  Check(v.x*runway.x+v.z*runway.z>.866*speed*std::hypot(runway.x,runway.z),
      "departure deflected more than 30 degrees from the parking heading");
  CFVector3 right(-v.z/speed,0,v.x/speed);
  if (right*panel.direction.Row(0)<0) right=-right;
  cockpit.Key(TURN_RIGHT,1);
  double bank=0,angle=0,lastBearing=0;
  unsigned turning=0;
  const double quarterTurn=std::acos(0.);
  for (;turning<400 && angle<quarterTurn/2;++turning) {
    Frames(1);
    const auto state=cockpit.Read();
    BodyContacts contacts;
    Check(cockpit.movement.ReadContacts(cockpit.player,contacts),"lost plane contact state");
    if (!contacts.surfaces.empty() || !contacts.units.empty()) {
      std::cout<<"turn contact tick="<<turning<<" surfaces="<<contacts.surfaces.size()
               <<" units="<<contacts.units.size()<<std::endl;
      throw std::runtime_error("turn encountered an obstacle");
    }
    const auto up=RotateVector(state.pose.rotation,{0,1,0});
    bank=(std::max)(bank,up.x*right.x+up.z*right.z);
    const auto velocity=state.linearVelocity;
    const double bearing=std::atan2(velocity.x*right.x+velocity.z*right.z,
        (velocity.x*v.x+velocity.z*v.z)/speed);
    angle+=std::remainder(bearing-lastBearing,4*quarterTurn);
    lastBearing=bearing;
  }
  const auto turn=cockpit.Read();
  const double alongTurn=turn.linearVelocity.x*right.x+turn.linearVelocity.z*right.z;
  cockpit.Key(TURN_RIGHT,0); cockpit.Key(MOVE_FORWARD,0);
  for (unsigned i=0;i<40;++i) {
    Frames(1);
    BodyContacts contacts;
    Check(cockpit.movement.ReadContacts(cockpit.player,contacts) && contacts.surfaces.empty() && contacts.units.empty(),
        "glide encountered an obstacle");
  }
  const auto glide=cockpit.Read();
  const auto exit=turn.linearVelocity;
  const double coast=((glide.pose.position.x-turn.pose.position.x)*exit.x+
      (glide.pose.position.z-turn.pose.position.z)*exit.z)/(std::max)(.01,std::hypot(exit.x,exit.z));
  std::cout<<"cockpit turn ticks="<<turning<<" radians="<<angle<<" bank="<<bank<<" turn_mps="<<alongTurn<<" coast_m="<<coast
           <<" velocity="<<turn.linearVelocity.x<<','<<turn.linearVelocity.y<<','<<turn.linearVelocity.z<<std::endl;
  Check(angle>=quarterTurn/2 && bank>.2 && alongTurn>5 && coast>10,"plane turn or glide missing at cockpit controls");
}
}
void CheckRetailBoarding(SimulationContext& context,const std::string& mode,const std::function<void()>& preview) {
  auto* movement=dynamic_cast<LegacyLevelMovement*>(context.movement);
  Check(movement!=nullptr,"missing live movement owner");
  const std::string plane="--runtime-board-plane";
  const std::string rotor="--runtime-board-rotor";
  const std::string pad="--runtime-board-rotor-pad";
  for (const auto& kind:{plane,rotor,pad}) if (mode==kind || mode.rfind(kind+"=",0)==0) {
    const auto cockpit=BoardParkedAircraft(context,*movement,mode==kind ? "0" : mode.substr(kind.size()+1),kind!=plane);
    if (kind==plane) CheckPlaneFlight(cockpit); else CheckRotorFlight(cockpit,kind==pad,preview);
    return;
  }
  const auto player=context.searchObject("Vehicle.Default");
  const auto control=[&](int action,double down) { Check(VehicleRuntimeState_ApplyControl(&context,action,down),"control refused"); };
  const auto actor=[&] {
    SRecoveredVehicleRuntimeState state{};
    Check(VehicleRuntimeState_Inspect(&context,player,&state) && state.active,"inactive player");
    return state;
  };
  const bool dinosaur=mode=="--runtime-jump-dinosaur",chicken=mode=="--runtime-jump-chicken";
  const bool hopper=mode=="--runtime-jump-grasshopper",turtle=mode=="--runtime-jump-turtle";
  const bool mount=dinosaur || chicken;
  const bool boat=mode=="--runtime-board-boat";
  const bool damagedTank=mode=="--runtime-board-damaged-tank";
  const bool jump=mode=="--runtime-jump-tower-jeep" || mount || hopper || turtle;
  const bool tower=mode=="--runtime-board-tower-jeep" || mode=="--runtime-jump-tower-jeep";
  const bool authored=tower || damagedTank;
  if (authored) Frames(40);
  else { Frames(10); control(MOVE_FORWARD,1); Frames(30); control(MOVE_FORWARD,0); Frames(90); }
  const auto before=actor();
  const bool jeep=tower || mode=="--runtime-board-jeep" || mode=="--runtime-eject-jeep";
  const bool voluntaryBail=mode=="--runtime-bail-hover";
  const bool air=mode=="--runtime-board-hover" || mode=="--runtime-eject-hover" || voluntaryBail;
  const char* variant=boat ? "wtr_boat" : dinosaur ? "anl_00" : chicken ? "anl_01" : hopper ? "srg_ghop" : turtle ? "wtr_t06" :
      tower ? "Jeep" : jeep ? "war_t07" : mode=="--runtime-board-roller" ? "vhl_roll" :
      air ? "war_t06" : damagedTank ? "HTank" : "war_t00";
  const bool cityOrMount=authored || mount;
  const std::string attribute=std::string(cityOrMount ? "Taxi.Attr." : "taxi.attr.")+variant+(damagedTank ? ".Dead" : "");
  auto taxi=KR_ObjectID::NUL();
  if (authored) {
    for (const auto& unit:BuildLegacyUnitProfiles(context)) if (unit.key.family==LegacyUnitFamily::Taxi && unit.attribute==attribute) {
      Check(taxi.isNUL(),"ambiguous parked "+attribute);
      taxi=KR_ObjectID(unit.liveOwner,unit.liveSlot);
    }
    Check(!taxi.isNUL(),"missing parked "+attribute);
  } else if (boat) {
    // Walk and swim from the island start to the nearest original mooring.
    BodyHandle selected;
    BodyState moored;
    double nearest=std::numeric_limits<double>::infinity();
    for (const auto& unit:BuildLegacyUnitProfiles(context)) {
      if (unit.key.family!=LegacyUnitFamily::Taxi || unit.attribute!=attribute) continue;
      const KR_ObjectID id(unit.liveOwner,unit.liveSlot);
      BodyState body;
      Check(movement->ReadBody(id,selected,body),"missing moored hull");
      const auto at=body.pose.position;
      const double d=std::hypot(before.position.x-at.x,before.position.z-at.z);
      if (d<nearest) { nearest=d; taxi=id; moored=body; }
    }
    Check(!taxi.isNUL(),"no original motorboat");
    unsigned ticks=0;
    double remaining=nearest;
    while (remaining>10 && ticks<2400) {
      const auto walker=actor();
      CFVector3 delta(moored.pose.position.x-walker.position.x,0,moored.pose.position.z-walker.position.z);
      remaining=Abs(delta);
      if (remaining<=10) break;
      delta/=remaining;
      const double forward=delta*(-walker.direction.Row(2)),side=delta*walker.direction.Row(0);
      control(forward>=0 ? MOVE_FORWARD : MOVE_BACKWARD,std::abs(forward));
      control(side>=0 ? STRAFE_RIGHT : STRAFE_LEFT,std::abs(side));
      Frames(4); ticks+=4;
    }
    control(MOVE_FORWARD,0); control(STRAFE_RIGHT,0);
    std::cout<<"approach mooring ticks="<<ticks<<" initial_m="<<nearest<<" remaining_m="<<remaining
             <<" player_y="<<actor().position.y<<std::endl;
    Check(remaining<=10,"player could not reach the mooring");
  } else {
    STaxiDebugSpawnPlacement placed{};
    std::string failure;
    const auto forward=-before.direction.Row(2),right=before.direction.Row(0);
    const auto offset=jeep ? -right*9. : mode=="--runtime-board-tank" ? (right-forward)*5. : (forward-right)*5.;
    // Face along the island ridge so a fully charged jump has a landing area.
    const auto stage=hopper ? CFVector3(1684,67,-2400) : turtle ? CFVector3(1668,66,-2400) : before.position+offset;
    const double angle=(hopper || turtle) ? 1.5707963267948966 : 0.;
    const bool spawned=TaxiSubjectState_DebugSpawn(&context,attribute.c_str(),"Passenger.Admission",
        stage,angle,Session::m_viewTime,&taxi,&placed,&failure);
    Check(spawned,"could not park "+attribute+": "+failure);
  }
  Frames(10);
  double expectedHeight=0,expectedRange=0,gravity=0;
  if (jump) {
    const auto source=ReadLiveUnitProfile(context,taxi,LegacyUnitFamily::Taxi);
    expectedHeight=LegacySourceValue(source,"vessel.fMaxJumpHeight");
    expectedRange=LegacySourceValue(source,"vessel.fMaxJumpDist");
    gravity=LegacySourceValue(source,"vessel.g");
  }
  BodyHandle vehicleHandle,walkingHandle,current;
  BodyState parked,walking,state;
  Check(movement->ReadBody(taxi,vehicleHandle,parked) && movement->ReadBody(player,walkingHandle,walking),
      "staged actors lack separate bodies");
  auto* parkedUnit=static_cast<IUnit*>(context.queryInterface(taxi,IUnitIID));
  Check(parkedUnit!=nullptr,"parked vehicle has no damage state");
  const double initialHealth=parkedUnit->getDamage();
  if (damagedTank) Check(initialHealth>0 && initialHealth<1,"garage spawned an undamaged tank");
  std::cout<<"staged "<<variant<<" separation="<<Distance(parked.pose.position,walking.pose.position)
      <<" player="<<walking.pose.position.x<<","<<walking.pose.position.y<<","<<walking.pose.position.z
      <<" chassis="<<parked.pose.position.x<<","<<parked.pose.position.y<<","<<parked.pose.position.z<<std::endl;
  control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(taxi);++i) Frames(1);
  Check(!context.isExist(taxi) && movement->ReadBody(player,current,state) &&
      current.unit==vehicleHandle.unit && current.generation==vehicleHandle.generation,
      std::string("boarding failed to preserve chassis identity, player=")+VehicleRuntimeState_AttributeName(&context,player));
  Check(Distance(parked.pose.position,state.pose.position)<.03,"boarding displaced the chassis");
  const auto board=actor();
  Check(board.damage==initialHealth,"boarding changed the parked vehicle's health");
  Check(std::string(VehicleRuntimeState_AttributeName(&context,player))==std::string(cityOrMount ? "Vehicle.Attr." : "vehicle.attr.")+variant &&
      Abs(board.position-board.subjectPosition)<.001,"occupied camera or attribute disagrees");
  if (jump) {
    const auto start=state.pose.position;
    // The original impulse is local to the standing chassis. Project that
    // authored launch into world space before measuring a jump on a grade.
    const double vertical=std::sqrt(2*gravity*expectedHeight);
    const auto launch=RotateVector(state.pose.rotation,{0,vertical,expectedRange*gravity/(2*vertical)});
    const double apex=launch.y*launch.y/(2*gravity);
    unsigned takeoff=0,landing=0;
    double peak=0,range=0,landingHeight=0,previousUp=0;
    control(JUMP,1);
    for (unsigned tick=1;tick<=230;++tick) {
      Frames(1);
      Check(movement->ReadBody(player,current,state) && current.unit==vehicleHandle.unit,"jump lost the occupied body");
      if (!takeoff && !actor().touchingGround) { takeoff=tick; control(JUMP,0); }
      if (takeoff && tick==takeoff+6) control(JUMP,1);
      if (takeoff && tick==takeoff+10) control(JUMP,0);
      if (takeoff && tick>takeoff+2 && !landing && !actor().touchingGround)
        Check(state.linearVelocity.y<=previousUp+.02,"second upward impulse in midair");
      previousUp=state.linearVelocity.y;
      peak=(std::max)(peak,state.pose.position.y-start.y);
      if (takeoff && !landing && actor().touchingGround) {
        landing=tick;
        landingHeight=state.pose.position.y-start.y;
        range=std::hypot(state.pose.position.x-start.x,state.pose.position.z-start.z);
      }
    }
    Check(launch.y>0 && landingHeight<=apex,"landing above the ballistic apex");
    const double flightTime=(launch.y+std::sqrt(launch.y*launch.y-2*gravity*landingHeight))/gravity;
    const double horizontal=std::hypot(launch.x,launch.z)*flightTime;
    std::cout<<"mounted-jump takeoff="<<takeoff<<" landing="<<landing<<" apex_m="<<peak<<" range_m="<<range
             <<" projected_apex_m="<<apex<<" projected_range_m="<<horizontal<<" landing_dy="<<landingHeight<<std::endl;
    Check(takeoff && landing>takeoff && actor().touchingGround && peak>.85*apex && peak<1.1*apex &&
        range>.85*horizontal && range<1.1*horizontal,
        "mounted jump missed its authored height or landing");
    std::cout<<"game-mounted-jump PASS"<<std::endl;
    return;
  }
  if (air) {
    control(STRAFE_UP,1); Frames(30); control(STRAFE_UP,0);
    Check(actor().position.y>board.position.y+3,"aircraft did not climb");
    Frames(1);
  }
  if (damagedTank) {
    // Its original parking heading faces the garage wall. Back out before
    // checking forward acceleration and steering in the open yard.
    control(MOVE_BACKWARD,1); Frames(48); control(MOVE_BACKWARD,0); Frames(40);
    Check((actor().position-board.position)*board.direction.Row(2)>2,"damaged tank could not back out of its bay");
  }
  const auto driveStart=actor();
  control(MOVE_FORWARD,1); Frames(25);
  const auto straight=actor();
  const auto distanceAlong=[](CFVector3 delta,CFVector3 axis) {
    return delta.x*axis.x+delta.z*axis.z;
  };
  const auto forwardTravel=distanceAlong(straight.position-driveStart.position,-driveStart.direction.Row(2));
  Check(forwardTravel>.3,"forward input moved away from camera heading: "+std::to_string(forwardTravel));
  control(TURN_RIGHT,1); Frames(20); control(TURN_RIGHT,0); control(MOVE_FORWARD,0); Frames(60);
  const auto turned=actor();
  const auto turn=distanceAlong(-turned.direction.Row(2),straight.direction.Row(0));
  Check(turn>.01,"right steering failed: "+std::to_string(turn));
  Check(movement->ReadBody(player,current,state),"lost occupied chassis");
  const auto travel=Distance(state.pose.position,parked.pose.position);
  control(MOVE_BACKWARD,1); Frames(28); control(MOVE_BACKWARD,0); Frames(60);
  const auto reverse=distanceAlong(actor().position-turned.position,turned.direction.Row(2));
  Check(reverse>.2,"reverse input failed: "+std::to_string(reverse));
  if (air) {
    control(STRAFE_DOWN,1); Frames(110); control(STRAFE_DOWN,0); Frames(15);
  }
  Check(movement->ReadBody(player,current,state),"lost vehicle before dismount");
  Check(VehicleRuntimeState_DebugDamageOccupiedVehicle(&context,actor().lastTime),"occupied vehicle rejected damage");
  const auto damaged=actor();
  const auto stopped=state.pose.position;
  control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0); Frames(4);
  Check(movement->ReadBody(player,current,state) && current.unit!=vehicleHandle.unit &&
      current.unit!=walkingHandle.unit && actor().attribute==before.attribute,"failed to return to walking");
  const auto exitDistance=Distance(stopped,state.pose.position);
  Check(exitDistance>1 && exitDistance<19,"unsafe dismount distance");
  KR_ObjectID parkedAgain=KR_ObjectID::NUL();
  for (const auto& unit:BuildLegacyUnitProfiles(context)) {
    if (unit.key.family!=LegacyUnitFamily::Taxi || unit.attribute!=attribute) continue;
    BodyHandle h;
    if (movement->ReadBody(KR_ObjectID(unit.liveOwner,unit.liveSlot),h,state) && h.unit==vehicleHandle.unit) {
      Check(h.generation==vehicleHandle.generation && Distance(state.pose.position,stopped)<.12,"parking reset or moved the chassis");
      parkedAgain=KR_ObjectID(unit.liveOwner,unit.liveSlot);
    }
  }
  Check(!parkedAgain.isNUL(),"dismount lost the parked chassis");
  if (boat) {
    Frames(80);
    const double surface=actor().position.y;
    control(STRAFE_DOWN,1); Frames(24); control(STRAFE_DOWN,0);
    const double submerged=actor().position.y;
    // Upward input must first cancel the descent at the swimmer's acceleration.
    control(STRAFE_UP,1);
    for (unsigned i=0;i<120 && actor().position.y<surface;++i) Frames(1);
    control(STRAFE_UP,0);
    const auto surfaced=actor();
    Check(!surfaced.dead && submerged<surface-.5 && surfaced.position.y>=surface,
        "passenger could not dive and ascend after going overboard");
    std::cout<<"overboard dive_m="<<surface-submerged<<" ascent_m="<<surfaced.position.y-submerged<<std::endl;
  } else {
    Frames(25);
    Check(actor().touchingGround && Abs(actor().speed)<.15,"passenger did not settle at the exit");
  }
  auto* pedestrian=static_cast<Vehicle*>(context.queryInterface(player,IVehicleIID));
  Check(pedestrian && movement->CanBoard(*pedestrian,parkedAgain),
      "the cabin cannot be reached from the passenger exit, distance_m="+std::to_string(exitDistance));
  control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(parkedAgain);++i) Frames(1);
  Check(!context.isExist(parkedAgain) && movement->ReadBody(player,current,state) &&
      current.unit==vehicleHandle.unit && current.generation==vehicleHandle.generation,
      "second boarding lost the parked chassis, player attribute="+std::to_string(actor().attribute.id));
  const auto reboarded=actor();
  Check(reboarded.damage==damaged.damage && reboarded.secondaryBulletCount==damaged.secondaryBulletCount,
      "reboarding changed damage or ammunition");
  if (mode=="--runtime-eject-jeep" || mode=="--runtime-eject-hover" || voluntaryBail) {
    if (air) { control(STRAFE_UP,1); Frames(30); control(STRAFE_UP,0); }
    const auto occupied=actor();
    SOrphanSubjectRuntimeTelemetry oldWrecks{},wrecks{};
    Check(OrphanSubjectState_RuntimeTelemetry(&context,&oldWrecks),"missing wreck telemetry");
    if (voluntaryBail) { control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0); }
    else Check(VehicleRuntimeState_DebugDestroyOccupiedVehicle(&context,occupied.lastTime),"vehicle destruction rejected");
    const auto ejected=actor();
    Check(!ejected.dead && ejected.attribute==before.attribute && ejected.damage==before.damage && movement->ReadBody(player,current,state) &&
        current.unit!=vehicleHandle.unit && Abs(ejected.position-occupied.position)<20,
        "destroyed vehicle lost the passenger");
    if (air) Check(ejected.position.y>board.position.y+3,"ejection teleported pilot to the ground");
    // Start the fall with the vehicle's climb velocity. Wait for both the
    // pilot and the wreck; their flight times differ on the real map.
    unsigned elapsed=0;
    for (;elapsed<400;++elapsed) {
      Frames(1);
      Check(OrphanSubjectState_RuntimeTelemetry(&context,&wrecks),"lost wreck telemetry");
      if (actor().touchingGround && Abs(actor().speed)<.15 && wrecks.impacts>oldWrecks.impacts) break;
    }
    Check(OrphanSubjectState_RuntimeTelemetry(&context,&wrecks) && wrecks.acceptedDrops==oldWrecks.acceptedDrops+1 &&
        wrecks.impacts>oldWrecks.impacts && wrecks.explosionStarts>oldWrecks.explosionStarts,"missing wreck impact");
    const auto landed=actor();
    Check(landed.touchingGround && !landed.dead && Abs(landed.speed)<.15,
        "ejected passenger did not settle: height="+std::to_string(landed.position.y)+
        " speed="+std::to_string(Abs(landed.speed))+" dead="+std::to_string(landed.dead));
    std::cout<<"ejection PASS "<<variant<<" displacement_m="<<Abs(ejected.position-occupied.position)
        <<" start_y="<<ejected.position.y<<" landing_y="<<landed.position.y<<" ticks="<<elapsed+1<<" wreck_impact=1\n";
  }
  std::cout<<"passenger PASS "<<variant<<" travel_m="<<travel<<" forward_m="<<forwardTravel
      <<" turn_right="<<turn<<" reverse_m="<<reverse<<" exit_m="<<exitDistance
      <<" initial_health="<<initialHealth<<" reboard_health="<<reboarded.damage<<" chassis_retained=1\n";
}
