#include "RetailGuideRoute.h"
#include "WheeledPathFollower.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
void Require(bool ok,const std::string& message) { if (!ok) throw std::runtime_error(message); }
}
void CheckRetailJeepRoute(const std::shared_ptr<const WorldDefinition>& definition,
    SimulationContext& context,const LegacyUnitProfile& guide) {
  const auto route=ReadLegacyPeopleRoute(context,guide.key);
  Require(route.nodes.size()==34 && route.previous==0 && route.next==1,"unexpected S25 start segment");
  const auto profile=PrepareLegacyJeepPlacement(context,guide,1);
  PhysicsWorld world(definition);
  SpawnRequest request;
  request.body=profile.body;
  request.pose=PhysicsPoseForLegacyModel(guide,profile.modelCOM);
  request.supportMinimumY=guide.modelOrigin.y-3;
  request.supportMaximumY=guide.modelOrigin.y+.25;
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"S25 route vehicle failed to spawn");
  std::vector<WheelPathPoint> points;
  for (std::size_t i=route.next;i<route.nodes.size();++i) {
    const auto node=route.nodes[i],from=route.nodes[i-1];
    const double angle=std::atan2(node.x-from.x,node.z-from.z);
    const double x=std::sin(angle),z=std::cos(angle);
    request.pose.rotation={0,std::sin(angle/2),0,std::cos(angle/2)};
    // The legacy marker is the model origin; PhysicsWorld owns the COM.
    request.pose.position={node.x-profile.modelCOM.z*x,node.y+profile.modelCOM.y,node.z-profile.modelCOM.z*z};
    // This course follows terrain. Its authored marker offsets change from 2
    // to more than 3 m. Bind the band to the local terrain under the tyres.
    double low=std::numeric_limits<double>::infinity(),high=-low;
    for (const auto& axle:profile.body.chassis.axles) for (double side:{-1.,1.}) {
      const double wx=request.pose.position.x+x*axle.attachment.z+z*side*axle.attachment.x;
      const double wz=request.pose.position.z+z*axle.attachment.z-x*side*axle.attachment.x;
      double floor=0;
      Require(SampleTerrainHeight(definition->terrain,wx,wz,floor),"route tyre outside terrain");
      low=std::min(low,floor); high=std::max(high,floor);
    }
    request.supportMinimumY=low-profile.body.chassis.suspensionMaximum;
    request.supportMaximumY=high+profile.body.chassis.suspensionMaximum;
    const auto fit=world.CheckPlacement(request);
    Require(fit.status==SpawnStatus::Created,"S25 ground fit refused node="+std::to_string(i)+
        " status="+std::to_string(int(fit.status)));
    points.push_back({fit.pose.position,i+1==route.nodes.size() ? .55 : 1.25,.65});
  }
  const auto initial=world.Capture();
  const auto speed=std::find_if(guide.numbers.begin(),guide.numbers.end(),[](const auto& n){return n.name=="m_speed";});
  Require(speed!=guide.numbers.end() && speed->value==profile.body.chassis.speed,"guide speed differs from source");
  WheeledPathFollower follow(world,spawn.body,points,speed->value);
  const auto beginning=follow.Capture();
  std::optional<WorldSnapshot> turn;
  WheeledPathFollower::Checkpoint turnCursor;
  const auto run=[&](bool trace) {
    const auto body=world.Find(1);
    std::size_t next=follow.Next();
    double peakSpeed=0,largestDeparture=0,travelled=0;
    double minY=std::numeric_limits<double>::infinity(),maxY=-minY;
    std::optional<Point3> previous;
    unsigned noContact=0,maxNoContact=0;
    std::vector<WheelState> wheels;
    while (world.TickNumber()<18000) {
      const auto i=world.TickNumber();
      const auto status=follow.Update();
      BodyState state;
      Require(world.Read(body,state),"lost S25 route body");
      const auto& p=state.pose.position;
      if (previous) {
        const double step=std::hypot(std::hypot(p.x-previous->x,p.z-previous->z),p.y-previous->y);
        Require(step<profile.body.chassis.speed*PhysicsWorld::TickSeconds*1.25,"unbounded S25 displacement");
        travelled+=step;
      }
      previous=p;
      minY=std::min(minY,p.y); maxY=std::max(maxY,p.y);
      Require(world.ReadWheels(body,wheels) && wheels.size()==4,"lost S25 tyre telemetry");
      const bool supported=std::any_of(wheels.begin(),wheels.end(),[](const auto& w){return w.surface!=0;});
      noContact=supported ? 0 : noContact+1;
      maxNoContact=std::max(maxNoContact,noContact);
      const auto q=state.pose.rotation;
      Require(1-2*(q.x*q.x+q.z*q.z)>.5,"S25 guide tipped over");
      const auto origin=next ? points[next-1].center : route.nodes.front();
      const auto dest=points[next].center;
      const double sx=dest.x-origin.x,sz=dest.z-origin.z;
      const double u=std::clamp(((p.x-origin.x)*sx+(p.z-origin.z)*sz)/std::max(1e-9,sx*sx+sz*sz),0.,1.);
      largestDeparture=std::max(largestDeparture,std::hypot(p.x-origin.x-u*sx,p.z-origin.z-u*sz));
      peakSpeed=std::max(peakSpeed,std::hypot(state.linearVelocity.x,state.linearVelocity.z));
      if (trace && !turn && follow.Shunting()) {
        turn.emplace(world.Capture());
        turnCursor=follow.Capture();
      }
      if (follow.Next()!=next || status!=WheelFollowStatus::Driving) {
        if (follow.Next()!=next) {
          Require(follow.Next()==next+1 && std::hypot(p.x-dest.x,p.z-dest.z)<=points[next].radius &&
              std::abs(p.y-dest.y)<=points[next].verticalTolerance,"waypoint clearance differs from observation");
        }
        if (trace) std::cout<<"jeep-route tick="<<i<<" target_node="<<next+1
            <<" status="<<int(status)<<" x="<<p.x<<" y="<<p.y<<" z="<<p.z
            <<" horizontal_error="<<std::hypot(p.x-points[next].center.x,p.z-points[next].center.z)<<'\n';
        next=follow.Next();
      }
      if (status==WheelFollowStatus::Arrived) {
        Require(maxNoContact==0,"S25 guide lost all tyre contacts on the route");
        if (trace) std::cout<<"jeep-route peak_speed="<<peakSpeed<<" max_line_departure="<<largestDeparture
            <<" travelled_m="<<travelled<<" height_range_m="<<maxY-minY<<" longest_airborne_ticks="<<maxNoContact<<'\n';
        return i;
      }
      Require(status==WheelFollowStatus::Driving,"S25 route stopped at node="+std::to_string(next+1));
      world.Tick();
    }
    throw std::runtime_error("S25 route exceeded its tick budget");
  };
  const auto ticks=run(true);
  const auto end=world.Capture();
  Require(turn && world.Restore(*turn) && follow.Restore(turnCursor),"S25 manoeuvre checkpoint failed");
  Require(run(false)==ticks && world.SamePhysicalState(end),"S25 manoeuvre resume diverged");
  Require(world.Restore(initial) && follow.Restore(beginning),"S25 route restore failed");
  Require(run(false)==ticks && world.SamePhysicalState(end),"S25 route continuation differs");
  std::cout<<"retail-jeep-route PASS route="<<route.name<<" nodes="<<route.nodes.size()
           <<" ticks="<<ticks<<" replay=exact manoeuvre_resume=exact\n";
}
