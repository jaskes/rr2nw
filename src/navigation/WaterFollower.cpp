#include "WaterFollower.h"
#include "NavigationArchive.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <queue>
#include <tuple>

namespace rr2nw::navigation {
namespace {
using namespace physics;
double Heading(Point3 a,Point3 b) { return std::atan2(b.x-a.x,b.z-a.z); }
double Range(Point3 a,Point3 b) { return std::hypot(b.x-a.x,b.z-a.z); }
// Sample intermediate upright headings when a hull must turn beside a bank.
template<class ClearHeading>
bool CanTurn(double from,double to,const ClearHeading& clear) {
  const double angle=std::remainder(to-from,6.283185307179586);
  const int samples=int(std::ceil(std::abs(angle)/.15));
  for (int i=1;i<=samples;++i)
    if (!clear(from+angle*i/samples)) return false;
  return true;
}
bool SearchPassage(const PhysicsWorld& world,BodyHandle unit,Point3 start,Point3 goal,double yaw,
    const BoatTrim& trim,double step,std::vector<VehiclePathPoint>& via) {
  // Search water to either side of a shoal. Edges use a swept hull, and the
  // incoming heading matters when the boat has to pivot in a narrow opening.
  const double depth=trim.target;
  struct Node { int x,z,heading,parent; double cost,yaw; bool astern; };
  std::vector<Node> nodes{{0,0,0,-1,0,yaw,false}};
  using Key=std::tuple<int,int,int>;
  std::map<Key,double> costs{{Key{0,0,0},0}};
  // The world, depth and grid remain fixed during this search. A cell can
  // be expanded at several incoming headings and still have the same hull
  // sweep for an outgoing course. Discard the answers before the next tick.
  struct CellClearance {
    std::optional<bool> toGoal;
    std::array<std::optional<bool>,16> legs;
    std::map<double,bool> headings;
  };
  std::map<std::pair<int,int>,CellClearance> clearances;
  using Entry=std::pair<double,int>;
  std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> open;
  open.emplace(Range(start,goal),0);
  const double c=std::cos(yaw),s=std::sin(yaw);
  const auto position=[&](const Node& n) {
    return Point3{start.x+(n.x*c+n.z*s)*step,start.y,start.z+(n.z*c-n.x*s)*step};
  };
  constexpr int dx[]={0,1,1,1,0,-1,-1,-1},dz[]={1,1,0,-1,-1,-1,0,1};
  while (!open.empty()) {
    const int index=open.top().second; open.pop();
    const auto current=nodes[index];
    if (current.cost>costs.at({current.x,current.z,current.heading})) continue;
    const auto p=position(current);
    const double finalYaw=Heading(p,goal);
    auto& cell=clearances[{current.x,current.z}];
    const auto clearHeading=[&](double heading) {
      auto [it,added]=cell.headings.try_emplace(heading);
      if (added) it->second=world.ClearWaterLeg(unit,p,p,heading,depth);
      return it->second;
    };
    if (!cell.toGoal.has_value()) cell.toGoal=world.ClearWaterLeg(unit,p,goal,finalYaw,depth);
    if (*cell.toGoal && CanTurn(current.yaw,finalYaw,clearHeading)) {
      for (int i=index;i>0;i=nodes[i].parent) {
        VehiclePathPoint point{position(nodes[i]),.10,.5};
        if (nodes[i].astern) point.use=VehiclePathUse::Retreat;
        via.push_back(point);
      }
      std::reverse(via.begin(),via.end());
      return true;
    }
    if (nodes.size()>=4096) continue;
    // Eight ahead courses and, if equipped, one reverse at the existing yaw.
    for (int edge=0;edge<(trim.reverseSpeed>0 ? 9 : 8);++edge) {
      const bool astern=edge==8;
      const int h=astern ? current.heading : edge;
      const int d=astern ? (h+4)%8 : h;
      const double length=step*(d%2 ? std::sqrt(2.) : 1.);
      Node n{current.x+dx[d],current.z+dz[d],h,index,current.cost+length*(astern ? 2 : 1),yaw+h*.7853981633974483,astern};
      const Key key{n.x,n.z,h};
      const auto known=costs.find(key);
      if (known!=costs.end() && n.cost>=known->second) continue;
      const auto q=position(n);
      auto& clearLeg=cell.legs[h+(astern ? 8 : 0)];
      if (!clearLeg.has_value()) clearLeg=world.ClearWaterLeg(unit,p,q,n.yaw,depth);
      if (!*clearLeg || !CanTurn(current.yaw,n.yaw,clearHeading)) continue;
      costs[key]=n.cost;
      open.emplace(n.cost+Range(q,goal),int(nodes.size()));
      nodes.push_back(n);
    }
  }
  return false;
}
// Inspect the lane needed to brake or turn before a newly occupied berth.
constexpr unsigned trafficInterval=16;
bool ClearTrafficAhead(const PhysicsWorld& world,BodyHandle unit,const BodyState& state,const VehiclePathPoint& leg,
    const BoatTrim& trim,double cruise,double depth) {
  const auto p=state.pose.position;
  const double distance=Range(p,leg.center);
  if (distance<=leg.radius) return true;
  const bool astern=leg.use==VehiclePathUse::Retreat;
  const auto velocity=state.linearVelocity;
  const double actualSpeed=std::hypot(velocity.x,velocity.z);
  const double speed=std::max(actualSpeed,astern ? trim.reverseSpeed : cruise);
  const double stopping=speed*speed/(2*trim.acceleration);
  const double response=trafficInterval*PhysicsWorld::TickSeconds+1.5707963267948966/trim.turnRate;
  const double fraction=std::min(1.,(trim.beam+stopping+speed*response)/distance);
  const Point3 ahead{p.x+fraction*(leg.center.x-p.x),p.y,p.z+fraction*(leg.center.z-p.z)};
  const double yaw=Heading(p,leg.center)+(astern ? 3.141592653589793 : 0.);
  if (!world.ClearWaterLeg(unit,p,ahead,yaw,depth)) return false;
  // The bow and stern sweep through intermediate headings while the boat
  // is still drifting. Leave room to brake along its measured velocity.
  const double driftTime=trafficInterval*PhysicsWorld::TickSeconds+actualSpeed/(2*trim.acceleration);
  const Point3 drift{p.x+velocity.x*driftTime,p.y,p.z+velocity.z*driftTime};
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  return CanTurn(std::atan2(forward.x,forward.z),yaw,
      [&](double h){return world.ClearWaterLeg(unit,p,drift,h,depth);});
}
bool PlanPassage(const PhysicsWorld& world,BodyHandle unit,const BodyState& state,const VehiclePathPoint& destination,
    double cruise,double yaw,const BoatTrim& trim,std::vector<VehiclePathPoint>& via,double& depth) {
  const auto start=state.pose.position,goal=destination.center;
  const double course=Heading(start,goal);
  const auto changeDepth=[&](double target) {
    return target==trim.target || world.ClearWaterLeg(unit,start,start,yaw,trim.target,target);
  };
  for (double candidate=0;candidate<=trim.maximum;candidate+=.5) {
    if (changeDepth(candidate) && world.ClearWaterLeg(unit,start,goal,course,candidate) &&
        (!candidate || world.ClearWaterLeg(unit,start,goal,course,candidate-.2)) &&
        CanTurn(yaw,course,[&](double heading){return world.ClearWaterLeg(unit,start,start,heading,candidate);})) {
      depth=candidate;
      return true;
    }
  }
  depth=trim.target;
  // A distant vessel can vacate its berth before we get there. Check the
  // entire channel against the level and all traffic within manoeuvring range.
  // The same local traffic sweep continues as we sail down the channel.
  const auto clearApproach=[&](double atDepth) {
    return ClearTrafficAhead(world,unit,state,destination,trim,cruise,atDepth) &&
        world.ClearWaterLeg(unit,start,goal,course,atDepth,{},WaterObstacles::LevelOnly);
  };
  if (destination.use!=VehiclePathUse::Retreat && Range(start,goal)>destination.radius && clearApproach(depth) &&
      (!depth || clearApproach(std::max(0.,depth-.2))) &&
      CanTurn(yaw,course,[&](double heading){return world.ClearWaterLeg(unit,start,start,heading,depth);}))
    return true;
  const double local=std::clamp(trim.beam*.75,2.,8.);
  // On a long river leg, start with long swept edges. The short helm grid
  // remains available for narrow channels and confined departures.
  for (double step=std::min(64.,Range(start,goal)/24);step>=2*local;step*=.5)
    if (SearchPassage(world,unit,start,goal,yaw,trim,step,via)) return true;
  return SearchPassage(world,unit,start,goal,yaw,trim,local,via);
}
bool GiveWayAtCrossing(const PhysicsWorld& world,BodyHandle unit,Point3 p,const VehiclePathPoint& leg,
    const BoatTrim& trim,double cruise) {
  const double distance=Range(p,leg.center);
  const double speed=leg.use==VehiclePathUse::Retreat ? trim.reverseSpeed : cruise;
  if (distance<=leg.radius || speed<=0) return false;
  const double fx=(leg.center.x-p.x)/distance,fz=(leg.center.z-p.z)/distance;
  // Allow time to brake, then to turn clear. A crossing ship coming from
  // starboard keeps its course. The intended course also applies while waiting at rest.
  constexpr double movingSpeed=.3;
  const double response=speed/trim.acceleration+1.5707963267948966/trim.turnRate+trafficInterval*PhysicsWorld::TickSeconds;
  const double horizon=std::min(distance/speed,response+trim.beam/movingSpeed);
  for (const auto& other:world.BoatEncounters(unit,{fx*speed,0,fz*speed},horizon,.1*trim.beam)) {
    const double v=std::hypot(other.velocity.x,other.velocity.z);
    if (v>=movingSpeed && other.velocity.x*fz-other.velocity.z*fx<-.4*v &&
        other.seconds<=response+trim.beam/v) return true;
  }
  return false;
}
std::optional<VehiclePathPoint> StarboardPass(const PhysicsWorld& world,BodyHandle unit,const BodyState& state,
    const VehiclePathPoint& goal,const BoatTrim& trim,double speed,double depth) {
  const auto p=state.pose.position;
  const double distance=Range(p,goal.center);
  if (distance<=goal.radius || goal.use==VehiclePathUse::Retreat) return {};
  const double dx=(goal.center.x-p.x)/distance,dz=(goal.center.z-p.z)/distance;
  const double response=speed/trim.acceleration+1.5707963267948966/trim.turnRate;
  const double horizon=std::min(distance/speed,response+2*trim.beam/speed);
  std::optional<BoatEncounter> oncoming;
  for (const auto& other:world.BoatEncounters(unit,{dx*speed,0,dz*speed},horizon,0)) {
    const double opposing=-(other.velocity.x*dx+other.velocity.z*dz);
    const double transverse=other.velocity.x*dz-other.velocity.z*dx;
    if (opposing>=.3 && std::abs(transverse)<=.4*opposing && (!oncoming || other.seconds<oncoming->seconds))
      oncoming=other;
  }
  if (!oncoming) return {};
  GroundObstacle hull;
  BoatTrim other;
  if (!world.ReadObstacle(unit,hull) || !world.ReadBoatTrim(world.Find(oncoming->unit),other)) return {};
  double bow=0;
  for (const auto& corner:hull.base) bow=std::max(bow,(corner.x-p.x)*dx+(corner.z-p.z)*dz);
  const double tolerance=std::min(.5,goal.radius);
  const double offset=.5*(trim.beam+other.beam)+tolerance;
  const double ahead=std::min(distance,oncoming->seconds*speed+bow);
  if (ahead<=offset || distance-ahead<=goal.radius) return {};
  // A third boat can accelerate into this space even if it is currently waiting.
  // Keep the ordinary crossing pilot in charge when an independent pass cannot fit.
  if (!world.ClearBoatPassingArea(unit,oncoming->unit,std::hypot(ahead,offset)+bow,ahead/speed+response)) return {};
  const Point3 target{p.x+dx*ahead+dz*offset,p.y,p.z+dz*ahead-dx*offset};
  const double yaw=Heading(p,target),rejoin=Heading(target,goal.center);
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const auto clear=[&](double atDepth) {
    return CanTurn(std::atan2(forward.x,forward.z),yaw,[&](double h){return world.ClearWaterLeg(unit,p,p,h,atDepth);}) &&
        world.ClearWaterLeg(unit,p,target,yaw,atDepth) &&
        CanTurn(yaw,rejoin,[&](double h){return world.ClearWaterLeg(unit,target,target,h,atDepth,{},WaterObstacles::LevelOnly);}) &&
        world.ClearWaterLeg(unit,target,goal.center,rejoin,atDepth,{},WaterObstacles::LevelOnly);
  };
  if (!clear(depth) || (depth>0 && !clear(std::max(0.,depth-.2)))) return {};
  return VehiclePathPoint{target,tolerance,goal.verticalTolerance};
}
VehicleFollowStatus SailTo(physics::PhysicsWorld& world,physics::BodyHandle handle,
    const VehiclePathPoint& goal,double cruiseSpeed) {
  physics::BodyState state;
  if (!world.Read(handle,state)) return VehicleFollowStatus::Invalid;
  const auto p=state.pose.position;
  const auto atHeading=goal.CenterAt(state.pose.rotation);
  const bool reached=std::hypot(atHeading.x-p.x,atHeading.z-p.z)<=goal.radius;
  const double dx=goal.center.x-p.x,dz=goal.center.z-p.z;
  const double distance=std::hypot(dx,dz);
  const auto forward=physics::RotateVector(state.pose.rotation,{0,0,1});
  const double gear=goal.use==VehiclePathUse::Retreat ? -1. : 1.;
  double error=std::atan2(gear*(forward.z*dx-forward.x*dz),gear*(forward.x*dx+forward.z*dz));
  // Turns were checked at the waypoint. Align there before feeding thrust.
  double speed=gear*std::min(cruiseSpeed,distance)*std::clamp(1.-10*std::abs(error),0.,1.);
  // A marker aft of the mass centre describes a circle when the ship turns.
  // Sail to the fixed centre of the authored arrival pose; turn there if the
  // stern has yet to cross the marker. Steering at the stern itself can orbit it.
  if (goal.marker && distance<goal.radius*.5) {
    const auto marker=goal.marker->position;
    const double ax=atHeading.x-marker.x,az=atHeading.z-marker.z;
    const double bx=goal.center.x-marker.x,bz=goal.center.z-marker.z;
    error=std::atan2(az*bx-ax*bz,ax*bx+az*bz);
    speed=0;
  }
  if (reached) speed=0;
  if (!world.Drive(handle,speed,reached ? 0 : std::clamp(error*2,-1.,1.))) return VehicleFollowStatus::Invalid;
  return reached ? VehicleFollowStatus::Arrived : VehicleFollowStatus::Driving;
}
} // namespace
void WaterFollower::WriteState(physics::archive::Writer& out) const {
  out(bool(goal_));
  if (goal_) out(*goal_);
  WritePath(out,waypoints_);
  out.Count(next_);
  out(depth_);
}
WaterFollower WaterFollower::ReadState(physics::archive::Reader& in,const physics::BoatTrim& trim) {
  WaterFollower result;
  if (in.Scalar<bool>()) result.goal_=in.Scalar<physics::Point3>();
  result.waypoints_=ReadPath(in);
  result.next_=in.Count(result.waypoints_.size());
  in(result.depth_);
  physics::archive::Expect(result.depth_>=0 && result.depth_<=trim.maximum);
  return result;
}
VehicleFollowStatus WaterFollower::Update(physics::PhysicsWorld& world,physics::BodyHandle unit,
    const VehiclePathPoint& goal,double speed) {
  physics::BodyState state;
  physics::BoatTrim trim;
  if (!std::isfinite(speed) || speed<=0 || !std::isfinite(goal.center.x) || !std::isfinite(goal.center.z) ||
      !std::isfinite(goal.radius) || goal.radius<=0 || !world.Read(unit,state) || !world.ReadBoatTrim(unit,trim))
    return VehicleFollowStatus::Invalid;
  // Stagger checks by ship on the simulation clock, including after a load.
  if (goal_ && goal_->x==goal.center.x && goal_->z==goal.center.z && std::abs(trim.immersion-depth_)<=.10) {
    const bool checkTraffic=(world.TickNumber()+unit.unit)%trafficInterval==0;
    if (checkTraffic && next_==waypoints_.size()) {
      if (const auto pass=StarboardPass(world,unit,state,goal,trim,speed,depth_)) {
        waypoints_.assign(1,*pass);
        next_=0;
      }
    }
    const auto& leg=next_<waypoints_.size() ? waypoints_[next_] : goal;
    if (GiveWayAtCrossing(world,unit,state.pose.position,leg,trim,speed))
      return world.Drive(unit,0,0) ? VehicleFollowStatus::Driving : VehicleFollowStatus::Invalid;
    if (checkTraffic && !ClearTrafficAhead(world,unit,state,leg,trim,speed,depth_))
      goal_.reset();
  }
  if (!goal_ || goal_->x!=goal.center.x || goal_->z!=goal.center.z) {
    const auto forward=physics::RotateVector(state.pose.rotation,{0,0,1});
    waypoints_.clear(); next_=0;
    if (!PlanPassage(world,unit,state,goal,speed,std::atan2(forward.x,forward.z),trim,waypoints_,depth_)) {
      world.Drive(unit,0,0);
      return VehicleFollowStatus::Stalled;
    }
    if (!world.SetBoatImmersion(unit,depth_)) return VehicleFollowStatus::Invalid;
    goal_=goal.center;
  }
  if (trim.maximum>0 && std::abs(trim.immersion-depth_)>.10) {
    world.Drive(unit,0,0);
    return VehicleFollowStatus::Driving;
  }
  if (next_<waypoints_.size()) {
    const auto& point=waypoints_[next_];
    const auto status=SailTo(world,unit,point,point.use==VehiclePathUse::Retreat ? trim.reverseSpeed : speed);
    if (status==VehicleFollowStatus::Arrived) ++next_;
    return status==VehicleFollowStatus::Invalid ? status : VehicleFollowStatus::Driving;
  }
  const auto status=SailTo(world,unit,goal,speed);
  if (status==VehicleFollowStatus::Arrived) goal_.reset();
  return status;
}
}
