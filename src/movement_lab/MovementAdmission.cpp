#include "BackendFixture.h"
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/StateRecorderImpl.h>

#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>
#include "LegacyTerrain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

void TerrainDecoderAdmission();

namespace {
using namespace rr2nw::admission;

void ContactAndRestore() {
  World w;
  w.Add(new JPH::BoxShape(JPH::Vec3(100, 1, 100)), JPH::RVec3(0, -1, 0));
  const auto box = w.Add(new JPH::BoxShape(JPH::Vec3(0.5f, 0.5f, 0.5f)),
      JPH::RVec3(0, 3, 0), JPH::EMotionType::Dynamic);
  w.Step(400);
  auto& bodies = w.physics.GetBodyInterface();
  const auto resting = bodies.GetPosition(box);
  Require(std::abs(resting.GetY() - 0.5) < 0.02, "box did not rest on floor");
  bodies.SetLinearVelocity(box, JPH::Vec3(5, 0, 0));
  w.Step(7);
  JPH::StateRecorderImpl checkpoint;
  w.physics.SaveState(checkpoint);
  w.Step(2000);
  JPH::StateRecorderImpl expected;
  w.physics.SaveState(expected);
  checkpoint.Rewind();
  Require(w.physics.RestoreState(checkpoint), "restore rejected unchanged topology");
  w.Step(2000);
  JPH::StateRecorderImpl actual;
  w.physics.SaveState(actual);
  Require(expected.IsEqual(actual), "2000-step continuation differs after restore");
  std::cout << "PASS contact-and-restore steps=2000 floor_y=" << resting.GetY() << '\n';
}

void ContinuousCollision() {
  World w;
  w.Add(new JPH::BoxShape(JPH::Vec3(0.025f, 5, 5), 0.01f), JPH::RVec3::sZero());
  const auto sphere = w.Add(new JPH::SphereShape(0.2f), JPH::RVec3(-5, 0, 0),
      JPH::EMotionType::Dynamic, JPH::EMotionQuality::LinearCast);
  auto& bodies = w.physics.GetBodyInterface();
  bodies.SetLinearVelocity(sphere, JPH::Vec3(500, 0, 0));
  w.Step(8);
  Require(bodies.GetPosition(sphere).GetX() < -0.19,
          "CCD sphere crossed a 5 cm wall");
  std::cout << "PASS continuous-collision wall_thickness=0.05\n";
}

class CharacterQueryFilter final : public JPH::ObjectLayerFilter {
 public:
  bool ShouldCollide(JPH::ObjectLayer layer) const override {
    // Virtual characters collide with each other through their dedicated
    // query interface. Counting their inner proxies again doubles contacts.
    return layer != kCharacterProxy;
  }
};

void CharacterContactAndRestore() {
  World w;
  const auto floor = w.Add(new JPH::BoxShape(JPH::Vec3(20, 1, 20)), JPH::RVec3(0, -1, 0));
  JPH::CharacterVirtualSettings settings;
  settings.mShape = new JPH::CapsuleShape(0.6f, 0.4f);
  settings.mInnerBodyShape = new JPH::CapsuleShape(0.6f, 0.38f);
  settings.mInnerBodyLayer = kCharacterProxy;
  JPH::CharacterVsCharacterCollisionSimple collisions;
  JPH::CharacterVirtual left(&settings, JPH::RVec3(-4, 1.02, 0),
                             JPH::Quat::sIdentity(), 1, &w.physics);
  // The default ID comes from the settings constructor, not the instance.
  // Each character must have its own stable ID even when sharing shapes.
  settings.mID = JPH::CharacterID::sNextCharacterID();
  JPH::CharacterVirtual right(&settings, JPH::RVec3(4, 1.02, 0),
                              JPH::Quat::sIdentity(), 2, &w.physics);
  collisions.Add(&left);
  collisions.Add(&right);
  left.SetCharacterVsCharacterCollision(&collisions);
  right.SetCharacterVsCharacterCollision(&collisions);
  CharacterQueryFilter filter;
  JPH::CharacterVirtual::ExtendedUpdateSettings movement;
  movement.mWalkStairsStepUp = JPH::Vec3::sZero();
  movement.mStickToFloorStepDown = JPH::Vec3(0, -0.15f, 0);
  auto advance = [&](unsigned steps) {
    for (unsigned i = 0; i < steps; ++i) {
      for (auto* character : {&left, &right}) {
        const auto vertical = character->IsSupported() ? 0.0f :
            character->GetLinearVelocity().GetY();
        character->SetLinearVelocity(JPH::Vec3(character == &left ? 2.0f : -2.0f,
            vertical - 9.81f * kStep, 0));
        character->ExtendedUpdate(kStep, w.physics.GetGravity(), movement,
            w.physics.GetDefaultBroadPhaseLayerFilter(kDynamic), filter,
            {}, {}, w.allocator);
        Require(!character->GetMaxHitsExceeded(), "character contact capacity exceeded");
      }
      w.Step();
      Require(right.GetPosition().GetX() - left.GetPosition().GetX() >= 0.78,
              "opposing characters overlap or pass through each other");
      Require(left.GetPosition().GetY() < 1.06 && right.GetPosition().GetY() < 1.06,
              "opposing characters climbed each other");
    }
  };
  advance(240);
  Require(left.GetPosition().GetX() > -1 && right.GetPosition().GetX() < 1,
          "characters did not move to their encounter");
  Require(left.GetGroundBodyID() == floor && right.GetGroundBodyID() == floor,
          "character support is not the floor");
  JPH::StateRecorderImpl savedWorld, savedLeft, savedRight;
  w.physics.SaveState(savedWorld);
  left.SaveState(savedLeft);
  right.SaveState(savedRight);
  advance(2000);
  JPH::StateRecorderImpl expectedWorld, expectedLeft, expectedRight;
  w.physics.SaveState(expectedWorld);
  left.SaveState(expectedLeft);
  right.SaveState(expectedRight);
  savedWorld.Rewind(); savedLeft.Rewind(); savedRight.Rewind();
  Require(w.physics.RestoreState(savedWorld), "character world restore failed");
  left.RestoreState(savedLeft);
  right.RestoreState(savedRight);
  advance(2000);
  JPH::StateRecorderImpl actualWorld, actualLeft, actualRight;
  w.physics.SaveState(actualWorld);
  left.SaveState(actualLeft);
  right.SaveState(actualRight);
  Require(expectedWorld.IsEqual(actualWorld) && expectedLeft.IsEqual(actualLeft) &&
      expectedRight.IsEqual(actualRight), "character continuation differs after restore");
  std::cout << "PASS opposing-characters-and-restore steps=2000\n";
}

void ChassisAdmission() {
  World w;
  w.Add(new JPH::BoxShape(JPH::Vec3(100, 1, 100)), JPH::RVec3(0, -1, 0));
  const auto bodyID = w.Add(new JPH::BoxShape(JPH::Vec3(0.9f, 0.2f, 2)),
      JPH::RVec3(0, 1, 0), JPH::EMotionType::Dynamic, JPH::EMotionQuality::LinearCast, 1500);
  JPH::VehicleConstraintSettings settings;
  settings.mMaxPitchRollAngle = JPH::DegreesToRadians(45.0f);
  for (int i = 0; i < 4; ++i) {
    auto* wheel = new JPH::WheelSettingsWV;
    wheel->mPosition = JPH::Vec3(i % 2 == 0 ? 0.9f : -0.9f, -0.18f, i < 2 ? 1.4f : -1.4f);
    wheel->mRadius = 0.3f;
    wheel->mWidth = 0.1f;
    wheel->mSuspensionMinLength = 0.2f;
    wheel->mSuspensionMaxLength = 0.6f;
    wheel->mMaxSteerAngle = i < 2 ? JPH::DegreesToRadians(30.0f) : 0.0f;
    settings.mWheels.push_back(wheel);
  }
  auto* drive = new JPH::WheeledVehicleControllerSettings;
  drive->mDifferentials.resize(2);
  for (int i = 0; i < 2; ++i) {
    drive->mDifferentials[i].mLeftWheel = 2 * i;
    drive->mDifferentials[i].mRightWheel = 2 * i + 1;
    drive->mDifferentials[i].mEngineTorqueRatio = 0.5f;
  }
  settings.mController = drive;
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  {
    JPH::BodyLockWrite lock(w.physics.GetBodyLockInterface(), bodyID);
    Require(lock.Succeeded(), "chassis body lock failed");
    vehicle = new JPH::VehicleConstraint(lock.GetBody(), settings);
  }
  vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterCastSphere(kDynamic, 0.05f));
  w.physics.AddConstraint(vehicle);
  w.physics.AddStepListener(vehicle);
  // Detach even when a requirement throws, before World destroys the chassis.
  struct ConstraintLifetime {
    World& world;
    JPH::VehicleConstraint* constraint;
    ~ConstraintLifetime() {
      world.physics.RemoveStepListener(constraint);
      world.physics.RemoveConstraint(constraint);
    }
  } lifetime{w, vehicle};
  w.Step(320);
  for (const auto* wheel : vehicle->GetWheels())
    Require(wheel->HasContact(), "chassis did not obtain four floor contacts");
  auto* controller = static_cast<JPH::WheeledVehicleController*>(vehicle->GetController());
  controller->SetDriverInput(1, 0, 0, 0);
  w.Step(240);
  const auto position = w.physics.GetBodyInterface().GetPosition(bodyID);
  Require(position.GetZ() > 3 && position.GetY() > 0.4 && position.GetY() < 1.3,
          "chassis did not drive along the floor");
  JPH::StateRecorderImpl saved;
  w.physics.SaveState(saved);
  w.Step(160);
  JPH::StateRecorderImpl expected;
  w.physics.SaveState(expected);
  saved.Rewind();
  Require(w.physics.RestoreState(saved), "chassis restore failed");
  w.Step(160);
  JPH::StateRecorderImpl actual;
  w.physics.SaveState(actual);
  Require(expected.IsEqual(actual), "chassis/controller continuation differs after restore");
  std::cout << "PASS chassis-drive-and-restore distance=" << position.GetZ() << '\n';
}

void TrackedAdmission() {
  World world;
  world.Add(new JPH::BoxShape(JPH::Vec3(100,1,100)),JPH::RVec3(0,-1,0));
  const auto body = world.Add(new JPH::BoxShape(JPH::Vec3(2.5f,0.7f,4.5f)),
      JPH::RVec3(0,1.5,0),JPH::EMotionType::Dynamic,JPH::EMotionQuality::LinearCast,4000);
  JPH::VehicleConstraintSettings settings;
  settings.mMaxPitchRollAngle = JPH::DegreesToRadians(45.0f);
  auto* drive = new JPH::TrackedVehicleControllerSettings;
  settings.mController = drive;
  for (unsigned side = 0; side < 2; ++side) {
    auto& track = drive->mTracks[side];
    for (unsigned i = 0; i < 3; ++i) {
      auto* wheel = new JPH::WheelSettingsTV;
      wheel->mPosition = JPH::Vec3(side == 0 ? 2.4f : -2.4f,-0.5f,3.5f*(float(i)-1));
      wheel->mRadius = 0.7f;
      wheel->mWidth = 0.3f;
      wheel->mSuspensionMinLength = 0.15f;
      wheel->mSuspensionMaxLength = 0.45f;
      wheel->mSuspensionSpring.mDamping = 1.0f;
      track.mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
      settings.mWheels.push_back(wheel);
    }
    track.mDrivenWheel = track.mWheels.back();
  }
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  {
    JPH::BodyLockWrite lock(world.physics.GetBodyLockInterface(),body);
    Require(lock.Succeeded(),"tracked body lock failed");
    vehicle = new JPH::VehicleConstraint(lock.GetBody(),settings);
  }
  vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterCastSphere(kDynamic,0.15f));
  world.physics.AddConstraint(vehicle);
  world.physics.AddStepListener(vehicle);
  struct Lifetime {
    World& world; JPH::VehicleConstraint* vehicle;
    ~Lifetime() { world.physics.RemoveStepListener(vehicle); world.physics.RemoveConstraint(vehicle); }
  } lifetime{world,vehicle};
  world.Step(320);
  for (const auto* wheel : vehicle->GetWheels()) Require(wheel->HasContact(),"track lacks support");
  auto* controller = static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
  controller->SetDriverInput(1,1,1,0);
  world.Step(320);
  const auto forward = world.physics.GetBodyInterface().GetPosition(body);
  Require(forward.GetZ() > 3 && forward.GetY() > 1.1 && forward.GetY() < 1.8,
          "tracked chassis failed to drive with support");
  controller->SetDriverInput(1,0.5f,1,0);
  JPH::StateRecorderImpl saved;
  world.physics.SaveState(saved);
  world.Step(160);
  const auto facing = world.physics.GetBodyInterface().GetRotation(body)*JPH::Vec3::sAxisZ();
  Require(std::abs(facing.GetX()) > 0.01f,"differential tracks did not turn chassis");
  JPH::StateRecorderImpl expected;
  world.physics.SaveState(expected);
  saved.Rewind();
  Require(world.physics.RestoreState(saved),"tracked restore failed");
  world.Step(160);
  JPH::StateRecorderImpl actual;
  world.physics.SaveState(actual);
  Require(expected.IsEqual(actual),"tracked differential continuation changed after restore");
  std::cout << "PASS tracked-drive-turn-restore distance=" << forward.GetZ() << '\n';
}

void FlightAdmission() {
  World world;
  world.Add(new JPH::BoxShape(JPH::Vec3(20,1,20)),JPH::RVec3(0,-1,0));
  world.Add(new JPH::BoxShape(JPH::Vec3(10,10,0.05f),0.01f),JPH::RVec3(0,10,12));
  constexpr float mass = 5000;
  const auto body = world.Add(new JPH::BoxShape(JPH::Vec3(3.5f,1,2.5f)),
      JPH::RVec3(0,8,0),JPH::EMotionType::Dynamic,JPH::EMotionQuality::LinearCast,mass);
  auto& bodies = world.physics.GetBodyInterface();
  auto advance = [&](unsigned steps) {
    for (unsigned i = 0; i < steps; ++i) {
      const auto position = bodies.GetPosition(body);
      const auto velocity = bodies.GetLinearVelocity(body);
      // Minimal arcade thrust: requested velocity plus altitude hold. The
      // collision solver retains ownership of position and contact impulses.
      const auto desired = JPH::Vec3(0,float(8-position.GetY())*2,5);
      const auto acceleration = (desired-velocity)*2-world.physics.GetGravity();
      bodies.AddForce(body,mass*acceleration);
      world.Step();
      const auto accepted = bodies.GetPosition(body);
      Require(std::abs(accepted.GetY()-8) < 0.1 && accepted.GetZ() < 9.55,
              "flying body lost altitude or crossed a wall");
    }
  };
  advance(400);
  Require(bodies.GetPosition(body).GetZ() > 9.3,"flying body never reached wall contact");
  JPH::StateRecorderImpl saved;
  world.physics.SaveState(saved);
  advance(160);
  JPH::StateRecorderImpl expected;
  world.physics.SaveState(expected);
  saved.Rewind();
  Require(world.physics.RestoreState(saved),"flying restore failed");
  advance(160);
  JPH::StateRecorderImpl actual;
  world.physics.SaveState(actual);
  Require(expected.IsEqual(actual),"flying contact continuation changed after restore");
  std::cout << "PASS flight-thrust-hover-wall-restore\n";
}

void AddTerrain(World& world, const rr2nw::physics::TriangleMesh& mesh) {
  Require(!mesh.vertices.empty(), "empty terrain mesh");
  const auto origin = mesh.vertices.front();
  const auto vertex = [&](std::uint32_t index) {
    const auto p = mesh.vertices.at(index);
    return JPH::Float3(float(p.x - origin.x), float(p.y - origin.y), float(p.z - origin.z));
  };
  JPH::TriangleList triangles;
  triangles.reserve(mesh.triangles.size());
  for (const auto t : mesh.triangles)
    triangles.emplace_back(vertex(t.a), vertex(t.b), vertex(t.c));
  JPH::MeshShapeSettings settings(triangles);
  const auto shape = settings.Create();
  Require(!shape.HasError(), "terrain collision mesh rejected by backend");
  world.Add(shape.Get(), JPH::RVec3(origin.x, origin.y, origin.z));
}

double RayHeight(World& world, double x, double z, double top,
                 JPH::Vec3* normal = nullptr) {
  const JPH::RRayCast ray(JPH::RVec3(x, top, z), JPH::Vec3(0, float(-top - 10), 0));
  JPH::RayCastResult hit;
  Require(world.physics.GetNarrowPhaseQuery().CastRay(ray, hit), "terrain ray missed ground");
  const auto point = ray.GetPointOnRay(hit.mFraction);
  JPH::BodyLockRead lock(world.physics.GetBodyLockInterface(), hit.mBodyID);
  Require(lock.Succeeded(), "terrain body lock failed");
  const auto surfaceNormal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
  Require(surfaceNormal.GetY() > 0, "terrain triangle winding is not upward");
  if (normal) *normal = surfaceNormal;
  return point.GetY();
}

void TerrainAdmission() {
  const rr2nw::physics::StaticPlacement turned{0,{{0,0,1,12},{0,1,0,5},{-1,0,0,-20}}};
  rr2nw::physics::ValidatePlacement(turned);
  const auto transformed = rr2nw::physics::TransformPoint(turned,{2,3,4});
  Require(transformed.x == 16 && transformed.y == 8 && transformed.z == -22,
          "rigid transform convention differs from analytic pose");
  for (int invalidKind = 0; invalidKind < 3; ++invalidKind) {
    auto invalidPlacement = turned;
    invalidPlacement.transform[0][2] = invalidKind == 0 ? 2.0 :
        invalidKind == 1 ? -1.0 : std::numeric_limits<double>::quiet_NaN();
    bool rejected = false;
    try { rr2nw::physics::ValidatePlacement(invalidPlacement); }
    catch (const std::runtime_error&) { rejected = true; }
    Require(rejected,"non-rigid or non-finite static placement accepted");
  }
  const rr2nw::physics::LegacyTerrain terrain{2, 2, 2.0, 0.25, {0,10,20,40}};
  const auto mesh = rr2nw::physics::BuildTerrainMesh(terrain, {0,0,1,1});
  Require(mesh.vertices.size() == 4 && mesh.triangles.size() == 2,
          "analytic terrain has wrong topology");
  World world;
  AddTerrain(world, mesh);
  // Independent known answers on opposite sides of the 00->11 diagonal.
  JPH::Vec3 lowerNormal, upperNormal;
  Require(std::abs(RayHeight(world, 1.5, -0.5, 30, &lowerNormal) - 7.5) < 0.0001,
          "lower terrain half-cell differs from analytic height");
  Require(std::abs(RayHeight(world, 0.5, -1.5, 30, &upperNormal) - 10.0) < 0.0001,
          "upper terrain half-cell differs from analytic height");
  // dy/dx and dy/d(-z), calculated directly from the fixture heights.
  // Legacy GetPlane used h11-h00 instead of h11-h10 for the lower half's Z.
  Require((lowerNormal - JPH::Vec3(-5, 2, 15).Normalized()).Length() < 0.00001f &&
          (upperNormal - JPH::Vec3(-10, 2, 10).Normalized()).Length() < 0.00001f,
          "terrain normal differs from its height plane");
  const auto edge = rr2nw::physics::BuildTerrainMesh(terrain, {1,1,1,1});
  Require(edge.vertices.back().x == 4 && edge.vertices.back().z == -4 && edge.vertices.back().y == 0,
          "finite terrain edge does not preserve wrapped height sample");
  bool rejected = false;
  try { rr2nw::physics::BuildTerrainMesh(terrain, {1,1,2,1}); }
  catch (const std::runtime_error&) { rejected = true; }
  Require(rejected, "out-of-bounds terrain patch accepted");
  auto invalid = terrain;
  invalid.cellSize = std::numeric_limits<double>::infinity();
  rejected = false;
  try { rr2nw::physics::BuildTerrainMesh(invalid, {0,0,1,1}); }
  catch (const std::runtime_error&) { rejected = true; }
  Require(rejected, "non-finite terrain scale accepted");
  std::cout << "PASS terrain-diagonal-winding-bounds\n";
}

void RetailTerrainAdmission(const std::filesystem::path& directory) {
  const auto terrain = rr2nw::physics::LoadLegacyTerrain(directory / "1.sce", directory / "covh7.spr");
  // A bounded real central patch, with both triangle halves sampled in every
  // fourth cell. Static buildings are intentionally not claimed by this gate.
  constexpr std::uint32_t begin = 192, span = 64;
  const auto mesh = rr2nw::physics::BuildTerrainMesh(terrain, {begin,begin,span,span});
  World world;
  AddTerrain(world, mesh);
  const auto height = [&](std::uint32_t x, std::uint32_t row) {
    return double(terrain.samples[std::size_t(row) * terrain.width + x]) * terrain.cellSize * terrain.heightRatio;
  };
  const double top = 255 * terrain.cellSize * terrain.heightRatio + 10;
  double maximumError = 0;
  unsigned rays = 0;
  for (std::uint32_t row = begin; row < begin + span; row += 4) {
    for (std::uint32_t x = begin; x < begin + span; x += 4) {
      const double h00 = height(x,row), h10 = height(x+1,row);
      const double h01 = height(x,row+1), h11 = height(x+1,row+1);
      for (int half = 0; half < 2; ++half) {
        const double u = half == 0 ? 0.75 : 0.25;
        const double v = half == 0 ? 0.25 : 0.75;
        const double expected = half == 0 ? h00 * 0.25 + h10 * 0.5 + h11 * 0.25 :
            h00 * 0.25 + h01 * 0.5 + h11 * 0.25;
        const auto actual = RayHeight(world, (x+u)*terrain.cellSize, -(row+v)*terrain.cellSize, top);
        maximumError = (std::max)(maximumError, std::abs(actual - expected));
        ++rays;
      }
    }
  }
  Require(maximumError <= 0.001, "real terrain rays differ from source heights");
  std::cout << "PASS retail-terrain level=" << directory.filename().string()
            << " cells=" << span * span << " rays=" << rays
            << " maximum_height_error=" << maximumError
            << " cell_size=" << terrain.cellSize << " (terrain only)\n";
}

template<class T, void (*Destroy)(T*)>
using Owner = std::unique_ptr<T, decltype(Destroy)>;

void NavigationAdmission() {
  rcContext context;
  // Two 10x10 floor islands separated by a 5 m gap. Neither the gap nor
  // unreachable status is inferred from the planner under test.
  const float vertices[] = {0,0,0, 0,0,10, 10,0,10, 10,0,0,
                            15,0,0, 15,0,10, 25,0,10, 25,0,0};
  const int triangles[] = {0,1,2, 0,2,3, 4,5,6, 4,6,7};
  unsigned char areas[4] = {};
  rcConfig config = {};
  config.cs = 0.2f;
  config.ch = 0.1f;
  config.walkableSlopeAngle = 45;
  config.walkableHeight = 20;
  config.walkableClimb = 3;
  config.walkableRadius = 2;
  config.maxVertsPerPoly = 6;
  config.maxSimplificationError = 1.3f;
  config.detailSampleDist = 1.2f;
  config.detailSampleMaxError = 0.1f;
  rcCalcBounds(vertices, 8, config.bmin, config.bmax);
  config.bmin[1] = -1;
  config.bmax[1] = 3;
  rcCalcGridSize(config.bmin, config.bmax, config.cs, &config.width, &config.height);
  Owner<rcHeightfield, rcFreeHeightField> field(rcAllocHeightfield(), rcFreeHeightField);
  Owner<rcCompactHeightfield, rcFreeCompactHeightfield> compact(
      rcAllocCompactHeightfield(), rcFreeCompactHeightfield);
  Owner<rcContourSet, rcFreeContourSet> contours(rcAllocContourSet(), rcFreeContourSet);
  Owner<rcPolyMesh, rcFreePolyMesh> mesh(rcAllocPolyMesh(), rcFreePolyMesh);
  Owner<rcPolyMeshDetail, rcFreePolyMeshDetail> detail(rcAllocPolyMeshDetail(), rcFreePolyMeshDetail);
  Require(field && compact && contours && mesh && detail, "Recast allocation failed");
  Require(rcCreateHeightfield(&context, *field, config.width, config.height,
      config.bmin, config.bmax, config.cs, config.ch), "heightfield creation failed");
  rcMarkWalkableTriangles(&context, 45, vertices, 8, triangles, 4, areas);
  Require(rcRasterizeTriangles(&context, vertices, 8, triangles, areas, 4, *field, 3),
          "rasterization failed");
  rcFilterLedgeSpans(&context, config.walkableHeight, config.walkableClimb, *field);
  rcFilterWalkableLowHeightSpans(&context, config.walkableHeight, *field);
  Require(rcBuildCompactHeightfield(&context, config.walkableHeight,
      config.walkableClimb, *field, *compact), "compact heightfield failed");
  Require(rcErodeWalkableArea(&context, config.walkableRadius, *compact), "erosion failed");
  Require(rcBuildDistanceField(&context, *compact), "distance field failed");
  Require(rcBuildRegions(&context, *compact, 0, 0, 0), "regions failed");
  Require(rcBuildContours(&context, *compact, config.maxSimplificationError, 0, *contours),
          "contours failed");
  Require(rcBuildPolyMesh(&context, *contours, 6, *mesh), "poly mesh failed");
  Require(rcBuildPolyMeshDetail(&context, *mesh, *compact, config.detailSampleDist,
      config.detailSampleMaxError, *detail), "detail mesh failed");
  for (int i = 0; i < mesh->npolys; ++i) mesh->flags[i] = 1;
  dtNavMeshCreateParams params = {};
  params.verts = mesh->verts; params.vertCount = mesh->nverts;
  params.polys = mesh->polys; params.polyAreas = mesh->areas;
  params.polyFlags = mesh->flags; params.polyCount = mesh->npolys;
  params.nvp = mesh->nvp;
  params.detailMeshes = detail->meshes; params.detailVerts = detail->verts;
  params.detailVertsCount = detail->nverts; params.detailTris = detail->tris;
  params.detailTriCount = detail->ntris;
  std::copy(mesh->bmin, mesh->bmin + 3, params.bmin);
  std::copy(mesh->bmax, mesh->bmax + 3, params.bmax);
  params.walkableHeight = 2; params.walkableRadius = 0.4f; params.walkableClimb = 0.3f;
  params.cs = config.cs; params.ch = config.ch; params.buildBvTree = true;
  unsigned char* data = nullptr;
  int size = 0;
  Require(dtCreateNavMeshData(&params, &data, &size), "Detour data creation failed");
  std::unique_ptr<unsigned char, decltype(&dtFree)> dataOwner(data, dtFree);
  Owner<dtNavMesh, dtFreeNavMesh> nav(dtAllocNavMesh(), dtFreeNavMesh);
  Require(nav && dtStatusSucceed(nav->init(data, size, DT_TILE_FREE_DATA)), "nav init failed");
  dataOwner.release();
  Owner<dtNavMeshQuery, dtFreeNavMeshQuery> query(dtAllocNavMeshQuery(), dtFreeNavMeshQuery);
  Require(query && dtStatusSucceed(query->init(nav.get(), 128)), "query init failed");
  const float start[3] = {2,0,2}, reachable[3] = {8,0,8}, unreachable[3] = {20,0,5};
  const float extents[3] = {0.5f,2,0.5f};
  dtQueryFilter filter;
  dtPolyRef startRef = 0, goodRef = 0, badRef = 0;
  Require(dtStatusSucceed(query->findNearestPoly(start, extents, &filter, &startRef, nullptr)) && startRef,
      "start not on mesh");
  Require(dtStatusSucceed(query->findNearestPoly(reachable, extents, &filter, &goodRef, nullptr)) && goodRef,
      "reachable goal not on mesh");
  Require(dtStatusSucceed(query->findNearestPoly(unreachable, extents, &filter, &badRef, nullptr)) && badRef,
      "second island not on mesh");
  dtPolyRef path[32] = {};
  int count = 0;
  auto status = query->findPath(startRef, goodRef, start, reachable, &filter, path, &count, 32);
  Require(dtStatusSucceed(status) && !(status & DT_STATUS_DETAIL_MASK) && count > 0 &&
      path[count - 1] == goodRef, "connected route did not reach goal");
  status = query->findPath(startRef, badRef, start, unreachable, &filter, path, &count, 32);
  Require(dtStatusSucceed(status) && dtStatusDetail(status, DT_PARTIAL_RESULT) &&
      count > 0 && path[count - 1] != badRef, "disconnected route was not partial");
  std::cout << "PASS navigation reachable-and-disconnected islands=2\n";
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  try {
    static_assert(sizeof(void*) == 4, "P0 admission must first exercise the active Win32 ABI");
    Registration registration;
    const auto start = std::chrono::steady_clock::now();
    if (argc == 3 && std::wcscmp(argv[1], L"--retail-level") == 0) {
      RetailTerrainAdmission(std::filesystem::path(argv[2]));
      return 0;
    }
    Require(argc == 1, "usage: rr2nw_movement_admission [--retail-level DIRECTORY]");
    ContactAndRestore();
    ContinuousCollision();
    CharacterContactAndRestore();
    ChassisAdmission();
    TrackedAdmission();
    FlightAdmission();
    TerrainAdmission();
    TerrainDecoderAdmission();
    NavigationAdmission();
    const auto ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    std::cout << "backend-admission PASS pointer_bits=" << 8 * sizeof(void*)
              << " elapsed_ms=" << ms << " (synthetic, not gameplay acceptance)\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "backend-admission FAIL: " << e.what() << '\n';
    return 1;
  }
}
