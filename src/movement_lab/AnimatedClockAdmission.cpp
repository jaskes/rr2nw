#include "AnimatedClockAdmission.h"
#include "AnimatedGeometryDescriptorAdmission.h"
#include "LegacyAnimatedClock.h"
#include "PhysicsArchiveIO.h"
#include "PhysicsArchiveFiles.h"
#include "RecoveredStaticMechanismRuntime.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"
#include "kernel/h/session.h"

namespace {
using namespace rr2nw::physics;
constexpr std::uint64_t archiveBuild=0x525232434c4f434bull;
void Require(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }

struct Fixture {
  CViewScene& scene;
  LegacyAnimatedGeometry geometry;
  LegacyAnimatedWorldGeometry exported;
  std::shared_ptr<WorldDefinition> definition;
  std::unique_ptr<PhysicsWorld> world;
  std::unique_ptr<LegacyAnimatedClock> clock;
  Fixture(CViewScene& source,const LegacyTerrain& terrain,const std::string& identity,double initialTime)
      :scene(source),geometry(source),exported(ExportLegacyAnimatedWorld(source,geometry,initialTime,
          LegacyFlagSheetPolicy::DecorativeNonColliding)),definition(std::make_shared<WorldDefinition>()) {
    definition->scene=std::move(exported.scene); definition->boxSurfaces=std::move(exported.boxSurfaces);
    definition->terrain=terrain; definition->identity=identity+"/animated-clock";
    Require(terrain.width && terrain.height && terrain.cellSize>0,"clock admission requires the complete terrain");
    definition->bounds={{0,-10000,-static_cast<double>(terrain.height)*terrain.cellSize},
                        {terrain.width*terrain.cellSize,10000,0}};
    world=std::make_unique<PhysicsWorld>(definition);
    const auto before=world->Capture();
    bool refused=false;
    try {
      LegacyAnimatedClock wrongTime(scene,geometry,exported.mapping,*world,initialTime+0.1);
    } catch (const std::runtime_error&) { refused=true; }
    Require(refused && world->SamePhysicalState(before),"mismatched initial phase acquired a renderer lease or changed physics");
    auto wrongMapping=exported.mapping;
    bool changed=false;
    for (auto& part:wrongMapping.parts) {
      if (part.kind!=LegacyAnimatedPartKind::Rigid) continue;
      BodyState actual;
      Require(world->ReadSurface(world->SurfaceForPlacement(*part.placement),actual),"initial rigid surface is absent");
      for (std::size_t p=0; p<definition->scene.placements.size(); ++p) {
        BodyState other;
        Require(world->ReadSurface(world->SurfaceForPlacement(p),other),"candidate surface is absent");
        const double x=actual.pose.position.x-other.pose.position.x;
        const double y=actual.pose.position.y-other.pose.position.y;
        const double z=actual.pose.position.z-other.pose.position.z;
        if (x*x+y*y+z*z>1) { part.placement=p; changed=true; break; }
      }
      break;
    }
    Require(changed,"clock fixture lacks a physically distinct mapping candidate");
    refused=false;
    try {
      LegacyAnimatedClock wrongSurface(scene,geometry,wrongMapping,*world,initialTime);
    } catch (const std::runtime_error&) { refused=true; }
    Require(refused && world->SamePhysicalState(before),"mismatched initial surface was accepted");
    // Success here also proves rejected constructors left ownership available.
    clock=std::make_unique<LegacyAnimatedClock>(scene,geometry,exported.mapping,*world,initialTime);
  }
};

template<class TimeForPlacement>
void RenderParity(CViewScene& scene,const LegacyAnimatedGeometry& geometry,TimeForPlacement timeForPlacement) {
  const double before=Session::m_viewTime;
  for (const auto placement:geometry.PlacementIndices()) {
    auto* reference=scene.StaticPlacements().at(placement).object;
    const auto callback=reference->GetAnimationCallback();
    Require(callback!=nullptr,"clock-owned mechanism lost its renderer callback");
    auto& set=reference->Model()->BaseSet(0);
    callback(&set,&set.Base(0),reference);
    VerifyLegacyRenderedMechanismPose(*reference,timeForPlacement(placement));
  }
  Require(std::memcmp(&before,&Session::m_viewTime,sizeof(before))==0,"renderer clock bridge changed Session time");
}

void RenderParity(Fixture& fixture) {
  RenderParity(fixture.scene,fixture.geometry,[&](std::uint32_t placement) {
    return fixture.clock->Read(placement).authoredTime;
  });
}

void RequireStopped(LegacyAnimatedClock& clock) {
  bool refused=false;
  try { (void)clock.Capture(); } catch (const std::exception&) { refused=true; }
  Require(refused,"faulted or expired mechanism clock admitted a checkpoint");
  refused=false;
  try { (void)clock.PrepareTick(); } catch (const std::exception&) { refused=true; }
  Require(refused,"faulted or expired mechanism clock admitted another tick");
}

void PhysicalPhase(Fixture& fixture,std::uint32_t placement) {
  const auto phase=fixture.clock->Read(placement).authoredTime;
  const auto proposal=ProposeLegacyAnimatedPlacement(fixture.geometry,fixture.exported.mapping,placement,phase);
  auto checkPose=[&](SurfaceId id,const Pose& expected) {
    BodyState actual;
    Require(fixture.world->ReadSurface(id,actual),"clock-owned physical part is absent");
    const double x=actual.pose.position.x-expected.position.x;
    const double y=actual.pose.position.y-expected.position.y;
    const double z=actual.pose.position.z-expected.position.z;
    const auto& a=actual.pose.rotation; const auto& b=expected.rotation;
    const double dot=std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
    Require(x*x+y*y+z*z<=1e-8 && std::abs(dot-1)<=1e-5,"physical part escaped its committed mechanism phase");
  };
  for (const auto& part:proposal.rigid) checkPose(fixture.world->SurfaceForPlacement(part.placement),part.pose);
  for (const auto& part:proposal.boxes) {
    const auto id=fixture.world->SurfaceForBox(part.box);
    checkPose(id,part.pose);
    Point3 half;
    Require(fixture.world->ReadSurfaceBox(id,half) && half.x==part.halfExtents.x &&
            half.y==part.halfExtents.y && half.z==part.halfExtents.z,
            "resizable part escaped its committed mechanism phase");
  }
}

LegacyAnimatedClockTick Step(Fixture& fixture,std::uint32_t observed) {
  const auto before=fixture.clock->Read(observed);
  try {
    const auto result=fixture.clock->PrepareTick();
    const auto staged=fixture.clock->Read(observed);
    Require(staged.acceptedSteps==before.acceptedSteps && staged.authoredTime==before.authoredTime,
            "mechanism phase was published before the physics tick completed");
    fixture.world->Tick();
    fixture.clock->CommitTick();
    PhysicalPhase(fixture,observed);
    return result;
  } catch (...) { fixture.clock->FailTick(); throw; }
}

const LegacyAnimatedPartMapping& FindPart(Fixture& fixture,std::uint32_t placement,std::uint32_t body) {
  for (const auto index:fixture.exported.mapping.partsByPlacement.at(placement)) {
    const auto& part=fixture.exported.mapping.parts.at(index);
    if (part.source.baseSet==0 && part.source.body==body) return part;
  }
  throw std::runtime_error("retail clock fixture has no expected body");
}

void FaultChecks(Fixture& fixture) {
  const auto before=fixture.clock->Capture();
  const auto placements=fixture.geometry.PlacementIndices();
  std::vector<LegacyAnimatedClockState> phases;
  for (const auto placement:placements) phases.push_back(fixture.clock->Read(placement));
  auto unchangedClocks=[&] {
    for (std::size_t i=0; i<placements.size(); ++i) {
      const auto current=fixture.clock->Read(placements[i]);
      Require(current.acceptedSteps==phases[i].acceptedSteps && current.authoredTime==phases[i].authoredTime,
              "failed transaction published a partial authored phase");
    }
  };

  // Deliberately violate sole-writer ownership in this disposable fixture.
  // Repeating the last mechanism's box update causes a late Invalid refusal;
  // earlier mechanisms must already have staged actual physical changes.
  bool injected=false;
  for (auto p=placements.rbegin(); p!=placements.rend(); ++p) {
    const auto proposal=ProposeLegacyAnimatedPlacement(fixture.geometry,fixture.exported.mapping,*p,
                                                      fixture.clock->Read(*p).authoredTime);
    if (proposal.boxes.empty()) continue;
    const auto& box=proposal.boxes.back();
    const auto surface=fixture.world->SurfaceForBox(box.box);
    Require(fixture.world->TryResizeSurfaces({{surface,box.pose,box.halfExtents}}),
            "could not inject a duplicate authored box command");
    injected=true;
    break;
  }
  Require(injected,"fault fixture has no box for a late refusal");
  const auto afterInjection=fixture.world->Capture();
  bool refused=false;
  try { (void)fixture.clock->PrepareTick(); }
  catch (const std::runtime_error& error) {
    refused=std::string(error.what()).find("reason=invalid")!=std::string::npos;
  }
  Require(refused,"duplicate late batch did not report a fatal Invalid refusal");
  Require(!fixture.world->SamePhysicalState(afterInjection),"late refusal did not exercise earlier accepted batches");
  unchangedClocks();
  RequireStopped(*fixture.clock);
  Require(fixture.clock->Restore(before) && fixture.clock->SameState(before),
          "paired restore did not recover a partly prepared Level");
  RenderParity(fixture);

  // The physics tick succeeds, then renderer callback ownership is broken
  // before publication. No draw occurs on this fault path before recovery.
  fixture.clock->PrepareTick();
  fixture.world->Tick();
  auto* reference=fixture.scene.StaticPlacements().at(placements.front()).object;
  const auto callback=reference->GetAnimationCallback();
  reference->SetAnimationCallback(nullptr);
  refused=false;
  try { fixture.clock->CommitTick(); } catch (const std::runtime_error&) { refused=true; }
  reference->SetAnimationCallback(callback);
  Require(refused,"commit ignored lost renderer callback ownership");
  unchangedClocks();
  RequireStopped(*fixture.clock);
  Require(fixture.clock->Restore(before) && fixture.clock->SameState(before),
          "paired restore did not recover a tick with failed publication");
  RenderParity(fixture);
}

void ProtocolChecks(Fixture& fixture,std::uint32_t observed) {
  const auto before=fixture.clock->Capture();
  Require(!fixture.clock->Restore({}) && fixture.clock->SameState(before),"empty clock restore mutated the Level");
  fixture.clock->PrepareTick();
  bool refused=false;
  try { (void)fixture.clock->Capture(); } catch (const std::logic_error&) { refused=true; }
  Require(refused,"partial prepared clock state was captured");
  refused=false;
  try { fixture.clock->CommitTick(); } catch (const std::logic_error&) { refused=true; }
  Require(refused,"clock committed without a completed physical tick");
  Require(fixture.clock->Restore(before) && fixture.clock->SameState(before),"combined restore did not abort the prepared tick");
  RenderParity(fixture);
  // A competing Level coordinator must not replace this renderer lease.
  refused=false;
  try {
    LegacyAnimatedClock duplicate(fixture.scene,fixture.geometry,fixture.exported.mapping,*fixture.world,
                                 fixture.clock->Read(observed).authoredTime);
  } catch (const std::runtime_error&) { refused=true; }
  Require(refused && fixture.clock->SameState(before),"competing renderer clock ownership was not rejected atomically");
  FaultChecks(fixture);
}

void HoldReleaseReplay(Fixture& fixture,std::uint32_t placement,const SpawnRequest& request,unsigned holdingTicks,
                       const char* label,const ClockArchiveFile& disk) {
  using namespace rr2nw::lab;
  const auto lookup=[&](std::uint32_t,std::uint64_t){return std::optional<BodyDefinition>(request.body);};
  auto expectedPath=disk.path; expectedPath+=".expected";
  if (!disk.path.empty() && !disk.write) {
    const auto held=ReadArchiveFile(disk.path);
    Require(!fixture.world->UnitCount() && fixture.clock->RestoreArchive(held,archiveBuild,lookup) &&
        fixture.clock->CaptureArchive(archiveBuild)==held,"fresh process failed to restore the held mechanism");
    PhysicalPhase(fixture,placement); RenderParity(fixture);
    Require(fixture.world->Remove(fixture.world->Find(request.body.unit)),"archived blocker not present");
    for (unsigned i=0;i<40;++i) Step(fixture,placement);
    Require(fixture.clock->CaptureArchive(archiveBuild)==ReadArchiveFile(expectedPath),"released mechanism diverged from disk reference");
    RenderParity(fixture);
    std::cout<<"mechanism archive PASS name="<<label<<" roster_after_release="<<fixture.world->UnitCount()
        <<" tick="<<fixture.world->TickNumber()<<" bytes="<<held.size()<<'\n';
    return;
  }
  const auto spawn=fixture.world->Spawn(request);
  Require(spawn.status==SpawnStatus::Created,"mechanism did not admit the physical blocker");
  const auto blocker=spawn.body;
  bool held=false;
  unsigned consecutive=0;
  LegacyAnimatedClockState heldState;
  for (unsigned tick=0; tick<holdingTicks; ++tick) {
    const auto before=fixture.clock->Read(placement);
    const auto result=Step(fixture,placement);
    const auto after=fixture.clock->Read(placement);
    if (after.acceptedSteps==before.acceptedSteps) {
      Require(result.held!=0,"clock stopped without an occupied-surface refusal");
      if (!held) { held=true; heldState=after; }
      Require(after.acceptedSteps==heldState.acceptedSteps && after.authoredTime==heldState.authoredTime,
              "blocked mechanism advanced part of its phase");
      ++consecutive;
    } else if (held) throw std::runtime_error("occupied retail mechanism resumed while its blocker remained");
  }
  Require(held && consecutive>=10,"retail mechanism did not remain held by the spawned blocker");
  RenderParity(fixture); // Hidden placements advanced without any draw calls.
  const auto heldSnapshot=fixture.clock->Capture();
  const auto heldArchive=fixture.clock->CaptureArchive(archiveBuild);
  const auto blockedTime=fixture.clock->Read(placement).authoredTime;
  Require(fixture.world->Remove(blocker),"could not remove retail animation blocker");
  for (unsigned tick=0; tick<40; ++tick) {
    const auto before=fixture.clock->Read(placement);
    Step(fixture,placement);
    Require(fixture.clock->Read(placement).acceptedSteps==before.acceptedSteps+1,
            "released retail mechanism did not resume from its held phase");
  }
  RenderParity(fixture);
  const auto expected=fixture.clock->Capture();
  if (disk.write) {
    WriteArchiveFile(disk.path,heldArchive);
    WriteArchiveFile(expectedPath,fixture.clock->CaptureArchive(archiveBuild));
  }
  Require(fixture.clock->Restore(heldSnapshot) && fixture.clock->SameState(heldSnapshot),
          "held phase and physics did not restore together");
  Require(fixture.clock->Read(placement).authoredTime==blockedTime,"held renderer phase changed on restore");
  RenderParity(fixture);
  Require(fixture.world->Remove(fixture.world->Find(blocker.unit)),"restored blocker identity was not rebound");
  for (unsigned tick=0; tick<40; ++tick) Step(fixture,placement);
  Require(fixture.clock->SameState(expected),"released mechanism continuation differs after combined restore");
  RenderParity(fixture);
  // Change the clock boundary while retaining a valid outer checksum. The
  // native state has the old tick, so even a fully parsed pair must be refused.
  auto damaged=heldArchive;
  constexpr std::size_t tickOffset=2*sizeof(std::uint32_t)+sizeof(double);
  damaged[tickOffset]^=1;
  const auto seal=[](std::vector<std::uint8_t>& bytes) {
    const auto end=bytes.size()-sizeof(std::uint64_t);
    const auto checksum=archive::Checksum(bytes,end);
    std::memcpy(bytes.data()+end,&checksum,sizeof(checksum));
  };
  seal(damaged);
  Require(!fixture.clock->RestoreArchive(damaged,archiveBuild,lookup) && fixture.clock->SameState(expected),
      "inconsistent archived clocks changed the published world");
  damaged=heldArchive;
  auto in=archive::Reader::Open(damaged);
  in.Take(tickOffset);
  const auto tick=in.Scalar<std::uint64_t>();
  const auto count=in.Count(fixture.geometry.PlacementIndices().size());
  bool replaced=false;
  for (unsigned i=0;i<count;++i) {
    const auto id=in.Scalar<std::uint32_t>();
    const auto offset=in.pos;
    const auto steps=in.Scalar<std::uint64_t>();
    if (id==placement && steps<tick) {
      std::memcpy(damaged.data()+offset,&tick,sizeof(tick));
      replaced=true;
    }
  }
  seal(damaged);
  Require(replaced && !fixture.clock->RestoreArchive(damaged,archiveBuild,lookup) && fixture.clock->SameState(expected),
      "wrong authored phase at the right tick changed the published world");
  RenderParity(fixture);
  Require(fixture.clock->RestoreArchive(heldArchive,archiveBuild,lookup) &&
      fixture.clock->CaptureArchive(archiveBuild)==heldArchive,"held phase failed exact disk restore");
  RenderParity(fixture);
  Require(fixture.world->Remove(fixture.world->Find(blocker.unit)),"archived blocker could not be removed");
  for (unsigned tick=0;tick<40;++tick) Step(fixture,placement);
  Require(fixture.clock->SameState(expected),"archived hold diverged on release");
  std::cout << "animation-clock PASS mechanism=" << label << " placement=" << placement
            << " held_ticks=" << consecutive << " held_time=" << blockedTime
            << " release_ticks=40 restore=exact renderer_parity=all session_clock_unchanged=1\n";
}

void LeaseAndResetChecks(Fixture& fixture,const std::string& identity,
                         const LegacyAnimatedClockSnapshot& initial,std::uint32_t observed) {
  const auto portable=fixture.clock->CaptureArchive(archiveBuild);
  Require(fixture.clock->Restore(initial),"could not return to the initial phase for lease checks");
  const double time=fixture.clock->Read(observed).authoredTime;
  fixture.clock.reset();
  const auto before=fixture.world->Capture();
  const auto placements=fixture.geometry.PlacementIndices();
  std::vector<SRecoveredMechanismClockAssignment> assignments;
  for (const auto placement:placements)
    assignments.push_back({fixture.scene.StaticPlacements().at(placement).object,time});
  Require(assignments.size()>1,"lease fixture requires multiple bindings");
  struct LeaseOwner {
    SRecoveredMechanismClockLease token;
    ~LeaseOwner() { RecoveredStaticMechanism_ReleaseClock(token); }
  } first,second;
  auto invalid=assignments;
  invalid.back().time=std::numeric_limits<double>::quiet_NaN();
  Require(!RecoveredStaticMechanism_AcquireClock(invalid,&first.token),"non-finite last assignment acquired a lease");
  invalid=assignments; invalid.back().reference=invalid.front().reference;
  Require(!RecoveredStaticMechanism_AcquireClock(invalid,&first.token),"duplicate binding acquired a lease");
  invalid=assignments; invalid.pop_back();
  Require(!RecoveredStaticMechanism_AcquireClock(invalid,&first.token),"incomplete roster acquired a lease");
  Require(RecoveredStaticMechanism_AcquireClock(assignments,&first.token),"invalid acquisitions left renderer ownership occupied");

  std::vector<double> times(assignments.size(),time+0.3);
  times.back()=std::numeric_limits<double>::quiet_NaN();
  Require(!RecoveredStaticMechanism_PublishClock(first.token,times.data(),times.size()),
          "non-finite last phase was published");
  // Invoke actual callbacks only in this isolated lease test to observe that
  // a rejected publication did not write any earlier binding's time.
  RenderParity(fixture.scene,fixture.geometry,[&](std::uint32_t) { return time; });
  times.assign(assignments.size(),time);
  Require(!RecoveredStaticMechanism_PublishClock(first.token,times.data(),times.size()-1) &&
          !RecoveredStaticMechanism_PublishClock(first.token,nullptr,times.size()),
          "invalid publication range was accepted");
  RecoveredStaticMechanism_ReleaseClock(first.token);
  Require(!RecoveredStaticMechanism_ClockValid(first.token),"released renderer lease remained valid");
  Require(RecoveredStaticMechanism_AcquireClock(assignments,&second.token),"fresh renderer owner could not acquire a lease");
  Require(!RecoveredStaticMechanism_PublishClock(first.token,times.data(),times.size()),
          "stale renderer owner published into its successor");
  RecoveredStaticMechanism_ReleaseClock(first.token);
  Require(RecoveredStaticMechanism_ClockValid(second.token),"stale release cleared the new renderer owner");
  RenderParity(fixture.scene,fixture.geometry,[&](std::uint32_t) { return time; });
  RecoveredStaticMechanism_ReleaseClock(second.token);
  Require(fixture.world->SamePhysicalState(before),"renderer lease checks mutated physics");

  fixture.clock=std::make_unique<LegacyAnimatedClock>(fixture.scene,fixture.geometry,fixture.exported.mapping,*fixture.world,time);
  const auto oldSnapshot=fixture.clock->Capture();
  auto oldClock=std::move(fixture.clock);
  RecoveredStaticMechanism_Release();
  bool refused=false;
  try { (void)oldClock->Read(observed); } catch (const std::runtime_error&) { refused=true; }
  Require(refused,"clock read survived destruction of its mechanism bindings");
  RequireStopped(*oldClock);
  Require(!oldClock->Restore(oldSnapshot),"expired coordinator restored across a binding generation");
  SRecoveredStaticMechanismSummary summary{};
  Require(RecoveredStaticMechanism_Initialize(&fixture.scene,identity.c_str(),time,&summary,false),
          "mechanism bindings failed to reinitialize after lease invalidation");
  LegacyAnimatedGeometry newGeometry(fixture.scene);
  LegacyAnimatedClock newClock(fixture.scene,newGeometry,fixture.exported.mapping,*fixture.world,time);
  const auto newSnapshot=newClock.Capture();
  Require(!newClock.Restore(oldSnapshot) && newClock.SameState(newSnapshot),
          "new Level owner accepted a previous generation's paired snapshot");
  refused=false;
  try { (void)oldClock->Read(observed); } catch (const std::runtime_error&) { refused=true; }
  Require(refused,"old coordinator became valid again after rebinding the same references");
  RequireStopped(*oldClock);
  Require(!oldClock->Restore(oldSnapshot),"old coordinator restored after rebinding the same references");
  oldClock.reset();
  Require(newClock.SameState(newSnapshot),"old coordinator destructor cleared the new renderer owner");
  Require(newClock.RestoreArchive(portable,archiveBuild,[](std::uint32_t,std::uint64_t)->std::optional<BodyDefinition>{return {};}) &&
      newClock.CaptureArchive(archiveBuild)==portable,"fresh renderer lease failed to resume the archived clocks");
  RenderParity(fixture.scene,newGeometry,[&](std::uint32_t placement) { return newClock.Read(placement).authoredTime; });
  std::cout << "animation-clock-protocol PASS late_fatal=restored failed_commit=restored invalid_publish=atomic"
               " stale_owner=refused binding_reset=expired old_destructor=new_owner_preserved\n";
}

void Door(CViewScene& scene,const LegacyTerrain& terrain,const std::string& identity,const ClockArchiveFile& disk) {
  Fixture fixture(scene,terrain,identity,39.5);
  const LegacyAnimatedPart* door=nullptr;
  for (const auto& part:fixture.geometry.Parts())
    if (part.mechanismName=="pol_03" && part.kind==LegacyAnimatedPartKind::ResizingBox) { door=&part; break; }
  Require(door!=nullptr,"retail door clock fixture is absent");
  if (disk.path.empty()) ProtocolChecks(fixture,door->key.placement);
  const auto initial=fixture.clock->Capture();
  const auto& floor=FindPart(fixture,door->key.placement,4);
  Require(floor.placement.has_value(),"door floor was omitted from collision");
  const auto ground=TransformPoint(door->placement,{0,7,1});
  SpawnRequest request;
  request.body.unit=910001; request.body.dimensions={0.35,1,0.35}; request.body.mass=80;
  request.pose.position=TransformPoint(door->placement,{0,8,1});
  request.supportMinimumY=ground.y-0.05; request.supportMaximumY=ground.y+0.05;
  request.requiredSurface=fixture.world->SurfaceForPlacement(*floor.placement);
  HoldReleaseReplay(fixture,door->key.placement,request,60,"pol_03",disk);
  if (disk.path.empty()) LeaseAndResetChecks(fixture,identity,initial,door->key.placement);
}

void Waterwheel(CViewScene& scene,const LegacyTerrain& terrain,const std::string& identity,const ClockArchiveFile& disk) {
  Fixture fixture(scene,terrain,identity,0.1);
  const LegacyAnimatedPart* tube=nullptr;
  for (const auto& part:fixture.geometry.Parts())
    if (part.mechanismName=="wtr_f04" && part.key.baseSet==0 && part.key.body==2) { tube=&part; break; }
  Require(tube!=nullptr,"retail waterwheel clock fixture is absent");
  if (disk.path.empty()) ProtocolChecks(fixture,tube->key.placement);
  const auto initial=fixture.clock->Capture();
  LegacyAnimatedBox box;
  bool found=false;
  for (const auto& sample:fixture.geometry.SamplePlacement(tube->key.placement,0.1))
    if (sample.key.baseSet==tube->key.baseSet && sample.key.body==tube->key.body) { box=sample.box; found=true; }
  Require(found,"waterwheel cap sample is absent");
  const double top=box.center.y+std::abs(box.axes[0].y)*box.halfExtents.x+
      std::abs(box.axes[1].y)*box.halfExtents.y+std::abs(box.axes[2].y)*box.halfExtents.z;
  SpawnRequest request;
  request.body.unit=910002; request.body.dimensions={0.02,0.02,0.02}; request.body.mass=1;
  request.mode=SpawnMode::Airborne;
  request.pose.position=TransformPoint(tube->placement,{box.center.x,top+0.04,box.center.z});
  const auto proposal=ProposeLegacyAnimatedPlacement(fixture.geometry,fixture.exported.mapping,tube->key.placement,0.125);
  Require(!proposal.rigid.empty() && !proposal.boxes.empty(),"waterwheel fixture is not a native mixed mechanism");
  HoldReleaseReplay(fixture,tube->key.placement,request,30,"wtr_f04",disk);
  if (disk.path.empty()) LeaseAndResetChecks(fixture,identity,initial,tube->key.placement);
}
}

void InspectAnimatedClock(CViewScene& scene,const rr2nw::physics::LegacyTerrain& terrain,const std::string& identity,
    const ClockArchiveFile& disk) {
  bool door=false,waterwheel=false;
  const double before=Session::m_viewTime;
  {
    LegacyAnimatedGeometry geometry(scene);
    for (const auto& part:geometry.Parts()) {
      door=door || part.mechanismName=="pol_03";
      waterwheel=waterwheel || part.mechanismName=="wtr_f04";
    }
  }
  Require(disk.path.empty() || door!=waterwheel,"archive fixture requires a Level with one supported mechanism test");
  if (door) Door(scene,terrain,identity,disk);
  if (waterwheel) Waterwheel(scene,terrain,identity,disk);
  // Destruction returns the same callbacks to their pre-lease Session clock.
  LegacyAnimatedGeometry geometry(scene);
  for (const auto placement:geometry.PlacementIndices()) {
    auto* reference=scene.StaticPlacements().at(placement).object;
    auto& set=reference->Model()->BaseSet(0);
    reference->GetAnimationCallback()(&set,&set.Base(0),reference);
    VerifyLegacyRenderedMechanismPose(*reference,Session::m_viewTime);
  }
  Require(std::memcmp(&before,&Session::m_viewTime,sizeof(before))==0,"clock admission changed the caller Session time");
}
