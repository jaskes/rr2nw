#pragma once
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ManifoldBetweenTwoFaces.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <algorithm>
#include <limits>

namespace rr2nw::physics {
// Requires a CollectFaces query. Internal-edge correction can change a mesh
// hit's normal without recomputing its scalar mPenetrationDepth. Measure the
// clipped contacts along that normal, as ContactConstraintManager does.
inline float ContactNormalPenetration(const JPH::CollideShapeResult& hit,
    const JPH::PhysicsSettings& settings,JPH::RVec3Arg baseOffset) {
  JPH::ContactPoints one,two;
  JPH::ManifoldBetweenTwoFaces(hit.mContactPointOn1,hit.mContactPointOn2,hit.mPenetrationAxis,
      settings.mSpeculativeContactDistance+settings.mManifoldTolerance,
      hit.mShape1Face,hit.mShape2Face,one,two JPH_IF_DEBUG_RENDERER(, baseOffset));
  (void)baseOffset;
  const auto normal=hit.mPenetrationAxis.Normalized();
  float depth=-(std::numeric_limits<float>::max)();
  for (JPH::ContactPoints::size_type i=0;i<one.size();++i)
    depth=(std::max)(depth,(one[i]-two[i]).Dot(normal));
  return depth;
}
}
