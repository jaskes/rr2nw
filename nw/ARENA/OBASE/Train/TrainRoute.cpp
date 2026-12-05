#include "TrainRoute.h"
#include <algorithm>
#include <cmath>
#include <utility>

bool TrainRoute::Load(const IRouteObject& route) {
  const int count=route.GetNodeCnt();
  if (count<2) return false;
  std::vector<Node> nodes;
  nodes.reserve(count);
  double length=0;
  for (int i=0;i<count;++i) {
    const auto p=route.GetNode(i);
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    if (!nodes.empty()) length+=Abs(p-nodes.back().position);
    nodes.push_back({p,length});
  }
  if (!(length>0)) return false;
  length+=Abs(nodes.back().position-nodes.front().position);
  if (!std::isfinite(length)) return false;
  nodes_=std::move(nodes);
  length_=length;
  return true;
}

double TrainRoute::Start(double fraction) const {
  if (nodes_.empty() || !std::isfinite(fraction)) return 0;
  return std::max(0.,std::min(.999,fraction))*nodes_.back().distance;
}

TrainRoute::Sample TrainRoute::At(double distance) const {
  if (nodes_.empty() || !std::isfinite(distance)) return {{0,0,0},{0,0,0},-1};
  distance=std::fmod(distance,length_);
  if (distance<0) distance+=length_;
  if (distance>=length_) distance=0;
  const auto next=std::upper_bound(nodes_.begin(),nodes_.end(),distance,
      [](double d,const Node& n) { return d<n.distance; });
  const auto& first=*(next-1);
  const auto& last=next!=nodes_.end() ? *next : nodes_.front();
  const double end=next!=nodes_.end() ? next->distance : length_;
  const auto forward=(last.position-first.position)/(end-first.distance);
  return {first.position+forward*(distance-first.distance),forward,static_cast<int>(next-nodes_.begin()-1)};
}

bool TrainRoute::Place(double distance, double span, Section& section, bool backwards) const {
  if (!std::isfinite(span) || span <= 0) return false;
  const Sample anchor = At(distance);
  if (anchor.node < 0) return false;
  CFVector3 start = anchor.position;
  double travelled = 0;
  int node = backwards ? anchor.node : (anchor.node + 1) % NodeCount();
  for (int step = 0; step <= NodeCount(); ++step) {
    const CFVector3 end = step == NodeCount() ? anchor.position : nodes_[node].position;
    const CFVector3 delta = end - start;
    const double length = Abs(delta);
    if (length > 0 && Abs(end - anchor.position) >= span) {
      const CFVector3 direction = delta / length;
      const CFVector3 offset = start - anchor.position;
      const double projected = offset.x*direction.x + offset.y*direction.y + offset.z*direction.z;
      const double inside = std::max(0., span*span - Abs2(offset));
      const double travel = std::min(length, std::sqrt(projected*projected + inside) - projected);
      const CFVector3 point = start + direction*travel;
      travelled += travel;
      section.centre = (anchor.position + point)*.5;
      section.forward = (point - anchor.position)/(backwards ? -span : span);
      section.rearDistance = backwards ? distance - travelled : distance;
      section.frontDistance = backwards ? distance : distance + travelled;
      return true;
    }
    start = end;
    travelled += length;
    node = (backwards ? node + NodeCount() - 1 : node + 1) % NodeCount();
  }
  return false;
}

void TrainJourney::Follow(double distance) {
  distance_ = std::fmod(distance, route_.Length());
  if (distance_ < 0) distance_ += route_.Length();
  if (distance_ >= route_.Length()) distance_ = 0;
  wait_ = 0;
}

bool TrainJourney::Start(const IRouteObject& source,double fraction,double speed) {
  if (!std::isfinite(fraction) || !std::isfinite(speed) || speed<=0 || !route_.Load(source)) return false;
  distance_=route_.Start(fraction);
  speed_=speed;
  wait_=0;
  stops_.clear();
  return true;
}

bool TrainJourney::SetPause(int node,double seconds) {
  if (node<0 || node>=route_.NodeCount() || !std::isfinite(seconds) || seconds<0) return false;
  if (seconds==0) stops_.erase(node);
  else stops_[node]=seconds;
  if (std::fmod(route_.DistanceAt(node),route_.Length())==distance_) {
    wait_=0;
    for (const auto& stop:stops_)
      if (std::fmod(route_.DistanceAt(stop.first),route_.Length())==distance_) wait_+=stop.second;
  }
  return true;
}

bool TrainJourney::Restore(double distance, double wait, const std::map<int,double>& stops) {
  if (!std::isfinite(distance) || distance < 0 || distance >= route_.Length() ||
      !std::isfinite(wait) || wait < 0) return false;
  double dwell = 0;
  for (const auto& stop : stops) {
    if (stop.first < 0 || stop.first >= route_.NodeCount() ||
        !std::isfinite(stop.second) || stop.second <= 0) return false;
    if (std::fmod(route_.DistanceAt(stop.first), route_.Length()) == distance)
      dwell += stop.second;
  }
  if (wait > dwell) return false;
  distance_ = distance;
  wait_ = wait;
  stops_ = stops;
  return true;
}

void TrainJourney::Advance(double seconds) {
  if (!(seconds>0) || !std::isfinite(seconds) || !speed_) return;
  const double held=std::min(wait_,seconds);
  wait_-=held;
  seconds-=held;
  if (!seconds) return;
  const double length=route_.Length();
  double lap=length/speed_;
  for (const auto& stop:stops_) lap+=stop.second;
  // A complete lap returns to this position after all scheduled waits.
  if (seconds>=lap) seconds=std::fmod(seconds,lap);
  while (seconds>0) {
    double travel=length,station=distance_,pause=0;
    for (const auto& stop:stops_) {
      const double at=std::fmod(route_.DistanceAt(stop.first),length);
      double delta=at-distance_;
      if (delta<=0) delta+=length;
      if (delta<travel || (!pause && delta==travel)) {
        travel=delta; station=at; pause=stop.second;
      } else if (at==station) pause+=stop.second;
    }
    if (!pause || seconds<travel/speed_) {
      distance_=std::fmod(distance_+seconds*speed_,length);
      return;
    }
    distance_=station;
    seconds-=travel/speed_;
    const double dwell=std::min(pause,seconds);
    wait_=pause-dwell;
    seconds-=dwell;
  }
}
