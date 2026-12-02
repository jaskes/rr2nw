#include <Recast.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

// Built from the unmodified pinned Recast source under a test-only name.
bool ReferenceBuildPolyMesh(rcContext*,const rcContourSet&,int,rcPolyMesh&);

namespace {
void Require(bool value,const char* message) {
  if (!value) throw std::runtime_error(message);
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
}

int main() try {
  unsigned largest=0;
  for (int layout=0;layout<8;++layout)
    for (int border:{0,3}) CheckContours(layout,border,largest);
  Require(largest>48,"dense contour missing");
  std::cout<<"64 polygon meshes match pinned Recast, largest contour "<<largest<<'\n';
  return 0;
} catch (const std::exception& e) {
  std::cerr<<e.what()<<'\n';
  return 1;
}
