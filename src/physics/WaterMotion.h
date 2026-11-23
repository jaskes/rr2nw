#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>

namespace JPH { class PhysicsSystem; class Shape; }
namespace rr2nw::physics {
struct BoatIntent { double speed=0,steering=0,immersion=0; };
struct SwimIntent { Point3 velocity{0,0,0}; double steering=0; };
bool ValidBoat(const BodyDefinition& definition);
bool SameBoat(const BoatProfile& a,const BoatProfile& b);
bool ValidSwim(const BodyDefinition& definition);
bool SameSwim(const SwimProfile& a,const SwimProfile& b);
void StepBoat(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,
    const BoatIntent& intent,double waterHeight,float buoyancy,float dt);
void StepSwimmer(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,const SwimIntent& intent);
// Native immersed volume; neutral density at full immersion. The chassis
// applies buoyancy at its COM for arcade handling, without an extra pitch torque.
double HullImmersion(const JPH::Shape& shape,const Pose& pose,double waterHeight);
void StepAmphibianBuoyancy(JPH::PhysicsSystem& world,JPH::BodyID body,
    const BodyDefinition& definition,const JPH::Shape& hull,double waterHeight);
}
