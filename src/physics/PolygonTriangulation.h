#pragma once
#include "WorldGeometry.h"
#include <cstddef>

namespace rr2nw::physics {
constexpr std::size_t MaximumPolygonVertices=256; // Retail maximum: 28; bounded O(n^3) ear search.
enum class NonplanarPolicy {
  RejectInvalidFan,
  TriangulateProjectedContour
};
struct PolygonTriangulation {
  std::vector<Triangle> triangles; // Indices into the unchanged input vertices.
  std::size_t removedContourVertices=0;
  std::size_t degenerateFanTriangles=0; // Source fan audit, independent of the chosen output.
  std::size_t degenerateOutputTriangles=0; // Triangles omitted from the selected final triangulation.
  double maximumPlaneError=0;
  bool preservedFan=false;
  bool projectedNonplanar=false;
};

// One cyclic contour, without holes. Adjacent duplicates and collinear 3D
// chains/retraces carry no area and are removed only for topology analysis.
// Retains a valid existing fan, including its original nonplanar geometry.
// Otherwise clips ears in its simple dominant-axis projection. The default
// rejects nonplanar invalid fans. Explicit TriangulateProjectedContour chooses
// a piecewise planar spanning surface through the unchanged 3D vertices; it
// does not imply equality to a legacy fan or all camera projections.
// Never moves vertices, reverses winding or accepts a nonsimple projection.
// At most MaximumPolygonVertices; finite coordinates with |component|<=1e7.
// Throws on unsupported topology or data beyond these explicit import limits.
PolygonTriangulation TriangulatePolygon(const std::vector<Point3>& vertices,
                                        NonplanarPolicy policy=NonplanarPolicy::RejectInvalidFan,
                                        double planarTolerance=1e-7);
}
