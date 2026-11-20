#pragma once
#include <string>
class CViewScene;
namespace rr2nw::physics { struct LegacyTerrain; }
void InspectAnimatedClock(CViewScene& scene,
                          const rr2nw::physics::LegacyTerrain& terrain,
                          const std::string& identity);
