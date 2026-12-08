#include "SceneGeometryProbe.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>

#define LAST_H__SCENE
#include "game.h"

#include "GameEntryRuntimeState.h"
#include "LegacySceneGeometry.h"
#include "RecoveredDrawableSceneRuntime.h"
#include "RecoveredLevelAssets.h"
#include "RecoveredLevelRuntime.h"
#include "RecoveredSoftwareGraph.h"
#include "ZavShutdownState.h"

namespace {
struct SourcePlaneHit {
  double height, normalY, maxPlaneError;
};

// Use the original contour and face normal, independently of the collision triangulator.
std::optional<SourcePlaneHit> SourceFaceAt(const CViewFigure& face, const CFMatrix3x4& transform,
                                          double x, double z, double low, double high) {
  const int count = face.VertexCount();
  if (count < 3) return {};
  const auto normal = transform * face.Normal() - transform * CFVector3(0, 0, 0);
  const double norm = Abs(normal);
  if (std::abs(normal.y) <= 1e-8 * norm) return {};
  const auto origin = transform * face.Vertex(0);
  const double y = origin.y - ((x - origin.x) * normal.x + (z - origin.z) * normal.z) / normal.y;
  if (y < low || y > high) return {};

  bool inside = false;
  double maxError = 0;
  auto previous = transform * face.Vertex(count - 1);
  for (int i = 0; i < count; ++i) {
    const auto v = transform * face.Vertex(i);
    if ((v.z > z) != (previous.z > z)) {
      const double crossingX = v.x + (previous.x - v.x) * (z - v.z) / (previous.z - v.z);
      if (x < crossingX) inside = !inside;
    }
    maxError = (std::max)(maxError, std::abs((v - origin) * normal));
    previous = v;
  }
  if (!inside) return {};
  return SourcePlaneHit{y, normal.y / norm, maxError / norm};
}

// Keep the visible contour order and original body/figure indices.
template<class Visitor>
void VisitPlacementFaces(CViewScene& scene, std::size_t placement, Visitor visit) {
  const auto& object = *scene.StaticPlacements().at(placement).object;
  auto& model = *object.Model();
  for (int s = 0; s < model.NumBaseSets(); ++s) {
    auto& base = model.BaseSet(s).Base(0);
    for (int b = 0; b < base.NumBodies(); ++b) {
      const auto& body = base.GetBody(b);
      for (int f = 0; f < body.ViewFigureCount(); ++f)
        visit(s, b, f, body.Figure(f), object.GetDir());
    }
  }
}

void PrintPlacement(CViewScene& scene, std::size_t placement) {
  VisitPlacementFaces(scene, placement, [&](int s, int b, int f, const CViewFigure& face, const CFMatrix3x4& transform) {
    std::printf("source-face %zu %d %d %d %d", placement, s, b, f, face.VertexCount());
    for (int v = 0; v < face.VertexCount(); ++v) {
      const auto point = transform * face.Vertex(v);
      std::printf(" %.9f %.9f %.9f", point.x, point.y, point.z);
    }
    std::putchar('\n');
  });
}

void SourceColumn(CViewScene& scene, double x, double z, double low, double high) {
  auto& terrain = *scene.GetTerrain();
  // GetPlane wraps at 512 cells. Only compare inside the physical map.
  const double extent = 512 * terrain.CellSize();
  if (x >= 0 && x <= extent && -z >= 0 && -z <= extent) {
    CFVector3 normal;
    double height = 0;
    terrain.GetPlane(CFVector3(x, 0, z), normal, height);
    if (height >= low && height <= high)
      std::printf("source-terrain x=%.6f z=%.6f y=%.6f\n", x, z, height);
  }
  const auto& placements = scene.StaticPlacements();
  for (std::size_t p = 0; p < placements.size(); ++p) {
    VisitPlacementFaces(scene, p, [&](int s, int b, int f, const CViewFigure& face, const CFMatrix3x4& transform) {
      const auto hit = SourceFaceAt(face, transform, x, z, low, high);
      if (hit)
        std::printf("source-column x=%.6f z=%.6f plane_y=%.6f normal_y=%.6f plane_error=%.6g"
            " placement=%zu set=%d body=%d figure=%d vertices=%d\n",
            x, z, hit->height, hit->normalY, hit->maxPlaneError, p, s, b, f, face.VertexCount());
    });
  }
}

void CompareTerrainPlanes(CViewTerrain& source, const rr2nw::physics::LegacyTerrain& terrain) {
  double maxHeightError = 0, maxSlopeError = 0;
  unsigned heightMismatches = 0, slopeMismatches = 0;
  const double step = terrain.cellSize / 8;
  const auto heightAt = [&](double x, double z) {
    double height = 0;
    if (!rr2nw::physics::SampleTerrainHeight(terrain, x, z, height) || !std::isfinite(height))
      throw std::runtime_error("invalid imported terrain sample");
    return height;
  };
  for (std::uint32_t row = 0; row < terrain.height; ++row)
    for (std::uint32_t column = 0; column < terrain.width; ++column)
      for (const double u : {.25, .75}) {
        const double x = (column + u) * terrain.cellSize;
        const double z = -(row + 1 - u) * terrain.cellSize;
        CFVector3 normal;
        double native = 0;
        source.GetPlane(CFVector3(x, 0, z), normal, native);
        if (!std::isfinite(native) || !std::isfinite(normal.x) || !std::isfinite(normal.y) ||
            !std::isfinite(normal.z) || normal.y <= 0) throw std::runtime_error("invalid legacy terrain plane");
        const double height = heightAt(x, z);
        const double heightError = std::abs(native - height);
        // Both offsets remain in the same triangle. Its grad(Y) equals -N_xz/N_y.
        const double slopeError = (std::max)(std::abs((heightAt(x + step, z) - height) / step + normal.x / normal.y),
                                             std::abs((heightAt(x, z + step) - height) / step + normal.z / normal.y));
        heightMismatches += heightError > 1e-7;
        slopeMismatches += slopeError > 1e-7;
        maxHeightError = (std::max)(maxHeightError, heightError);
        maxSlopeError = (std::max)(maxSlopeError, slopeError);
      }
  std::printf("source-terrain-grid samples=%u height_mismatches=%u max_height_error=%.9g slope_mismatches=%u max_slope_error=%.9g\n",
              2 * terrain.width * terrain.height, heightMismatches, maxHeightError, slopeMismatches, maxSlopeError);
  if (heightMismatches || slopeMismatches) throw std::runtime_error("legacy terrain differs from imported surface");
}

void Inventory(CViewScene& scene) {
  std::map<std::tuple<int,int,int,int>, unsigned> ranges;
  unsigned shelters = 0, bodies = 0, figures = 0, degenerate = 0;
  double planeError = 0;
  unsigned anomalousFaces = 0;
  for (const auto& placement : scene.StaticPlacements()) {
    if (placement.shelter) ++shelters;
    auto& model = *placement.object->Model();
    for (int s = 0; s < model.NumBaseSets(); ++s) {
      auto& base = model.BaseSet(s).Base(0); // Legacy collision always uses LOD 0.
      for (int b = 0; b < base.NumBodies(); ++b) {
        ++bodies;
        const auto& body = base.GetBody(b);
        ++ranges[{body.FigureCount(),body.ViewFigureCount(),body.FirstBumpFigure(),body.FirstCutFigure()}];
        for (int f = 0; f < body.FigureCount(); ++f) {
          ++figures;
          const auto& face = body.Figure(f);
          const auto& normal = face.Normal();
          const auto& origin = face.Vertex0();
          double area2 = 0;
          double facePlaneError = 0;
          for (int v = 0; v < face.VertexCount(); ++v) {
            const auto& p = face.Vertex(v);
            const double error = std::abs((p-origin)*normal);
            if (!std::isfinite(error)) throw std::runtime_error("non-finite scene polygon");
            if (error > planeError) planeError = error;
            if (error > facePlaneError) facePlaneError = error;
            if (v > 0 && v+1 < face.VertexCount())
              area2 += Abs((p-origin)%(face.Vertex(v+1)-origin));
          }
          if (area2 < 1e-10) ++degenerate;
          if (facePlaneError > 0.001 || area2 < 1e-10) {
            ++anomalousFaces;
            if (anomalousFaces <= 12) {
              int modelIndex = 0;
              while (modelIndex < scene.BaseCount() && &scene.Base(modelIndex) != &model) ++modelIndex;
              std::printf("face-anomaly model=%d set=%d body=%d face=%d visible=%d vertices=%d area2=%.9g plane_error=%.9g\n",
                  modelIndex,s,b,f,f<body.ViewFigureCount(),face.VertexCount(),area2,facePlaneError);
            }
          }
        }
      }
    }
  }
  std::printf("static-inventory placements=%zu shelters=%u bodies=%u figures=%u degenerate=%u anomalous=%u max_plane_error=%.9g\n",
      scene.StaticPlacements().size(), shelters, bodies, figures, degenerate, anomalousFaces, planeError);
  for (const auto& row : ranges)
    std::printf("body-range total=%d view=%d first_bump=%d first_cut=%d instances=%u\n",
        std::get<0>(row.first),std::get<1>(row.first),std::get<2>(row.first),std::get<3>(row.first),row.second);
}
}

int main(int argc, char** argv) {
  const bool columns = argc == 3 && std::string(argv[2]) == "--source-columns";
  const bool placement = argc == 4 && std::string(argv[2]) == "--source-placement";
  if (argc < 2 || (argc > 3 && !placement) || (argc == 3 && !columns && std::string(argv[2]) != "--motion")) {
    std::fputs("expected retail level directory [--motion | --source-columns (stdin: X Z minY maxY) | --source-placement index]\n", stderr);
    return EXIT_FAILURE;
  }
  // Software buffer only; no desktop window or retail file mutation.
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); } } lifetime;
  try {
    if (!RecoveredSoftwareGraph_Initialize(nullptr)) throw std::runtime_error("graph initialization failed");
    GameEntry_UseRecoveredRuntime();
    if (!RecoveredLevelRuntime_Prepare(argv[1]) || !RecoveredLevelAssets_Initialize() ||
        !RecoveredDrawableScene_Initialize()) throw std::runtime_error("scene initialization failed");
    if (placement) {
      std::size_t index = 0;
      const std::string value = argv[3];
      const auto end = value.data() + value.size();
      const auto parsed = std::from_chars(value.data(), end, index);
      auto& scene = *RecoveredDrawableScene_Get();
      if (parsed.ec != std::errc{} || parsed.ptr != end || index >= scene.StaticPlacements().size())
        throw std::runtime_error("invalid static placement index");
      PrintPlacement(scene, index);
      return EXIT_SUCCESS;
    }
    if (columns) {
      while (std::cin >> std::ws && std::cin.peek() != std::char_traits<char>::eof()) {
        double x, z, low, high;
        if (!(std::cin >> x >> z >> low >> high) || !std::isfinite(x) || !std::isfinite(z) ||
            !std::isfinite(low) || !std::isfinite(high) || low >= high)
          throw std::runtime_error("invalid column");
        SourceColumn(*RecoveredDrawableScene_Get(), x, z, low, high);
      }
      if (std::cin.bad()) throw std::runtime_error("error reading column input");
      return EXIT_SUCCESS;
    }
    Inventory(*RecoveredDrawableScene_Get());
    auto& scene = *RecoveredDrawableScene_Get();
    const auto geometry = ExportLegacySceneGeometry(scene);
    std::size_t vertices = 0, triangles = 0, skipped = 0, retriangulated = 0, nonplanar = 0;
    for (const auto& model : geometry.models) {
      vertices += model.mesh.vertices.size();
      triangles += model.mesh.triangles.size();
      skipped += model.degenerateTriangles;
      retriangulated += model.retriangulatedFigures;
      nonplanar += model.projectedNonplanarFigures;
    }
    std::printf("static-export PASS models=%zu placements=%zu shared_vertices=%zu shared_triangles=%zu omitted_zero_area_triangles=%zu retriangulated_figures=%zu projected_nonplanar_figures=%zu\n",
        geometry.models.size(),geometry.placements.size(),vertices,triangles,skipped,retriangulated,nonplanar);
    // Compare the adapter's transform with the legacy operator independently.
    for (std::size_t i = 0; i < geometry.placements.size(); ++i) {
      const auto& source = *scene.StaticPlacements()[i].object;
      const auto expected = source.GetDir()*CFVector3(1.25,2.5,-3.75);
      const auto actual = rr2nw::physics::TransformPoint(geometry.placements[i],{1.25,2.5,-3.75});
      if (std::abs(expected.x-actual.x)+std::abs(expected.y-actual.y)+std::abs(expected.z-actual.z) > 1e-8)
        throw std::runtime_error("static transform differs from legacy operator");
    }
    const auto directory = std::filesystem::path(RecoveredLevelRuntime_Directory());
    const auto terrain = rr2nw::physics::LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    CompareTerrainPlanes(*scene.GetTerrain(), terrain);
    std::vector<SceneRayExpectation> contourRays;
    if (directory.filename()=="Level.02D" || directory.filename()=="Level.02N") {
      // Independently audited visible bridge contour, model65/body1/face3.
      // The first point is outside all coplanar contours of the complete model;
      // the original fan fills it. The second is inside the real bridge surface.
      const auto* bridge=scene.StaticPlacements().at(1364).object;
      if (bridge->Model()!=&scene.Base(65)) throw std::runtime_error("bridge regression source identity changed");
      for (const auto local: {CFVector3(4.03125,1.5,-4.257779653716746),CFVector3(4.25,1.5,0)}) {
        const auto world=bridge->GetDir()*local;
        contourRays.push_back({{world.x,world.y,world.z},{0,1,0},!contourRays.empty()});
      }
    }
    if (directory.filename()=="Level.05D") {
      // The harbour gangway rises two metres over seven metres in X.
      // Convex clip planes at its toe and above the slope enclose no polygon.
      contourRays.push_back({{3814,73.75+6./7.,-2791},{0,1,0},true});
      contourRays.push_back({{3814,75.75,-2791},{0,1,0},false});
      contourRays.push_back({{3817,74.25,-2793.5},{1,0,0},false});
    }
    ProbeSceneGeometry(geometry,terrain,argc == 3,contourRays);
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "scene-geometry-admission: %s\n", error.what());
    return EXIT_FAILURE;
  }
}
