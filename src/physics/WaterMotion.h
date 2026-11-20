#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>

namespace JPH { class PhysicsSystem; }
namespace rr2nw::physics {
struct BoatIntent { double speed=0,steering=0; };
bool ValidBoat(const BodyDefinition& definition);
bool SameBoat(const BoatProfile& a,const BoatProfile& b);
void StepBoat(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,
    const BoatIntent& intent,double waterHeight,float dt);
}
