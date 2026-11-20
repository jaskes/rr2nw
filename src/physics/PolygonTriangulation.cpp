#include "PolygonTriangulation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
using Point=std::array<double,2>;
Point3 Subtract(Point3 a,Point3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Point3 Cross3(Point3 a,Point3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
double Length2(Point3 a) { return a.x*a.x+a.y*a.y+a.z*a.z; }
Point Project(Point3 p,unsigned axis) {
  return axis==0 ? Point{p.y,p.z} : axis==1 ? Point{p.z,p.x} : Point{p.x,p.y};
}
double Cross(Point a,Point b,Point c) {
  return (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
}
int Orientation(Point a,Point b,Point c) {
  const double u=(b[0]-a[0])*(c[1]-a[1]),v=(b[1]-a[1])*(c[0]-a[0]);
  // A roundoff bound for the products, not a world-space opening/merge radius.
  const double value=u-v,error=64*std::numeric_limits<double>::epsilon()*(std::abs(u)+std::abs(v));
  return std::abs(value)<=error ? 0 : value>0 ? 1 : -1;
}
bool Equal(Point3 a,Point3 b) { return a.x==b.x && a.y==b.y && a.z==b.z; }
bool Collinear(Point3 a,Point3 b,Point3 c) {
  for (unsigned axis=0; axis<3; ++axis)
    if (Orientation(Project(a,axis),Project(b,axis),Project(c,axis))) return false;
  return true;
}
bool OnSegment(Point a,Point b,Point p) {
  return Orientation(a,b,p)==0 && p[0]>=(std::min)(a[0],b[0]) && p[0]<=(std::max)(a[0],b[0]) &&
      p[1]>=(std::min)(a[1],b[1]) && p[1]<=(std::max)(a[1],b[1]);
}
bool Intersect(Point a,Point b,Point c,Point d) {
  const int abC=Orientation(a,b,c),abD=Orientation(a,b,d),cdA=Orientation(c,d,a),cdB=Orientation(c,d,b);
  return (abC*abD<0 && cdA*cdB<0) || (!abC && OnSegment(a,b,c)) || (!abD && OnSegment(a,b,d)) ||
      (!cdA && OnSegment(c,d,a)) || (!cdB && OnSegment(c,d,b));
}
}

PolygonTriangulation TriangulatePolygon(const std::vector<Point3>& vertices,NonplanarPolicy policy,double planarTolerance) {
  if (vertices.size()<3 || vertices.size()>MaximumPolygonVertices ||
      !std::isfinite(planarTolerance) || planarTolerance<0 ||
      (policy!=NonplanarPolicy::RejectInvalidFan && policy!=NonplanarPolicy::TriangulateProjectedContour))
    throw std::runtime_error("invalid polygon input");
  for (const auto v:vertices)
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
        std::abs(v.x)>1e7 || std::abs(v.y)>1e7 || std::abs(v.z)>1e7)
      throw std::runtime_error("invalid polygon vertex");
  PolygonTriangulation result;
  Point3 area{};
  double largest2=0;
  for (std::size_t i=1; i+1<vertices.size(); ++i) {
    const auto cross=Cross3(Subtract(vertices[i],vertices[0]),Subtract(vertices[i+1],vertices[0]));
    area.x+=cross.x; area.y+=cross.y; area.z+=cross.z;
    const double length2=Length2(cross);
    largest2=(std::max)(largest2,length2);
    if (length2<=1e-20) { ++result.degenerateFanTriangles; continue; }
    result.triangles.push_back({0,static_cast<std::uint32_t>(i),static_cast<std::uint32_t>(i+1)});
  }
  result.degenerateOutputTriangles=result.degenerateFanTriangles;
  if (largest2<=1e-20) { result.preservedFan=true; return result; }
  const double length=std::sqrt(Length2(area));
  if (length<=1e-10) throw std::runtime_error("polygon has zero signed area but nonzero triangles");
  const Point3 normal{area.x/length,area.y/length,area.z/length};
  for (const auto v:vertices) {
    const auto d=Subtract(v,vertices[0]);
    result.maximumPlaneError=(std::max)(result.maximumPlaneError,std::abs(d.x*normal.x+d.y*normal.y+d.z*normal.z));
  }
  unsigned axis=std::abs(normal.y)>std::abs(normal.x) ? 1u : 0u;
  if (std::abs(normal.z)>(axis==0 ? std::abs(normal.x) : std::abs(normal.y))) axis=2;
  std::vector<Point> points;
  double extent=0;
  for (const auto v:vertices) {
    const auto p=Project(Subtract(v,vertices[0]),axis);
    points.push_back(p); extent=(std::max)(extent,(std::max)(std::abs(p[0]),std::abs(p[1])));
  }
  std::vector<std::uint32_t> ring(vertices.size()); std::iota(ring.begin(),ring.end(),0u);
  bool changed=true;
  while (changed && ring.size()>=3) {
    changed=false;
    for (std::size_t k=0; k<ring.size(); ++k) {
      const auto a=ring[(k+ring.size()-1)%ring.size()],b=ring[k],c=ring[(k+1)%ring.size()];
      if (Equal(vertices[a],vertices[b]) || Collinear(vertices[a],vertices[b],vertices[c])) {
        ring.erase(ring.begin()+k); changed=true; break;
      }
    }
  }
  result.removedContourVertices=vertices.size()-ring.size();
  if (ring.size()<3) throw std::runtime_error("nonzero polygon collapsed during contour cleanup");
  for (std::size_t i=0; i<ring.size(); ++i) for (std::size_t j=i+1; j<ring.size(); ++j) {
    if (j==i+1 || (i==0 && j+1==ring.size())) continue;
    if (Intersect(points[ring[i]],points[ring[(i+1)%ring.size()]],points[ring[j]],points[ring[(j+1)%ring.size()]]))
      throw std::runtime_error("unsupported nonsimple polygon contour");
  }
  double signedArea=0;
  for (std::size_t i=1; i+1<ring.size(); ++i) signedArea+=Cross(points[ring[0]],points[ring[i]],points[ring[i+1]]);
  const int sign=signedArea>0 ? 1 : -1;
  // A nonplanar fan may contain a triangle edge-on to the chosen projection.
  // Projection/rebasing roundoff can give it a tiny opposite determinant;
  // retain its original 3D triangle within the polygon-scale arithmetic bound.
  const double fanRoundoff=64*std::numeric_limits<double>::epsilon()*extent*extent;
  bool validFan=true;
  for (const auto t:result.triangles)
    if (sign*Cross(points[t.a],points[t.b],points[t.c]) < -fanRoundoff) { validFan=false; break; }
  if (validFan) { result.preservedFan=true; return result; }
  result.projectedNonplanar=result.maximumPlaneError>planarTolerance;
  if (result.projectedNonplanar && policy==NonplanarPolicy::RejectInvalidFan)
    throw std::runtime_error("nonplanar polygon requires an explicit triangulation policy");
  result.triangles.clear();
  while (ring.size()>3) {
    bool clipped=false;
    for (std::size_t k=0; k<ring.size(); ++k) {
      const auto a=ring[(k+ring.size()-1)%ring.size()],b=ring[k],c=ring[(k+1)%ring.size()];
      if (sign*Orientation(points[a],points[b],points[c])<=0) continue;
      bool contains=false;
      for (const auto v:ring) if (v!=a && v!=b && v!=c &&
          sign*Orientation(points[a],points[b],points[v])>=0 &&
          sign*Orientation(points[b],points[c],points[v])>=0 &&
          sign*Orientation(points[c],points[a],points[v])>=0) { contains=true; break; }
      if (contains) continue;
      result.triangles.push_back({a,b,c}); ring.erase(ring.begin()+k); clipped=true; break;
    }
    if (!clipped) throw std::runtime_error("polygon ear clipping made no progress");
  }
  if (sign*Orientation(points[ring[0]],points[ring[1]],points[ring[2]])<=0)
    throw std::runtime_error("degenerate final polygon ear");
  result.triangles.push_back({ring[0],ring[1],ring[2]});
  double covered=0;
  for (const auto t:result.triangles) covered+=Cross(points[t.a],points[t.b],points[t.c]);
  if (std::abs(covered-signedArea)>1e-10*(std::max)(1.0,std::abs(signedArea)))
    throw std::runtime_error("polygon area changed during triangulation");
  result.degenerateOutputTriangles=0;
  result.triangles.erase(std::remove_if(result.triangles.begin(),result.triangles.end(),[&](const Triangle& t) {
    const auto cross=Cross3(Subtract(vertices[t.b],vertices[t.a]),Subtract(vertices[t.c],vertices[t.a]));
    if (Length2(cross)>1e-20) return false;
    ++result.degenerateOutputTriangles;
    return true;
  }),result.triangles.end());
  return result;
}
}
