#include "RetailVehicleAdmission.h"
#include "GroundVehicleFollower.h"
#include "GroundNavigation.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
void Require(bool ok,const std::string& message) { if (!ok) throw std::runtime_error(message); }
// Independent check when neither drum has a traction contact. Sample the visible
// model against the full road geometry, including the crest above plain terrain.
double DrumRoadGap(const PhysicsWorld& world,const Pose& pose,Point3 com) {
  const auto model=LegacyModelPlacement(pose,com);
  // Coordinates measured on the two visible retail model drums (Y,Z,radius,half-width).
  constexpr SupportDrum drums[]={{1.5,2.8,1.5,2},{.9,-4.25,.9,1}};
  double lowest=std::numeric_limits<double>::infinity();
  for (const auto& drum:drums) for (int lateral=-8;lateral<=8;++lateral) for (int deg=-60;deg<=60;++deg) {
    const double angle=deg*3.141592653589793/180;
    const Point3 local{lateral*.125*drum.halfWidth,drum.y-drum.radius*std::cos(angle),drum.z+drum.radius*std::sin(angle)};
    const auto sample=TransformPoint(model,local);
    double floor=0;
    Require(world.SampleDriveSurface(sample.x,sample.z,sample.y-4,sample.y+.25,floor),"drum sample outside road");
    lowest=std::min(lowest,sample.y-floor);
  }
  return lowest;
}
}
void CheckRetailRollerRoadEdge(const std::shared_ptr<const WorldDefinition>& definition,const BodyDefinition& roller) {
  // Observed S22 approach to node 13. Start just above the physical road so
  // the real hull acquires its own pitch, roll and load-bearing contacts.
  PhysicsWorld world(definition);
  SpawnRequest request;
  request.body=roller; request.mode=SpawnMode::Airborne;
  const double yaw=std::atan2(2017.67-2036.64,-2703.45+2690.12);
  request.pose={{2036.64,85.2,-2690.12},{0,std::sin(.5*yaw),0,std::cos(.5*yaw)}};
  const auto spawn=world.Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"road edge setup rejected");
  for (unsigned i=0;i<50;++i) world.Tick();
  double height=0;
  SurfaceId road=0;
  Require(world.SampleDriveSurface(2036.64,-2690.12,82,84,height,&road) && !world.IsTerrainSurface(road),
      "retail road fixture lost its raised surface");
  Require(world.Drive(spawn.body,3,0),"road traversal command rejected");
  unsigned bearing=0,falseStops=0;
  BodyState state;
  for (unsigned i=0;i<220;++i) {
    Require(world.Read(spawn.body,state),"road edge vehicle disappeared");
    if (state.pose.position.x<2031) break;
    std::array<DrumSupport,2> contacts;
    Require(world.ReadDrumSupports(spawn.body,contacts),"road support missing");
    if (std::any_of(contacts.begin(),contacts.end(),[road](const DrumSupport& s){return s.lowestId==road || s.highestId==road;})) {
      ++bearing;
      double clearance=0;
      SurfaceId blocking=0;
      Require(world.ChassisHullClearance(spawn.body,.5,roller.drum.slopeRadians,clearance,nullptr,&blocking),
          "road approach sweep rejected");
      if (blocking==road && clearance<.35) ++falseStops;
    }
    world.Tick();
  }
  std::cout<<"retail-road-edge bearing_ticks="<<bearing<<" false_stops="<<falseStops<<" final_x="<<state.pose.position.x<<'\n';
  Require(state.pose.position.x<2031 && bearing>20 && !falseStops,"driveable supporting road reported as an obstacle");
}
void CheckRetailRollerPatrol(PhysicsWorld& world,const std::shared_ptr<const WorldDefinition>& definition,UnitId id,Point3 com,
    const LegacyPeopleRoute& route,unsigned waitTicks) {
  const auto& terrain=definition->terrain;
  Require(route.nodes.size()==15 && route.previous==0 && route.next==1 && route.repeatFrom==13u,
      "unexpected S22 route topology");
  const auto read=[&]() {
    BodyState state;
    Require(world.Read(world.Find(id),state),"lost S22 vehicle");
    return state;
  };
  const auto start=read().pose.position;
  for (unsigned i=0;i<waitTicks;++i) {
    world.Tick();
    const auto p=read().pose.position;
    Require(std::hypot(std::hypot(p.x-start.x,p.z-start.z),p.y-start.y)<.02,"S22 moved before departure");
  }
  std::vector<VehiclePathPoint> points{{start,1,.8,0,true}};
  for (unsigned i=1;i<route.nodes.size();++i) {
    const auto p=route.nodes[i],prev=route.nodes[i-1];
    const double dx=p.x-prev.x,dz=p.z-prev.z,length=std::hypot(dx,dz);
    Require(length>0 && com.x==0,"invalid S22 route geometry");
    const double x=p.x-com.z*dx/length,z=p.z-com.z*dz/length;
    double floor=0;
    Require(SampleTerrainHeight(terrain,x,z,floor),"S22 point outside terrain");
    points.push_back({{x,floor+com.y,z},1,.8,0,true});
  }
  BodyDefinition profile;
  Require(world.ReadDefinition(world.Find(id),profile) && profile.motion==MotionKind::Drum,"missing S22 drum profile");
  GroundBakeSettings bake;
  bake.cellSize=.25; bake.cellHeight=.1;
  unsigned x0=~0u,z0=~0u,x1=0,z1=0;
  for (const auto& point:points) {
    const auto x=unsigned((point.center.x-definition->bounds.minimum.x)/bake.tileSize);
    const auto z=unsigned((point.center.z-definition->bounds.minimum.z)/bake.tileSize);
    x0=std::min(x0,x); x1=std::max(x1,x); z0=std::min(z0,z); z1=std::max(z1,z);
  }
  Require(x0>0 && z0>0,"S22 fixture needs one neighbouring tile on each side");
  const auto mesh=BakeGroundNavigation(definition,profile,{x0-1,z0-1,x1-x0+3,z1-z0+3},bake);
  std::vector<GroundEndpoint> endpoints;
  for (std::size_t i=0;i<points.size();++i) {
    const auto p=points[i].center;
    SpawnRequest request;
    request.body=profile; request.pose.position=p;
    request.supportMinimumY=p.y-com.y-3.5; request.supportMaximumY=p.y-com.y+3.5;
    const auto endpoint=ResolveGroundEndpoint(mesh,world,request,2,GroundEndpointUse::SurfaceTransit);
    Require(endpoint.reason==GroundReason::None,"S22 corridor endpoint node="+std::to_string(i)+" reason="+GroundReasonName(endpoint.reason));
    endpoints.push_back(endpoint);
  }
  const auto authored=points;
  points.resize(1);
  std::vector<std::optional<std::size_t>> missionNode{0};
  std::size_t repeat=0;
  const auto via=[&](Point3 p) {
    points.push_back({{p.x,p.y+com.y,p.z},.35,.8});
    missionNode.push_back(std::nullopt);
  };
  const auto leg=[&](std::size_t from,std::size_t to,bool wrap) {
    auto search=BeginGroundPath(mesh,endpoints[from],endpoints[to]);
    const GroundPathResult* path;
    do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
    if (path->status!=GroundPathStatus::Full || path->corners.size()<2) {
      std::cout<<"roller-plan from="<<from<<" to="<<to<<" start="<<endpoints[from].point.x<<','<<endpoints[from].point.z
               <<" end="<<endpoints[to].point.x<<','<<endpoints[to].point.z<<" status="<<int(path->status)
               <<" reason="<<GroundReasonName(path->reason)<<" corners="<<path->corners.size()<<'\n';
      for (const auto p:path->corners) std::cout<<"roller-plan partial x="<<p.x<<" z="<<p.z<<'\n';
      throw std::runtime_error("S22 failed to plan leg "+std::to_string(from)+" to "+std::to_string(to));
    }
    for (std::size_t i=0;i<path->corners.size();++i) {
      const auto p=path->corners[i];
      if (i==0 || i+1==path->corners.size()) {
        const auto goal=authored[i==0 ? from : to];
        Require(std::hypot(goal.center.x-p.x,goal.center.z-p.z)<=goal.radius,
            "S22 navigation anchor outside the authored goal tolerance");
        continue;
      }
      via(p);
    }
    if (!wrap) {
      if (to==*route.repeatFrom) repeat=points.size();
      points.push_back(authored[to]); missionNode.push_back(to);
    }
  };
  for (std::size_t i=1;i<authored.size();++i) leg(i-1,i,false);
  leg(authored.size()-1,*route.repeatFrom,true);
  GroundVehicleFollower follow(world,world.Find(id),points,profile.drum.speed,{1,repeat});
  const auto beginning=world.Capture();
  const auto cursor=follow.Capture();
  std::optional<WorldSnapshot> hill;
  GroundVehicleFollower::Checkpoint hillCursor;
  const auto run=[&](bool trace,std::optional<std::uint64_t> end={}) {
    unsigned lastVisits=0,noTraction=0,longestWithoutTraction=0;
    double travelled=0,low=read().pose.position.y,high=low,largestGap=0,largestHullGap=0;
    auto previous=read().pose.position;
    const auto first=world.TickNumber();
    while (world.TickNumber()-first<16000) {
      const auto target=follow.Next();
      const auto state=read();
      const auto p=state.pose.position,goal=points[target].center;
      const auto q=state.pose.rotation;
      Require(1-2*(q.x*q.x+q.z*q.z)>.6,"S22 overturned");
      const double step=std::hypot(std::hypot(p.x-previous.x,p.z-previous.z),p.y-previous.y);
      Require(step<profile.drum.speed*PhysicsWorld::TickSeconds*1.35,"S22 unbounded displacement");
      travelled+=step; previous=p; low=std::min(low,p.y); high=std::max(high,p.y);
      std::array<DrumSupport,2> supports;
      Require(world.ReadDrumSupports(world.Find(id),supports),"lost drum supports");
      noTraction=(supports[0].lowestId || supports[1].lowestId) ? 0 : noTraction+1;
      longestWithoutTraction=std::max(longestWithoutTraction,noTraction);
      if (trace && noTraction) {
        const double gap=DrumRoadGap(world,state.pose,com);
        SpawnRequest lower;
        lower.body=profile; lower.mode=SpawnMode::Airborne;
        double hullGap=1.;
        for (const double drop:{.001,.002,.005,.01,.02,.05,.1,.25}) {
          lower.pose=state.pose; lower.pose.position.y-=drop;
          if (world.CheckPlacement(lower).status==SpawnStatus::Occupied) { hullGap=drop; break; }
        }
        largestGap=std::max(largestGap,gap);
        largestHullGap=std::max(largestHullGap,hullGap);
        lower.pose=state.pose; lower.pose.position.y+=.02;
        Require(world.CheckPlacement(lower).status==SpawnStatus::Created,"S22 hull penetration outside contact allowance");
        std::cout<<"roller-no-contact tick="<<world.TickNumber()<<" node="<<target<<" gap="<<gap<<" hull_gap_bound="<<hullGap
                 <<" vy="<<state.linearVelocity.y<<" x="<<p.x<<" z="<<p.z<<'\n';
      }
      const auto status=follow.Update();
      if (trace && (follow.Next()!=target || status!=VehicleFollowStatus::Driving)) {
        std::cout<<"roller-patrol tick="<<world.TickNumber()<<" target="<<target<<" node="<<(missionNode[target] ? int(*missionNode[target]) : -1)<<" status="<<int(status)
                 <<" x="<<p.x<<" y="<<p.y<<" z="<<p.z<<" error="<<std::hypot(goal.x-p.x,goal.z-p.z)
                 <<" dy="<<p.y-goal.y<<" support="<<supports[0].lowestId<<','<<supports[1].lowestId<<'\n';
      }
      Require(status==VehicleFollowStatus::Driving,"S22 patrol stopped at node "+std::to_string(target));
      if (follow.Next()!=target) {
        Require(follow.Next()==(target+1==points.size() ? repeat : target+1) &&
            std::hypot(p.x-goal.x,p.z-goal.z)<=points[target].radius && std::abs(p.y-goal.y)<=points[target].verticalTolerance,
            "S22 advanced outside waypoint");
        for (const auto& drum:supports)
          Require(drum.lowestId && (!points[target].terrainOnly || (world.IsTerrainSurface(drum.lowestId) &&
              world.IsTerrainSurface(drum.highestId))),"S22 wrong contact layer");
        if (missionNode[target]==authored.size()-1) ++lastVisits;
      }
      if (trace && !hill && p.y>start.y+8 && missionNode[target]==10u) { hill=world.Capture(); hillCursor=follow.Capture(); }
      if (end ? world.TickNumber()==*end : lastVisits==3) {
        if (trace) {
          std::cout<<"roller-patrol travelled_m="<<travelled<<" height_range_m="<<high-low
                   <<" longest_ticks_without_drum_traction="<<longestWithoutTraction<<" largest_sampled_drum_gap="<<largestGap
                   <<" maximum_chassis_gap_bound="<<largestHullGap<<" last_visits="<<lastVisits<<'\n';
          Require(high-low>18 && largestHullGap<=.002 && largestGap<=.005 && longestWithoutTraction<=4,
              "S22 missed the hill or exceeded supported crest clearance");
        }
        return world.TickNumber();
      }
      world.Tick();
    }
    throw std::runtime_error("S22 patrol exceeded its tick budget");
  };
  const auto last=run(true);
  const auto finish=world.Capture();
  const auto endTarget=follow.Next();
  Require(hill && world.Remove(world.Find(id)) && world.Restore(*hill) && follow.Restore(hillCursor),"S22 uphill restore failed");
  run(false,last);
  Require(world.SamePhysicalState(finish) && follow.Next()==endTarget,"S22 uphill resume diverged");
  Require(world.Restore(beginning) && follow.Restore(cursor),"S22 full restore failed");
  run(false,last);
  Require(world.SamePhysicalState(finish) && follow.Next()==endTarget,"S22 full replay diverged");
  std::cout<<"retail-roller-patrol PASS route="<<route.name<<" ticks="<<last<<" nodes="<<authored.size()<<" planned_points="<<points.size()
           <<" last_visits=3 replay=exact uphill_resume=exact\n";
}
