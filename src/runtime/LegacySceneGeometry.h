#pragma once

#include "WorldGeometry.h"

class CViewScene;

// Exports a fully decoded scene, including unnamed placements and collision-only
// faces. No renderer globals or mutable legacy pointers escape the adapter.
// Unsupported collision semantics throw before the result can be published.
rr2nw::physics::StaticScene ExportLegacySceneGeometry(CViewScene& scene);
