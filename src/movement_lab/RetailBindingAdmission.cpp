#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include "PhysicsArchiveFiles.h"
#include "PhysicsArchiveIO.h"
#include "ActiveWorldRuntimeProbe.h"
#include "ActiveWorldSave.h"
#include "RecoveredGameServicesRuntime.h"
#include "obase/vehicle/VehicleRuntimeState.h"
class CGRPanel;
#include "h/vehicle.h"
#include "hardware.h"
#include <iostream>

namespace {
using namespace rr2nw::physics;
void Require(bool ok,const char* reason) { if (!ok) throw std::runtime_error(reason); }
void Frames(unsigned count) {
  for (unsigned i=0;i<count;++i)
    if (!RecoveredGameServices_RunScheduledPresentation(PhysicsWorld::TickSeconds))
      throw std::runtime_error(RecoveredGameServices_LastFrameFailure());
}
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
    Frames(guide ? 900 : 40);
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
      for (unsigned i=0;i<240 && !seated();++i) Frames(1);
      Require(seated(),"player could not board for save");
      Frames(5);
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
  Frames(7);
  const auto data=ReadArchiveFile(path);
  auto in=archive::Reader::Open(data);
  const auto arena=in.Bytes(),physics=in.Bytes(),bindings=in.Bytes();
  Require(in.pos==in.end && ActiveWorldSave_Decode(arena,&snapshot,&status) && snapshot.level==level &&
      snapshot.contentFingerprint==build,"wrong Arena fixture");
  // Arena destroys and rebuilds its owners. The old movement controller
  // must receive no callbacks into those objects during reconstruction.
  struct MovementLease {
    SimulationContext& context;
    ArenaMovement* owner;
    ~MovementLease() { context.movement=owner; }
  } lease{context,context.movement};
  context.movement=nullptr;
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
