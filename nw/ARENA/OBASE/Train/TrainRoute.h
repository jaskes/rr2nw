#pragma once

#include <map>
#include <vector>
#include "i/route.i"

// The retail spawn fraction uses the open path. Movement also traverses last to first.
class TrainRoute {
 public:
  struct Sample { CFVector3 position, forward; int node; };
  struct Section { CFVector3 centre, forward; double rearDistance, frontDistance; };

  bool Load(const IRouteObject& source);
  double Start(double fraction) const;
  double Length() const { return length_; }
  int NodeCount() const { return static_cast<int>(nodes_.size()); }
  double DistanceAt(int node) const { return nodes_.at(node).distance; }
  Sample At(double distance) const;
  // The rear reference point follows the path. Find the front at the specified
  // straight-line separation even on a bend, with a bounded search of one lap.
  bool Place(double rearDistance, double span, Section& section, bool backwards = false) const;

 private:
  struct Node { CFVector3 position; double distance; };
  std::vector<Node> nodes_;
  double length_ = 0;
};

class TrainJourney {
 public:
  bool Start(const IRouteObject& source, double fraction, double speed);
  bool SetPause(int node, double seconds);
  void Advance(double seconds);
  void Follow(double distance);
  const TrainRoute& Route() const { return route_; }
  double Distance() const { return distance_; }
  bool Restore(double distance, double wait, const std::map<int,double>& stops);
  const std::map<int,double>& Stops() const { return stops_; }
  double Wait() const { return wait_; }

 private:
  TrainRoute route_;
  std::map<int, double> stops_;
  double distance_ = 0, speed_ = 0, wait_ = 0;
};
