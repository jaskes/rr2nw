#pragma once
#include "PhysicsWorld.h"

namespace rr2nw::physics {
// Ground navigation keys only immutable geometry that participates in baking.
std::uint64_t GroundGeometryFingerprint(const WorldDefinition& world);
// Native continuation also depends on the level identity, animated surface
// layout and movement limits. Equal geometry in two sessions has the same key.
std::uint64_t PhysicsGeometryFingerprint(const WorldDefinition& world);
std::uint64_t BodyProfileFingerprint(const BodyDefinition& body);
std::uint64_t HullGeometryFingerprint(const std::vector<std::vector<Point3>>& parts,
    const std::optional<std::array<SupportDrum,2>>& drums,unsigned landing,std::optional<std::size_t> bearingPart,
    std::uint64_t footMask=0);
}
