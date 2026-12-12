#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>

#include "obase/people/People.h"
#include "obase/taxi/Taxi.h"
#include "obase/vehicle/VehicleRuntimeState.h"
#include "kernel/h/context.h"

namespace {
using namespace rr2nw::physics;
double Difference(Point3 a,const CFVector3& b) {
  return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);
}

template<class Actor>
double RenderPoseError(Actor& actor,double time,const StaticPlacement& model,Point3 origin) {
  CViewDynamicList list;
  actor.render(list,time);
  const bool linked=list.Contains(&actor.m_viewDynObj)!=0;
  list.Clear(FALSE);
  if (!linked) throw std::runtime_error("active unit absent from the renderer list");
  const auto& matrix=actor.m_skin.GetDir();
  double error=Difference(origin,matrix.Offset());
  for (int c=0;c<3;++c) {
    const double column=Difference({model.transform[0][c],model.transform[1][c],model.transform[2][c]},matrix.Column(c));
    if (!std::isfinite(column)) throw std::runtime_error("non-finite rendered orientation");
    error=(std::max)(error,column);
  }
  if (!std::isfinite(error)) throw std::runtime_error("non-finite rendered origin");
  return error;
}
}

// Observe the first visible pose in the scheduled loop. Publishing or
// ticking here would hide any gap between activation and the first draw.
void CheckRetailRollerAtRest(const LegacyPhysicsSession& session,People& actor) {
  const auto* binding=session.Binding(actor.getObjectID().id);
  if (!binding || !binding->published || !binding->drumSkin || actor.m_vehicleAnimation.source!=binding->drumSkin)
    throw std::runtime_error("visible Roller lacks its published drum skin");
  const auto& world=session.World();
  const auto handle=world.Find(binding->unit);
  BodyState state;
  std::array<DrumSupport,2> support;
  std::array<double,2> angle;
  if (!world.Read(handle,state) || !world.ReadDrumSupports(handle,support) || !world.ReadDrumRotation(handle,angle))
    throw std::runtime_error("visible Roller lacks a physical axle");
  for (unsigned i=0;i<2;++i) {
    if (!support[i].lowestId) throw std::runtime_error("idle Roller drum lost ground support");
    if (!(std::abs(angle[i])<=.002)) throw std::runtime_error("Roller spun before departure");
  }
  const auto model=LegacyModelPlacement(state.pose,binding->modelCOM);
  const auto origin=TransformPoint(model,{0,0,0});
  for (double fraction:{0.,.5,1.}) {
    const double time=actor.m_lastMoveTimeStamp+fraction*PhysicsWorld::TickSeconds;
    if (RenderPoseError(actor,time,model,origin)>1e-5)
      throw std::runtime_error("idle Roller render differs from its physical pose");
    CheckRetailIdleDrums(actor,time);
  }
}

void CheckRetailPublishedPoses(LegacyPhysicsSession& session,SimulationContext& context,
    const std::vector<LegacyUnitProfile>& sources,double time) {
  auto& world=session.World();
  std::map<int,Point3> lastOrigin;
  double worst=0;
  unsigned drawn=0,views=0;
  People* roller=nullptr;
  for (unsigned tick=0;tick<4;++tick) {
    const double now=time+tick*PhysicsWorld::TickSeconds;
    if (tick) world.Tick();
    session.Publish(now);
    bool duplicateRejected=false;
    try { session.Publish(now); } catch (const std::runtime_error&) { duplicateRejected=true; }
    if (!duplicateRejected) throw std::runtime_error("repeated presentation advanced pose history");
    for (const auto& source:sources) {
      if (source.dead || source.notCreated) continue;
      const auto* binding=session.Binding(source.liveOwner);
      BodyState state;
      if (!binding || !world.Read(world.Find(binding->unit),state))
        throw std::runtime_error("published owner lacks a physical body");
      const KR_ObjectID id(source.liveOwner,source.liveSlot);
      auto* object=static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID));
      if (binding->family==LegacyUnitFamily::Vehicle) {
        CFMatrix3x4 camera;
        Point3 view;
        if (!session.ReadPlayerView(source.liveOwner,view) || !VehicleRuntimeState_BuildCamera(&context,&camera))
          throw std::runtime_error("published camera unavailable");
        CFMatrix3x4 inverse;
        inverse.LoadTransposed(camera);
        worst=(std::max)(worst,Difference(view,inverse.Offset()));
        auto* subject=dynamic_cast<ct_Subject*>(object);
        if (!subject) throw std::runtime_error("missing player spatial owner");
        worst=(std::max)(worst,Difference(view,subject->getPosition()));
        ++views;
        continue;
      }
      const auto model=LegacyModelPlacement(state.pose,binding->modelCOM);
      const Point3 origin{model.transform[0][3],model.transform[1][3],model.transform[2][3]};
      auto* people=dynamic_cast<People*>(object);
      auto* taxi=dynamic_cast<Taxi*>(object);
      if (binding->drumSkin) roller=people;
      if (!people && !taxi) throw std::runtime_error("unexpected rendered family in 03N");
      // Call the actual family renderer at both interpolation endpoints and
      // halfway between. Inspect the matrix submitted to its dynamic list.
      for (double fraction:{0.,.5,1.}) {
        const double renderTime=now+fraction*PhysicsWorld::TickSeconds;
        Point3 expected=origin;
        if (people && tick) {
          const auto old=lastOrigin.at(source.liveOwner);
          expected={old.x+(origin.x-old.x)*fraction,old.y+(origin.y-old.y)*fraction,old.z+(origin.z-old.z)*fraction};
        }
        const double error=people ? RenderPoseError(*people,renderTime,model,expected) :
            RenderPoseError(*taxi,renderTime,model,expected);
        worst=(std::max)(worst,error);
        ++drawn;
      }
      lastOrigin[source.liveOwner]=origin;
    }
  }
  std::cout<<"published poses model_matrices="<<drawn<<" player_views="<<views<<" max_error="<<worst<<'\n';
  if (worst>1e-5 || views!=4 || drawn!=12*(world.UnitCount()-1))
    throw std::runtime_error("real family render or player camera differs from the accepted physical pose");
  if (roller) CheckRetailRollerAnimation(session,*roller,time+3*PhysicsWorld::TickSeconds);
}
