#include "LegacyAnimatedWorld.h"
#include "LegacySceneGeometry.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <tuple>

#define LAST_H__SCENE
#include "game.h"

namespace rr2nw::physics {
namespace {
using Key=std::tuple<std::uint32_t,std::uint32_t,std::uint32_t>;
Key KeyFor(LegacyAnimatedSourceKey key) { return {key.placement,key.baseSet,key.body}; }

StaticPlacement Compose(const StaticPlacement& outer,const StaticPlacement& inner) {
  StaticPlacement result{};
  for (unsigned row=0; row<3; ++row) {
    for (unsigned col=0; col<3; ++col)
      for (unsigned axis=0; axis<3; ++axis)
        result.transform[row][col]+=outer.transform[row][axis]*inner.transform[axis][col];
    result.transform[row][3]=outer.transform[row][3];
    for (unsigned axis=0; axis<3; ++axis)
      result.transform[row][3]+=outer.transform[row][axis]*inner.transform[axis][3];
  }
  ValidatePlacement(result);
  return result;
}

StaticPlacement ShiftOrigin(const StaticPlacement& transform,Point3 origin) {
  auto result=transform;
  const auto position=TransformPoint(transform,origin);
  result.transform[0][3]=position.x;
  result.transform[1][3]=position.y;
  result.transform[2][3]=position.z;
  return result;
}

StaticPlacement BoxPlacement(const StaticPlacement& parent,const LegacyAnimatedBox& box) {
  StaticPlacement local{};
  for (unsigned axis=0; axis<3; ++axis) {
    local.transform[0][axis]=box.axes[axis].x;
    local.transform[1][axis]=box.axes[axis].y;
    local.transform[2][axis]=box.axes[axis].z;
  }
  local.transform[0][3]=box.center.x;
  local.transform[1][3]=box.center.y;
  local.transform[2][3]=box.center.z;
  ValidatePlacement(local);
  return Compose(parent,local);
}

Point3 BoxDimensions(const LegacyAnimatedBox& box) {
  const auto dimensions=box.halfExtents;
  const bool zero=dimensions.x==0 || dimensions.y==0 || dimensions.z==0;
  if (box.empty!=zero)
    throw std::runtime_error("animated box empty state disagrees with its dimensions");
  return dimensions;
}

StaticModel BodyModel(const LegacyAnimatedBodySource& source,Point3& origin) {
  StaticModel result;
  result.bodies=1;
  result.figures=static_cast<std::uint32_t>(source.faces.size());
  result.degenerateTriangles=source.degenerateTriangles;
  result.retriangulatedFigures=source.retriangulatedFigures;
  result.projectedNonplanarFigures=source.projectedNonplanarFigures;
  if (source.mesh.vertices.empty()) throw std::runtime_error("animated body has no source vertices");
  auto low=source.mesh.vertices[0],high=low;
  for (const auto point:source.mesh.vertices) {
    low.x=(std::min)(low.x,point.x); low.y=(std::min)(low.y,point.y); low.z=(std::min)(low.z,point.z);
    high.x=(std::max)(high.x,point.x); high.y=(std::max)(high.y,point.y); high.z=(std::max)(high.z,point.z);
  }
  origin={(low.x+high.x)*0.5,(low.y+high.y)*0.5,(low.z+high.z)*0.5};
  for (const auto point:source.mesh.vertices)
    result.mesh.vertices.push_back({point.x-origin.x,point.y-origin.y,point.z-origin.z});
  for (const auto triangle:source.mesh.triangles) {
    const auto a=source.mesh.vertices.at(triangle.a);
    const auto b=source.mesh.vertices.at(triangle.b);
    const auto c=source.mesh.vertices.at(triangle.c);
    const double ux=b.x-a.x,uy=b.y-a.y,uz=b.z-a.z;
    const double vx=c.x-a.x,vy=c.y-a.y,vz=c.z-a.z;
    const double x=uy*vz-uz*vy,y=uz*vx-ux*vz,z=ux*vy-uy*vx;
    const double area2=x*x+y*y+z*z;
    if (!std::isfinite(area2)) throw std::runtime_error("non-finite animated part triangle");
    if (area2<=1e-20) { ++result.degenerateTriangles; continue; }
    result.mesh.triangles.push_back(triangle);
  }
  if (result.mesh.triangles.empty())
    throw std::runtime_error("animated solid part has no nondegenerate collision faces");
  return result;
}

std::map<Key,std::size_t> PartIndex(const LegacyAnimatedGeometry& animated) {
  std::map<Key,std::size_t> result;
  for (std::size_t i=0; i<animated.Parts().size(); ++i)
    if (!result.emplace(KeyFor(animated.Parts()[i].key),i).second)
      throw std::runtime_error("duplicate animated source key");
  return result;
}
}

LegacyAnimatedWorldGeometry ExportLegacyAnimatedWorld(
    CViewScene& source,const LegacyAnimatedGeometry& animated,double initialTime,
    LegacyFlagSheetPolicy flags,double maximumPointSpeed) {
  if (!std::isfinite(initialTime) || !std::isfinite(maximumPointSpeed) ||
      maximumPointSpeed<=0 || maximumPointSpeed>100)
    throw std::runtime_error("invalid animated world time or owner speed limit");
  if (flags!=LegacyFlagSheetPolicy::Reject && flags!=LegacyFlagSheetPolicy::DecorativeNonColliding)
    throw std::runtime_error("unknown flag sheet collision policy");
  auto original=ExportLegacySceneGeometry(source);
  LegacyAnimatedWorldGeometry result;
  result.scene.waterHeight=original.waterHeight;
  result.mapping.untouchedPlacements.resize(original.placements.size());
  const auto parts=PartIndex(animated);
  std::map<std::uint32_t,std::vector<LegacyAnimatedPartSample>> samples;
  std::map<CViewObjectModel*,bool> animatedModels;
  for (const auto placement:animated.PlacementIndices()) {
    if (placement>=source.StaticPlacements().size())
      throw std::runtime_error("animated source placement is outside the scene");
    animatedModels.emplace(source.StaticPlacements()[placement].object->Model(),true);
    samples.emplace(placement,animated.SamplePlacement(placement,initialTime));
  }
  std::map<std::uint32_t,std::uint32_t> originalModels;
  struct BodyModelRecord { std::uint32_t model; Point3 origin; };
  std::map<const LegacyAnimatedBodySource*,BodyModelRecord> bodyModels;
  for (std::size_t p=0; p<original.placements.size(); ++p) {
    const auto sampled=samples.find(static_cast<std::uint32_t>(p));
    if (sampled==samples.end()) {
      // Such a reference would otherwise inherit whichever animation was last
      // drawn on the shared model. That legacy ambiguity needs an explicit rule.
      if (animatedModels.count(source.StaticPlacements()[p].object->Model()))
        throw std::runtime_error("unbound placement shares a mutable animated model");
      auto placement=original.placements[p];
      auto model=originalModels.find(placement.model);
      if (model==originalModels.end()) {
        const auto newIndex=static_cast<std::uint32_t>(result.scene.models.size());
        result.scene.models.push_back(std::move(original.models.at(placement.model)));
        model=originalModels.emplace(placement.model,newIndex).first;
      }
      placement.model=model->second;
      result.mapping.untouchedPlacements[p]=result.scene.placements.size();
      result.scene.placements.push_back(placement);
      continue;
    }
    for (const auto& sample:sampled->second) {
      const auto partFound=parts.find(KeyFor(sample.key));
      if (partFound==parts.end()) throw std::runtime_error("animated sample has no source part");
      const auto& part=animated.Parts()[partFound->second];
      LegacyAnimatedPartMapping mapping;
      mapping.source=part.key; mapping.kind=part.kind;
      mapping.descriptor=partFound->second;
      if (part.kind==LegacyAnimatedPartKind::CosmeticFlag) {
        if (flags!=LegacyFlagSheetPolicy::DecorativeNonColliding)
          throw std::runtime_error("flag sheet collision policy requires explicit admission");
        ++result.mapping.decorativeSheets;
      } else if (part.kind==LegacyAnimatedPartKind::ResizingBox) {
        mapping.box=result.boxSurfaces.size();
        BoxSurfaceDefinition box;
        box.pose=PoseForPlacement(BoxPlacement(part.placement,sample.box));
        box.halfExtents=BoxDimensions(sample.box);
        box.maximumPointSpeed=maximumPointSpeed;
        result.boxSurfaces.push_back(box);
      } else {
        auto model=bodyModels.find(part.source.get());
        if (model==bodyModels.end()) {
          const auto newIndex=static_cast<std::uint32_t>(result.scene.models.size());
          Point3 origin;
          result.scene.models.push_back(BodyModel(*part.source,origin));
          model=bodyModels.emplace(part.source.get(),BodyModelRecord{newIndex,origin}).first;
        }
        mapping.localOrigin=model->second.origin;
        auto placement=Compose(part.placement,ShiftOrigin(sample.rigidDelta,mapping.localOrigin));
        placement.model=model->second.model;
        placement.kinematic=part.kind==LegacyAnimatedPartKind::Rigid;
        placement.maximumPointSpeed=maximumPointSpeed;
        ValidatePlacement(placement);
        mapping.placement=result.scene.placements.size();
        result.scene.placements.push_back(placement);
      }
      result.mapping.partsByPlacement[part.key.placement].push_back(result.mapping.parts.size());
      result.mapping.parts.push_back(mapping);
    }
  }
  return result;
}

LegacyAnimatedPlacementProposal ProposeLegacyAnimatedPlacement(
    const LegacyAnimatedGeometry& animated,const LegacyAnimatedWorldMapping& mapping,
    std::uint32_t sourcePlacement,double authoredTime) {
  const auto group=mapping.partsByPlacement.find(sourcePlacement);
  if (group==mapping.partsByPlacement.end()) throw std::runtime_error("animated placement has no surface mapping");
  const auto samples=animated.SamplePlacement(sourcePlacement,authoredTime);
  if (samples.size()!=group->second.size()) throw std::runtime_error("animated surface mapping count changed");
  LegacyAnimatedPlacementProposal result;
  result.sourcePlacement=sourcePlacement; result.authoredTime=authoredTime;
  for (std::size_t i=0; i<samples.size(); ++i) {
    const auto& sample=samples[i];
    const auto& target=mapping.parts.at(group->second[i]);
    const auto& part=animated.Parts().at(target.descriptor);
    if (KeyFor(part.key)!=KeyFor(sample.key) || KeyFor(target.source)!=KeyFor(sample.key) || target.kind!=sample.kind)
      throw std::runtime_error("animated surface mapping does not match its source");
    switch (sample.kind) {
      case LegacyAnimatedPartKind::Rigid:
        if (!target.placement || target.box) throw std::runtime_error("rigid part has an invalid surface mapping");
        result.rigid.push_back({*target.placement,PoseForPlacement(Compose(part.placement,ShiftOrigin(sample.rigidDelta,target.localOrigin)))});
        break;
      case LegacyAnimatedPartKind::ResizingBox:
        if (!target.box || target.placement) throw std::runtime_error("box part has an invalid surface mapping");
        result.boxes.push_back({*target.box,PoseForPlacement(BoxPlacement(part.placement,sample.box)),BoxDimensions(sample.box)});
        break;
      case LegacyAnimatedPartKind::Fixed:
        if (!target.placement || target.box) throw std::runtime_error("fixed part has an invalid surface mapping");
        break;
      case LegacyAnimatedPartKind::CosmeticFlag:
        if (target.placement || target.box) throw std::runtime_error("decorative sheet has an unexpected solid mapping");
        break;
    }
  }
  return result;
}
}  // namespace rr2nw::physics
