#pragma once

#include "LegacyAnimatedGeometry.h"
#include "PhysicsWorld.h"

#include <optional>
#include <map>

namespace rr2nw::physics {

enum class LegacyFlagSheetPolicy { Reject, DecorativeNonColliding };

struct LegacyAnimatedPartMapping {
  LegacyAnimatedSourceKey source{};
  LegacyAnimatedPartKind kind=LegacyAnimatedPartKind::Fixed;
  std::size_t descriptor=0;
  Point3 localOrigin{0,0,0}; // Mesh vertex = source vertex - this body center.
  std::optional<std::size_t> placement;
  std::optional<std::size_t> box;
};

struct LegacyAnimatedWorldMapping {
  std::vector<LegacyAnimatedPartMapping> parts;
  std::map<std::uint32_t,std::vector<std::size_t>> partsByPlacement;
  // Original scene placement -> generated placement, for untouched objects.
  // Animated objects have per-body entries above instead of an aggregate body.
  std::vector<std::optional<std::size_t>> untouchedPlacements;
  std::size_t decorativeSheets=0;
};

struct LegacyAnimatedWorldGeometry {
  StaticScene scene;
  std::vector<BoxSurfaceDefinition> boxSurfaces;
  LegacyAnimatedWorldMapping mapping;
};

// Replaces every animated aggregate with its proved parts, including fixed
// frames/poles. Inputs and renderer geometry remain untouched. The limit is a
// chosen owner safety bound; it is not an estimate of the authored velocity.
LegacyAnimatedWorldGeometry ExportLegacyAnimatedWorld(
    CViewScene& scene, const LegacyAnimatedGeometry& animated,
    double initialTime, LegacyFlagSheetPolicy flags, double maximumPointSpeed);

struct LegacyRigidSurfaceProposal { std::size_t placement; Pose pose; };
struct LegacyBoxSurfaceProposal { std::size_t box; Pose pose; Point3 halfExtents; };
struct LegacyAnimatedPlacementProposal {
  std::uint32_t sourcePlacement=0;
  double authoredTime=0;
  std::vector<LegacyRigidSurfaceProposal> rigid;
  std::vector<LegacyBoxSurfaceProposal> boxes;
};

// Pure proposed endpoints for ONE mechanism. Resolve generated indices through
// PhysicsWorld SurfaceForPlacement/SurfaceForBox, then submit one atomic batch.
// No part, renderer clock or authored clock is committed by this function.
LegacyAnimatedPlacementProposal ProposeLegacyAnimatedPlacement(
    const LegacyAnimatedGeometry& animated,
    const LegacyAnimatedWorldMapping& mapping,
    std::uint32_t sourcePlacement, double authoredTime);

}  // namespace rr2nw::physics
