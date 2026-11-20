#include "LegacyTerrain.h"

#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
void Require(bool condition, const char* reason) {
  if (!condition) throw std::runtime_error(reason);
}

std::uint32_t U32(const unsigned char* p) {
  return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
      (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

double F64(const unsigned char* p) {
  const std::uint64_t bits = std::uint64_t(U32(p)) | (std::uint64_t(U32(p + 4)) << 32);
  double result = 0;
  static_assert(sizeof(result) == sizeof(bits) && std::numeric_limits<double>::is_iec559,
                "terrain decoder requires IEEE binary64");
  std::memcpy(&result, &bits, sizeof(result));
  return result;
}

void Read(std::istream& input, unsigned char* data, std::size_t count) {
  Require(bool(input.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(count))),
          "truncated terrain resource");
}

void Validate(const LegacyTerrain& terrain) {
  Require(terrain.width >= 2 && terrain.width <= 512 && terrain.height >= 2 && terrain.height <= 512,
          "unsupported terrain dimensions");
  Require(terrain.samples.size() == std::size_t(terrain.width) * terrain.height,
          "terrain sample count mismatch");
  Require(std::isfinite(terrain.cellSize) && terrain.cellSize > 0 &&
      std::isfinite(terrain.heightRatio) && terrain.heightRatio > 0,
      "invalid terrain scale");
  const double extent = terrain.cellSize * 512;
  const double top = terrain.cellSize * terrain.heightRatio * 255;
  Require(std::isfinite(extent) && std::isfinite(top) && extent <= 1.0e7 && top <= 1.0e7,
          "terrain extent outside supported numerical range");
}
}  // namespace

LegacyTerrain LoadLegacyTerrain(const std::filesystem::path& scene,
                                const std::filesystem::path& heightMap) {
  const auto sceneSize = std::filesystem::file_size(scene);
  Require(sceneSize >= 68 && sceneSize <= 128 * 1024 * 1024, "invalid SCEN resource size");
  std::ifstream input(scene, std::ios::binary);
  std::array<unsigned char, 68> bytes = {};
  Read(input, bytes.data(), bytes.size());
  auto chunk = [&](std::size_t at, const char* tag, std::uint32_t versionFlags,
                   std::uint32_t size) {
    Require(std::memcmp(bytes.data() + at, tag, 4) == 0 &&
        U32(bytes.data() + at + 4) == versionFlags && U32(bytes.data() + at + 8) == size,
        "unsupported or inconsistent SCEN/SCEH header");
  };
  chunk(0, "TFBF", 1, static_cast<std::uint32_t>(sceneSize - 12));
  chunk(12, "SCEN", 0, static_cast<std::uint32_t>(sceneSize - 24));
  chunk(24, "SCEH", 0x10000, 32);
  Require(U32(bytes.data() + 36) <= 1000000 && U32(bytes.data() + 40) <= 1000000 &&
      U32(bytes.data() + 44) <= 1000000 && U32(bytes.data() + 64) <= 32,
      "invalid SCEH counts");
  LegacyTerrain result;
  result.cellSize = F64(bytes.data() + 48);
  result.heightRatio = F64(bytes.data() + 56);
  std::ifstream sprite(heightMap, std::ios::binary);
  std::array<unsigned char, 5> header = {};
  Read(sprite, header.data(), header.size());
  result.width = header[0] | (std::uint32_t(header[1]) << 8);
  result.height = header[2] | (std::uint32_t(header[3]) << 8);
  Require(result.width == 512 && result.height == 512 && header[4] == 0,
          "unsupported terrain SPR format");
  Require(std::filesystem::file_size(heightMap) == 5 + 512 * 512,
          "terrain SPR payload length mismatch");
  result.samples.resize(512 * 512);
  Read(sprite, result.samples.data(), result.samples.size());
  Validate(result);
  return result;
}

bool SampleTerrainHeight(const LegacyTerrain& terrain,double x,double z,double& height) {
  if (terrain.samples.empty() || !std::isfinite(x) || !std::isfinite(z)) return false;
  Validate(terrain);
  const double gx=x/terrain.cellSize,gy=-z/terrain.cellSize;
  if (gx<0 || gy<0 || gx>terrain.width || gy>terrain.height) return false;
  const auto column=(std::min)(std::uint32_t(gx),terrain.width-1);
  const auto row=(std::min)(std::uint32_t(gy),terrain.height-1);
  const auto sample=[&](std::uint32_t cx,std::uint32_t cy) {
    return terrain.samples[std::size_t(cy%terrain.height)*terrain.width+cx%terrain.width]*terrain.cellSize*terrain.heightRatio;
  };
  const double u=gx-column,v=gy-row;
  const double h00=sample(column,row),h10=sample(column+1,row),h01=sample(column,row+1),h11=sample(column+1,row+1);
  height=u>=v ? h00+(h10-h00)*u+(h11-h10)*v : h00+(h11-h01)*u+(h01-h00)*v;
  return true;
}

TriangleMesh BuildTerrainMesh(const LegacyTerrain& terrain, CellRect cells) {
  Validate(terrain);
  Require(cells.width > 0 && cells.height > 0 && cells.x < terrain.width &&
      cells.row < terrain.height && cells.width <= terrain.width - cells.x &&
      cells.height <= terrain.height - cells.row, "terrain patch outside finite world");
  TriangleMesh result;
  const std::uint32_t stride = cells.width + 1;
  result.vertices.reserve(std::size_t(stride) * (cells.height + 1));
  result.triangles.reserve(std::size_t(cells.width) * cells.height * 2);
  for (std::uint32_t row = 0; row <= cells.height; ++row) {
    const auto sourceRow = (cells.row + row) % terrain.height;
    for (std::uint32_t x = 0; x <= cells.width; ++x) {
      const auto sourceX = (cells.x + x) % terrain.width;
      const double y = terrain.samples[std::size_t(sourceRow) * terrain.width + sourceX] *
          terrain.cellSize * terrain.heightRatio;
      result.vertices.push_back({(cells.x + x) * terrain.cellSize, y,
                                 -double(cells.row + row) * terrain.cellSize});
    }
  }
  for (std::uint32_t row = 0; row < cells.height; ++row) {
    for (std::uint32_t x = 0; x < cells.width; ++x) {
      const auto a = row * stride + x;
      // Exactly the 00->11 diagonal in _CViewTerrain::GetPlane. With landY=-z
      // this order gives upward-facing normals on both half-cells.
      result.triangles.push_back({a, a + 1, a + stride + 1});
      result.triangles.push_back({a, a + stride + 1, a + stride});
    }
  }
  return result;
}
}  // namespace rr2nw::physics
