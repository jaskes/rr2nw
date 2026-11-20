#pragma once

#include "WorldGeometry.h"
#include <filesystem>

namespace rr2nw::physics {

struct LegacyTerrain {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  double cellSize = 0;
  double heightRatio = 0;
  std::vector<std::uint8_t> samples;
};

struct CellRect {
  std::uint32_t x, row, width, height;
};

// Read only the known SCEH and raw SPR terrain formats. Does not certify the
// rest of SCEN (static geometry is a separate required importer).
// Invalid/truncated inputs throw before publishing any output.
LegacyTerrain LoadLegacyTerrain(const std::filesystem::path& scene,
                                const std::filesystem::path& heightMap);

// The legacy height array wraps its final row/column. Geometry occupies a
// finite [0,width*cellSize] x [-height*cellSize,0] rectangle, not a torus.
// Output remains in legacy units; the physics adapter owns unit conversion.
TriangleMesh BuildTerrainMesh(const LegacyTerrain& terrain, CellRect cells);

// Same two triangles as BuildTerrainMesh; no bilinear smoothing. False outside
// the finite terrain or for an empty terrain. Malformed terrain still throws.
bool SampleTerrainHeight(const LegacyTerrain& terrain,double x,double z,double& height);

}  // namespace rr2nw::physics
