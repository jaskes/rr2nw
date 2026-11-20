#pragma once

#include "WorldGeometry.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class CViewScene;

namespace rr2nw::physics {

// Indices refer to the decoded scene, not callback order or process addresses.
struct LegacyAnimatedSourceKey {
  std::uint32_t placement, baseSet, body;
};

enum class LegacyAnimatedPartKind { Fixed, Rigid, ResizingBox, CosmeticFlag };

struct LegacyAnimatedBodySource {
  // Unique body vertices in the baked model basis, before the reference pose.
  TriangleMesh mesh;
  std::vector<std::uint32_t> baseVertexIndices;
  std::vector<std::vector<std::uint32_t>> faces;
  std::uint32_t degenerateTriangles=0, retriangulatedFigures=0, projectedNonplanarFigures=0;
};

struct LegacyAnimatedBox {
  Point3 center{};
  std::array<Point3, 3> axes{};  // Orthonormal, right handed, model coordinates.
  Point3 halfExtents{};
  bool empty = false;          // Authored zero volume; not an epsilon slab.
};

struct LegacyAnimatedPart {
  LegacyAnimatedSourceKey key{};
  std::string mechanismName;
  LegacyAnimatedPartKind kind = LegacyAnimatedPartKind::Fixed;
  std::shared_ptr<const LegacyAnimatedBodySource> source;
  StaticPlacement placement{};
  LegacyAnimatedBox referenceBox{};
  // Full formula interval of the changing box side, not a sampled estimate.
  double minimumChangingExtent = 0, maximumChangingExtent = 0;
};

struct LegacyAnimatedPartSample {
  LegacyAnimatedSourceKey key{};
  LegacyAnimatedPartKind kind = LegacyAnimatedPartKind::Fixed;
  // Model-space delta applied to source->mesh, then the scene placement.
  StaticPlacement rigidDelta{};
  LegacyAnimatedBox box{};
  // Only explicit cosmetic sheets need vertices. Classification does not opt
  // them out of collision; the owner must choose that policy deliberately.
  std::vector<Point3> sheetVertices;
  double maximumVertexError = 0;
};

// Pure pose sampling: no callback invocation, Session clock writes, renderer
// cache updates or dependence on whether a placement was visible. Lifetime is
// bounded by the decoded scene and RecoveredStaticMechanism runtime bindings.
class LegacyAnimatedGeometry {
 public:
  explicit LegacyAnimatedGeometry(CViewScene& scene);
  ~LegacyAnimatedGeometry();
  LegacyAnimatedGeometry(LegacyAnimatedGeometry&&) noexcept;
  LegacyAnimatedGeometry& operator=(LegacyAnimatedGeometry&&) noexcept;
  LegacyAnimatedGeometry(const LegacyAnimatedGeometry&) = delete;
  LegacyAnimatedGeometry& operator=(const LegacyAnimatedGeometry&) = delete;

  const std::vector<LegacyAnimatedPart>& Parts() const;
  std::vector<std::uint32_t> PlacementIndices() const;
  std::vector<LegacyAnimatedPartSample> SamplePlacement(
      std::uint32_t scenePlacement, double authoredTime) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace rr2nw::physics
