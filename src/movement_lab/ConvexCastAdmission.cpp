#include "BackendFixture.h"
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <cmath>
#include <iostream>

namespace {
using namespace JPH;
using rr2nw::admission::Require;

RefConst<Shape> Mesh(const TriangleList& triangles) {
  const auto result=MeshShapeSettings(triangles).Create();
  Require(!result.HasError(),"invalid cast fixture mesh");
  return result.Get();
}

using Hits=AllHitCollisionCollector<CastShapeCollector>;
void Cast(const Shape* from,const Shape* to,Mat44Arg start,Vec3Arg travel,Hits& hits) {
  const ShapeCast cast(from,Vec3::sOne(),start,travel);
  ShapeCastSettings settings;
  settings.mUseShrunkenShapeAndConvexRadius=true;
  settings.mReturnDeepestPoint=true;
  settings.mActiveEdgeMovementDirection=travel;
  CollisionDispatch::sCastShapeVsShapeLocalSpace(cast,settings,to,Vec3::sOne(),{},
      Mat44::sIdentity(),{},{},hits);
}

void GrazingCrest(const Shape* hull) {
  unsigned casts=0,initial=0;
  for (const float drop:{1.25f,3.f}) for (const float offset:{0.f,40.f,290.f}) {
    const Vec3 a(offset,0,-offset),b=a+Vec3(10,0,0),c=a+Vec3(10,0,-10),d=a+Vec3(0,-drop,-10);
    const Triangle flat(a,b,c),slope(a,c,d);
    const auto joined=Mesh({flat,slope}),one=Mesh({flat}),two=Mesh({slope});
    // The flat underside touches the ridge along a line. Both ground faces
    // are below that supporting plane, including when cooked as separate tiles.
    const Vec3 up=((c-a).Cross(d-a).Normalized()+Vec3::sAxisY()).Normalized();
    for (const bool split:{false,true}) for (const float yaw:{-.8f,.2f,1.4f,2.8f}) {
      const Quat rotation=Quat::sFromTo(Vec3::sAxisY(),up)*Quat::sRotation(Vec3::sAxisY(),yaw);
      const Vec3 start=(a+c)*.5f+up*(.4f+.00006f);
      const Vec3 travel=rotation*Vec3(.08f,-.002f,.025f);
      Hits hits;
      Cast(hull,split ? one.GetPtr() : joined.GetPtr(),Mat44::sRotationTranslation(rotation,start),travel,hits);
      if (split) Cast(hull,two,Mat44::sRotationTranslation(rotation,start),travel,hits);
      Require(hits.HadHit(),"cast missed the support ridge");
      for (const auto& hit:hits.mHits) {
        Require(hit.mPenetrationAxis.Normalized().Dot(-up)>.97f,"grazing crest produced a transverse impact");
        if (hit.mFraction==0.f) ++initial;
      }
      ++casts;
    }
  }
  Require(initial>0,"crest fixture missed the initial-contact path");
  std::cout<<"PASS "<<casts<<" crest sweeps, "<<initial<<" initial contacts\n";
}

void Obstructions(const Shape* hull) {
  // Strike the exposed side of a single triangle. Its face normal is
  // vertical, but this contact must stop the hull horizontally.
  const auto ledge=Mesh({Triangle(Vec3::sZero(),Vec3(8,0,0),Vec3(0,0,-8))});
  Hits edge;
  Cast(hull,ledge,Mat44::sTranslation(Vec3(-4,-.15f,-3)),Vec3(16,0,0),edge);
  Require(edge.HadHit() && edge.mHits.front().mPenetrationAxis.Normalized().GetX()>.99f &&
      std::abs(edge.mHits.front().mFraction-.2f)<.001f,"exposed ledge lost its side impact");
  Hits penetrating,departing;
  Cast(hull,ledge,Mat44::sTranslation(Vec3(2,.3f,-2)),Vec3(.2f,-.01f,0),penetrating);
  Require(penetrating.HadHit() && penetrating.mHits.front().mFraction==0 &&
      penetrating.mHits.front().mPenetrationAxis.Normalized().GetY()<-.99f &&
      std::abs(penetrating.mHits.front().mPenetrationDepth-.1f)<.001f,"lost initial penetration");
  Cast(hull,ledge,Mat44::sTranslation(Vec3(2,.7f,-2)),Vec3(.2f,.1f,0),departing);
  Require(!departing.HadHit(),"clear departing hull acquired a contact");
  // Cross a zero-thickness wall and a steep face in one simulation step.
  for (const float angle:{DegreesToRadians(70.f),DegreesToRadians(90.f)}) {
    const Quat rotation=Quat::sRotation(Vec3::sAxisZ(),angle);
    const auto wall=Mesh({Triangle(rotation*Vec3(-12,0,-8),rotation*Vec3(0,0,12),rotation*Vec3(12,0,-8))});
    const Vec3 normal=rotation*Vec3::sAxisY();
    Hits hits;
    Cast(hull,wall,Mat44::sRotationTranslation(rotation,normal*6),normal*-30,hits);
    Require(hits.HadHit() && hits.mHits.front().mPenetrationAxis.Normalized().Dot(-normal)>.99f &&
        std::abs(hits.mHits.front().mFraction-5.6f/30)<.001f,"fast hull crossed a solid face");
  }
  std::cout<<"PASS exposed edge, initial overlap, departing hull, steep face and thin wall\n";
}
}

int main() {
  try {
    rr2nw::admission::Registration registration;
    JPH::RefConst<JPH::Shape> hull=new JPH::BoxShape(JPH::Vec3(.8f,.4f,1.2f),0);
    Obstructions(hull);
    GrazingCrest(hull);
    return 0;
  } catch (const std::exception& error) {
    std::cerr<<"convex cast FAIL "<<error.what()<<'\n';
    return 1;
  }
}
