#include "PolygonTriangulation.h"
#include "BackendFixture.h"
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
double Cross(Point3 a,Point3 b,Point3 c) { return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x); }
bool Inside(const std::vector<Point3>& p,Point3 q) {
  bool inside=false;
  for (std::size_t i=0,j=p.size()-1; i<p.size(); j=i++)
    if ((p[i].y>q.y)!=(p[j].y>q.y) && q.x<(p[j].x-p[i].x)*(q.y-p[i].y)/(p[j].y-p[i].y)+p[i].x)
      inside=!inside;
  return inside;
}
bool Covered(const std::vector<Point3>& p,const std::vector<Triangle>& triangles,Point3 q) {
  for (const auto t:triangles) {
    const double a=Cross(p[t.a],p[t.b],q),b=Cross(p[t.b],p[t.c],q),c=Cross(p[t.c],p[t.a],q);
    if ((a>=-1e-12 && b>=-1e-12 && c>=-1e-12) || (a<=1e-12 && b<=1e-12 && c<=1e-12)) return true;
  }
  return false;
}
std::vector<Triangle> Fan(std::size_t size) {
  std::vector<Triangle> triangles;
  for (std::uint32_t i=1; i+1<size; ++i) triangles.push_back({0,i,i+1});
  return triangles;
}
bool RayHit(const std::vector<Point3>& p,const std::vector<Triangle>& triangles,Point3 point,Point3 normal,float halfLength=.25f) {
  JPH::TriangleList data;
  auto vertex=[&](std::uint32_t i) { return JPH::Float3(float(p[i].x-point.x),float(p[i].y-point.y),float(p[i].z-point.z)); };
  for (const auto t:triangles) data.emplace_back(vertex(t.a),vertex(t.b),vertex(t.c));
  const auto created=JPH::MeshShapeSettings(data).Create();
  Require(!created.HasError(),"Jolt rejected triangulated fixture");
  const auto shape=created.Get();
  const JPH::Vec3 n(float(normal.x),float(normal.y),float(normal.z));
  JPH::AllHitCollisionCollector<JPH::CastRayCollector> hits;
  JPH::RayCastSettings settings; settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
  shape->CastRay(JPH::RayCast(n*halfLength,n*(-2*halfLength)),settings,{},hits);
  return hits.HadHit();
}
void Rejects(const std::vector<Point3>& points,const char* message,
             NonplanarPolicy policy=NonplanarPolicy::RejectInvalidFan) {
  bool rejected=false;
  try { (void)TriangulatePolygon(points,policy); } catch (const std::runtime_error&) { rejected=true; }
  Require(rejected,message);
}
void Concave() {
  std::vector<Point3> contour={{0,0,0},{4,0,0},{4,4,0},{3,4,0},{3,1,0},{1,1,0},{1,4,0},{0,4,0}};
  for (unsigned reverse=0; reverse<2; ++reverse) {
    const auto result=TriangulatePolygon(contour);
    Require(!result.preservedFan,"U contour retained its overlapping fan");
    double area=0;
    for (const auto t:result.triangles) {
      const double a=Cross(contour[t.a],contour[t.b],contour[t.c])*.5;
      Require(reverse ? a<0 : a>0,"ear winding differs from the input contour"); area+=a;
    }
    Require(std::abs(std::abs(area)-10)<1e-12,"U contour area was not preserved");
    Point3 witness{}; bool foundWitness=false; const auto oldFan=Fan(contour.size());
    for (unsigned y=0; y<80; ++y) for (unsigned x=0; x<80; ++x) {
      const Point3 q{(x+.5)*.05,(y+.5)*.05,0};
      Require(Inside(contour,q)==Covered(contour,result.triangles,q),"triangulation added area or left a hole");
      if (!Inside(contour,q) && Covered(contour,oldFan,q)) { witness=q; foundWitness=true; }
    }
    Require(foundWitness && RayHit(contour,Fan(contour.size()),witness,{0,0,1}),"old U fan lacks the intended regression witness");
    Require(!RayHit(contour,result.triangles,witness,{0,0,1}),"Jolt still collides with the U notch");
    Require(RayHit(contour,result.triangles,{.5,2,0},{0,0,1}),"Jolt lost a real U arm");
    std::reverse(contour.begin(),contour.end());
  }
}
void RetailContours() {
  // Decoded using CViewScene/LOD0 APIs, Level.02D: model92/body14/face8.
  // Face-level regression; another coplanar body face covers this point in
  // the complete model, so this case alone does not prove an invisible wall.
  const std::vector<Point3> evil={{2.2891305907133006,-1,1.4711998295862148},{3,-1,3},{3,-1,-5},
      {2.197841147742873,-1,-4.3385955124274895},{2.2891305907133006,-1,-.43125299531693945}};
  const auto simple=TriangulatePolygon(evil);
  const Point3 q{2.2834250005276493,-1,-.5565586010799017};
  Require(!simple.preservedFan && simple.triangles.size()==3,"simple retail concave face did not triangulate");
  Require(RayHit(evil,Fan(evil.size()),q,{0,1,0}) && !RayHit(evil,simple.triangles,q,{0,1,0}),
          "simple retail face retained its false triangle");

  // model26/body5/face3: exact zero-area retrace, auxiliary collision face.
  // This validates contour math only; auxiliary halfspace policy is separate.
  const std::vector<Point3> retrace={{2.698224852071006,-2.5,-3.7},{0,-2.5,-2.4666666666666672},
      {-2.698224852071006,-2.5,-3.7},{-2.698224852071006,-2.5,-1.2333333333333336}};
  const auto cleaned=TriangulatePolygon(retrace);
  Require(!cleaned.preservedFan && cleaned.removedContourVertices==1 && cleaned.triangles.size()==1,
          "retail retraced edge was not reduced to its nonzero contour");
  const Point3 r{-2.192307692307692,-2.5,-3.622916666666667};
  Require(RayHit(retrace,Fan(retrace.size()),r,{0,1,0}) && !RayHit(retrace,cleaned.triangles,r,{0,1,0}),
          "retail retrace retained the overlapping opposite-winding triangles");

  // model65/body1/face3: visible bridge underside. The witness is outside
  // every coplanar visible/auxiliary contour of the complete decoded model.
  const std::vector<Point3> bridge={{4.5,1.5,5},{4,1.5,5},{3.9999999999999987,1.5,3.425491382074287},
      {4,1.5,2.925491382074288},{4,1.5,.25},{4,1.5,-.25},{3.9999999999999996,1.5,-3.124474459467938},
      {4,1.5,-5},{4,1.5,-3.6244744594679377},{4.5,1.5,-5},{4.5,1.5,-3.6244744594679377},
      {4.5,1.5,-3.124474459467938},{4.5,1.5,-.25},{4.5,1.5,.25},{4.499999999999998,1.5,2.925491382074288},
      {4.5,1.5,3.425491382074287}};
  const auto corrected=TriangulatePolygon(bridge);
  const Point3 b{4.03125,1.5,-4.257779653716746};
  Require(!corrected.preservedFan,"retail bridge retained its invalid fan");
  Require(corrected.degenerateOutputTriangles==1,"bridge final degenerate-ear counter differs from its source fan");
  for (const auto t:corrected.triangles) {
    // This source face lies in XZ, so use its actual 3D cross magnitude.
    const auto a=bridge[t.a],c=bridge[t.b],d=bridge[t.c];
    const double x=(c.y-a.y)*(d.z-a.z)-(c.z-a.z)*(d.y-a.y);
    const double y=(c.z-a.z)*(d.x-a.x)-(c.x-a.x)*(d.z-a.z);
    const double z=(c.x-a.x)*(d.y-a.y)-(c.y-a.y)*(d.x-a.x);
    Require(x*x+y*y+z*z>1e-20,"retail bridge output contains a degenerate new ear");
  }
  Require(RayHit(bridge,Fan(bridge.size()),b,{0,1,0}) && !RayHit(bridge,corrected.triangles,b,{0,1,0}),
          "bridge still collides outside its software-rendered contour");
  Require(RayHit(bridge,corrected.triangles,{4.25,1.5,0},{0,1,0}),"bridge triangulation opened a hole in the real surface");
}
void CheckProjected(const std::vector<Point3>& source,unsigned axis,const std::vector<unsigned>& boundary) {
  Rejects(source,"nonplanar invalid fan bypassed the strict default");
  const auto original=source;
  const auto result=TriangulatePolygon(source,NonplanarPolicy::TriangulateProjectedContour);
  const auto again=TriangulatePolygon(source,NonplanarPolicy::TriangulateProjectedContour);
  Require(!result.preservedFan && result.projectedNonplanar,"explicit nonplanar policy was not reported");
  Require(result.triangles.size()==boundary.size()-2 && again.triangles.size()==result.triangles.size(),
          "projected contour did not produce a deterministic disk");
  std::vector<Point3> projected;
  for (std::size_t i=0; i<source.size(); ++i) {
    const auto a=source[i],b=original[i];
    Require(a.x==b.x && a.y==b.y && a.z==b.z,"triangulation changed an original 3D vertex");
    projected.push_back(axis==0 ? Point3{a.y,a.z,a.x} : axis==1 ? Point3{a.z,a.x,a.y} : a);
  }
  double area=0,covered=0;
  for (std::size_t i=1; i+1<projected.size(); ++i) area+=Cross(projected[0],projected[i],projected[i+1]);
  std::map<std::pair<unsigned,unsigned>,unsigned> edges;
  for (std::size_t i=0; i<result.triangles.size(); ++i) {
    const auto t=result.triangles[i],u=again.triangles[i];
    Require(t.a==u.a && t.b==u.b && t.c==u.c,"nonplanar triangulation is nondeterministic");
    Require(t.a<source.size() && t.b<source.size() && t.c<source.size(),"nonplanar triangulation invented a vertex");
    const double triangleArea=Cross(projected[t.a],projected[t.b],projected[t.c]);
    Require(triangleArea*area>0,"projected triangle reverses the contour winding"); covered+=triangleArea;
    ++edges[{t.a,t.b}]; ++edges[{t.b,t.c}]; ++edges[{t.c,t.a}];
  }
  Require(std::abs(covered-area)<1e-10,"nonplanar projection area changed");
  unsigned boundaryEdges=0,interiorEdges=0;
  for (const auto& edge:edges) {
    Require(edge.second==1,"projected triangles duplicate a directed edge");
    if (edges.find({edge.first.second,edge.first.first})!=edges.end()) { ++interiorEdges; continue; }
    ++boundaryEdges; bool expected=false;
    for (std::size_t i=0; i<boundary.size(); ++i)
      if (edge.first.first==boundary[i] && edge.first.second==boundary[(i+1)%boundary.size()]) expected=true;
    Require(expected,"projected mesh boundary differs from the source contour");
  }
  Require(boundaryEdges==boundary.size() && interiorEdges==2*(result.triangles.size()-1),
          "nonplanar projected mesh is not one triangulated disk");
  Point3 low=projected[0],high=projected[0];
  for (const auto p:projected) {
    low.x=(std::min)(low.x,p.x); low.y=(std::min)(low.y,p.y);
    high.x=(std::max)(high.x,p.x); high.y=(std::max)(high.y,p.y);
  }
  for (unsigned y=0; y<64; ++y) for (unsigned x=0; x<64; ++x) {
    const Point3 q{low.x+(high.x-low.x)*(x+.4321)/64,low.y+(high.y-low.y)*(y+.5678)/64,0};
    Require(Inside(projected,q)==Covered(projected,result.triangles,q),"projected nonplanar surface adds area or leaves a hole");
  }
}
void NonplanarContours() {
  const std::vector<Point3> raised={{0,0,0},{4,0,0},{4,4,0},{3,4,.1},{3,1,0},{1,1,0},{1,4,0},{0,4,0}};
  CheckProjected(raised,2,{0,1,2,3,4,5,6,7});
  const auto result=TriangulatePolygon(raised,NonplanarPolicy::TriangulateProjectedContour);
  bool checkedHeight=false;
  auto flattened=raised; for (auto& v:flattened) v.z=0;
  for (const auto t:result.triangles) if (t.a==3 || t.b==3 || t.c==3) {
    const auto a=raised[t.a],b=raised[t.b],c=raised[t.c];
    const Point3 centroid{(a.x+b.x+c.x)/3,(a.y+b.y+c.y)/3,(a.z+b.z+c.z)/3};
    Require(RayHit(raised,result.triangles,centroid,{0,0,1},.001f) &&
        !RayHit(flattened,result.triangles,centroid,{0,0,1},.001f),"nonplanar fixture lost its actual 3D height");
    checkedHeight=true; break;
  }
  Require(checkedHeight,"raised boundary vertex was omitted");
  // Largest nonplanarity among retail invalid fans: Level.01D mammoth body4/face6.
  const std::vector<Point3> mammoth={{4.490593684601553,4.724344917513279,-4.617942523566564},
      {4.856442826651511,3.094553616532616,-4.8530003220639415},{5.551096053082917,0,-5.299314497379867},
      {-6.538390264994753,1.4802973661668753e-15,-2.828467153284661},
      {-6.538390264994752,3.548780487804879,-2.4794541012734643},
      {-6.538390264994752,4.719512195121951,-2.364315774836781},{1.743217033712494,4.719512195121951,-4.016194248082602}};
  CheckProjected(mammoth,2,{0,2,3,4,5,6}); // Vertex1 lies on the original 3D edge 0->2.
  // Repeated across all nine levels, auxiliary portal body32/face9.
  const std::vector<Point3> portal={{-3.5558358936841583,-.4608358607470182,-.23814326580600012},
      {-4.471178995470681,-.5,-2.3388491011299197},{-4.16899556431107,-.5,-7.355460992907809},
      {-3.131140249642849,-.5,-10},{2.9871797783949017,-.5,-10},{4.395633137680777,-.5,-2.3388491011299197},
      {3.557753777473473,-.4887616083342012,-.23003579070004396},
      {2.7675584225672734,-.4927942642853874,-.22886501961744143},
      {-2.770373959200141,-.4583111551389861,-.23887624485349332}};
  CheckProjected(portal,1,{0,1,2,3,4,5,6,7,8});
}
void Policies() {
  const std::vector<Point3> folded={{0,0,0},{2,0,0},{2,2,1},{0,2,0}};
  const auto unchanged=TriangulatePolygon(folded);
  Require(unchanged.preservedFan && unchanged.maximumPlaneError>.1 && unchanged.triangles.size()==2 &&
      unchanged.triangles[0].a==0 && unchanged.triangles[0].b==1 && unchanged.triangles[0].c==2 &&
      unchanged.triangles[1].a==0 && unchanged.triangles[1].b==2 && unchanged.triangles[1].c==3,
      "valid nonplanar fan was replaced or flattened");
  const auto duplicate=TriangulatePolygon({{0,0,0},{2,0,0},{2,0,0},{2,2,0},{0,2,0},{0,0,0}});
  Require(duplicate.preservedFan && duplicate.triangles.size()==2 && duplicate.removedContourVertices==2,
          "duplicate endpoints changed a valid rectangle");
  Require(duplicate.degenerateOutputTriangles==duplicate.degenerateFanTriangles,
          "preserved fan output degeneracy counter differs from its source");
  Require(TriangulatePolygon({{0,0,0},{1,0,0},{2,0,0},{3,0,0}}).triangles.empty(),
          "zero-area contour generated a solid triangle");
  Rejects({{0,0,0},{2,2,0},{0,2,0},{2,0,0}},"self-crossing contour was silently filled");
  Rejects({{0,0,0},{2,2,.1},{0,2,0},{2,0,0}},"nonplanar opt-in silently filled a self-crossing projection",
          NonplanarPolicy::TriangulateProjectedContour);
  Rejects({{0,0,0},{4,0,0},{4,4,0},{3,4,.1},{3,1,0},{1,1,0},{1,4,0},{0,4,0}},
          "invalid nonplanar fan was silently approximated");
  Rejects(std::vector<Point3>(MaximumPolygonVertices+1,{0,0,0}),"oversized contour bypassed its explicit complexity bound");
  Rejects({{0,0,0},{1,0,0},{0,std::numeric_limits<double>::quiet_NaN(),0}},"NaN polygon was accepted");
  Rejects({{0,0,0},{1e8,0,0},{0,1,0}},"out-of-range polygon was accepted");
}
}

int main() {
  try {
    rr2nw::admission::Registration registration;
    Concave(); RetailContours(); NonplanarContours(); Policies();
    std::cout << "polygon-triangulation PASS concave=both_windings coverage=12800_samples"
                 " retail=simple,retrace,bridge jolt_outside=clear nonplanar_valid_fan=unchanged"
                 " nonplanar_opt_in=3_fixtures,12288_samples,exact_3D,deterministic_disk"
                 " unsupported=explicit bounded_vertices=256\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "polygon-triangulation FAIL " << error.what() << '\n'; return 1;
  }
}
