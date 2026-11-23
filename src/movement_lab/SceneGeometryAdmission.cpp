#include "SceneGeometryProbe.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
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
  if (argc < 2 || argc > 3 || (argc == 3 && std::string(argv[2]) != "--motion")) {
    std::fputs("expected retail level directory [--motion]\n", stderr); return EXIT_FAILURE;
  }
  // Software buffer only; no desktop window or retail file mutation.
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); } } lifetime;
  try {
    if (!RecoveredSoftwareGraph_Initialize(nullptr)) throw std::runtime_error("graph initialization failed");
    GameEntry_UseRecoveredRuntime();
    if (!RecoveredLevelRuntime_Prepare(argv[1]) || !RecoveredLevelAssets_Initialize() ||
        !RecoveredDrawableScene_Initialize()) throw std::runtime_error("scene initialization failed");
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
