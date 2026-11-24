#include "WheeledManeuver.h"
#include "GroundCharacterFollower.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
double Heading(Quaternion q) {
  const auto f=RotateVector(q,{0,0,1});
  return std::atan2(f.x,f.z);
}
struct WheelPose { Pose body; SurfaceId surface; };
struct ArcPrefix { WheelPose end; double distance; };
class WheelArc {
 public:
  WheelArc(const PhysicsWorld& world,BodyHandle handle,const BodyDefinition& body,bool terrainOnly)
      :world_(world),handle_(handle),terrainOnly_(terrainOnly),
       axleZ_(body.chassis.axles[body.chassis.trailingSupportAxles].attachment.z),
       radius_(body.chassis.SteeringWheelbase()/std::tan(body.chassis.steeringRadians)) {
    request_.body=body;
    request_.maximumSlopeRadians=body.chassis.slopeRadians;
  }
  double Radius() const { return radius_; }
  void UseLevelRoadEstimate(std::optional<double> floor,double initialY) {
    flatFloor_=floor;
    if (floor) rideHeight_=initialY-*floor;
  }
  // Integrate the fixed axle's horizontal arc. Exact fit samples include the end and are at most 0.5 m apart.
  std::optional<WheelPose> Advance(Pose from,double curvature,double distance,ArcPrefix* prefix=nullptr) {
    constexpr double room=.35;
    double initialRoom=0;
    const Point3 bumper{0,0,std::copysign(room,distance)};
    if (!world_.ChassisHullClearance(handle_,bumper,request_.maximumSlopeRadians,initialRoom,
        nullptr,nullptr,nullptr,&from) || initialRoom<room) return {};
    const double yaw=Heading(from.rotation);
    const auto fixed=RotateVector(from.rotation,{0,0,axleZ_});
    const auto start=from.position;
    for (double done=0;done<std::abs(distance);) {
      const double next=std::min(std::abs(distance),done+(flatFloor_ ? 1. : .5));
      const double travel=std::copysign(next,distance);
      const double heading=yaw+travel*curvature,s=std::sin(heading),c=std::cos(heading);
      // The chord expression stays accurate for an almost straight arc.
      const double halfTurn=.5*travel*curvature;
      const double chord=halfTurn==0 ? travel : travel*std::sin(halfTurn)/halfTurn;
      request_.pose={{start.x+fixed.x+chord*std::sin(yaw+halfTurn)-axleZ_*s,from.position.y,
          start.z+fixed.z+chord*std::cos(yaw+halfTurn)-axleZ_*c},{0,std::sin(.5*heading),0,std::cos(.5*heading)}};
      request_.supportMaximumY=from.position.y;
      const auto fit=Fit();
      const auto& chassis=request_.body.chassis;
      if (fit.status!=SpawnStatus::Created ||
          std::abs(fit.pose.position.y-from.position.y)>(next-done)*std::tan(chassis.slopeRadians)+chassis.suspensionMaximum ||
          (!flatFloor_ && !world_.ClearHullMotion(handle_,from,fit.pose))) return {};
      // The follower can accept a waypoint off centre by its tracking tolerance.
      // Reserve that space beside the tyres as well as the driver's stopping gap.
      double clear=0;
      if (!world_.ChassisHullClearance(handle_,bumper,chassis.slopeRadians,
          clear,nullptr,nullptr,nullptr,&fit.pose,.25) || clear<room) return {};
      const WheelPose sampled{fit.pose,fit.surface};
      if (prefix) *prefix={sampled,next};
      if (next==std::abs(distance)) return sampled;
      done=next; from=fit.pose;
    }
    return {};
  }
  VehiclePathPoint AxlePoint(const WheelPose& pose,bool forward,double curvature) const {
    const auto center=pose.body.position;
    const bool terrain=world_.IsTerrainSurface(pose.surface);
    VehiclePathPoint step{center,.25,.6,terrain ? 0 : pose.surface,terrain,
        forward ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc};
    step.arc=Guide(pose,curvature);
    step.marker=VehicleRouteMarker{step.arc->axleEnd,{0,0,-axleZ_}};
    return step;
  }
  // Both positions of the marker must lie on the same circle about the
  // turn centre. The signed angle between the two radii selects the gear.
  std::optional<VehiclePathPoint> Connect(Pose from,const VehiclePathPoint& goal) {
    const auto q=from.rotation;
    const double yaw=Heading(q),s=std::sin(yaw),c=std::cos(yaw);
    const auto endpoint=goal.CenterAt(q),p=from.position;
    const double dx=endpoint.x-p.x,dz=endpoint.z-p.z;
    const double side=c*dx-s*dz,along=s*dx+c*dz;
    const auto offset=goal.marker ? goal.marker->localOffsetToCenter : Point3{};
    const auto arm=RotateVector(q,{-offset.x,-offset.y,-offset.z-axleZ_});
    const double x=c*arm.x-s*arm.z,z=s*arm.x+c*arm.z;
    const double denominator=side*side+along*along+2*(x*side+z*along);
    if (std::abs(denominator)<1.e-8) return {};
    const double curvature=2*side/denominator;
    if (std::abs(curvature)*radius_>.65) return {};
    double travel=along;
    if (std::abs(curvature)>1.e-6) {
      const double a=x-1/curvature;
      travel=std::atan2(side*z-along*a,a*(a+side)+z*(z+along))/curvature;
    }
    if (std::abs(travel)>3*radius_ || (travel<0 && !request_.body.chassis.reverseSpeed)) return {};
    auto end=Advance(from,curvature,travel);
    double tolerance=.5*goal.radius;
    if (!end && goal.marker) {
      // A script tests an arrival disc. A bumper can clear the wall inside
      // that disc even when the arc to its mathematical centre cannot fit.
      const double setback=.8*goal.radius;
      if (std::abs(travel)<=setback) return {};
      end=Advance(from,curvature,travel-std::copysign(setback,travel));
      tolerance=goal.radius;
    }
    if (!end || (goal.requiredSurface && end->surface!=goal.requiredSurface) ||
        (goal.terrainOnly && !world_.IsTerrainSurface(end->surface))) return {};
    const auto target=goal.CenterAt(end->body.rotation);
    const auto landed=end->body.position;
    const auto y=goal.ArrivalHeight(world_.Definition()->terrain,target);
    if (!y || std::abs(*y-landed.y)>goal.verticalTolerance ||
        std::hypot(target.x-landed.x,target.z-landed.z)>tolerance) return {};
    auto result=goal;
    result.use=travel>0 ? VehiclePathUse::ForwardArc : VehiclePathUse::ReverseArc;
    result.arc=Guide(*end,curvature);
    if (!result.marker) result.marker=VehicleRouteMarker{goal.center,{}};
    return result;
  }
 private:
  SteeringArc Guide(const WheelPose& pose,double curvature) const {
    const auto p=pose.body.position,arm=RotateVector(pose.body.rotation,{0,0,axleZ_});
    return {{p.x+arm.x,p.y+arm.y,p.z+arm.z},Heading(pose.body.rotation),curvature};
  }
  PlacementResult Fit() {
    // On level ground the search can transport the observed ride height.
    // The selected path still runs the full suspension fit at every sample.
    if (flatFloor_) {
      auto pose=request_.pose;
      SurfaceId surface=0;
      double y=0;
      if (world_.SampleDriveSurface(pose.position.x,pose.position.z,*flatFloor_-.025,
          request_.supportMaximumY,y,&surface,0,terrainOnly_) && std::abs(y-*flatFloor_)<=.02) {
        pose.position.y=y+rideHeight_;
        return {SpawnStatus::Created,pose,surface};
      }
    }
    if (!world_.SelectGroundLayer(request_,terrainOnly_)) return {};
    return world_.CheckPlacement(request_);
  }
  const PhysicsWorld& world_;
  BodyHandle handle_;
  bool terrainOnly_;
  double axleZ_,radius_;
  SpawnRequest request_;
  std::optional<double> flatFloor_;
  double rideHeight_=0;
};
}

std::optional<VehiclePathPoint> FindWheeledPassingPlace(const PhysicsWorld& world,BodyHandle handle,
    const GroundObstacle& traffic,const std::vector<Point3>& course,bool forward,bool terrainOnly) {
  BodyState state;
  GroundObstacle footprint;
  BodyDefinition body;
  if (course.size()<2 || !world.Read(handle,state) || !world.ReadObstacle(handle,footprint) ||
      !world.ReadDefinition(handle,body) || body.motion!=MotionKind::Wheeled || (!forward && !body.chassis.reverseSpeed)) return {};
  WheelArc arc(world,handle,body,terrainOnly);
  double shortest=std::min(30.,2.7*arc.Radius());
  const double initial=Heading(state.pose.rotation);
  std::optional<VehiclePathPoint> result;
  for (double k:{0.,.75/arc.Radius(),-.75/arc.Radius()}) {
    Pose last=state.pose;
    for (double d=.5;d<=shortest;d+=.5) {
      auto step=arc.Advance(last,k,forward ? .5 : -.5);
      if (!step) break;
      last=step->body;
      if (!ClearPassingCourse(footprint,state.pose.position,last.position,traffic,course,Heading(last.rotation)-initial)) continue;
      result=arc.AxlePoint(*step,forward,k);
      shortest=d-.5;
      break;
    }
  }
  return result;
}

namespace {
constexpr unsigned maxExpansions=64;
constexpr unsigned actionsPerPose=7;
}

WheeledApproachSearch::WheeledApproachSearch(const PhysicsWorld& world,BodyHandle vehicle,const BodyState& state,std::size_t target)
    :target_(target) {
  nodes_.push_back({state.pose,0,0,0,0,0,0,true,false});
  if (RotateVector(state.pose.rotation,{0,1,0}).y<.9999) return;
  std::vector<WheelState> wheels;
  if (!world.ReadWheels(vehicle,wheels) || wheels.empty()) return;
  const double floor=wheels.front().contactPoint.y;
  for (const auto& w:wheels) if (!w.bearing || std::abs(w.contactPoint.y-floor)>.02) return;
  flatFloor_=floor;
}

std::optional<std::vector<VehiclePathPoint>> WheeledApproachSearch::Advance(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const VehiclePathPoint& goal,bool terrainOnly,unsigned operations) {
  const std::vector<VehiclePathPoint> exhausted;
  if (body.motion!=MotionKind::Wheeled) return exhausted;
  WheelArc exact(world,handle,body,terrainOnly);
  auto proposal=exact;
  // Copy the start before appending to the node vector.
  const auto origin=nodes_.front().pose;
  const auto target=goal.CenterAt(origin.rotation);
  if (std::hypot(target.x-origin.position.x,target.z-origin.position.z)>3*exact.Radius()) return exhausted;
  proposal.UseLevelRoadEstimate(flatFloor_,origin.position.y);
  const double stride=std::clamp(.8*body.chassis.SteeringWheelbase(),1.5,4.);
  const auto key=[&](const Node& n)->Key {
    const auto p=n.pose.position;
    constexpr int headings=64;
    const auto yaw=int(std::lround(Heading(n.pose.rotation)*headings/6.283185307179586));
    return {int(std::lround((p.x-origin.position.x)/(.25*stride))),int(std::lround((p.z-origin.position.z)/(.25*stride))),
        int(std::lround((p.y-origin.position.y)/.5)),(yaw+headings)%headings,n.surface,n.forward};
  };
  if (cheapest_.empty()) for (const auto& n:nodes_) {
    auto [best,added]=cheapest_.emplace(key(n),n.cost);
    if (!added) best->second=std::min(best->second,n.cost);
  }
  while (operations--) {
    if (action_==actionsPerPose) {
      if (expanded_==maxExpansions) return exhausted;
      double best=std::numeric_limits<double>::infinity();
      unsigned first=0;
      for (unsigned i=0;i<nodes_.size();++i) {
        auto& n=nodes_[i];
        if (!n.closed && n.rank<best) {
          if (n.cost>cheapest_.at(key(n))) n.closed=true;
          else { best=n.rank; first=i; }
        }
      }
      if (!std::isfinite(best)) return exhausted;
      current_=first;
      nodes_[first].closed=true;
      action_=0;
      ++expanded_;
    }
    const auto node=nodes_[current_];
    const auto action=action_++;
    if (!action) {
      if (!proposal.Connect(node.pose,goal)) continue;
      std::vector<unsigned> chain;
      for (auto i=current_;i;i=nodes_[i].parent) chain.push_back(i);
      std::vector<VehiclePathPoint> path;
      BodyState live;
      if (!world.Read(handle,live)) return exhausted;
      auto pose=live.pose;
      bool clear=true;
      // Recheck every selected arc against the current traffic from the actual stopped pose.
      while (!chain.empty() && clear) {
        const auto& step=nodes_[chain.back()];
        double travel=0;
        do { travel+=nodes_[chain.back()].distance; chain.pop_back(); }
        while (!chain.empty() && nodes_[chain.back()].forward==step.forward && nodes_[chain.back()].curvature==step.curvature);
        const auto end=exact.Advance(pose,step.curvature,step.forward ? travel : -travel);
        clear=bool(end);
        if (end) { pose=end->body; path.push_back(exact.AxlePoint(*end,step.forward,step.curvature)); }
      }
      if (clear) if (auto end=exact.Connect(pose,goal)) {
        path.push_back(*end);
        return path;
      }
      continue;
    }
    const bool forward=action<=3;
    if (!forward && !body.chassis.reverseSpeed) continue;
    constexpr double bends[3]{0,.55,-.55};
    const double k=bends[(action-1)%3]/exact.Radius();
    ArcPrefix prefix{};
    auto end=proposal.Advance(node.pose,k,forward ? stride : -stride,&prefix);
    if (!end && prefix.distance>=.5) end=prefix.end;
    if (!end) continue;
    const double cost=node.cost+prefix.distance+(current_ && node.forward!=forward ? stride : 0.);
    const auto to=goal.CenterAt(end->body.rotation),p=end->body.position;
    Node next{end->body,end->surface,cost,cost+std::hypot(p.x-to.x,p.z-to.z),k,prefix.distance,current_,forward,false};
    auto [record,added]=cheapest_.try_emplace(key(next),cost);
    if (!added && record->second<=cost) continue;
    record->second=cost;
    nodes_.push_back(next);
  }
  return {};
}

void WheeledApproachSearch::WriteState(archive::Writer& out) const {
  out.Count(target_); out(expanded_,current_,action_,bool(flatFloor_));
  if (flatFloor_) out(*flatFloor_);
  out.Count(nodes_.size());
  for (const auto& n:nodes_)
    out(n.pose.position,n.pose.rotation,n.surface,n.cost,n.rank,n.curvature,n.distance,n.parent,n.forward,n.closed);
}
WheeledApproachSearch WheeledApproachSearch::ReadState(archive::Reader& in,std::size_t pathSize) {
  WheeledApproachSearch search;
  search.target_=in.Count(pathSize);
  archive::Expect(search.target_>0 && search.target_<pathSize);
  in(search.expanded_,search.current_,search.action_);
  archive::Expect(search.expanded_<=maxExpansions && search.action_<=actionsPerPose);
  if (in.Scalar<bool>()) search.flatFloor_=in.Scalar<double>();
  const auto count=in.Count(1+6*search.expanded_);
  archive::Expect(count && search.current_<count);
  for (unsigned i=0;i<count;++i) {
    auto& n=search.nodes_.emplace_back();
    in(n.pose.position,n.pose.rotation,n.surface,n.cost,n.rank,n.curvature,n.distance,n.parent,n.forward,n.closed);
    archive::Expect(n.rank>=n.cost && n.cost>=0 && n.distance>=0 && n.distance<=4 &&
        (i ? n.parent<i && n.distance>0 : !n.parent && !n.distance && !n.cost));
  }
  return search;
}

}
