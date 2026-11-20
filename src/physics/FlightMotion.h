#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>

namespace JPH { class PhysicsSystem; }
namespace rr2nw::physics {
bool IsFlight(MotionKind kind);
bool ValidFlight(const BodyDefinition& definition);
bool SameFlight(const FlightProfile& a,const FlightProfile& b);
void StepFlight(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,const FlightIntent& intent);
}
