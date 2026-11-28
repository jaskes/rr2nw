#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Physics/Body/BodyID.h>

namespace JPH { class PhysicsSystem; }
namespace rr2nw::physics {
bool ValidFlight(const BodyDefinition& definition);
bool SameFlight(const FlightProfile& a,const FlightProfile& b);
JPH::Quat RotorHeading(JPH::Quat rotation);
struct FlightContact {
  FlightGround state=FlightGround::Airborne;
  bool gearTrim=false;
  JPH::Vec3 normal=JPH::Vec3::sZero();
};
void StepFlight(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,const FlightIntent& intent,
    const FlightContact& ground,std::optional<std::array<double,2>>& station);
}
