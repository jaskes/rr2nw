#include "BackendFixture.h"
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <cmath>
#include <iostream>

// The ground fitter lost two wheel rays on an interior edge of this finite
// plane. Its cooked vertices moved by about 2 micrometres during quantization.
int main() {
  using namespace rr2nw::admission;
  using namespace JPH;
  try {
    Registration registration;
    TriangleList triangles;
    for (int x=-16;x<16;++x) for (int z=-16;z<16;++z) {
      const Float3 a(x*.25f,0,z*.25f),b(x*.25f,0,(z+1)*.25f);
      const Float3 c((x+1)*.25f,0,z*.25f),d((x+1)*.25f,0,(z+1)*.25f);
      triangles.emplace_back(a,b,c);
      triangles.emplace_back(c,b,d);
    }
    const auto cooked=MeshShapeSettings(triangles).Create();
    Require(!cooked.HasError(),"could not cook the quarter-grid mesh");
    const auto mesh=cooked.Get();
    RayCastResult seed;
    Require(mesh->CastRay(RayCast(Vec3(2.3841858e-8f,.01f,0),Vec3(0,-.02f,0)),{},seed),
        "native mesh culled the wheel seed ray");
    unsigned checked=0;
    for (int pose=0;pose<4;++pose) {
      World world(4);
      const auto position=pose==0 ? RVec3::sZero() : RVec3(12,3,-12);
      const auto rotation=Quat::sRotation(Vec3::sAxisY(),pose*.3f)*Quat::sRotation(Vec3::sAxisX(),pose==3?.2f:0.f);
      const auto body=world.Add(mesh,position,EMotionType::Static,EMotionQuality::Discrete,0,rotation);
      const auto instance=world.physics.GetBodyInterface().GetTransformedShape(body);
      for (int x=-16;x<=16;++x) for (int z=-16;z<=16;++z) for (float offset:{0.f,1e-6f}) {
        const RRayCast ray(position+rotation*Vec3(x*.25f+offset,1,z*.25f),rotation*Vec3(0,-2,0));
        // The native query narrows the local ray. Use that exact ray to
        // determine analytically whether its plane intersection is on the floor.
        const RayCast local(ray.Transformed(instance.GetInverseCenterOfMassTransform()));
        const double fraction=-double(local.mOrigin.GetY())/local.mDirection.GetY();
        const double px=local.mOrigin.GetX()+fraction*local.mDirection.GetX();
        const double pz=local.mOrigin.GetZ()+fraction*local.mDirection.GetZ();
        const bool expected=std::abs(px)<=4&&std::abs(pz)<=4;
        RayCastResult result;
        const bool hit=world.physics.GetNarrowPhaseQuery().CastRay(ray,result);
        Require(hit==expected,"cooked mesh ray disagrees with finite plane");
        Require(!hit||std::abs(result.mFraction-fraction)<1e-6,"wrong support ray fraction");
        ++checked;
      }
    }
    std::cout << "PASS mesh bounds fixed wheel seed and " << checked << " finite-plane rays\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "mesh bounds FAIL " << error.what() << '\n';
    return 1;
  }
}
