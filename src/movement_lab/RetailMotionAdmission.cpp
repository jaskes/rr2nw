#include "RetailMotionAdmission.h"
#include "BackendFixture.h"
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>

namespace {
using namespace rr2nw::admission;
using Clock = std::chrono::steady_clock;

class StaticOnly final : public JPH::ObjectLayerFilter {
 public: bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer == kStatic; }
};

double Surface(World& world, double x, double z) {
  const JPH::RRayCast ray(JPH::RVec3(x,2000,z),JPH::Vec3(0,-4000,0));
  JPH::RayCastResult hit;
  Require(world.physics.GetNarrowPhaseQuery().CastRay(ray,hit,{},StaticOnly{}),"retail ground ray missed");
  return ray.GetPointOnRay(hit.mFraction).GetY();
}

// Exploratory P0 fixture selection, not route acceptance. A complete empty
// volume above a sampled flat patch is required before any controller runs.
// Selected coordinates are emitted so the exact case can be reproduced.
JPH::RVec3 FindCorridor(World& world, const rr2nw::physics::LegacyTerrain& terrain) {
  JPH::RefConst<JPH::Shape> volume = new JPH::BoxShape(JPH::Vec3(6,12,50));
  const double maximumX = terrain.width*terrain.cellSize;
  const double maximumZ = terrain.height*terrain.cellSize;
  for (double x=128; x<maximumX-128; x+=32)
    for (double z=-128; z>-maximumZ+128; z-=32) {
      const double h = Surface(world,x,z);
      // High dry terrain for this admission; no water physics is asserted.
      if (h < 40) continue;
      bool flat=true;
      for (int dz=-48; dz<=48 && flat; dz+=4)
        for (int dx=-6; dx<=6; dx+=3)
          if (std::abs(Surface(world,x+dx,z+dz)-h)>0.05) { flat=false; break; }
      if (!flat) continue;
      const JPH::RVec3 center(x,h+12.1,z);
      JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hits;
      world.physics.GetNarrowPhaseQuery().CollideShape(volume,JPH::Vec3::sReplicate(1),
          JPH::RMat44::sTranslation(center),{},center,hits,{},StaticOnly{});
      if (!hits.HadHit()) return JPH::RVec3(x,h,z-30);
    }
  throw std::runtime_error("no independently checked flat retail admission corridor");
}

struct Samples {
  std::vector<double> ticks;
  void Add(Clock::time_point start) {
    ticks.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
  }
  void Print(const char* name, unsigned substeps, JPH::RVec3 delta) {
    std::sort(ticks.begin(),ticks.end());
    std::cout << "retail-motion PASS profile=" << name << " substeps=" << substeps
              << " dx=" << delta.GetX() << " dy=" << delta.GetY() << " dz=" << delta.GetZ()
              << " ticks=" << ticks.size() << " p95_ms=" << ticks[ticks.size()*95/100]
              << " p99_ms=" << ticks[ticks.size()*99/100] << '\n';
  }
};

void Character(World& world, JPH::RVec3 ground, unsigned substeps, bool walker) {
  const float radius = walker ? 2.572f : 0.335f;
  const float height = walker ? 5.8f : 2.08f;
  const float dt = 0.025f/substeps;
  JPH::CharacterVirtualSettings settings;
  settings.mShape = new JPH::CapsuleShape(height*0.5f-radius,radius);
  settings.mMaxSlopeAngle = JPH::DegreesToRadians(40);
  const auto start = ground+JPH::Vec3(0,height*0.5f+0.02f,0);
  JPH::CharacterVirtual character(&settings,start,JPH::Quat::sIdentity(),0,&world.physics);
  JPH::CharacterVirtual::ExtendedUpdateSettings update;
  update.mWalkStairsStepUp = JPH::Vec3(0,0.25f,0);
  update.mStickToFloorStepDown = JPH::Vec3(0,-0.25f,0);
  Samples samples;
  auto tick = [&](bool move) {
    const auto time = Clock::now();
    for (unsigned s=0; s<substeps; ++s) {
      const float vy = character.IsSupported() ? 0 : character.GetLinearVelocity().GetY();
      character.SetLinearVelocity(JPH::Vec3(0,vy-9.81f*dt,move ? 4.0f : 0));
      character.ExtendedUpdate(dt,world.physics.GetGravity(),update,{},StaticOnly{},{},{},world.allocator);
      Require(!character.GetMaxHitsExceeded(),"retail character hit capacity");
      world.Step(1,dt);
      const auto position = character.GetPosition();
      Require(std::abs(position.GetY()-start.GetY())<0.08,"retail character lost ground support");
    }
    samples.Add(time);
  };
  for (unsigned i=0; i<40; ++i) tick(false);
  Require(character.IsSupported(),"retail character did not ground");
  for (unsigned i=0; i<160; ++i) tick(true);
  JPH::StateRecorderImpl saved, savedCharacter;
  world.physics.SaveState(saved); character.SaveState(savedCharacter);
  for (unsigned i=0; i<80; ++i) tick(true);
  JPH::StateRecorderImpl expected,expectedCharacter;
  world.physics.SaveState(expected); character.SaveState(expectedCharacter);
  saved.Rewind(); savedCharacter.Rewind();
  Require(world.physics.RestoreState(saved),"retail character world restore");
  character.RestoreState(savedCharacter);
  for (unsigned i=0; i<80; ++i) tick(true);
  JPH::StateRecorderImpl actual,actualCharacter;
  world.physics.SaveState(actual); character.SaveState(actualCharacter);
  Require(expected.IsEqual(actual) && expectedCharacter.IsEqual(actualCharacter),"retail character replay differs");
  const auto delta = character.GetPosition()-start;
  Require(delta.GetZ()>23 && delta.GetZ()<25 && std::abs(delta.GetX())<0.1,"retail character failed straight motion");
  samples.Print(walker ? "walker" : "infantry",substeps,delta);
}

struct BodyLifetime {
  World& world; JPH::BodyID id;
  ~BodyLifetime() { world.Remove(id); }
};

void Chassis(World& world,JPH::RVec3 ground,unsigned substeps,bool tracked) {
  const float dt = 0.025f/substeps;
  // Outer bounds come from the live asset catalogue. Suspension splits the
  // height between chassis and wheels; these are admission, not final handling.
  const float halfWidth=tracked ? 1.5f : 2.5f;
  const float halfLength=tracked ? 3.6915f : 4.6665f;
  const float halfHeight=tracked ? 0.55f : 1.2f;
  const float radius=tracked ? 0.45f : 0.7f;
  const float attachment=-halfHeight+0.1f;
  const float mass=tracked ? 3500.0f : 5000.0f;
  const auto start=ground+JPH::Vec3(0,halfHeight+radius+0.3f,0);
  const auto body=world.Add(new JPH::BoxShape(JPH::Vec3(halfWidth,halfHeight,halfLength)),
      start,JPH::EMotionType::Dynamic,JPH::EMotionQuality::LinearCast,mass);
  BodyLifetime bodyLifetime{world,body};
  JPH::VehicleConstraintSettings settings;
  settings.mMaxPitchRollAngle=JPH::DegreesToRadians(45);
  auto* tv=tracked ? new JPH::TrackedVehicleControllerSettings : nullptr;
  auto* wv=tracked ? nullptr : new JPH::WheeledVehicleControllerSettings;
  settings.mController=tracked ? static_cast<JPH::VehicleControllerSettings*>(tv) : wv;
  for (unsigned side=0; side<2; ++side)
    for (unsigned axle=0; axle<3; ++axle) {
      JPH::WheelSettings* wheel=tracked ? static_cast<JPH::WheelSettings*>(new JPH::WheelSettingsTV) : new JPH::WheelSettingsWV;
      wheel->mPosition=JPH::Vec3((side==0 ? 1 : -1)*(halfWidth-0.1f),attachment,(float(axle)-1)*(halfLength-0.7f));
      wheel->mRadius=radius;
      wheel->mWidth=0.25f;
      wheel->mSuspensionMinLength=0.15f;
      wheel->mSuspensionMaxLength=0.45f;
      wheel->mSuspensionSpring.mDamping=1;
      if (tracked) tv->mTracks[side].mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
      else static_cast<JPH::WheelSettingsWV*>(wheel)->mMaxSteerAngle=0;
      settings.mWheels.push_back(wheel);
    }
  if (tracked) {
    for (auto& track : tv->mTracks) track.mDrivenWheel=track.mWheels.back();
  } else {
    wv->mDifferentials.resize(3);
    for (int i=0; i<3; ++i) {
      wv->mDifferentials[i].mLeftWheel=i;
      wv->mDifferentials[i].mRightWheel=i+3;
      wv->mDifferentials[i].mEngineTorqueRatio=1.0f/3;
    }
  }
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  {
    JPH::BodyLockWrite lock(world.physics.GetBodyLockInterface(),body);
    Require(lock.Succeeded(),"retail chassis lock");
    vehicle=new JPH::VehicleConstraint(lock.GetBody(),settings);
  }
  vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterCastSphere(kDynamic,0.12f));
  world.physics.AddConstraint(vehicle); world.physics.AddStepListener(vehicle);
  struct ConstraintLifetime {
    World& world; JPH::VehicleConstraint* vehicle;
    ~ConstraintLifetime() { world.physics.RemoveStepListener(vehicle); world.physics.RemoveConstraint(vehicle); }
  } lifetime{world,vehicle};
  auto& bodies=world.physics.GetBodyInterface();
  Samples samples;
  auto tick=[&](bool move) {
    const auto time=Clock::now();
    for (unsigned s=0; s<substeps; ++s) {
      const float speed=bodies.GetLinearVelocity(body).GetZ();
      const float throttle=move ? std::clamp((5.0f-speed)*0.3f,0.0f,1.0f) : 0;
      if (tracked) static_cast<JPH::TrackedVehicleController*>(vehicle->GetController())->SetDriverInput(throttle,1,1,move ? 0.0f : 1.0f);
      else static_cast<JPH::WheeledVehicleController*>(vehicle->GetController())->SetDriverInput(throttle,0,move ? 0.0f : 1.0f,0);
      world.Step(1,dt);
      const auto p=bodies.GetPosition(body);
      Require(std::isfinite(p.GetY()) && p.GetY()>ground.GetY()+halfHeight && p.GetY()<start.GetY()+0.2,
              "retail chassis lost support or penetrated ground");
      Require(std::abs(p.GetX()-start.GetX())<1 && p.GetZ()<start.GetZ()+65,"retail chassis left verified corridor");
    }
    samples.Add(time);
  };
  for (unsigned i=0; i<160; ++i) tick(false);
  for (const auto* wheel : vehicle->GetWheels()) Require(wheel->HasContact(),"retail chassis wheel has no contact");
  for (unsigned i=0; i<160; ++i) tick(true);
  JPH::StateRecorderImpl saved; world.physics.SaveState(saved);
  for (unsigned i=0; i<80; ++i) tick(true);
  JPH::StateRecorderImpl expected; world.physics.SaveState(expected);
  saved.Rewind(); Require(world.physics.RestoreState(saved),"retail chassis restore");
  for (unsigned i=0; i<80; ++i) tick(true);
  JPH::StateRecorderImpl actual; world.physics.SaveState(actual);
  Require(expected.IsEqual(actual),"retail chassis replay differs");
  const auto delta=bodies.GetPosition(body)-start;
  Require(delta.GetZ()>8,"retail chassis made insufficient progress");
  for (const auto* wheel : vehicle->GetWheels()) Require(wheel->HasContact(),"retail moving chassis lost contact");
  samples.Print(tracked ? "tracked" : "roller",substeps,delta);
}

void Flight(World& world,JPH::RVec3 ground,unsigned substeps) {
  const float dt=0.025f/substeps, mass=5000;
  const auto start=ground+JPH::Vec3(0,10,0);
  const auto body=world.Add(new JPH::BoxShape(JPH::Vec3(3.5715f,2.1165f,4.463f)),start,
      JPH::EMotionType::Dynamic,JPH::EMotionQuality::LinearCast,mass);
  BodyLifetime lifetime{world,body};
  auto& bodies=world.physics.GetBodyInterface();
  Samples samples;
  for (unsigned i=0; i<240; ++i) {
    const auto time=Clock::now();
    for (unsigned s=0; s<substeps; ++s) {
      const auto p=bodies.GetPosition(body);
      const auto desired=JPH::Vec3(0,float(start.GetY()-p.GetY())*2,5);
      bodies.AddForce(body,mass*((desired-bodies.GetLinearVelocity(body))*2-world.physics.GetGravity()));
      world.Step(1,dt);
      Require(std::abs(bodies.GetPosition(body).GetY()-start.GetY())<0.1,"retail flight altitude drift");
    }
    samples.Add(time);
  }
  const auto delta=bodies.GetPosition(body)-start;
  Require(delta.GetZ()>25 && delta.GetZ()<31,"retail flight failed forward motion");
  samples.Print("air",substeps,delta);
}
}

void ProbeRetailMotion(rr2nw::admission::World& world,const rr2nw::physics::LegacyTerrain& terrain) {
  const auto ground=FindCorridor(world,terrain);
  std::cout << std::setprecision(12) << "retail-corridor x=" << ground.GetX()
            << " y=" << ground.GetY() << " z=" << ground.GetZ()
            << " width=12 length=100 clearance=24 sampled_height_variation=0.05\n";
  for (unsigned substeps : {1u,2u}) {
    Character(world,ground,substeps,false);
    Character(world,ground,substeps,true);
    Chassis(world,ground,substeps,false);
    Chassis(world,ground,substeps,true);
    Flight(world,ground,substeps);
  }
}
