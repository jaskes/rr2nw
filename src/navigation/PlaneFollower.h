#pragma once
#include "PhysicsWorld.h"
namespace rr2nw::navigation {
struct PlaneLeg {
  physics::Point3 before,start,end,after;
  std::optional<std::array<physics::Point3,2>> secondDerivatives;
  double cruise=0;
};
PlaneLeg PatrolLeg(const std::vector<physics::Point3>& points,std::optional<std::size_t> repeat,
    std::size_t start,std::size_t end);
// One curve and throttle target per outgoing leg, shared by the pilot and
// its speed planner. A closed circuit has continuous curvature at the seam.
std::vector<PlaneLeg> PlanPlaneCourse(const std::vector<physics::Point3>& points,std::optional<std::size_t> repeat,
    const physics::FlightProfile& flight,double cruise);
// These four authored points define a smooth pass through the two middle
// markers. Position and velocity come from the body on every update.
physics::FlightIntent FlyPlaneLeg(const PlaneLeg& leg,const physics::BodyState& body,
    const physics::FlightProfile& flight,double cruise,double exitSpeed);
}
