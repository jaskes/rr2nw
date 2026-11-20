#pragma once
#include "LegacyTerrain.h"

struct SceneRayExpectation {
  rr2nw::physics::Point3 point, normal;
  bool hit;
};
void ProbeSceneGeometry(const rr2nw::physics::StaticScene& scene,
                        const rr2nw::physics::LegacyTerrain& terrain, bool motion = false,
                        const std::vector<SceneRayExpectation>& contourRays = {});
