#pragma once
#include <functional>
#include <string>

class SimulationContext;
namespace rr2nw {
// Exercises the actual recruitment, perception, movement and projectile queues
// with the two player starts supplied by build_campaign_placement_pack.py.
std::string RunS22EncounterSmoke(SimulationContext& context,bool covered,const std::function<bool(double)>& present);
}
