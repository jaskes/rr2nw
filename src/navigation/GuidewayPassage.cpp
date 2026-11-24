#include "GuidewayPassage.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double pi=3.14159265358979323846;
constexpr double degrees=pi/180;
constexpr double clearance=.01;
double Distance(Point3 a,Point3 b) { return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z); }
double Heading(Point3 forward) { return std::atan2(forward.x,forward.z); }
double Pitch(Point3 forward) { return std::atan2(forward.y,std::hypot(forward.x,forward.z)); }
}
Quaternion GuidewayAttitude(double heading,double pitch) {
  const double s=std::sin(.5*heading),c=std::cos(.5*heading);
  const double x=std::sin(-.5*pitch),w=std::cos(.5*pitch);
  return {c*x,s*w,-s*x,c*w};
}
GuidewayPassage::GuidewayPassage(Pose end,Point3 start,double diagonal,bool outbound):outbound_(outbound) {
  const auto axis=RotateVector(end.rotation,{0,0,1});
  nodes_.push_back({end,0,Heading(axis),Pitch(axis)});
  const auto p=end.position;
  const double along=(start.x-p.x)*axis.x+(start.z-p.z)*axis.z;
  spacing_=std::copysign(std::clamp(diagonal/13.,.5,2.),along);
  radius_=.5*diagonal;
}
bool GuidewayPassage::Connect(const PhysicsWorld& world,BodyHandle unit,Pose start,unsigned node,
    std::vector<Pose>& path) const {
  const Pose origin=start;
  const auto& entry=nodes_[node];
  std::vector<Pose> prefix;
  const auto clear=[&](Pose a,Pose b,double margin) {
    return outbound_ ? world.ClearHoverMotion(unit,b,a,margin) : world.ClearHoverMotion(unit,a,b,margin);
  };
  if (clear(start,entry.pose,clearance)) prefix.push_back(entry.pose);
  else {
    // Change heading and grade progressively when withdrawing a long nose
    // from a throat. Each subsegment is checked with its full 3-D attitude.
    const auto forward=RotateVector(start.rotation,{0,0,1});
    const double yaw=Heading(forward),pitch=Pitch(forward);
    const double dyaw=std::remainder(entry.yaw-yaw,2*pi),dpitch=entry.pitch-pitch;
    const auto a=start.position,b=entry.pose.position;
    const double steps=std::ceil(std::max(Distance(a,b)/2.,std::hypot(dyaw,dpitch)/.12));
    if (steps>32 || steps<1) return false;
    for (unsigned i=1;i<=unsigned(steps);++i) {
      const double f=i/steps;
      const Pose next{{a.x+f*(b.x-a.x),a.y+f*(b.y-a.y),a.z+f*(b.z-a.z)},GuidewayAttitude(yaw+f*dyaw,pitch+f*dpitch)};
      if (!clear(start,next,clearance)) return false;
      prefix.push_back(next); start=next;
    }
  }
  while (node) {
    node=nodes_[node].parent;
    prefix.push_back(nodes_[node].pose);
  }
  // Every pose left in the list is a required stop. Skip interior samples
  // when a single sweep has room for tracking error along the shortcut.
  start=origin;
  path.clear();
  for (std::size_t first=0;first<prefix.size();) {
    std::size_t next=prefix.size()-1;
    while (next>first && !clear(start,prefix[next],2*clearance)) --next;
    start=prefix[next];
    path.push_back(start);
    first=next+1;
  }
  if (outbound_) {
    path.pop_back(); // The anchor is the initial physical pose.
    std::reverse(path.begin(),path.end());
    path.push_back(origin);
  }
  return true;
}
GuidewayPassage::Result GuidewayPassage::Advance(const PhysicsWorld& world,BodyHandle unit,Pose start,
    std::vector<Pose>& path) {
  constexpr double grades[]={0,3,6,9,12,15,18,-3,-6};
  constexpr double turns[]={0,-3,3,-6,6};
  constexpr double heights[]={0,-.3,.3,-.6,.6};
  constexpr double sides[]={0,-.24,.24};
  constexpr unsigned samples=std::size(grades)*std::size(turns)*std::size(heights)*std::size(sides);
  static_assert(samples==samplesPerLayer);
  const auto root=nodes_.front();
  for (unsigned budget=0;budget<48;++budget) {
    if (sample_==samples) {
      if (nodes_.size()==last_ || ++layer_>layers) return Result::Exhausted;
      first_=last_; last_=unsigned(nodes_.size()); sample_=0;
    }
    unsigned n=sample_++;
    const double side=sides[n%std::size(sides)]; n/=std::size(sides);
    const double height=heights[n%std::size(heights)]; n/=std::size(heights);
    const double yaw=root.yaw+turns[n%std::size(turns)]*degrees; n/=std::size(turns);
    const double pitch=root.pitch+grades[n]*degrees*(root.pitch<0 ? -1 : 1);
    if (std::abs(pitch)>pi/3) continue;
    const double s=layer_*spacing_,sn=std::sin(yaw),cs=std::cos(yaw);
    const auto p=root.pose.position;
    const Pose candidate{{p.x+s*sn+side*cs,p.y+s*std::tan(pitch)+height,p.z+s*cs-side*sn},GuidewayAttitude(yaw,pitch)};
    if (!world.ClearHoverMotion(unit,candidate,candidate,clearance)) continue;
    // Keep the nearest four predecessors by translation and hull tip motion.
    std::array<std::pair<double,unsigned>,4> nearest;
    nearest.fill({1.e30,0});
    for (unsigned i=first_;i<last_;++i) {
      const auto& prior=nodes_[i];
      const double cost=Distance(candidate.position,prior.pose.position)+radius_*std::hypot(yaw-prior.yaw,pitch-prior.pitch);
      const auto slot=std::lower_bound(nearest.begin(),nearest.end(),std::pair<double,unsigned>{cost,i});
      if (slot==nearest.end()) continue;
      std::move_backward(slot,nearest.end()-1,nearest.end());
      *slot={cost,i};
    }
    for (const auto& [cost,index]:nearest) {
      if (cost==1.e30) break;
      const auto& prior=nodes_[index].pose;
      // A vehicle may already be closer than the tracking margin to its
      // starting frame. Its outgoing sweep must still clear the real hull.
      const double margin=outbound_ && index==0 ? 0 : clearance;
      if (!(outbound_ ? world.ClearHoverMotion(unit,prior,candidate,margin) :
          world.ClearHoverMotion(unit,candidate,prior,margin))) continue;
      const auto node=unsigned(nodes_.size());
      nodes_.push_back({candidate,index,yaw,pitch});
      if (std::abs(s)>=.5*radius_ && Connect(world,unit,start,node,path)) return Result::Connected;
      break;
    }
  }
  return Result::Searching;
}
}
