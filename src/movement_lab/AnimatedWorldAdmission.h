#pragma once

#include <string>

class CViewScene;
namespace rr2nw::physics { struct LegacyTerrain; }

// Disposable physics owner over the full decoded retail scene. Leaves the
// legacy scene/clock alone; no gameplay Units are created by this admission.
void InspectAnimatedWorld(CViewScene& scene,
                          const rr2nw::physics::LegacyTerrain& terrain,
                          const std::string& identity,
                          double initialTime=0, unsigned ticks=400);
