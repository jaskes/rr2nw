#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include "obase/people/People.h"
#include "kernel/h/session.h"
#include <cmath>
#include <iostream>

namespace {
// Inspect the actual shared vertices immediately after this reference's
// callback, just as the renderer consumes them before drawing the next actor.
void CheckDrums(CViewObjectRef& reference,ISkin& skin,double front,double rear,double renderTime) {
  auto& base=reference.Model()->BaseSet(0);
  const auto callback=reference.GetAnimationCallback();
  if (!callback) throw std::runtime_error("missing Roller draw callback");
  const auto lastTime=Session::m_viewTime;
  Session::m_viewTime=renderTime;
  callback(&base,&base.Base(0),&reference);
  Session::m_viewTime=lastTime;
  for (int slot:{1,2}) {
    auto* modifier=skin.get0(slot,0);
    const double angle=slot==1 ? front : rear;
    const double y=slot==1 ? .9 : 1.5,z=slot==1 ? -4.25 : 2.8;
    if (modifier->VertexCount()!=20) throw std::runtime_error("Roller animation lost a drum");
    for (int v=0;v<modifier->VertexCount();++v) {
      const auto& rest=modifier->Vertex0(v);
      const auto& drawn=modifier->Vertex(v);
      const double dy=rest.y-y,dz=rest.z-z;
      if (std::hypot(drawn.x-rest.x,drawn.y-(y+dy*std::cos(angle)-dz*std::sin(angle)),
          drawn.z-(z+dy*std::sin(angle)+dz*std::cos(angle)))>1e-6)
        throw std::runtime_error("drawn drum vertex disagrees with its physical axle");
    }
  }
}
}

void CheckRetailIdleDrums(People& actor,double renderTime) {
  CheckDrums(actor.m_skin,*actor.m_askin,0,0,renderTime);
}

void CheckRetailRollerAnimation(rr2nw::physics::LegacyPhysicsSession& session,People& actor,double start) {
  using namespace rr2nw::physics;
  auto& world=session.World();
  const auto& binding=*session.Binding(actor.getObjectID().id);
  const auto handle=world.Find(binding.unit);
  std::array<double,2> previous{};
  if (!world.ReadDrumRotation(handle,previous) || !binding.drumSkin)
    throw std::runtime_error("guide lacks physical drum angles");
  const auto idle=previous;
  std::array<double,2> forward{};
  CViewObjectRef other;
  other.Attach(actor.m_skin.Model());
  SkinVehicleAnimation otherPose;
  otherPose.Publish(*binding.drumSkin,other,1.3,-.8);
  for (unsigned tick=1;tick<=180;++tick) {
    if (tick==41 && !world.Drive(handle,4,0)) throw std::runtime_error("Roller drive refused");
    if (tick==101 && !world.Drive(handle,-3,0)) throw std::runtime_error("Roller reverse refused");
    world.Tick();
    const double now=start+tick*PhysicsWorld::TickSeconds;
    session.Publish(now);
    std::array<double,2> current{};
    if (!world.ReadDrumRotation(handle,current)) throw std::runtime_error("Roller disappeared");
    if (tick<=40 && (std::abs(current[0]-idle[0])>.002 || std::abs(current[1]-idle[1])>.002))
      throw std::runtime_error("idle Roller spun at its mission marker");
    if (tick==100) forward=current;
    if (tick<4 || tick%9==0 || tick==100) {
      for (double fraction:{0.,.5,1.}) {
        const double time=now+fraction*PhysicsWorld::TickSeconds;
        CViewDynamicList list;
        actor.render(list,time);
        list.Clear(FALSE);
        const auto angle=[&](unsigned i){return -(previous[i]+(current[i]-previous[i])*fraction);};
        CheckDrums(actor.m_skin,*actor.m_askin,angle(1),angle(0),time);
        CheckDrums(other,*actor.m_askin,1.3,-.8,time+.1);
        CheckDrums(actor.m_skin,*actor.m_askin,angle(1),angle(0),time+.2);
      }
    }
    previous=current;
  }
  if (forward[0]-idle[0]<1 || forward[1]-idle[1]<2 || previous[0]-forward[0]>-1 || previous[1]-forward[1]>-2)
    throw std::runtime_error("actual guide drums did not roll in both directions");
  otherPose.Release(other);
  CheckDrums(other,*actor.m_askin,-3,-3,.3);
  std::cout<<"Roller draw PASS idle_s=1 front_forward_rad="<<forward[1]-idle[1]
      <<" rear_forward_rad="<<forward[0]-idle[0]<<" front_reverse_rad="<<previous[1]-forward[1]
      <<" rear_reverse_rad="<<previous[0]-forward[0]<<'\n';
}
