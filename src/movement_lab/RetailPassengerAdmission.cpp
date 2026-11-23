#include "LegacyLevelMovement.h"
#include "LegacyUnitProfiles.h"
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
#include <cmath>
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
}
void CheckRetailBoarding(SimulationContext& context,const std::string& mode) {
  auto* movement=dynamic_cast<LegacyLevelMovement*>(context.movement);
  Check(movement!=nullptr,"missing live movement owner");
  const auto player=context.searchObject("Vehicle.Default");
  const auto control=[&](int action,double down) { Check(VehicleRuntimeState_ApplyControl(&context,action,down),"control refused"); };
  const auto actor=[&] {
    SRecoveredVehicleRuntimeState state{};
    Check(VehicleRuntimeState_Inspect(&context,player,&state) && state.active,"inactive player");
    return state;
  };
  const bool authored=mode=="--runtime-board-tower-jeep";
  if (authored) Frames(40);
  else { Frames(10); control(MOVE_FORWARD,1); Frames(30); control(MOVE_FORWARD,0); Frames(90); }
  const auto before=actor();
  const bool jeep=authored || mode=="--runtime-board-jeep" || mode=="--runtime-eject-jeep";
  const bool voluntaryBail=mode=="--runtime-bail-hover";
  const bool air=mode=="--runtime-board-hover" || mode=="--runtime-eject-hover" || voluntaryBail;
  const char* variant=authored ? "Jeep" : jeep ? "war_t07" : mode=="--runtime-board-roller" ? "vhl_roll" :
      air ? "war_t06" : "war_t00";
  const std::string attribute=authored ? "Taxi.Attr.Jeep" : std::string("taxi.attr.")+variant;
  auto taxi=KR_ObjectID::NUL();
  if (authored) {
    for (const auto& unit:BuildLegacyUnitProfiles(context)) if (unit.key.family==LegacyUnitFamily::Taxi && unit.attribute==attribute) {
      Check(taxi.isNUL(),"ambiguous initial Jeep");
      taxi=KR_ObjectID(unit.liveOwner,unit.liveSlot);
    }
    Check(!taxi.isNUL(),"original tower Jeep missing");
  } else {
    STaxiDebugSpawnPlacement placed{};
    std::string failure;
    const auto forward=-before.direction.Row(2),right=before.direction.Row(0);
    const auto offset=jeep ? -right*9. : mode=="--runtime-board-tank" ? (right-forward)*5. : (forward-right)*5.;
    const bool spawned=TaxiSubjectState_DebugSpawn(&context,attribute.c_str(),"Passenger.Admission",
        before.position+offset,0,Session::m_viewTime,&taxi,&placed,&failure);
    Check(spawned,"could not park "+attribute+": "+failure);
  }
  Frames(10);
  BodyHandle vehicleHandle,walkingHandle,current;
  BodyState parked,walking,state;
  Check(movement->ReadBody(taxi,vehicleHandle,parked) && movement->ReadBody(player,walkingHandle,walking),
      "staged actors lack separate bodies");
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
  Check(std::string(VehicleRuntimeState_AttributeName(&context,player))==(authored ? "Vehicle.Attr.Jeep" : std::string("vehicle.attr.")+variant) &&
      Abs(board.position-board.subjectPosition)<.001,"occupied camera or attribute disagrees");
  if (air) {
    control(STRAFE_UP,1); Frames(30); control(STRAFE_UP,0);
    Check(actor().position.y>board.position.y+3,"aircraft did not climb");
    Frames(1);
  }
  control(MOVE_FORWARD,1); Frames(25);
  const auto straight=actor();
  const auto distanceAlong=[](CFVector3 delta,CFVector3 axis) {
    return delta.x*axis.x+delta.z*axis.z;
  };
  const auto forwardTravel=distanceAlong(straight.position-board.position,-board.direction.Row(2));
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
  Frames(25);
  Check(actor().touchingGround && Abs(actor().speed)<.15,"passenger did not settle at the exit");
  control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0);
  for (unsigned i=0;i<240 && context.isExist(parkedAgain);++i) Frames(1);
  Check(!context.isExist(parkedAgain) && movement->ReadBody(player,current,state) &&
      current.unit==vehicleHandle.unit && current.generation==vehicleHandle.generation,
      "second boarding lost the parked chassis");
  Check(actor().damage==damaged.damage && actor().secondaryBulletCount==damaged.secondaryBulletCount,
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
      <<" turn_right="<<turn<<" reverse_m="<<reverse<<" exit_m="<<exitDistance<<" chassis_retained=1\n";
}
