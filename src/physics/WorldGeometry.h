#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace rr2nw::physics {

struct Point3 { double x, y, z; };
struct Triangle { std::uint32_t a, b, c; };
struct TriangleMesh {
  std::vector<Point3> vertices;
  std::vector<Triangle> triangles;
};

// A Level's decoded static models are shared by all of their placements.
// Coordinates remain in legacy units (the selected mapping is one metre/unit).
struct StaticModel {
  TriangleMesh mesh;
  std::uint32_t bodies = 0, figures = 0, degenerateTriangles = 0;
  std::uint32_t disagreeingNormals = 0;
  std::uint32_t retriangulatedFigures = 0, projectedNonplanarFigures = 0;
};

struct StaticPlacement {
  std::uint32_t model;
  double transform[3][4];
  bool kinematic=false; // Authored rigid motion; never a gameplay Unit.
  double maximumPointSpeed=20; // Includes rotation; controls contact prediction.
};

struct StaticScene {
  std::vector<StaticModel> models;
  std::vector<StaticPlacement> placements;
  std::optional<double> waterHeight;
};

Point3 TransformPoint(const StaticPlacement& placement, Point3 point);
// True when the loaded support positions surround the centre of mass in XZ.
// Offsets are relative to the centre in world axes. Points on the rim fail.
bool SupportsProjectedCenter(std::vector<Point3> offsets);
// Per-step callers can reuse both buffers. Offsets are sorted in place.
bool SupportsProjectedCenter(std::vector<Point3>& offsets,std::vector<Point3>& polygon);
// Jolt rigid bodies cannot silently represent a scaled/sheared/reflected pose.
// Matches the legacy orthogonality tolerance, also in optimized builds.
void ValidatePlacement(const StaticPlacement& placement);

}  // namespace rr2nw::physics
