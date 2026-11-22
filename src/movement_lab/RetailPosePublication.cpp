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
        CViewDynamicList list;
        const double renderTime=now+fraction*PhysicsWorld::TickSeconds;
        if (people) people->render(list,renderTime); else taxi->render(list,renderTime);
        const auto& matrix=people ? people->m_skin.GetDir() : taxi->m_skin.GetDir();
        const bool linked=list.Contains(people ? &people->m_viewDynObj : &taxi->m_viewDynObj)!=0;
        list.Clear(FALSE);
        if (!linked) throw std::runtime_error("active unit absent from the renderer list");
        Point3 expected=origin;
        if (people && tick) {
          const auto old=lastOrigin.at(source.liveOwner);
          expected={old.x+(origin.x-old.x)*fraction,old.y+(origin.y-old.y)*fraction,old.z+(origin.z-old.z)*fraction};
        }
        worst=(std::max)(worst,Difference(expected,matrix.Offset()));
        for (int c=0;c<3;++c) worst=(std::max)(worst,Difference(
            {model.transform[0][c],model.transform[1][c],model.transform[2][c]},matrix.Column(c)));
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
