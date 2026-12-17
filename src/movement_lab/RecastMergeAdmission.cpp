#include <Recast.h>
#include <RecastAlloc.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>

// Built from the unmodified pinned Recast source under a test-only name.
bool ReferenceBuildPolyMesh(rcContext*,const rcContourSet&,int,rcPolyMesh&);

namespace {
void Require(bool value,const char* message) {
  if (!value) throw std::runtime_error(message);
}

void CompareMeshes(rcContext& context,const rcContourSet& contours) {
  for (int nvp=3;nvp<=6;++nvp) {
    rcPolyMesh original,optimized;
    Require(ReferenceBuildPolyMesh(&context,contours,nvp,original) &&
        rcBuildPolyMesh(&context,contours,nvp,optimized),"polygon merge failed");
    Require(original.npolys>0 && original.nverts==optimized.nverts && original.npolys==optimized.npolys &&
        original.nvp==optimized.nvp,"polygon counts changed");
    const int count=original.npolys;
    Require(std::equal(original.verts,original.verts+3*original.nverts,optimized.verts) &&
        std::equal(original.polys,original.polys+2*nvp*count,optimized.polys) &&
        std::equal(original.regs,original.regs+count,optimized.regs) &&
        std::equal(original.areas,original.areas+count,optimized.areas),"polygon order, topology or regions changed");
  }
}

void CheckCollapsedEdge() {
  // The duplicate point is level with a non-incident edge across the notch.
  // Rejecting the pair on X alone changes the pinned triangulation.
  constexpr int vertices[][4]={
      {1,1,6,0},{3,1,6,0},{3,1,6,0},{3,1,3,0},{4,1,3,0},
      {4,1,6,0},{6,1,6,0},{6,1,1,0},{1,1,1,0}};
  rcContext context(false);
  rcContourSet contours;
  contours.width=contours.height=8;
  contours.cs=contours.ch=1;
  auto* storage=rcAlloc(sizeof(rcContour),RC_ALLOC_PERM);
  Require(storage!=nullptr,"contour allocation");
  contours.conts=new(storage) rcContour{};
  contours.nconts=1;
  auto& contour=contours.conts[0];
  contour.reg=1;
  contour.area=RC_WALKABLE_AREA;
  contour.nverts=sizeof(vertices)/sizeof(vertices[0]);
  contour.verts=static_cast<int*>(rcAlloc(sizeof(vertices),RC_ALLOC_PERM));
  Require(contour.verts!=nullptr,"contour vertices");
  std::memcpy(contour.verts,vertices,sizeof(vertices));
  CompareMeshes(context,contours);
}

void CheckContours(int layout,int border,unsigned& largestContour) {
  constexpr int side=64;
  const float minimum[]={0,0,0},maximum[]={side,12,side};
  rcContext context(false);
  rcHeightfield field;
  Require(rcCreateHeightfield(&context,field,side,side,minimum,maximum,1,1),"heightfield");
  for (int z=0;z<side;++z) {
    for (int x=0;x<side;++x) {
      // Stair-stepped shores, repeated islands and connected areas produce
      // dense outlines, holes and many equal-length edges in different orders.
      if (z<2+(x+layout)%(4+layout) || (x>11 && x<53 && z>11 && z<52 &&
          (x+layout)%13<3 && (z+2*layout)%11<4)) continue;
      const unsigned char region=x+z<44+layout ? 1 : RC_WALKABLE_AREA;
      Require(rcAddSpan(&context,field,x,z,0,1,region,0),"walkable span");
    }
  }
  rcCompactHeightfield compact;
  rcContourSet contours;
  Require(rcBuildCompactHeightfield(&context,2,1,field,compact) &&
      rcBuildDistanceField(&context,compact) && rcBuildRegions(&context,compact,border,0,0) &&
      rcBuildContours(&context,compact,0,0,contours),"contours");
  for (int i=0;i<contours.nconts;++i)
    largestContour=std::max(largestContour,unsigned(contours.conts[i].nverts));
  CompareMeshes(context,contours);
}
}

int main() try {
  CheckCollapsedEdge();
  unsigned largest=0;
  for (int layout=0;layout<8;++layout)
    for (int border:{0,3}) CheckContours(layout,border,largest);
  Require(largest>48,"dense contour missing");
  std::cout<<"68 polygon meshes match pinned Recast, largest contour "<<largest<<'\n';
  return 0;
} catch (const std::exception& e) {
  std::cerr<<e.what()<<'\n';
  return 1;
}
