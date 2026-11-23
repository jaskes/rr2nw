#include "LegacySceneGeometry.h"
#include "PolygonTriangulation.h"

#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

#define LAST_H__SCENE
#include "game.h"

namespace {
using namespace rr2nw::physics;

Point3 Point(const CFVector3& p) {
  if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
      std::abs(p.x) > 1e7 || std::abs(p.y) > 1e7 || std::abs(p.z) > 1e7)
    throw std::runtime_error("invalid static geometry coordinate");
  return {p.x,p.y,p.z};
}

StaticModel ExportModel(CViewObjectModel& source) {
  StaticModel result;
  for (int s = 0; s < source.NumBaseSets(); ++s) {
    auto& base = source.BaseSet(s).Base(0);
    for (int b = 0; b < base.NumBodies(); ++b) {
      const auto& body = base.GetBody(b);
      // Verified for every body on all nine retail Levels. Cut planes and
      // selective bump ranges need an explicit conversion, not guessed walls.
      if (body.FirstBumpFigure() != 0 || body.FirstCutFigure() != body.FigureCount())
        throw std::runtime_error("unsupported static collision face range");
      ++result.bodies;
      // AdvancedBump uses the polygon prefix. The remaining records describe
      // half-spaces for the convex clipper; their three points can lie outside
      // the solid (e.g. a horizontal plane above a sloping gangway).
      for (int f = 0; f < body.ViewFigureCount(); ++f) {
        const auto& face = body.Figure(f);
        ++result.figures;
        const auto first = static_cast<std::uint32_t>(result.mesh.vertices.size());
        if (result.mesh.vertices.size() + face.VertexCount() > 1000000)
          throw std::runtime_error("static model vertex capacity exceeded");
        std::vector<Point3> contour;
        for (int v = 0; v < face.VertexCount(); ++v)
          contour.push_back(Point(face.Vertex(v)));
        PolygonTriangulation polygon;
        try {
          if (contour.size()>=3) polygon=TriangulatePolygon(contour,NonplanarPolicy::TriangulateProjectedContour);
          else polygon.preservedFan=true; // Fewer than three corners cannot enclose a surface.
        }
        catch (const std::exception& error) {
          throw std::runtime_error("static polygon set="+std::to_string(s)+" body="+std::to_string(b)+
              " face="+std::to_string(f)+": "+error.what());
        }
        result.mesh.vertices.insert(result.mesh.vertices.end(),contour.begin(),contour.end());
        result.degenerateTriangles+=static_cast<std::uint32_t>(polygon.degenerateOutputTriangles);
        result.retriangulatedFigures+=!polygon.preservedFan;
        result.projectedNonplanarFigures+=polygon.projectedNonplanar;
        // Preserve vertex winding, as CViewFigure::RecalcNormal does. Stored
        // normals are sometimes even perpendicular to the actual retail face;
        // do not twist/flip individual triangles to agree with those normals.
        CFVector3 areaVector(0,0,0);
        for (int v = 1; v+1 < face.VertexCount(); ++v)
          areaVector += (face.Vertex(v)-face.Vertex(0)) % (face.Vertex(v+1)-face.Vertex(0));
        const double facing = areaVector*face.Normal();
        if (!std::isfinite(facing)) throw std::runtime_error("invalid static polygon normal");
        if (Abs2(areaVector) > 1e-20 && facing < 0.99*Abs(areaVector))
          ++result.disagreeingNormals;
        for (const auto triangle:polygon.triangles)
          result.mesh.triangles.push_back({first+triangle.a,first+triangle.b,first+triangle.c});
      }
    }
  }
  return result;
}
}

rr2nw::physics::StaticScene ExportLegacySceneGeometry(CViewScene& scene) {
  using namespace rr2nw::physics;
  StaticScene result;
  if (scene.GetTerrain()) {
    const double water=scene.GetTerrain()->Waterline();
    if (!std::isfinite(water) || std::abs(water)>1e7) throw std::runtime_error("invalid scene waterline");
    result.waterHeight=water;
  }
  std::map<const CViewObjectModel*, std::uint32_t> modelIds;
  for (const auto& source : scene.StaticPlacements()) {
    if (source.shelter) throw std::runtime_error("shelter collision conversion is not supported");
    auto* model = source.object->Model();
    if (!model) throw std::runtime_error("static placement without model");
    auto found = modelIds.find(model);
    if (found == modelIds.end()) {
      const auto index = static_cast<std::uint32_t>(result.models.size());
      result.models.push_back(ExportModel(*model));
      found = modelIds.emplace(model,index).first;
    }
    StaticPlacement placement{};
    placement.model = found->second;
    const auto& transform = source.object->GetDir();
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 4; ++column) {
        const double value = transform.m[row][column];
        placement.transform[row][column] = value;
      }
    ValidatePlacement(placement);
    result.placements.push_back(placement);
  }
  return result;
}
