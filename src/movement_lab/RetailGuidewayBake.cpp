#include "RetailGuidewayBake.h"
#include "GuidewayPassage.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double pi=3.14159265358979323846,degree=pi/180;
struct Sample {
  Point3 p;
  double yaw,pitch,bank=0;
  Pose Native() const {
    const auto q=GuidewayAttitude(yaw,pitch);
    if (!bank) return {p,q};
    const double s=std::sin(.5*bank),c=std::cos(.5*bank);
    return {p,{q.x*c+q.y*s,q.y*c-q.x*s,q.w*s+q.z*c,q.w*c-q.z*s}};
  }
};
Sample SampleFrom(Pose pose) {
  const auto axis=RotateVector(pose.rotation,{0,0,1});
  Sample result{pose.position,std::atan2(axis.x,axis.z),std::atan2(axis.y,std::hypot(axis.x,axis.z))};
  const auto right=RotateVector(pose.rotation,{1,0,0});
  const auto neutralRight=RotateVector(result.Native().rotation,{1,0,0});
  const auto neutralUp=RotateVector(result.Native().rotation,{0,1,0});
  const auto dot=[](Point3 a,Point3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
  result.bank=std::atan2(dot(right,neutralUp),dot(right,neutralRight));
  if (std::abs(result.bank)<.001) result.bank=0;
  return result;
}
double Distance(Point3 a,Point3 b) { return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z); }
double Cost(const Sample& a,const Sample& b,double radius) {
  const double turn=std::hypot(std::remainder(a.yaw-b.yaw,2*pi),a.pitch-b.pitch);
  return Distance(a.p,b.p)+radius*(a.bank==b.bank ? turn : std::hypot(turn,a.bank-b.bank));
}
bool Different(const std::vector<Sample>& set,const Sample& q,double radius,double gap) {
  return std::none_of(set.begin(),set.end(),[&](const Sample& other){return Cost(other,q,radius)<gap;});
}
Sample Axial(Sample pose,double run) {
  const auto axis=RotateVector(pose.Native().rotation,{0,0,1});
  pose.p={pose.p.x+run*axis.x,pose.p.y+run*axis.y,pose.p.z+run*axis.z};
  return pose;
}

class PassageSearch {
public:
  PassageSearch(const PhysicsWorld& world,const BodyHandle& unit,Pose start,double radius,const GuidewayDriveTest& drive)
      :world_(world),unit_(unit),start_(start),radius_(radius),origin_(SampleFrom(start)),drive_(drive) {}
  bool Run(Point3 marker,Point3 offset,const std::vector<Pose>& withdrawal,const std::vector<Pose>& knownPassage) {
    const auto direct=[&](Quaternion rotation) {
      const auto com=RotateVector(rotation,offset);
      const Pose stop{{marker.x+com.x,marker.y+com.y,marker.z+com.z},rotation};
      return world_.ClearHoverMotion(unit_,start_,stop,.008) && drive_({stop});
    };
    const auto p=start_.position;
    const double dx=marker.x-p.x,dz=marker.z-p.z;
    const double yaw=std::atan2(dx,dz),pitch=std::atan2(marker.y+offset.y-p.y,std::hypot(dx,dz));
    if (direct(start_.rotation) || direct(GuidewayAttitude(yaw,pitch)) || direct(GuidewayAttitude(yaw+pi,-pitch))) return true;
    MakeDepartures(marker);
    // Reverse the previous leg only as far as the native hull can travel.
    // This supplies real exits from frames that are too narrow for a turn.
    std::vector<Pose> prefix;
    auto from=start_;
    for (const auto& stop:withdrawal) {
      if (!world_.ClearHoverMotion(unit_,from,stop,.002)) break;
      prefix.push_back(stop);
      withdrawalIndices_.push_back(unsigned(departures_.size()));
      departures_.push_back({SampleFrom(stop),prefix});
      from=stop;
    }
    if (!knownPassage.empty()) {
      std::vector<Sample> suffix;
      for (auto it=knownPassage.rbegin();it!=knownPassage.rend();++it) {
        suffix.insert(suffix.begin(),SampleFrom(*it));
        if (Connect(suffix,true)) return true;
      }
    }
    std::vector<Sample> arrivals;
    SampleArrivals(arrivals,marker,offset,0);
    // A tilted track may require a small bank to clear an octagonal frame.
    if (arrivals.empty()) for (int bank:{-3,3,-6,6,-9,9,-12,12}) {
      SampleArrivals(arrivals,marker,offset,bank);
      if (bank>0 && !arrivals.empty()) break;
    }
    std::stable_sort(arrivals.begin(),arrivals.end(),[&](const Sample& a,const Sample& b){
      return Cost(origin_,a,radius_)<Cost(origin_,b,radius_);
    });
    std::vector<Sample> goals;
    for (const auto& q:arrivals) {
      if (Different(goals,q,radius_,.1*radius_)) goals.push_back(q);
      if (goals.size()==32) break;
    }
    for (const auto& goal:goals) if (Connect({goal},true)) return true;
    if (goals.empty()) return false;
    // Enter parallel to the final frame. At an open end the train can first
    // turn on the spot instead of rotating while sliding through the doorway.
    for (const auto& goal:goals) for (double span:{.25,.5,1.,1.5,2.}) for (int sign:{-1,1}) {
      const auto axial=Axial(goal,sign*span*radius_);
      for (double lift:{0.,-.04,.04,-.12,.12}) {
        auto entrance=axial;
        entrance.p.y+=lift*radius_;
        if (world_.ClearHoverMotion(unit_,entrance.Native(),goal.Native(),.004) && Connect({entrance,goal},true))
          return true;
      }
    }
    // If the start is in a frame, grow swept departure paths on both sides.
    // One-sided expansion can never reach a train that first has to back out.
    if (!world_.ClearHoverLeg(unit_,start_.position,start_.position)) {
      for (int side:{1,-1}) Expand(origin_,goals.front(),side,true);
      for (const auto& goal:goals) if (Connect({goal})) return true;
    }
    for (int side:{1,-1}) for (const auto& goal:goals) if (Expand(goal,origin_,side,false)) return true;
    return false;
  }

private:
  struct Node { Sample pose; unsigned parent; };
  struct Departure { Sample pose; std::vector<Pose> stops; };
  const PhysicsWorld& world_;
  const BodyHandle& unit_;
  Pose start_;
  double radius_;
  Sample origin_;
  std::vector<Departure> departures_;
  std::vector<unsigned> withdrawalIndices_;
  const GuidewayDriveTest& drive_;

  void SampleArrivals(std::vector<Sample>& arrivals,Point3 marker,Point3 offset,int bank) const {
    for (double ring:{0.,.45,.525}) for (int h=-180;h<180;h+=3) for (int t=-45;t<=45;t+=3) {
      Sample q{{},h*degree,t*degree,bank*degree};
      const auto rotation=q.Native().rotation;
      const auto com=RotateVector(rotation,offset);
      const auto add=[&](double x,double y,double z) {
        q.p={marker.x+com.x+x,marker.y+com.y+y,marker.z+com.z+z};
        const Pose pose{q.p,rotation};
        if (world_.ClearHoverMotion(unit_,pose,pose,.01)) arrivals.push_back(q);
      };
      for (int angle=0;angle<(ring ? 360 : 1);angle+=45) {
        const double side=ring*std::cos(angle*degree);
        add(side*std::cos(q.yaw),ring*std::sin(angle*degree),-side*std::sin(q.yaw));
      }
      if (ring && bank) for (int sign:{-1,1}) add(sign*ring*std::sin(q.yaw),0,sign*ring*std::cos(q.yaw));
    }
  }
  bool NewDeparture(const Sample& pose,double spacing) const {
    return std::none_of(departures_.begin(),departures_.end(),[&](const Departure& other) {
      return Cost(other.pose,pose,radius_)<spacing;
    });
  }
  void MakeDepartures(Point3 target) {
    departures_.push_back({origin_,{}});
    const auto add=[&](Sample q) {
      if (NewDeparture(q,.16*radius_) && world_.ClearHoverMotion(unit_,start_,q.Native(),.004))
        departures_.push_back({q,{q.Native()}});
    };
    for (double fraction:{.25,.5,.75,1.}) for (int sign:{-1,1}) add(Axial(origin_,sign*2*radius_*fraction));
    const auto p=start_.position;
    const double dx=target.x-p.x,dz=target.z-p.z,span=std::hypot(dx,dz);
    if (span<.01) return;
    for (double f:{.25,.5,.65,.8,.9}) for (double lateral:{0.,-.15,.15,-.30,.30})
      for (double height:{0.,-.075,.075,.15}) for (double turn:{0.,-.5,.5}) {
        const double side=radius_*lateral;
        add({{p.x+f*dx+side*dz/span,p.y+f*(target.y-p.y)+height*radius_,p.z+f*dz-side*dx/span},
            origin_.yaw+turn,origin_.pitch,origin_.bank});
      }
  }
  // Check a cross-connection from the start frame to the mouth of the
  // destination frame. Tail entries are already swept in travel order.
  bool Connect(const std::vector<Sample>& tail,bool allowPivot=false) {
    const auto& tip=tail.front();
    std::array<std::pair<double,unsigned>,12> nearest;
    nearest.fill({std::numeric_limits<double>::infinity(),0});
    for (unsigned i=0;i<departures_.size();++i) {
      const auto score=std::make_pair(Cost(departures_[i].pose,tip,radius_),i);
      const auto slot=std::lower_bound(nearest.begin(),nearest.end(),score);
      if (slot!=nearest.end()) { std::move_backward(slot,nearest.end()-1,nearest.end()); *slot=score; }
    }
    std::vector<unsigned> origins;
    for (const auto& [cost,i]:nearest) {
      if (!std::isfinite(cost)) break;
      origins.push_back(i);
    }
    for (auto i:withdrawalIndices_)
      if (std::find(origins.begin(),origins.end(),i)==origins.end()) origins.push_back(i);
    for (const auto i:origins) {
      const auto here=i ? departures_[i].stops.back() : start_;
      std::optional<Pose> pivot;
      const auto there=tip.Native();
      if (!world_.ClearHoverMotion(unit_,here,there,.008)) {
        if (!allowPivot) continue;
        const Pose aligned{here.position,there.rotation},unturned{there.position,here.rotation};
        const auto clear=[&](const Pose& mid) {
          return world_.ClearHoverMotion(unit_,here,mid,.008) && world_.ClearHoverMotion(unit_,mid,there,.008);
        };
        if (clear(aligned)) pivot=aligned;
        else if (clear(unturned)) pivot=unturned;
        else continue;
      }
      std::vector<Pose> stops=departures_[i].stops;
      if (pivot) stops.push_back(*pivot);
      for (const auto& step:tail) stops.push_back(step.Native());
      auto from=start_;
      std::vector<Pose> result;
      for (std::size_t first=0;first<stops.size();) {
        auto last=stops.size()-1;
        while (last>first && !world_.ClearHoverMotion(unit_,from,stops[last],.012)) --last;
        from=stops[last]; result.push_back(from); first=last+1;
      }
      if (drive_(result)) return true;
    }
    return false;
  }
  // Keep spatially different predecessors. A thin gate often admits both
  // a high and a low nose, but only one stance also clears the ground ahead.
  std::vector<unsigned> Frontier(const std::vector<Node>& nodes,std::vector<unsigned> next) const {
    constexpr unsigned limit=40;
    if (next.size()<=limit) return next;
    std::vector<unsigned> keep{next[next.size()/2]};
    std::vector<double> nearest(next.size(),std::numeric_limits<double>::infinity());
    while (keep.size()<limit) {
      for (std::size_t i=0;i<next.size();++i)
        nearest[i]=std::min(nearest[i],Cost(nodes[next[i]].pose,nodes[keep.back()].pose,radius_));
      const auto farthest=std::max_element(nearest.begin(),nearest.end());
      if (*farthest==0) break;
      keep.push_back(next[farthest-nearest.begin()]);
    }
    return keep;
  }
  bool Expand(const Sample& goal,const Sample& toward,int side,bool outbound) {
    const double sn=std::sin(goal.yaw),cs=std::cos(goal.yaw);
    const double along=(toward.p.x-goal.p.x)*sn+(toward.p.z-goal.p.z)*cs;
    const double step=side*std::copysign(std::clamp(radius_*.1,.5,2.),along);
    std::vector<Node> nodes{{goal,0}};
    std::vector<unsigned> front{0};
    for (unsigned depth=1;depth<=20 && !front.empty();++depth) {
      std::map<std::array<int,5>,unsigned> tried;
      std::vector<unsigned> next;
      for (const auto parent:front) {
        const auto p=nodes[parent].pose;
        for (double slide:{0.,-.2,.2}) for (double rise:{0.,-.24,.24})
          for (double turn:{0.,-2.,2.}) for (double grade:{0.,-3.,3.}) {
            const double lateral=step*std::tan(p.yaw-goal.yaw)+slide*std::abs(step);
            const Sample q{{p.p.x+step*sn+lateral*cs,p.p.y+step*std::tan(p.pitch)+rise*std::abs(step),
                p.p.z+step*cs-lateral*sn},p.yaw+turn*degree,p.pitch+grade*degree,p.bank};
            if (std::abs(q.yaw-goal.yaw)>.7 || std::abs(q.pitch)>.9) continue;
            const auto bin=[](double value,double size){return int(std::round(value/size));};
            const double cell=.15*std::abs(step);
            const std::array<int,5> key{bin(q.p.x-goal.p.x,cell),bin(q.p.y-goal.p.y,cell),
                bin(q.p.z-goal.p.z,cell),bin(q.yaw-goal.yaw,.033),bin(q.pitch,.04)};
            auto& attempts=tried[key];
            if (attempts>=2) continue;
            ++attempts;
            if (!(outbound ? world_.ClearHoverMotion(unit_,p.Native(),q.Native(),.004) :
                world_.ClearHoverMotion(unit_,q.Native(),p.Native(),.004))) continue;
            attempts=2;
            next.push_back(unsigned(nodes.size()));
            nodes.push_back({q,parent});
          }
      }
      front=Frontier(nodes,std::move(next));
      if (depth<2) continue;
      for (const auto tip:front) {
        if (outbound && !NewDeparture(nodes[tip].pose,.18*radius_)) continue;
        std::vector<Sample> tail;
        auto i=tip;
        while (i) { tail.push_back(nodes[i].pose); i=nodes[i].parent; }
        tail.push_back(goal);
        if (outbound) {
          Departure departure{nodes[tip].pose,{}};
          for (auto n=tail.rbegin()+1;n!=tail.rend();++n) departure.stops.push_back(n->Native());
          departures_.push_back(std::move(departure));
        } else if (Connect(tail)) return true;
      }
    }
    return false;
  }
};
}

bool PlanGuidewayRecording(const PhysicsWorld& world,const BodyHandle& unit,Pose start,Point3 marker,Point3 offset,
    const GuidewayDriveTest& drive,const std::vector<Pose>& withdrawal,const std::vector<Pose>& knownPassage) {
  GroundObstacle box;
  if (!world.ReadObstacle(unit,box)) return false;
  const double radius=.5*std::hypot(box.base[2].x-box.base[0].x,box.base[2].z-box.base[0].z);
  return radius>=.1 && PassageSearch(world,unit,start,radius,drive).Run(marker,offset,withdrawal,knownPassage);
}
}
