#pragma once
#include "PhysicsWorld.h"
#include <Jolt/Jolt.h>

namespace JPH { class Body; class ContactManifold; class ContactSettings; }
namespace rr2nw::physics {
bool ValidDrum(const BodyDefinition& body);
bool SameDrum(const DrumProfile& a,const DrumProfile& b);
std::optional<unsigned> ApplyDrumTraction(const DrumProfile& profile,double speed,double steer,float dt,float contactSkin,
    const JPH::Body& drum,const JPH::Body& support,bool drumFirst,const JPH::ContactManifold& contact,
    JPH::ContactSettings& settings);
}
