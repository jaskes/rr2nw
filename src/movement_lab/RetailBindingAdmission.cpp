#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include "LegacyLevelMovement.h"
#include "LegacyPeopleMovement.h"
#include "PhysicsArchiveFiles.h"
#include "PhysicsArchiveIO.h"
#include "ActiveWorldRuntimeProbe.h"
#include "ActiveWorldSave.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredFramePreview.h"
#include "kernel/h/session.h"
#include "obase/vehicle/VehicleRuntimeState.h"
class CGRPanel;
#include "h/vehicle.h"
#include "hardware.h"
#include <iostream>

void AdvanceRetailTicks(unsigned count) {
  for (unsigned i=0;i<count;++i) {
    const auto before=Session::m_simulationTick;
    // The first presentation after a blocking briefing can consume its
    // discarded wall-time sample without advancing the simulation.
    for (int frame=0;frame<2 && Session::m_simulationTick==before;++frame)
      if (!RecoveredGameServices_RunScheduledPresentation(rr2nw::physics::PhysicsWorld::TickSeconds))
        throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
    if (Session::m_simulationTick!=before+1) throw std::runtime_error("expected one retail simulation tick");
  }
}
namespace {
using namespace rr2nw::physics;
void Require(bool ok,const char* reason) { if (!ok) throw std::runtime_error(reason); }
struct MovementLease {
  SimulationContext& context;
  ArenaMovement* owner;
  explicit MovementLease(SimulationContext& arena):context(arena),owner(arena.movement) { context.movement=nullptr; }
  ~MovementLease() { context.movement=owner; }
};
}

void CheckRetailSavePosition(const std::filesystem::path& directory) {
  const auto root=directory.wstring();
  const auto file=LevelSaveSlot_Path(root,1);
  Require(!std::filesystem::exists(file),"choose a test directory with an unused slot 1");
  std::filesystem::create_directories(directory);
  AdvanceRetailTicks(4);
  std::vector<std::uint8_t> png;
  SRecoveredFramePreviewSummary preview{};
  std::string failure;
  if (!RecoveredFramePreview_CapturePng(&png,&preview,&failure)) throw std::runtime_error(failure);
  SLevelSaveSlotSummary slot{};
  SLevelContinuationSummary continuation{};
  const auto save=[&] { return RecoveredGameServices_SaveLevelSlot(root,1,"Position regression","",png,&slot,&continuation); };
  if (!save()) throw std::runtime_error(RecoveredGameServices_LastLevelSaveSlotError());
  const auto good=rr2nw::lab::ReadArchiveFile(file);
  const auto original=g_vehicle->getPosition();
  const auto displaced=original+CFVector3(10,0,0);
  g_vehicle->SetPos(displaced);
  g_vehicle->setPosition(displaced);
  Require(!save(),"a split player/body position overwrote the slot");
  failure=RecoveredGameServices_LastLevelSaveSlotError();
  Require(failure.find("published body for Vehicle.Default")!=std::string::npos,
      "the invalid slot was rejected for an unrelated reason");
  Require(rr2nw::lab::ReadArchiveFile(file)==good,"rejected save changed the previous slot");
  if (!RecoveredGameServices_LoadLevelSlot(root,1,&slot,&continuation))
    throw std::runtime_error(RecoveredGameServices_LastLevelSaveSlotError());
  Require(Abs(g_vehicle->getPosition()-original)<.001,"loading the good slot failed to recover the player");
  std::cout<<"retail save position PASS preserved_bytes="<<good.size()<<" rejection="<<failure<<'\n';
}

void CheckRetailBindingArchive(SimulationContext& context,const LegacyPhysicsSession& session,
    const std::string& level,const std::filesystem::path& path,BindingArchiveMode mode) {
  using namespace rr2nw::physics;
  using namespace rr2nw::lab;
  const auto& live=session.World();
  constexpr std::uint64_t build=0x42494e444c414231ull;
  SActiveWorldRuntimeProbeSummary summary;
  SActiveWorldSnapshot snapshot;
  SActiveWorldSaveStatus status;
  std::string failure;
  if (mode!=BindingArchiveMode::Read) {
    const bool guide=mode==BindingArchiveMode::Guide;
    AdvanceRetailTicks(guide ? 900 : 40);
    if (guide) {
      const auto id=context.searchObject("i.unit.ms22.rl00");
      const auto* binding=session.Binding(id.id);
      std::array<double,2> angles;
      Require(binding && binding->drumSkin && live.ReadDrumRotation(live.Find(binding->unit),angles) &&
          std::abs(angles[0])>1 && std::abs(angles[1])>1,"mission guide has not rolled far enough for the axle test");
    }
    if (mode==BindingArchiveMode::Driver) {
      const auto id=context.searchObject("Vehicle.Default");
      Require(VehicleRuntimeState_ApplyControl(&context,CHANGE_VEHICLE,1) &&
          VehicleRuntimeState_ApplyControl(&context,CHANGE_VEHICLE,0),"boarding input refused");
      const auto seated=[&] { const auto* b=session.Binding(id.id); return b && b->parkedAttribute.has_value(); };
      for (unsigned i=0;i<240 && !seated();++i) AdvanceRetailTicks(1);
      Require(seated(),"player could not board for save");
      AdvanceRetailTicks(5);
    }
    const auto before=live.Capture();
    std::vector<std::uint8_t> arena;
    if (!ActiveWorldRuntime_Capture(&context,build,level,&arena,&summary,&failure)) throw std::runtime_error(failure);
    Require(ActiveWorldSave_Decode(arena,&snapshot,&status),"could not decode the recorded Arena");
    archive::Writer out;
    out.Blob(arena); out.Blob(live.CaptureArchive(build)); out.Blob(session.CaptureBindings(snapshot));
    WriteArchiveFile(path,out.Seal());
    Require(live.SamePhysicalState(before),"recording save owners changed the physical world");
    std::cout<<"retail binding archive written tick="<<snapshot.simulationTick<<" bodies="<<live.UnitCount()<<'\n';
    return;
  }

  LegacyPhysicsSession receiver(live.Definition(),context);
  AdvanceRetailTicks(7);
  const auto data=ReadArchiveFile(path);
  auto in=archive::Reader::Open(data);
  const auto arena=in.Bytes(),physics=in.Bytes(),bindings=in.Bytes();
  Require(in.pos==in.end && ActiveWorldSave_Decode(arena,&snapshot,&status) && snapshot.level==level &&
      snapshot.contentFingerprint==build,"wrong Arena fixture");
  // Arena destroys and rebuilds its owners. The old movement controller
  // must receive no callbacks into those objects during reconstruction.
  MovementLease lease(context);
  if (!ActiveWorldRuntime_Restore(&context,arena,&summary,&failure)) throw std::runtime_error(failure);
  std::optional<LegacyPhysicsSession::RestoredBindings> prepared;
  const auto initial=receiver.World().Capture();
  const auto lookup=receiver.ProfilesForRestore();
  const auto restore=[&](const std::vector<std::uint8_t>& input) {
    return receiver.World().RestoreArchive(physics,build,lookup,[&](const PhysicsWorld& candidate) {
      prepared=receiver.PrepareBindings(snapshot,input,candidate);
      return bool(prepared);
    });
  };
  auto damaged=bindings;
  damaged.back()^=1;
  Require(!restore(damaged) && receiver.World().SamePhysicalState(initial),"invalid bindings replaced the target world");
  // A valid file for a different Arena must also leave this receiver alone.
  snapshot.worldFingerprint^=1;
  Require(!restore(bindings) && receiver.World().SamePhysicalState(initial),"foreign Arena bindings replaced the target world");
  snapshot.worldFingerprint^=1;
  Require(restore(bindings),"could not bind the saved bodies to rebuilt Arena owners");
  receiver.CommitBindings(std::move(*prepared));
  Require(receiver.CaptureBindings(snapshot)==bindings && receiver.World().CaptureArchive(build)==physics,
      "rebuilt owners do not reproduce their physical checkpoint");
  const auto count=receiver.World().UnitCount();
  receiver.World().Tick();
  const auto time=snapshot.simulationTime+PhysicsWorld::TickSeconds;
  receiver.Publish(time);
  auto player=context.searchObject("Vehicle.Default");
  const auto* seat=receiver.Binding(player.id);
  const bool occupied=seat && seat->parkedAttribute.has_value();
  if (occupied) {
    auto* actor=dynamic_cast<Vehicle*>(static_cast<KR_Object*>(context.queryInterface(player,IUnknownIID)));
    Require(actor && receiver.Dismount(*actor,time) && !receiver.Binding(player.id)->parkedAttribute &&
        receiver.World().UnitCount()==count+1,"restored driver failed to leave the saved vehicle");
  }
  std::cout<<"retail binding archive PASS tick="<<snapshot.simulationTick<<" bodies="<<count
      <<" sections="<<snapshot.sections.size()<<" events="<<snapshot.events.size()<<" dismounted="<<occupied<<'\n';
}

void CheckRetailMovementArchive(SimulationContext& context,const std::string& level,
    const std::filesystem::path& path,BindingArchiveMode mode,unsigned saveTick) {
  using namespace rr2nw::physics;
  using namespace rr2nw::lab;
  auto& movement=dynamic_cast<LegacyLevelMovement&>(*context.movement);
  SLevelContinuationSummary summary;
  constexpr unsigned replayTicks=100;
  const auto fullCheck=[](unsigned step){return step==1 || step==10 || step==replayTicks;};
  const auto capture=[&] {
    std::vector<std::uint8_t> bytes;
    if (!RecoveredGameServices_CaptureLevelContinuation(&bytes,&summary))
      throw std::runtime_error(RecoveredGameServices_LastLevelContinuationError());
    Require(summary.ready && summary.movementBytes,"continuation omitted live movement");
    return bytes;
  };
  if (mode!=BindingArchiveMode::Read) {
    AdvanceRetailTicks(saveTick);
    archive::Writer out;
    out.Blob(capture());
    for (unsigned step=1;step<=replayTicks;++step) {
      AdvanceRetailTicks(1);
      const auto bytes=capture();
      out(summary.containerFingerprint);
      if (fullCheck(step)) out.Blob(bytes);
    }
    WriteArchiveFile(path,out.Seal());
    std::cout<<"movement branch recorded through tick "<<summary.simulationTick<<'\n';
    return;
  }
  AdvanceRetailTicks(7);
  const auto file=ReadArchiveFile(path);
  auto in=archive::Reader::Open(file);
  const auto checkpoint=in.Bytes();
  SLevelContinuation incoming;
  SActiveWorldSnapshot snapshot;
  SActiveWorldSaveStatus status;
  Require(LevelContinuation_Decode(checkpoint,&incoming) &&
      ActiveWorldSave_Decode(incoming.activeWorld,&snapshot,&status) && snapshot.level==level &&
      !incoming.movement.empty(),"wrong movement branch fixture");

  // A well-formed container with a damaged movement member goes through the
  // production rollback, including rebuilding the previous Arena and controls.
  const auto rejectDamaged=[&](SLevelContinuation& target) {
    target.movement.back()^=1;
    std::vector<std::uint8_t> damaged;
    Require(LevelContinuation_Encode(target,&damaged),"could not encode the damaged fixture");
    Require(!RecoveredGameServices_RestoreLevelContinuation(damaged,&summary),"damaged movement was adopted");
  };
  const auto before=capture();
  rejectDamaged(incoming);
  Require(capture()==before,"movement rejection did not restore the target session");
  if (!RecoveredGameServices_RestoreLevelContinuation(checkpoint,&summary))
    throw std::runtime_error(RecoveredGameServices_LastLevelContinuationError());
  Require(capture()==checkpoint,"loaded continuation differs before its first control tick");
  SLevelContinuation earlier;
  Require(LevelContinuation_Decode(before,&earlier) && !earlier.movement.empty(),"invalid starting session");
  rejectDamaged(earlier);
  Require(capture()==checkpoint,"failed load of earlier world changed the restored mission");
  const auto count=movement.ObserveRoutes().size();
  for (unsigned step=1;step<=replayTicks;++step) {
    AdvanceRetailTicks(1);
    const auto replay=capture();
    const auto fingerprint=in.Scalar<std::uint64_t>();
    if (!fullCheck(step)) {
      if (fingerprint!=summary.containerFingerprint)
        throw std::runtime_error("scheduled continuation first diverged at tick "+std::to_string(summary.simulationTick));
      continue;
    }
    const auto expected=in.Bytes();
    if (replay==expected) {
      Require(fingerprint==summary.containerFingerprint,"inconsistent continuation fingerprint");
      continue;
    }
    WriteArchiveFile(path.string()+".actual",replay);
    WriteArchiveFile(path.string()+".expected",expected);
    SLevelContinuation a,b;
    Require(LevelContinuation_Decode(expected,&a) && LevelContinuation_Decode(replay,&b),"invalid final continuation");
    std::cerr<<"branch comparison arena="<<(a.activeWorld==b.activeWorld)<<" movement="<<(a.movement==b.movement)
        <<" controls="<<(VehicleControlJournal_Fingerprint(a.controlJournal)==VehicleControlJournal_Fingerprint(b.controlJournal))<<'\n';
    SActiveWorldSnapshot first,second;
    Require(ActiveWorldSave_Decode(a.activeWorld,&first,&status) && ActiveWorldSave_Decode(b.activeWorld,&second,&status),
        "invalid final Arena");
    for (std::size_t i=0;i<first.sections.size() && i<second.sections.size();++i) {
      const auto& left=first.sections[i].payload;
      const auto& right=second.sections[i].payload;
      if (left!=right) {
        const auto pair=std::mismatch(left.begin(),left.end(),right.begin(),right.end());
        std::cerr<<"section "<<int(first.sections[i].kind)<<" first difference at "<<(pair.first-left.begin())
            <<" sizes "<<left.size()<<" / "<<right.size()<<'\n';
      }
    }
    throw std::runtime_error("scheduled continuation diverged at tick "+std::to_string(summary.simulationTick));
  }
  Require(in.pos==in.end,"trailing movement branch data");
  std::cout<<"retail movement branch PASS tick="<<summary.simulationTick<<" routes="<<count
      <<" bodies="<<movement.PhysicsSession().World().UnitCount()<<'\n';
}
