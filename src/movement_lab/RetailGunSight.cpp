#include "RetailVehicleAdmission.h"
#include "LegacyLevelMovement.h"
#include "LegacyPhysicsSession.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/people/People.h"
#include "obase/bullet/BulletSubjectState.h"
class CGRPanel;
#include "h/vehicle.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace rr2nw::physics;
namespace {
void Require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
constexpr char rival[]="i.unit.ms25.jp02";
auto& Movement(SimulationContext& context) { return dynamic_cast<LegacyLevelMovement&>(*context.movement); }
const LegacyBodyBinding& Mount(SimulationContext& context) {
  auto* b=Movement(context).PhysicsSession().Binding(context.searchObject(rival).id);
  Require(b && b->gun.skin,"S25 patrol vehicle has no yawing Gun block");
  return *b;
}
void CheckDrawnGun(SimulationContext& context) {
  const auto& b=Mount(context);
  auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(context.searchObject(rival),IUnknownIID)));
  Require(actor && actor->m_skin.GetAnimationCallback(),"missing patrol gun draw callback");
  auto& base=actor->m_skin.Model()->BaseSet(0);
  const auto& pose=actor->m_vehicleAnimation;
  const double yaw=b.gunYaw+std::remainder(b.previousGunYaw-b.gunYaw,6.283185307179586)*pose.previousWeight;
  actor->m_skin.GetAnimationCallback()(&base,&base.Base(0),&actor->m_skin);
  auto* block=actor->m_askin->get0(b.gun.slot,0);
  Require(block->VertexCount()>1,"missing patrol gun vertices");
  for (int i=0;i<block->VertexCount();++i) {
    const auto& rest=block->Vertex0(i);
    const double x=rest.x-b.gun.pivotX,z=rest.z-b.gun.pivotZ;
    const auto& drawn=block->Vertex(i);
    Require(std::hypot(drawn.x-b.gun.pivotX-x*std::cos(yaw)-z*std::sin(yaw),
                       drawn.z-b.gun.pivotZ-z*std::cos(yaw)+x*std::sin(yaw))<1e-5,
            "rendered gun disagrees with the physical bearing");
  }
}

void PlaceBroadside(SimulationContext& context,bool covered) {
  auto& movement=Movement(context);
  const auto& session=movement.PhysicsSession();
  const auto& world=session.World();
  const auto player=context.searchObject("Vehicle.Default"),enemy=context.searchObject(rival);
  BodyHandle car,foot;
  BodyState pose,standing;
  SpawnRequest request;
  Require(movement.ReadBody(enemy,car,pose) && movement.ReadBody(player,foot,standing) &&
          world.ReadDefinition(foot,request.body),"missing patrol or player body");
  const auto at=pose.pose.position;
  const auto f=RotateVector(pose.pose.rotation,{0,0,1});
  auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(enemy,IUnknownIID)));
  auto* target=static_cast<IUnit*>(context.queryInterface(player,IUnitIID));
  Require(actor && target && !target->isFriend(actor->m_commanderID),"S25 briefing did not establish hostile sides");
  const auto eye=session.Binding(player.id)->viewOffset;
  for (double range:{70.,55.,85.,40.}) for (int i=0;i<64;++i) {
    const double a=i*.09817477042468103,dx=std::cos(a),dz=std::sin(a);
    if (!covered && std::abs(f.x*dx+f.z*dz)>.4) continue;
    const double x=at.x+range*dx,z=at.z+range*dz;
    // Visit each walkable storey. Cover can be a wall on the patrol's own road
    // as well as a deck above the player.
    const double low=at.y-(covered ? 45. : 6.);
    double high=at.y+(covered ? 20. : 6.),y=0;
    while (world.SampleWalkingFloor(x,z,low,high,request.body.character.slopeRadians,y)) {
      high=y-.05;
      request.pose.position={x,y+2.,z};
      request.supportMaximumY=y+2.;
      if (!world.SelectGroundLayer(request,false)) continue;
      const auto stand=world.CheckPlacement(request);
      if (stand.status!=SpawnStatus::Created) continue;
      const auto center=stand.pose.position;
      const CFVector3 view(center.x+eye.x,center.y+eye.y,center.z+eye.z);
      CFVector3 muzzle(0,0,0),facing(0,0,0);
      if (actor->physicalWeaponSight(player,view,muzzle,facing)==covered) continue;
      // A unit-length bore is returned only after passing the view-distance check.
      if (Abs2(facing)<.99) continue;
      const Point3 aim{view.x,view.y,view.z};
      if (covered && (world.ClearFireLine(car,foot,{muzzle.x+10*f.x,muzzle.y,muzzle.z+10*f.z},aim) ||
                      world.ClearFireLine(car,foot,{muzzle.x-10*f.x,muzzle.y,muzzle.z-10*f.z},aim))) continue;
      if (movement.PlaceAtExit(*g_vehicle,view)) {
        std::cout<<"S25 "<<(covered ? "covered" : "broadside")<<" player="<<view.x<<','<<view.y<<','<<view.z
                 <<" range="<<range<<std::endl;
        return;
      }
    }
  }
  throw std::runtime_error("no broadside with the requested visibility on the retail arena");
}
}

void CheckRetailGunSight(SimulationContext& context,bool covered) {
  Mount(context);
  PlaceBroadside(context,covered);
  BulletRuntimeTelemetry shots{};
  Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,rival,&shots),"missing patrol shot counters");
  const auto beforeHits=shots.playerImpacts;
  bool replayed=false;
  unsigned visible=0,selected=0;
  double maxYaw=0;
  for (unsigned tick=0;tick<300;++tick) {
    AdvanceRetailTicks(1);
    const auto& b=Mount(context);
    const auto yaw=b.gunYaw;
    maxYaw=(std::max)(maxYaw,std::abs(yaw));
    const auto player=context.searchObject("Vehicle.Default");
    auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(context.searchObject(rival),IUnknownIID)));
    auto* target=static_cast<IDynamicObject*>(context.queryInterface(player,IDynamicObjectIID));
    CFVector3 muzzle,facing;
    if (actor && target && actor->physicalWeaponSight(player,target->getPos(),muzzle,facing)) ++visible;
    if (actor && actor->getState()==pe_STATE_ATTACK && actor->getEnemyID()==player) ++selected;
    if (covered) {
      Require(!visible && !selected,"covered S25 player was visible or acquired");
      Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,rival,&shots) && shots.playerImpacts==beforeHits,
              "S25 gun hit the player through cover");
      if (tick==79) {
        std::cout<<"S25 covered patrol gun PASS ticks=80 player_acquisitions=0 player_hits=0"<<std::endl;
        return;
      }
      continue;
    }
    if (!replayed && std::abs(yaw)>.25 && std::abs(yaw-b.previousGunYaw)>.001) {
      CheckDrawnGun(context);
      std::vector<std::uint8_t> checkpoint;
      SLevelContinuationSummary status{};
      Require(RecoveredGameServices_CaptureLevelContinuation(&checkpoint,&status) && status.ready,"could not save turning patrol gun");
      std::array<double,4> next;
      for (auto& angle:next) { AdvanceRetailTicks(1); angle=Mount(context).gunYaw; }
      Require(RecoveredGameServices_RestoreLevelContinuation(checkpoint,&status) && status.worldMatches,"could not restore turning patrol gun");
      Require(Mount(context).gunYaw==yaw,"restored gun lost its bearing");
      CheckDrawnGun(context);
      for (auto expected:next) {
        AdvanceRetailTicks(1);
        Require(std::abs(Mount(context).gunYaw-expected)<1e-8,"patrol gun diverged after load");
      }
      replayed=true;
    }
    Require(BulletSubjectState_OwnerRuntimeTelemetry(&context,rival,&shots),"patrol disappeared");
    if (replayed && shots.playerImpacts>beforeHits) {
      std::cout<<"S25 patrol gun PASS tick="<<tick<<" shots="<<shots.acceptedStarts<<" hits="<<shots.playerImpacts
               <<" replay_ticks=4"<<std::endl;
      return;
    }
  }
  std::cout<<"S25 broadside visible="<<visible<<" targeted="<<selected<<" max_yaw="<<maxYaw
           <<" replayed="<<replayed<<" shots="<<shots.acceptedStarts<<" hits="<<shots.playerImpacts<<std::endl;
  throw std::runtime_error("S25 patrol gun failed to turn, restore or hit the broadside player");
}
