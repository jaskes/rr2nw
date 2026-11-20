#pragma once
#include <Jolt/Jolt.h>
#include <Jolt/Math/Mat44.h>
#include <Jolt/Math/DMat44.h>
#include <Jolt/Math/UVec4.h>

namespace rr2nw::physics {
// Rigid transforms require a zero homogeneous lane in every rotation column.
// MSVC 19.40 Win32 /O2 /Ob2 can retain an upper double lane while inlining the
// scalar quaternion conversion into Jolt's SSE2 rotation-matrix constructor.
// An explicit bit mask preserves XYZ exactly and enforces the affine contract.
inline JPH::Mat44 RotationMatrix(JPH::QuatArg rotation) {
  auto matrix=JPH::Mat44::sRotation(rotation);
  const auto xyz=JPH::UVec4(0xffffffffu,0xffffffffu,0xffffffffu,0).ReinterpretAsFloat();
  for (unsigned column=0; column<3; ++column)
    matrix.SetColumn4(column,JPH::Vec4::sAnd(matrix.GetColumn4(column),xyz));
  return matrix;
}
inline JPH::RMat44 RigidTransform(JPH::QuatArg rotation,JPH::RVec3Arg position) {
  return JPH::RMat44(RotationMatrix(rotation),position);
}
}
