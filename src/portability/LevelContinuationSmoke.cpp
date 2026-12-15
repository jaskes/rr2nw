#include "ActiveWorldSave.h"
#include "LevelContinuation.h"
#include "SimulationRandom.h"
#include "TimeRuntimeState.h"
#include "hardware.h"
#include "message/hardmsg.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

int Fail(const char* message) {
  std::fprintf(stderr, "level-continuation-smoke: %s\n", message);
  return EXIT_FAILURE;
}

}  // namespace

int main() {
  SSimulationClockState before;
  std::vector<std::uint8_t> randomBefore;
  if (!SUA_CaptureSimulationClock(&before) ||
      !SimulationRandom_Capture(&randomBefore))
    return Fail("could not capture the process continuation state");

  SSimulationClockState boundary = before;
  boundary.tick = 4096u;
  boundary.eventMoment = 73.5;
  boundary.viewTime = 73.5;
  boundary.frameSeconds = 0.025;
  if (!SUA_ApplySimulationClock(boundary))
    return Fail("could not install the LCN1 boundary");
  SimulationRandom_Reset(0x4c434e31u);

  double held[VEHICLE_CONTROL_JOURNAL_HELD_ACTION_COUNT] = {};
  SVehicleControlJournal journal;
  if (!VehicleControlJournal_Begin(
          "Vehicle.Default", true, held, &journal) ||
      !VehicleControlJournal_AppendAction(
          &journal, boundary.tick, boundary.eventMoment,
          MOVE_FORWARD, 1.0) ||
      !VehicleControlJournal_AppendAction(
          &journal, boundary.tick, boundary.eventMoment,
          MOVE_FORWARD, 0.0) ||
      !VehicleControlJournal_Seal(
          &journal, boundary.tick, boundary.eventMoment))
    return Fail("could not build the sealed CTJ1 fixture");

  SActiveWorldSnapshot world;
  world.engineCompatibility = ActiveWorldSave_EngineCompatibilityVersion();
  world.contentFingerprint = 0x4c434e3146495854ull;
  world.simulationTick = boundary.tick;
  world.simulationTime = boundary.eventMoment;
  world.rngAlgorithm = SimulationRandom_Algorithm();
  if (!SimulationRandom_Capture(&world.rngState))
    return Fail("could not capture the simulation RNG");
  world.level = "Level.Fixture";
  SActiveWorldSection section = {};
  section.kind = EActiveWorldSectionKind::Commander;
  section.schemaVersion = 1u;
  section.owner = "Commander";
  section.payload.push_back(0x31u);
  world.sections.push_back(section);

  SActiveWorldSaveStatus status;
  SLevelContinuation continuation;
  if (!ActiveWorldSave_Encode(
          world, &continuation.activeWorld, &status))
    return Fail("could not encode the active-world fixture");
  continuation.controlJournal = journal;

  std::vector<std::uint8_t> encoded;
  SLevelContinuation decoded;
  if (!LevelContinuation_Encode(continuation, &encoded) || encoded.empty() ||
      !LevelContinuation_Decode(encoded, &decoded) ||
      decoded.fingerprint == 0 ||
      decoded.controlJournal.finalTick != boundary.tick ||
      decoded.controlJournal.finalTime != boundary.eventMoment ||
      decoded.activeWorld != continuation.activeWorld)
    return Fail("LCN1 canonical round trip diverged");

  const std::uint64_t decodedFingerprint = decoded.fingerprint;
  if (encoded[4] != 1 || !decoded.movement.empty())
    return Fail("legacy continuation changed format");
  SLevelContinuation physical = continuation;
  physical.movement = {0x4d, 0x4f, 0x56, 0x31, 0x00, 0xff};
  physical.eventOrder.ranks = {2,0,1};
  physical.eventOrder.removals.push_back({75.0, "People", "Intro.Robot.04", 3});
  std::vector<std::uint8_t> movementBytes;
  SLevelContinuation loaded;
  if (!LevelContinuation_Encode(physical, &movementBytes) ||
      movementBytes[4] != 2 || !LevelContinuation_Decode(movementBytes, &loaded) ||
      loaded.activeWorld != continuation.activeWorld || loaded.movement != physical.movement ||
      loaded.eventOrder.ranks != physical.eventOrder.ranks ||
      loaded.eventOrder.removals.size()!=1 || loaded.eventOrder.removals[0].name!="Intro.Robot.04" ||
      loaded.eventOrder.removals[0].ordinal!=3 || loaded.eventOrder.removals[0].time!=75.0 ||
      VehicleControlJournal_Fingerprint(loaded.controlJournal) != VehicleControlJournal_Fingerprint(journal))
    return Fail("movement continuation lost a member");
  const auto movementFingerprint = loaded.fingerprint;
  for (const auto offset : {std::size_t(4), std::size_t(16), movementBytes.size() - 9}) {
    auto damaged = movementBytes;
    damaged[offset] ^= 0xff;
    if (LevelContinuation_Decode(damaged, &loaded) ||
        loaded.fingerprint != movementFingerprint || loaded.movement != physical.movement)
      return Fail("damaged movement continuation replaced the decode destination");
  }
  std::vector<std::uint8_t> corrupt = encoded;
  auto& input=physical.eventOrder.input;
  input.present=true;
  input.exclusiveOwner="DebugMap";
  input.listeners={{0,NORMAL,"Briefing"},{3,EXCLUSIVE,"DebugMap"}};
  input.pending={{CTRL_UNSUBSCRIBE,0,.1,"GameConsole","GameConsole"},
                 {CTRL_SET_NORMAL,0,.25,"DebugMap",""}};
  std::vector<std::uint8_t> canonical;
  if (!LevelContinuation_Encode(physical,&movementBytes) || movementBytes[4]!=3 ||
      !LevelContinuation_Decode(movementBytes,&loaded) || !loaded.eventOrder.input.present ||
      !LevelContinuation_Encode(loaded,&canonical) || canonical!=movementBytes)
    return Fail("input owners, pending events or sparse listener slots changed in transit");
  physical.eventOrder.hasPlayerContacts=true;
  if (!LevelContinuation_Encode(physical,&movementBytes) || movementBytes[4]!=5 ||
      !LevelContinuation_Decode(movementBytes,&loaded) || !loaded.eventOrder.hasPlayerContacts ||
      !loaded.eventOrder.playerContacts.empty())
    return Fail("an empty player collision queue lost its version boundary");
  physical.eventOrder.playerContacts.push_back({1.5,"Portal","PortalObj",0});
  physical.eventOrder.playerContacts.push_back({1.5,"People","Patrol",2});
  if (!LevelContinuation_Encode(physical,&movementBytes) || !LevelContinuation_Decode(movementBytes,&loaded) ||
      !LevelContinuation_Encode(loaded,&canonical) || canonical!=movementBytes ||
      loaded.eventOrder.playerContacts.size()!=2 || loaded.eventOrder.playerContacts[1].ordinal!=2)
    return Fail("simultaneous player contacts lost their symbolic recipients");
  physical.eventOrder.playerContacts.back().time=-1.;
  if (LevelContinuation_Encode(physical,&canonical)) return Fail("accepted an invalid collision time");
  physical.eventOrder.playerContacts.clear();
  auto& repeats=physical.eventOrder.playerRepeats;
  repeats={{2.525,false,true},{2.525,true,false}};
  if (!LevelContinuation_Encode(physical,&movementBytes) || movementBytes[4]!=6 ||
      !LevelContinuation_Decode(movementBytes,&loaded) || loaded.eventOrder.playerRepeats.size()!=2 ||
      loaded.eventOrder.playerRepeats[0].primary || !loaded.eventOrder.playerRepeats[0].fromPlayer ||
      !loaded.eventOrder.playerRepeats[1].primary || loaded.eventOrder.playerRepeats[1].fromPlayer ||
      loaded.eventOrder.playerRepeats[0].time!=2.525 || loaded.eventOrder.playerRepeats[1].time!=2.525 ||
      !LevelContinuation_Encode(loaded,&canonical) || canonical!=movementBytes)
    return Fail("simultaneous player repeats lost time, order or sender");
  repeats[1].primary=false;
  if (LevelContinuation_Encode(physical,&canonical)) return Fail("duplicate player button timer accepted");
  repeats[1]={2.,true,false};
  if (LevelContinuation_Encode(physical,&canonical)) return Fail("reordered player button timers accepted");
  repeats={{-1.,true,false}};
  if (LevelContinuation_Encode(physical,&canonical)) return Fail("invalid button repeat time accepted");
  repeats.clear();
  input.listeners.back().slot=0;
  if (LevelContinuation_Encode(physical,&canonical))
    return Fail("duplicated input listener slot was accepted");
  corrupt[corrupt.size() / 2u] ^= 0x40u;
  if (LevelContinuation_Decode(corrupt, &decoded) ||
      decoded.fingerprint != decodedFingerprint)
    return Fail("LCN1 corruption mutated the decode destination");
  corrupt = encoded;
  corrupt.pop_back();
  if (LevelContinuation_Decode(corrupt, &decoded) ||
      decoded.fingerprint != decodedFingerprint)
    return Fail("truncated LCN1 mutated the decode destination");

  bool active = false;
  double finalHeld[VEHICLE_CONTROL_JOURNAL_HELD_ACTION_COUNT] = {};
  if (!VehicleControlJournal_DeriveLifecycle(
          decoded.controlJournal, &active, finalHeld) || !active ||
      finalHeld[VehicleControlJournal_HeldActionIndex(MOVE_FORWARD)] != 0.0 ||
      !VehicleControlJournal_Resume(&decoded.controlJournal) ||
      decoded.controlJournal.sealed ||
      !VehicleControlJournal_AppendAction(
          &decoded.controlJournal, boundary.tick + 1u,
          boundary.eventMoment + 0.025, TURN_RIGHT, 1.0))
    return Fail("sealed CTJ1 did not resume canonically");

  if (!SUA_ApplySimulationClock(before) ||
      !SimulationRandom_Apply(SimulationRandom_Algorithm(), randomBefore) ||
      !SUA_SimulationClockMatches(before) ||
      !SimulationRandom_Matches(SimulationRandom_Algorithm(), randomBefore))
    return Fail("could not restore the process continuation state");

  std::printf("level continuation codec=LCN1 world=AWV1 journal=CTJ1 "
              "boundary=%llu/%.3f bytes=%zu fingerprint=%llu\n",
              static_cast<unsigned long long>(boundary.tick),
              boundary.eventMoment, encoded.size(),
              static_cast<unsigned long long>(decodedFingerprint));
  return EXIT_SUCCESS;
}
