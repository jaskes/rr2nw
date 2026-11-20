#include "AnimatedGeometryDescriptorAdmission.h"
#include "LegacyAnimatedGeometry.h"
#include "RecoveredStaticMechanismRuntime.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"
#include "kernel/h/session.h"

namespace {
struct FigureState { CFVector3 normal, origin; };
struct GeometryState {
  double clock=Session::m_viewTime;
  std::map<const CFVector3*,CFVector3> vertices;
  std::map<const CViewFigure*,FigureState> figures;
  explicit GeometryState(CViewScene& scene) {
    for (const auto& placement:scene.StaticPlacements()) {
      auto& model=*placement.object->Model();
      for (int s=0; s<model.NumBaseSets(); ++s) {
        auto& base=model.BaseSet(s).Base(0);
        for (int v=0; v<base.NumVertices(); ++v)
          vertices.emplace(base.GetVertexPtr(v),*base.GetVertexPtr(v));
        for (int b=0; b<base.NumBodies(); ++b)
          for (int f=0; f<base.GetBody(b).FigureCount(); ++f) {
            const auto& face=base.GetBody(b).Figure(f);
            figures.emplace(&face,FigureState{face.Normal(),face.Vertex0()});
          }
      }
    }
  }
  void VerifyUnchanged() const {
    if (std::memcmp(&clock,&Session::m_viewTime,sizeof(clock)))
      throw std::runtime_error("pure animation sampling changed the caller clock");
    for (const auto& vertex:vertices)
      if (std::memcmp(vertex.first,&vertex.second,sizeof(CFVector3)))
        throw std::runtime_error("pure animation sampling changed a renderer vertex");
    for (const auto& figure:figures)
      if (std::memcmp(&figure.first->Normal(),&figure.second.normal,sizeof(CFVector3)) ||
          std::memcmp(&figure.first->Vertex0(),&figure.second.origin,sizeof(CFVector3)))
        throw std::runtime_error("pure animation sampling changed a renderer face cache");
  }
};

bool SamePoint(rr2nw::physics::Point3 a,rr2nw::physics::Point3 b) {
  return a.x==b.x && a.y==b.y && a.z==b.z;
}
void SameSamples(const std::vector<rr2nw::physics::LegacyAnimatedPartSample>& a,
                 const std::vector<rr2nw::physics::LegacyAnimatedPartSample>& b) {
  if (a.size()!=b.size()) throw std::runtime_error("animated sample topology depends on call order");
  for (std::size_t i=0; i<a.size(); ++i) {
    bool same=a[i].kind==b[i].kind && a[i].key.placement==b[i].key.placement &&
        a[i].key.baseSet==b[i].key.baseSet && a[i].key.body==b[i].key.body &&
        a[i].box.empty==b[i].box.empty && SamePoint(a[i].box.center,b[i].box.center) &&
        SamePoint(a[i].box.halfExtents,b[i].box.halfExtents) &&
        a[i].sheetVertices.size()==b[i].sheetVertices.size() &&
        a[i].maximumVertexError==b[i].maximumVertexError;
    for (unsigned row=0; row<3; ++row) {
      same=same && SamePoint(a[i].box.axes[row],b[i].box.axes[row]);
      for (unsigned col=0; col<4; ++col)
        same=same && a[i].rigidDelta.transform[row][col]==b[i].rigidDelta.transform[row][col];
    }
    for (std::size_t v=0; v<a[i].sheetVertices.size() && v<b[i].sheetVertices.size(); ++v)
      same=same && SamePoint(a[i].sheetVertices[v],b[i].sheetVertices[v]);
    if (!same) throw std::runtime_error("animated pose depends on intervening samples");
  }
}
}

void InspectAnimatedGeometryDescriptors(CViewScene& scene) {
  using namespace rr2nw::physics;
  const GeometryState before(scene);
  LegacyAnimatedGeometry geometry(scene);
  unsigned counts[4]={};
  for (const auto& part:geometry.Parts()) ++counts[static_cast<unsigned>(part.kind)];
  const auto placements=geometry.PlacementIndices();
  unsigned sampled=0,empty=0;
  double maximumError=0;
  // Door transitions/endpoints and negative-cycle wrap are explicit. WTR
  // lifetime bounds are established algebraically by the descriptor, not by
  // this finite time list.
  for (const auto placement:placements) {
    const auto first=geometry.SamplePlacement(placement,10.25);
    for (const double time:{-60.25,0.0,0.25,1.0,10.0,10.25,10.5,20.0,39.5,39.75,40.0,60.0,1000000.125})
      for (const auto& sample:geometry.SamplePlacement(placement,time)) {
        if (sample.kind==LegacyAnimatedPartKind::ResizingBox) {
          const auto dimensions=sample.box.halfExtents;
          if (sample.box.empty!=(dimensions.x==0 || dimensions.y==0 || dimensions.z==0))
            throw std::runtime_error("sampled empty box does not have an exact zero half extent");
        }
        ++sampled; empty+=sample.kind==LegacyAnimatedPartKind::ResizingBox && sample.box.empty ? 1u : 0u;
        maximumError=(std::max)(maximumError,sample.maximumVertexError);
      }
    SameSamples(first,geometry.SamplePlacement(placement,10.25));
  }
  for (const auto& part:geometry.Parts()) {
    if (part.mechanismName!="pol_03" || part.kind!=LegacyAnimatedPartKind::ResizingBox) continue;
    for (const double time:{0.0,10.0,10.5-1e-9,10.5,20.0,39.5,39.5+1e-9,40.0}) {
      bool checked=false;
      for (const auto& sample:geometry.SamplePlacement(part.key.placement,time))
        if (sample.key.baseSet==part.key.baseSet && sample.key.body==part.key.body) {
          const bool expectedEmpty=time>=10.5 && time<=39.5;
          if (sample.box.empty!=expectedEmpty)
            throw std::runtime_error("door collapsed outside its authored fully-open interval");
          checked=true;
        }
      if (!checked) throw std::runtime_error("door endpoint sample lost its body");
    }
  }
  const auto benchmarkStart=std::chrono::steady_clock::now();
  std::size_t benchmarkParts=0;
  double benchmarkError=0;
  for (unsigned tick=0; tick<400; ++tick)
    for (const auto placement:placements)
      for (const auto& sample:geometry.SamplePlacement(placement,tick*0.025)) {
        ++benchmarkParts;
        benchmarkError=(std::max)(benchmarkError,sample.maximumVertexError);
      }
  const double benchmarkMilliseconds=std::chrono::duration<double,std::milli>(
      std::chrono::steady_clock::now()-benchmarkStart).count();
  before.VerifyUnchanged();
  std::cout << "animation-descriptors\tplacements=" << placements.size()
            << "\tfixed=" << counts[0] << "\trigid=" << counts[1]
            << "\tresizing_boxes=" << counts[2] << "\tcosmetic_sheets=" << counts[3]
            << "\tsampled_parts=" << sampled << "\tempty_boxes=" << empty
            << "\tmaximum_vertex_error=" << maximumError
            << "\tcall_order_independent=1\trender_geometry_unchanged=1\n";
  std::cout << "animation-sampling-benchmark\tplacements=" << placements.size()
            << "\tticks=400\tparts=" << benchmarkParts
            << "\tmean_tick_ms=" << benchmarkMilliseconds/400
            << "\tmaximum_vertex_error=" << benchmarkError << '\n';
}

void VerifyLegacyRenderedMechanismPose(CViewObjectRef& reference,double authoredTime) {
  const auto* descriptor=RecoveredStaticMechanism_Geometry(&reference);
  if (!descriptor) throw std::runtime_error("rendered mechanism has no geometry descriptor");
  const auto sample=RecoveredStaticMechanism_SampleVertices(&reference,authoredTime);
  if (sample.size()!=static_cast<std::size_t>(descriptor->base->NumVertices()))
    throw std::runtime_error("sampled mechanism changed base vertex count");
  for (std::size_t i=0; i<sample.size(); ++i) {
    const auto& actual=*descriptor->base->GetVertexPtr(static_cast<int>(i));
    const auto& expected=sample[i];
    const double error=std::sqrt((actual.x-expected.x)*(actual.x-expected.x)+
        (actual.y-expected.y)*(actual.y-expected.y)+(actual.z-expected.z)*(actual.z-expected.z));
    if (!std::isfinite(error) || error>1e-10)
      throw std::runtime_error("pure mechanism sample differs from rendered callback vertices");
  }
}
