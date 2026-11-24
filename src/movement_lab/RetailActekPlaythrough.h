#pragma once
#include <functional>
#include <iosfwd>

class SimulationContext;
namespace rr2nw {
// The caller advances one ordinary game tick and owns the presentation loop.
void PlayActekBoarding(SimulationContext& context,const std::function<void()>& tick,std::ostream& log);
void PlayActekEscort(SimulationContext& context,const std::function<void()>& advance,std::ostream& log);
}
