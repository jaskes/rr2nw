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
  Frames(10); control(MOVE_FORWARD,1); Frames(30); control(MOVE_FORWARD,0); Frames(90);
  const auto before=actor();
  const char* variant=mode=="--runtime-board-jeep" ? "war_t07" : mode=="--runtime-board-roller" ? "vhl_roll" :
      mode=="--runtime-board-hover" ? "war_t06" : "war_t00";
  const std::string attribute=std::string("taxi.attr.")+variant;
  KR_ObjectID taxi;
  STaxiDebugSpawnPlacement placed{};
  std::string failure;
  const auto forward=-before.direction.Row(2),right=before.direction.Row(0);
  // Fixed parking markers beside the 03N start, chosen for each silhouette.
  const auto offset=mode=="--runtime-board-jeep" ? -right*9. : mode=="--runtime-board-tank" ?
      (right-forward)*5. : (forward-right)*5.;
  const bool spawned=TaxiSubjectState_DebugSpawn(&context,attribute.c_str(),"Passenger.Admission",
      before.position+offset,0,Session::m_viewTime,&taxi,&placed,&failure);
  Check(spawned,"could not park "+attribute+": "+failure);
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
  Check(std::string(VehicleRuntimeState_AttributeName(&context,player))==std::string("vehicle.attr.")+variant &&
      Abs(board.position-board.subjectPosition)<.001,"occupied camera or attribute disagrees");
  const bool air=mode=="--runtime-board-hover";
  if (air) {
    control(STRAFE_UP,1); Frames(30); control(STRAFE_UP,0);
    Check(actor().position.y>board.position.y+3,"aircraft did not climb");
    control(CHANGE_VEHICLE,1); control(CHANGE_VEHICLE,0); Frames(1);
    Check(movement->ReadBody(player,current,state) && current.unit==vehicleHandle.unit,
        "airborne dismount left the aircraft");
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
  std::cout<<"passenger PASS "<<variant<<" travel_m="<<travel<<" forward_m="<<forwardTravel
      <<" turn_right="<<turn<<" reverse_m="<<reverse<<" exit_m="<<exitDistance<<" chassis_retained=1\n";
}
