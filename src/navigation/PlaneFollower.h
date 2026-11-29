#pragma once
#include "PhysicsWorld.h"
namespace rr2nw::navigation {
struct PlaneLeg {
  physics::Point3 before,start,end,after;
};
PlaneLeg PatrolLeg(const std::vector<physics::Point3>& points,std::optional<std::size_t> repeat,
    std::size_t start,std::size_t end);
// One throttle target per outgoing leg. The backwards pass reserves room
// for the next bend, including speed gained while descending to it.
std::vector<double> PlanPlaneCruise(const std::vector<physics::Point3>& points,std::optional<std::size_t> repeat,
    const physics::FlightProfile& flight,double cruise);
// These four authored points define a smooth pass through the two middle
// markers. Position and velocity come from the body on every update.
physics::FlightIntent FlyPlaneLeg(const PlaneLeg& leg,const physics::BodyState& body,
    const physics::FlightProfile& flight,double cruise,double exitSpeed);
}
