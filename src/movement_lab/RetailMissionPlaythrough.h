#pragma once
#include <functional>
#include <iosfwd>
#include <vector>

class SimulationContext;
class KR_ObjectID;
namespace rr2nw {
// The caller advances one ordinary game tick and owns the presentation loop.
unsigned WalkToRecruitment(SimulationContext& context,const char* name,const std::function<void()>& advance);
void PlayActekBoarding(SimulationContext& context,const std::function<void()>& tick,std::ostream& log);
void PlayActekEscort(SimulationContext& context,const std::function<void()>& advance,std::ostream& log);
void PlayS22Sortie(SimulationContext& context,const std::vector<KR_ObjectID>* previousTaxis,
    const std::function<void()>& advance,const std::function<void()>& save,std::ostream& log);
}
