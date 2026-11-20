#include "SceneGeometryProbe.h"
#include "BackendFixture.h"
#include "RetailMotionAdmission.h"

#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <limits>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

namespace {
using namespace rr2nw::admission;
using namespace rr2nw::physics;

JPH::RefConst<JPH::Shape> MakeMesh(const TriangleMesh& mesh, Point3 origin = {0,0,0}) {
  JPH::TriangleList triangles;
  triangles.reserve(mesh.triangles.size());
  auto vertex = [&](std::uint32_t i) {
    const auto& p = mesh.vertices.at(i);
    return JPH::Float3(float(p.x-origin.x),float(p.y-origin.y),float(p.z-origin.z));
  };
  for (const auto t : mesh.triangles)
    triangles.emplace_back(vertex(t.a),vertex(t.b),vertex(t.c));
  const auto shape = JPH::MeshShapeSettings(triangles).Create();
  Require(!shape.HasError(), "static collision mesh rejected");
  return shape.Get();
}

class OnlyBody final : public JPH::BodyFilter {
 public:
  explicit OnlyBody(JPH::BodyID body) : id(body) {}
  bool ShouldCollide(const JPH::BodyID& body) const override { return body == id; }
 private:
  JPH::BodyID id;
};

JPH::RVec3 Vector(Point3 p) { return {p.x,p.y,p.z}; }

std::size_t PrivateBytes() {
  PROCESS_MEMORY_COUNTERS_EX memory{};
  memory.cb = sizeof(memory);
  Require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)) != FALSE,
          "process memory query failed");
  return memory.PrivateUsage;
}

void FreeAddressSpace(std::uint64_t& total, std::uint64_t& largest) {
  total = largest = 0;
  std::uintptr_t address = 0;
  MEMORY_BASIC_INFORMATION region{};
  while (VirtualQuery(reinterpret_cast<void*>(address),&region,sizeof(region))) {
    if (region.State == MEM_FREE) { total += region.RegionSize; largest=(std::max)(largest,std::uint64_t(region.RegionSize)); }
    const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
    if (next <= address) break;
    address = next;
  }
}

JPH::Quat Rotation(const StaticPlacement& placement) {
  const auto& m = placement.transform;
  JPH::Mat44 matrix(JPH::Vec4(float(m[0][0]),float(m[1][0]),float(m[2][0]),0),
                    JPH::Vec4(float(m[0][1]),float(m[1][1]),float(m[2][1]),0),
                    JPH::Vec4(float(m[0][2]),float(m[1][2]),float(m[2][2]),0),
                    JPH::Vec4(0,0,0,1));
  return matrix.GetQuaternion().Normalized();
}
}

void ProbeSceneGeometry(const rr2nw::physics::StaticScene& scene,
                        const rr2nw::physics::LegacyTerrain& terrain, bool motion,
                        const std::vector<SceneRayExpectation>& contourRays) {
  const auto started = std::chrono::steady_clock::now();
  const auto privateBefore = PrivateBytes();
  Registration registration;
  World world(16384);
  std::vector<JPH::RefConst<JPH::Shape>> shapes;
  for (const auto& model : scene.models)
    shapes.push_back(model.mesh.triangles.empty() ? nullptr : MakeMesh(model.mesh));
  std::vector<JPH::BodyID> placed;
  unsigned empty = 0;
  for (const auto& placement : scene.placements) {
    const auto shape = shapes.at(placement.model);
    if (!shape) { placed.emplace_back(); ++empty; continue; }
    placed.push_back(world.Add(shape, Vector(TransformPoint(placement,{0,0,0})),
        JPH::EMotionType::Static, JPH::EMotionQuality::Discrete, 0, Rotation(placement)));
  }
  // Tile origins keep float mesh coordinates local. All 512x512 source cells
  // participate; no camera-dependent geometry selection or reduced terrain.
  for (std::uint32_t row = 0; row < terrain.height; row += 64)
    for (std::uint32_t x = 0; x < terrain.width; x += 64) {
      const auto mesh = BuildTerrainMesh(terrain,{x,row,64,64});
      const auto origin = mesh.vertices.front();
      world.Add(MakeMesh(mesh,origin), Vector(origin));
    }
  world.physics.OptimizeBroadPhase();
  const auto built = std::chrono::steady_clock::now();
  unsigned rays = 0;
  double maximumError = 0;
  for (std::size_t index = 0; index < scene.placements.size(); ++index) {
    if (placed[index].IsInvalid()) continue;
    const auto& placement = scene.placements[index];
    const auto& mesh = scene.models.at(placement.model).mesh;
    OnlyBody body(placed[index]);
    // One well-conditioned sample from each quarter of each placed model.
    for (std::size_t part = 0; part < 4; ++part) {
      double area = 0;
      const Triangle* chosen = nullptr;
      for (auto i = mesh.triangles.size()*part/4; i < mesh.triangles.size()*(part+1)/4; ++i) {
        const auto t = mesh.triangles[i];
        const auto a = Vector(mesh.vertices[t.a]), b = Vector(mesh.vertices[t.b]), c = Vector(mesh.vertices[t.c]);
        const double candidate = (b-a).Cross(c-a).LengthSq();
        if (candidate > area) { area = candidate; chosen = &mesh.triangles[i]; }
      }
      if (!chosen || area < 1e-8) continue;
      const auto a = Vector(TransformPoint(placement,mesh.vertices[chosen->a]));
      const auto b = Vector(TransformPoint(placement,mesh.vertices[chosen->b]));
      const auto c = Vector(TransformPoint(placement,mesh.vertices[chosen->c]));
      const auto normal = JPH::Vec3((b-a).Cross(c-a).Normalized());
      const auto expected = (a+b+c)/3.0;
      const JPH::RRayCast ray(expected + normal*0.02f, normal*-0.04f);
      JPH::AllHitCollisionCollector<JPH::CastRayCollector> hits;
      world.physics.GetNarrowPhaseQuery().CastRay(ray,{},hits,{}, {}, body);
      if (!hits.HadHit()) {
        std::cerr << "static-ray missed placement=" << index << " model=" << placement.model << " part=" << part << '\n';
        throw std::runtime_error("placed static mesh ray missed");
      }
      // Adjacent convex pieces can contain another face along this short ray.
      // Require the expected source surface among all hits, not necessarily
      // the nearest one from a different piece of the same compound mesh.
      double error = std::numeric_limits<double>::max();
      for (const auto& hit : hits.mHits)
        error = (std::min)(error,(ray.GetPointOnRay(hit.mFraction)-expected).Length());
      if (error >= 0.002)
        std::cerr << "static-ray displaced placement=" << index << " model=" << placement.model
                  << " part=" << part << " error=" << error << '\n';
      maximumError = (std::max)(maximumError,error);
      ++rays;
    }
  }
  Require(rays > 0 && maximumError < 0.002, "placed static collision differs from source transform");
  for (const auto& expected:contourRays) for (float direction:{-1.0f,1.0f}) {
    const auto point=Vector(expected.point);
    const JPH::Vec3 normal(float(expected.normal.x),float(expected.normal.y),float(expected.normal.z));
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> hits;
    JPH::RayCastSettings settings;
    settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
    world.physics.GetNarrowPhaseQuery().CastRay(
        JPH::RRayCast(point+normal*(.02f*direction),normal*(-.04f*direction)),settings,hits);
    Require(hits.HadHit()==expected.hit,"whole-scene contour regression ray differs from independent expectation");
  }
  const auto ended = std::chrono::steady_clock::now();
  std::uint64_t freeBytes = 0, largestFree = 0;
  FreeAddressSpace(freeBytes,largestFree);
  constexpr double mib = 1024.0*1024.0;
  const auto privateAfter = PrivateBytes();
  Require(freeBytes >= 512ull*1024*1024,"static world violates Win32 free address-space reserve");
  std::cout << "scene-backend PASS bodies=" << world.owned.size() << " empty_placements=" << empty
            << " terrain_cells=" << terrain.width*terrain.height << " static_rays=" << rays
            << " contour_rays=" << contourRays.size()*2
            << " maximum_error=" << maximumError
            << " build_ms=" << std::chrono::duration<double,std::milli>(built-started).count()
            << " query_ms=" << std::chrono::duration<double,std::milli>(ended-built).count()
            << " private_delta_mib=" << (double(privateAfter)-privateBefore)/mib
            << " free_va_mib=" << freeBytes/mib << " largest_free_va_mib=" << largestFree/mib << '\n';
  if (motion) ProbeRetailMotion(world, terrain);
}
