#pragma once
#include <functional>
#include <string>

class SimulationContext;
namespace rr2nw {
enum class S22Encounter { Open,Covered,Entry,Exit };
std::string RunS22EncounterSmoke(SimulationContext& context,S22Encounter scenario,const std::function<bool()>& runFrame);
}
