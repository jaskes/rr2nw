#include "PhysicsWorld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace rr2nw::physics;
constexpr double kPi=3.141592653589793238462643383279502884;

void Require(bool condition,const std::string& message) {
  if (!condition) throw std::runtime_error("placement pose: "+message);
}

StaticPlacement Identity() {
  StaticPlacement placement{};
  for (unsigned axis=0;axis<3;++axis) placement.transform[axis][axis]=1;
  return placement;
}

StaticPlacement AxisAngle(Point3 axis,double angle) {
  const double length=std::sqrt(axis.x*axis.x+axis.y*axis.y+axis.z*axis.z);
  axis={axis.x/length,axis.y/length,axis.z/length};
  const std::array<double,3> a={axis.x,axis.y,axis.z};
  const double c=std::cos(angle),s=std::sin(angle),t=1-c;
  auto placement=Identity();
  // Rodrigues' formula supplies independent expected matrices. This does not
  // reproduce the matrix-to-quaternion algorithm under test.
  for (unsigned row=0;row<3;++row)
    for (unsigned column=0;column<3;++column)
      placement.transform[row][column]=t*a[row]*a[column]+(row==column ? c : 0);
  placement.transform[0][1]-=s*axis.z; placement.transform[1][0]+=s*axis.z;
  placement.transform[0][2]+=s*axis.y; placement.transform[2][0]-=s*axis.y;
  placement.transform[1][2]-=s*axis.x; placement.transform[2][1]+=s*axis.x;
  return placement;
}

std::array<std::array<double,3>,3> QuaternionMatrix(Quaternion q) {
  // No normalization here: an unnormalized returned quaternion must fail,
  // rather than being silently repaired by the acceptance test.
  return {{{1-2*(q.y*q.y+q.z*q.z),2*(q.x*q.y-q.z*q.w),2*(q.x*q.z+q.y*q.w)},
           {2*(q.x*q.y+q.z*q.w),1-2*(q.x*q.x+q.z*q.z),2*(q.y*q.z-q.x*q.w)},
           {2*(q.x*q.z-q.y*q.w),2*(q.y*q.z+q.x*q.w),1-2*(q.x*q.x+q.y*q.y)}}};
}

void Reject(StaticPlacement placement,const char* name) {
  bool rejected=false;
  try { (void)PoseForPlacement(placement); }
  catch (const std::runtime_error&) { rejected=true; }
  Require(rejected,std::string(name)+" was accepted");
}
} // namespace

// Called by the physics owner admission. It requires no native world, retail
// assets or global backend initialization: only the public pure pose boundary.
void CheckPlacementPoses() {
  using namespace rr2nw::physics;
  struct Case { std::string name; StaticPlacement placement; };
  std::vector<Case> cases={{"identity",Identity()}};
  const std::array<Point3,3> axes={Point3{1,0,0},Point3{0,1,0},Point3{0,0,1}};
  for (unsigned axis=0;axis<axes.size();++axis) {
    auto exact=Identity();
    for (unsigned diagonal=0;diagonal<3;++diagonal)
      exact.transform[diagonal][diagonal]=diagonal==axis ? 1 : -1;
    cases.push_back({"exact_pi_axis"+std::to_string(axis),exact});
    for (const double delta:{-1e-10,1e-10})
      cases.push_back({"near_pi_axis"+std::to_string(axis)+(delta<0 ? "_below" : "_above"),
          AxisAngle(axes[axis],kPi+delta)});
  }
  cases.push_back({"mixed_axis",AxisAngle({1,2,3},1.23456789)});
  cases.push_back({"mixed_axis_near_pi",AxisAngle({-2,3,-5},kPi-1e-9)});
  // Trace sign decides between conversion branches; cover both sides without
  // assuming which sign of the equivalent quaternion is returned.
  cases.push_back({"trace_zero_below",AxisAngle({1,-2,4},2*kPi/3-1e-10)});
  cases.push_back({"trace_zero_above",AxisAngle({1,-2,4},2*kPi/3+1e-10)});
  auto soldier=Identity();
  // Exact source yaw from Level.03N man_hc; the old early-float conversion
  // produced a 1.77106069e-7 column error for this source/basis pair.
  soldier.transform[0][0]=.28727547939212189;
  soldier.transform[2][0]=-.95784800409043325;
  soldier.transform[0][2]=.95784800409043325;
  soldier.transform[2][2]=.28727547939212189;
  cases.push_back({"source_soldier_body_yaw",soldier});

  double maximumError=0;
  for (std::size_t index=0;index<cases.size();++index) {
    auto placement=cases[index].placement;
    // Nontrivial double translations must remain exact and independent of
    // rotation, including at magnitudes where a float position would lose cm.
    const Point3 position{2390.094+static_cast<double>(index)*.125,63.05,-860.257-static_cast<double>(index)*12345.625};
    placement.transform[0][3]=position.x;
    placement.transform[1][3]=position.y;
    placement.transform[2][3]=position.z;
    const auto pose=PoseForPlacement(placement);
    Require(pose.position.x==position.x && pose.position.y==position.y && pose.position.z==position.z,
        cases[index].name+" changed translation");
    const auto q=pose.rotation;
    const double normSquared=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    Require(std::isfinite(normSquared) && std::abs(normSquared-1)<=1e-12,
        cases[index].name+" returned a nonunit quaternion");
    for (const double sign:{1.0,-1.0}) {
      const auto matrix=QuaternionMatrix({sign*q.x,sign*q.y,sign*q.z,sign*q.w});
      for (unsigned row=0;row<3;++row)
        for (unsigned column=0;column<3;++column) {
          const double error=std::abs(matrix[row][column]-placement.transform[row][column]);
          maximumError=(std::max)(maximumError,error);
          Require(std::isfinite(error) && error<=1e-12,cases[index].name+" changed rotation matrix");
        }
    }
  }
  auto scaled=Identity(); scaled.transform[0][0]=1.01;
  Reject(scaled,"nonuniform scale");
  auto reflected=Identity(); reflected.transform[0][0]=-1;
  Reject(reflected,"reflection");
  auto sheared=Identity(); sheared.transform[0][1]=.01;
  Reject(sheared,"shear");
  auto nonfinite=Identity(); nonfinite.transform[1][3]=(std::numeric_limits<double>::quiet_NaN)();
  Reject(nonfinite,"nonfinite translation");
  std::cout << "placement-pose PASS cases=" << cases.size() << " max_matrix_error="
            << std::setprecision(17) << maximumError
            << " translation=exact quaternion_sign=irrelevant invalid_transforms=rejected\n";
}
