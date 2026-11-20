#include "WorldGeometry.h"
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
Point3 TransformPoint(const StaticPlacement& placement, Point3 point) {
  const auto& m = placement.transform;
  return {m[0][0]*point.x + m[0][1]*point.y + m[0][2]*point.z + m[0][3],
          m[1][0]*point.x + m[1][1]*point.y + m[1][2]*point.z + m[1][3],
          m[2][0]*point.x + m[2][1]*point.y + m[2][2]*point.z + m[2][3]};
}

void ValidatePlacement(const StaticPlacement& placement) {
  if (placement.kinematic && (!std::isfinite(placement.maximumPointSpeed) ||
      placement.maximumPointSpeed<=0 || placement.maximumPointSpeed>100))
    throw std::runtime_error("invalid moving surface speed limit");
  const auto& m = placement.transform;
  for (int row = 0; row < 3; ++row)
    for (int col = 0; col < 4; ++col)
      if (!std::isfinite(m[row][col]) || std::abs(m[row][col]) > 1e7)
        throw std::runtime_error("invalid static placement transform");
  for (int a = 0; a < 3; ++a)
    for (int b = 0; b < 3; ++b) {
      const double dot = m[0][a]*m[0][b]+m[1][a]*m[1][b]+m[2][a]*m[2][b];
      if (std::abs(dot-(a == b ? 1.0 : 0.0)) >= 1e-5)
        throw std::runtime_error("static placement has scale or shear");
    }
  const double determinant = m[0][0]*(m[1][1]*m[2][2]-m[1][2]*m[2][1])
      -m[0][1]*(m[1][0]*m[2][2]-m[1][2]*m[2][0])
      +m[0][2]*(m[1][0]*m[2][1]-m[1][1]*m[2][0]);
  if (determinant <= 0) throw std::runtime_error("static placement contains reflection");
}
}
