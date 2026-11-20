#include "LiveProfileDetails.h"
#include "AnimatedGeometryDescriptorAdmission.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#define LAST_H__SCENE
#include "game.h"
#include "kernel/h/session.h"

void PortalCallback(CViewObjectBaseSet*,CViewObjectBase*,CViewObjectRef*);

namespace {
using Points = std::vector<CFVector3>;
Points Vertices(const CViewBody& body) {
  Points points;
  for (int f=0; f<body.FigureCount(); ++f) {
    const auto& face=body.Figure(f);
    for (int v=0; v<face.VertexCount(); ++v) points.push_back(face.Vertex(v));
  }
  return points;
}

struct Basis {
  CFVector3 u,v,n;
  std::size_t b=0,c=0;
  bool valid=false;
};

Basis ReferenceBasis(const Points& points) {
  Basis result;
  if (points.size()<3) return result;
  double longest=0, area=0;
  for (std::size_t i=1; i<points.size(); ++i) {
    const double length=Abs2(points[i]-points[0]);
    if (length>longest) { longest=length; result.b=i; }
  }
  if (longest<1e-16) return result;
  result.u=(points[result.b]-points[0])/std::sqrt(longest);
  for (std::size_t i=1; i<points.size(); ++i) {
    const auto cross=result.u%(points[i]-points[0]);
    if (Abs2(cross)>area) { area=Abs2(cross); result.c=i; result.n=cross; }
  }
  if (area<1e-16) return result;
  result.n/=std::sqrt(area);
  result.v=result.n%result.u;
  result.valid=true;
  return result;
}

double RigidError(const Points& before,const Points& after,const Basis& reference) {
  if (before.size()!=after.size()) throw std::runtime_error("animated body topology changed");
  if (!reference.valid) return 0;
  const auto u=Normal(after[reference.b]-after[0]);
  const auto n=Normal(u%(after[reference.c]-after[0]));
  const auto v=n%u;
  double maximum=0;
  for (std::size_t i=0; i<before.size(); ++i) {
    const auto offset=before[i]-before[0];
    const auto predicted=after[0]+u*(offset*reference.u)+v*(offset*reference.v)+n*(offset*reference.n);
    const double error=Abs(after[i]-predicted);
    if (!std::isfinite(error)) throw std::runtime_error("non-finite animated body");
    maximum=(std::max)(maximum,error);
  }
  return maximum;
}
}

void InspectAnimatedGeometry(CViewScene& scene) {
  // This disposable admission process samples callbacks directly, without
  // publishing their geometry as a physical state. Preserve the caller clock.
  struct Clock { double time=Session::m_viewTime; ~Clock(){Session::m_viewTime=time;} } clock;
  std::map<CViewObjectRef*,std::string> names;
  auto& declarations=scene.ObjRefNames();
  for (int i=0; i<declarations.Count(); ++i)
    for (int j=0; j<declarations[i].Count(); ++j)
      names.emplace(static_cast<CViewObjectRef*>(declarations[i][j]),declarations[i].Name());
  unsigned placements=0, rigid=0, deforming=0, degenerate=0;
  double maximumError=0;
  std::map<std::string,unsigned> deformations;
  for (const auto& placement : scene.StaticPlacements()) {
    auto* ref=placement.object;
    const auto callback=ref->GetAnimationCallback();
    if (!callback || callback==PortalCallback) continue;
    ++placements;
    auto& model=*ref->Model();
    for (int s=0; s<model.NumBaseSets(); ++s) {
      auto& set=model.BaseSet(s);
      auto& base=set.Base(0);
      Session::m_viewTime=0;
      callback(&set,&base,ref);
      VerifyLegacyRenderedMechanismPose(*ref,Session::m_viewTime);
      std::vector<Points> reference;
      std::vector<Basis> bases;
      std::vector<double> errors(base.NumBodies(),0);
      for (int b=0; b<base.NumBodies(); ++b) {
        reference.push_back(Vertices(base.GetBody(b)));
        bases.push_back(ReferenceBasis(reference.back()));
      }
      for (double time : {0.25,1.0,10.25,20.0,39.75,45.0}) {
        Session::m_viewTime=time;
        callback(&set,&base,ref);
        VerifyLegacyRenderedMechanismPose(*ref,Session::m_viewTime);
        for (int b=0; b<base.NumBodies(); ++b)
          errors[b]=(std::max)(errors[b],RigidError(reference[b],Vertices(base.GetBody(b)),bases[b]));
      }
      for (int b=0; b<base.NumBodies(); ++b) {
        maximumError=(std::max)(maximumError,errors[b]);
        if (!bases[b].valid) ++degenerate;
        else if (errors[b]>0.001) { ++deforming; ++deformations[names.count(ref) ? names[ref] : "<unnamed>"]; }
        else ++rigid;
      }
      Session::m_viewTime=clock.time;
      callback(&set,&base,ref);
    }
  }
  std::cout << "animation-rigidity\tplacements=" << placements << "\trigid_bodies=" << rigid
            << "\tdeforming_bodies=" << deforming << "\tdegenerate_bodies=" << degenerate
            << "\tmaximum_error=" << maximumError << "\tsampled_times=7\n";
  for (const auto& row : deformations)
    std::cout << "animation-deformation\tname=" << row.first << "\tbody_instances=" << row.second << '\n';
}
