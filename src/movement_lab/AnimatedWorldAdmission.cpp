#include "AnimatedWorldAdmission.h"
#include "LegacyAnimatedWorld.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"

namespace {
using namespace rr2nw::physics;
using Clock=std::chrono::steady_clock;
void Require(bool condition,const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void CheckPose(PhysicsWorld& world,SurfaceId surface,const Pose& expected) {
  BodyState actual;
  Require(surface!=0 && world.ReadSurface(surface,actual),"animated surface identity is missing");
  const double x=actual.pose.position.x-expected.position.x;
  const double y=actual.pose.position.y-expected.position.y;
  const double z=actual.pose.position.z-expected.position.z;
  const auto& a=actual.pose.rotation; const auto& b=expected.rotation;
  const double orientation=std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
  Require(x*x+y*y+z*z<=1e-8 && std::abs(orientation-1)<=1e-5,
          "physical animated pose disagrees with its geometry proposal");
}

void Resolve(const PhysicsWorld& world,const LegacyAnimatedPlacementProposal& proposal,
             std::vector<RigidSurfaceUpdate>& rigid,std::vector<BoxSurfaceUpdate>& boxes) {
  rigid.clear(); boxes.clear();
  for (const auto& part:proposal.rigid)
    rigid.push_back({world.SurfaceForPlacement(part.placement),part.pose});
  for (const auto& part:proposal.boxes)
    boxes.push_back({world.SurfaceForBox(part.box),part.pose,part.halfExtents});
}

double CheckMapping(const LegacyAnimatedGeometry& geometry,
                  const LegacyAnimatedWorldGeometry& exported,
                  std::size_t originalPlacements,double initialTime) {
  Require(exported.mapping.untouchedPlacements.size()==originalPlacements,
          "animated export lost the original placement map");
  Require(exported.mapping.parts.size()==geometry.Parts().size(),
          "animated export lost a fixed frame, pole or moving part");
  const auto sourcePlacements=geometry.PlacementIndices();
  const std::set<std::uint32_t> animatedPlacements(sourcePlacements.begin(),sourcePlacements.end());
  std::vector<std::optional<LegacyAnimatedPartSample>> initialSamples(geometry.Parts().size());
  for (const auto placement:sourcePlacements) {
    auto samples=geometry.SamplePlacement(placement,initialTime);
    const auto& group=exported.mapping.partsByPlacement.at(placement);
    Require(samples.size()==group.size(),"animated mapping lost an initial body sample");
    for (std::size_t i=0; i<samples.size(); ++i)
      initialSamples.at(exported.mapping.parts.at(group[i]).descriptor)=std::move(samples[i]);
  }
  double maximumVertexError=0;
  std::vector<unsigned> placements(exported.scene.placements.size(),0);
  std::vector<unsigned> boxes(exported.boxSurfaces.size(),0);
  for (std::size_t p=0; p<originalPlacements; ++p) {
    const auto untouched=exported.mapping.untouchedPlacements[p];
    Require(untouched.has_value()==(animatedPlacements.count(static_cast<std::uint32_t>(p))==0),
            "animated aggregate survived as an additional frozen collider");
    if (untouched) ++placements.at(*untouched);
  }
  std::size_t sheets=0;
  for (const auto& part:exported.mapping.parts) {
    const auto& source=geometry.Parts().at(part.descriptor);
    Require(part.source.placement==source.key.placement && part.source.baseSet==source.key.baseSet &&
            part.source.body==source.key.body && part.kind==source.kind,
            "animated source key changed during export");
    if (part.kind==LegacyAnimatedPartKind::CosmeticFlag) {
      Require(!part.placement && !part.box,"decorative flag sheet became a solid collider");
      ++sheets;
    } else if (part.kind==LegacyAnimatedPartKind::ResizingBox) {
      Require(part.box.has_value() && !part.placement,"resizing body kept a frozen mesh copy");
      ++boxes.at(*part.box);
    } else {
      Require(part.placement.has_value() && !part.box,"solid fixed/rigid part was omitted");
      const auto& placement=exported.scene.placements.at(*part.placement);
      Require(placement.kinematic==(part.kind==LegacyAnimatedPartKind::Rigid),
              "animated solid part has the wrong physical motion kind");
      const auto& mesh=exported.scene.models.at(placement.model).mesh;
      Require(mesh.vertices.size()==source.source->mesh.vertices.size(),
              "animated body mesh does not preserve original vertices");
      const auto& sample=initialSamples.at(part.descriptor).value();
      for (std::size_t v=0; v<mesh.vertices.size(); ++v) {
        const auto a=TransformPoint(placement,mesh.vertices[v]);
        const auto b=TransformPoint(source.placement,TransformPoint(sample.rigidDelta,source.source->mesh.vertices[v]));
        const double x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
        const double error=std::sqrt(x*x+y*y+z*z);
        Require(std::isfinite(error) && error<=1e-7,"animated body world vertex changed when its origin was centered");
        maximumVertexError=(std::max)(maximumVertexError,error);
      }
      ++placements.at(*part.placement);
    }
  }
  Require(sheets==exported.mapping.decorativeSheets,"decorative sheet count is inconsistent");
  for (const auto count:placements) Require(count==1,"generated placement lacks a unique source mapping");
  for (const auto count:boxes) Require(count==1,"generated box lacks a unique source mapping");
  std::vector<bool> models(exported.scene.models.size(),false);
  for (const auto& placement:exported.scene.placements) models.at(placement.model)=true;
  for (const auto used:models) Require(used,"export kept an unused frozen aggregate model");
  return maximumVertexError;
}

void DiagnoseBatch(PhysicsWorld& world,const WorldDefinition& definition,
                   const LegacyAnimatedGeometry& geometry,const LegacyAnimatedWorldMapping& mapping,
                   const LegacyAnimatedPlacementProposal& proposal,double previousTime) {
  const auto before=world.Capture();
  const auto previous=geometry.SamplePlacement(proposal.sourcePlacement,previousTime);
  const auto next=geometry.SamplePlacement(proposal.sourcePlacement,proposal.authoredTime);
  const auto& group=mapping.partsByPlacement.at(proposal.sourcePlacement);
  for (std::size_t i=0; i<group.size(); ++i) {
    const auto& mapped=mapping.parts.at(group[i]);
    const auto& part=geometry.Parts().at(mapped.descriptor);
    if (mapped.kind!=LegacyAnimatedPartKind::Rigid && mapped.kind!=LegacyAnimatedPartKind::ResizingBox) continue;
    const auto id=mapped.placement ? world.SurfaceForPlacement(*mapped.placement) : world.SurfaceForBox(*mapped.box);
    BodyState state;
    Require(world.ReadSurface(id,state),"failed to read rejected animation surface");
    Pose target;
    bool accepted=false;
    if (mapped.kind==LegacyAnimatedPartKind::Rigid) {
      const auto entry=std::find_if(proposal.rigid.begin(),proposal.rigid.end(),
          [&](const LegacyRigidSurfaceProposal& value) { return value.placement==*mapped.placement; });
      Require(entry!=proposal.rigid.end(),"diagnostic lost a rigid proposal");
      target=entry->pose;
      accepted=world.TryAnimateSurfaces({{id,target}},{});
      double ax=0,ay=0,az=0,pointTravel=0;
      const auto& mesh=definition.scene.models.at(definition.scene.placements.at(*mapped.placement).model).mesh;
      for (const auto vertex:mesh.vertices) {
        ax=(std::max)(ax,std::abs(vertex.x)); ay=(std::max)(ay,std::abs(vertex.y)); az=(std::max)(az,std::abs(vertex.z));
      }
      for (const auto vertex:part.source->mesh.vertices) {
        const auto a=TransformPoint(part.placement,TransformPoint(previous[i].rigidDelta,vertex));
        const auto b=TransformPoint(part.placement,TransformPoint(next[i].rigidDelta,vertex));
        const double x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
        pointTravel=(std::max)(pointTravel,std::sqrt(x*x+y*y+z*z));
      }
      const double x=state.pose.position.x-target.position.x;
      const double y=state.pose.position.y-target.position.y;
      const double z=state.pose.position.z-target.position.z;
      const auto& a=state.pose.rotation; const auto& b=target.rotation;
      const double dot=std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
      const double turn=2*std::acos((std::min)(1.0,dot));
      const double radius=std::sqrt(ax*ax+ay*ay+az*az);
      const double translation=std::sqrt(x*x+y*y+z*z);
      std::cout << "animation-rejection-part kind=rigid accepted=" << accepted
                << " placement=" << part.key.placement << " set=" << part.key.baseSet << " body=" << part.key.body
                << " origin_distance=" << translation << " origin_radius=" << radius
                << " angle=" << turn << " conservative_travel=" << translation+radius*turn
                << " point_endpoint_travel=" << pointTravel << '\n';
    } else {
      const auto entry=std::find_if(proposal.boxes.begin(),proposal.boxes.end(),
          [&](const LegacyBoxSurfaceProposal& value) { return value.box==*mapped.box; });
      Require(entry!=proposal.boxes.end(),"diagnostic lost a box proposal");
      target=entry->pose;
      accepted=world.TryAnimateSurfaces({},{{id,target,entry->halfExtents}});
      std::cout << "animation-rejection-part kind=box accepted=" << accepted
                << " placement=" << part.key.placement << " set=" << part.key.baseSet << " body=" << part.key.body
                << " old_half=" << previous[i].box.halfExtents.x << ',' << previous[i].box.halfExtents.y << ',' << previous[i].box.halfExtents.z
                << " new_half=" << entry->halfExtents.x << ',' << entry->halfExtents.y << ',' << entry->halfExtents.z << '\n';
    }
    std::cout << "animation-rejection-pose surface=" << id
              << " before=" << state.pose.position.x << ',' << state.pose.position.y << ',' << state.pose.position.z
              << " target=" << target.position.x << ',' << target.position.y << ',' << target.position.z
              << " before_q=" << state.pose.rotation.x << ',' << state.pose.rotation.y << ',' << state.pose.rotation.z << ',' << state.pose.rotation.w
              << " target_q=" << target.rotation.x << ',' << target.rotation.y << ',' << target.rotation.z << ',' << target.rotation.w << '\n';
    Require(world.Restore(before),"disposable rejection diagnostic could not restore physics state");
  }
}
}

void InspectAnimatedWorld(CViewScene& scene,const rr2nw::physics::LegacyTerrain& terrain,
                          const std::string& identity,double initialTime,unsigned ticks) {
  using namespace rr2nw::physics;
  Require(std::isfinite(initialTime) && ticks>0 && ticks<=100000,
          "invalid animated world admission time window");
  LegacyAnimatedGeometry geometry(scene);
  auto exported=ExportLegacyAnimatedWorld(scene,geometry,initialTime,
      LegacyFlagSheetPolicy::DecorativeNonColliding,100);
  const double initialVertexError=CheckMapping(geometry,exported,scene.StaticPlacements().size(),initialTime);
  const auto placements=geometry.PlacementIndices();
  if (exported.mapping.decorativeSheets) {
    bool rejected=false;
    try { (void)ExportLegacyAnimatedWorld(scene,geometry,initialTime,LegacyFlagSheetPolicy::Reject,100); }
    catch (const std::runtime_error& error) {
      rejected=std::string(error.what())=="flag sheet collision policy requires explicit admission";
    }
    Require(rejected,"flag omission did not require the explicit collision policy");
  }
  auto definition=std::make_shared<WorldDefinition>();
  definition->scene=std::move(exported.scene);
  definition->boxSurfaces=std::move(exported.boxSurfaces);
  definition->terrain=terrain;
  definition->identity=identity+"/animated-parts";
  Require(terrain.width!=0 && terrain.height!=0 && terrain.cellSize>0,
          "animated world admission requires the complete decoded terrain");
  definition->bounds={{0,-10000,-static_cast<double>(terrain.height)*terrain.cellSize},
                      {terrain.width*terrain.cellSize,10000,0}};
  PhysicsWorld world(definition);
  for (std::size_t p=0; p<definition->scene.placements.size(); ++p)
    CheckPose(world,world.SurfaceForPlacement(p),PoseForPlacement(definition->scene.placements[p]));
  for (std::size_t b=0; b<definition->boxSurfaces.size(); ++b)
    CheckPose(world,world.SurfaceForBox(b),definition->boxSurfaces[b].pose);

  std::vector<RigidSurfaceUpdate> rigid;
  std::vector<BoxSurfaceUpdate> boxes;
  bool mixedAtomicChecked=false;
  for (const auto placement:placements) {
    const auto proposal=ProposeLegacyAnimatedPlacement(geometry,exported.mapping,placement,initialTime+0.025);
    if (proposal.rigid.empty() || proposal.boxes.empty()) continue;
    Resolve(world,proposal,rigid,boxes);
    boxes.back().halfExtents.x=-1;
    const auto before=world.Capture();
    Require(!world.TryAnimateSurfaces(rigid,boxes),"mixed animation accepted an invalid box");
    Require(world.SamePhysicalState(before),"rejected mixed animation changed pending targets or shapes");
    mixedAtomicChecked=true;
    break;
  }

  const auto checkpoint=world.Capture();
  auto advance=[&](unsigned tick) {
    const double time=initialTime+(tick+1)*0.025;
    for (const auto placement:placements) {
      const auto proposal=ProposeLegacyAnimatedPlacement(geometry,exported.mapping,placement,time);
      Resolve(world,proposal,rigid,boxes);
      if (!world.TryAnimateSurfaces(rigid,boxes)) {
        DiagnoseBatch(world,*definition,geometry,exported.mapping,proposal,initialTime+tick*0.025);
        const auto mappingIndex=exported.mapping.partsByPlacement.at(placement).front();
        const auto descriptor=exported.mapping.parts.at(mappingIndex).descriptor;
        std::ostringstream error;
        error << "retail animation batch refused: mechanism=" << geometry.Parts().at(descriptor).mechanismName
              << " placement=" << placement << " authored_time=" << time
              << " rigid_parts=" << rigid.size() << " boxes=" << boxes.size();
        throw std::runtime_error(error.str());
      }
    }
    world.Tick();
  };
  std::vector<double> times;
  for (unsigned tick=0; tick<ticks; ++tick) {
    const auto before=Clock::now();
    advance(tick);
    times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-before).count());
  }
  for (const auto placement:placements) {
    const auto last=ProposeLegacyAnimatedPlacement(geometry,exported.mapping,placement,initialTime+ticks*0.025);
    for (const auto& part:last.rigid) CheckPose(world,world.SurfaceForPlacement(part.placement),part.pose);
    for (const auto& part:last.boxes) CheckPose(world,world.SurfaceForBox(part.box),part.pose);
  }
  const auto expected=world.Capture();
  Require(world.Restore(checkpoint),"animated world checkpoint restore failed");
  for (unsigned tick=0; tick<ticks; ++tick) advance(tick);
  Require(world.SamePhysicalState(expected),"animated shapes/targets differ after deterministic replay");
  std::sort(times.begin(),times.end());
  std::cout << "animation-world PASS placements=" << placements.size()
            << " physical_placements=" << definition->scene.placements.size()
            << " box_surfaces=" << definition->boxSurfaces.size()
            << " decorative_sheets=" << exported.mapping.decorativeSheets
            << " ticks=" << ticks << " initial_time=" << initialTime
            << " units=0 initial_pose=matched restore=exact"
            << " initial_vertex_error=" << initialVertexError
            << " mixed_invalid_atomic=" << (mixedAtomicChecked ? "checked" : "no_mixed_placement")
            << " p95_ms=" << times[times.size()*95/100]
            << " p99_ms=" << times[times.size()*99/100] << '\n';
}
