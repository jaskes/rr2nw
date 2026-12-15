#include <Recast.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>

// Unmodified pinned Recast, compiled under a test-only name.
bool ReferenceBuildPolyMeshDetail(rcContext*,const rcPolyMesh&,const rcCompactHeightfield&,
                                  float,float,rcPolyMeshDetail&);

namespace {
void Require(bool ok,const char* message) {
  if (!ok) throw std::runtime_error(message);
}

void CheckSurface(int layout,int nvp,int& largest) {
  constexpr int side=64;
  const float minimum[]={-11,2,9},maximum[]={5,10,25};
  rcContext context(false);
  rcHeightfield field;
  Require(rcCreateHeightfield(&context,field,side,side,minimum,maximum,0.25f,0.125f),"heightfield");
  for (int z=0;z<side;++z) {
    for (int x=0;x<side;++x) {
      // Keep a level rim. Extra vertices in the quad must come from inside.
      int rise=0;
      if (x>2 && z>2 && x<side-3 && z<side-3) {
        if (layout==1) rise=(x/8+z/8)%2*4;
        if (layout==2) rise=(x-32)*(x-32)+(z-32)*(z-32)<225 ? 4 : 0;
        if (layout==3) rise=(x*37+z*19+x*z)%5;
      }
      Require(rcAddSpan(&context,field,x,z,0,1+rise,RC_WALKABLE_AREA,0),"span");
    }
  }
  rcCompactHeightfield compact;
  rcContourSet contours;
  rcPolyMesh mesh;
  Require(rcBuildCompactHeightfield(&context,2,4,field,compact) &&
      rcBuildDistanceField(&context,compact) && rcBuildRegions(&context,compact,0,0,0) &&
      rcBuildContours(&context,compact,1,0,contours) &&
      rcBuildPolyMesh(&context,contours,nvp,mesh),"base mesh");
  Require(mesh.nverts==4 && mesh.npolys==(nvp==4 ? 1 : 2),"unexpected surface");
  for (float spacing:{0.75f,1.5f,2.25f,10.0f}) {
    for (float tolerance:{0.0f,0.125f,0.5f}) {
      rcPolyMeshDetail original,optimized;
      Require(ReferenceBuildPolyMeshDetail(&context,mesh,compact,spacing,tolerance,original) &&
          rcBuildPolyMeshDetail(&context,mesh,compact,spacing,tolerance,optimized),"detail build");
      Require(original.nmeshes==mesh.npolys && original.ntris>0 &&
          original.nmeshes==optimized.nmeshes && original.nverts==optimized.nverts &&
          original.ntris==optimized.ntris,"detail counts changed");
      Require(!std::memcmp(original.meshes,optimized.meshes,4*original.nmeshes*sizeof(unsigned int)) &&
          !std::memcmp(original.verts,optimized.verts,3*original.nverts*sizeof(float)) &&
          !std::memcmp(original.tris,optimized.tris,4*original.ntris*sizeof(unsigned char)),
          "detail order, coordinates or flags changed");
      if (nvp==4) largest=std::max(largest,original.nverts);
    }
  }
}
}

int main() try {
  int largest=0;
  for (int layout=0;layout<4;++layout)
    for (int nvp:{3,4}) CheckSurface(layout,nvp,largest);
  Require(largest>=64,"missing repeated interior refinement");
  std::cout<<"96 detail meshes match pinned Recast, largest quad has "<<largest<<" vertices\n";
  return 0;
} catch (const std::exception& e) {
  std::cerr<<e.what()<<'\n';
  return 1;
}
