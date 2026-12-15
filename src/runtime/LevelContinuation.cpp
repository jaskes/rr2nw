#include "LevelContinuation.h"

#include "ActiveWorldRuntimeProbe.h"
#include "ActiveWorldSave.h"
#include "MissionActiveWorldState.h"
#include "obase/train/TrainState.h"

#include "kernel/h/context.h"
#include "message/unitmsg.h"
#include "obase/howitzer/HowitzerActiveWorldState.h"
#include "obase/people/PeopleActiveWorldState.h"
#include "obase/smoke/SmokeActiveWorldState.h"
#include "obase/portal/PortalActiveWorldState.h"
#include "obase/vehicle/VehicleActiveWorldState.h"
#include "obase/group/TankGroupState.h"
#include <exception>
#include <cmath>
#include <cstring>

namespace {

const std::uint32_t kMagic = 0x314e434cu;  // LCN1
const std::uint32_t kVersion = 1u;
const std::uint32_t kMovementVersion = 2u;
const std::uint32_t kInputRoutesVersion = 3u;
const std::uint32_t kRoutineVersion = 4u;
const std::uint32_t kPlayerContactVersion = 5u;
const std::uint32_t kPlayerRepeatVersion = 6u;
const std::size_t kMaximumPartBytes = 64u * 1024u * 1024u;
const std::uint64_t kHashOffset = 14695981039346656037ull;
const std::uint64_t kHashPrime = 1099511628211ull;

void SetFailure(std::string* failure, const std::string& message) {
  if (failure != nullptr) *failure = message;
}

void HashBytes(std::uint64_t* hash, const std::uint8_t* bytes,
               std::size_t count) {
  for (std::size_t index = 0; index < count; ++index) {
    *hash ^= bytes[index];
    *hash *= kHashPrime;
  }
}

struct Writer {
  std::vector<std::uint8_t>* bytes;

  void U32(std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8)
      bytes->push_back(static_cast<std::uint8_t>(value >> shift));
  }
  void U64(std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8)
      bytes->push_back(static_cast<std::uint8_t>(value >> shift));
  }
  void Bytes(const std::vector<std::uint8_t>& value) {
    bytes->insert(bytes->end(), value.begin(), value.end());
  }
  void Name(const std::string& name) {
    U32(static_cast<std::uint32_t>(name.size()));
    bytes->insert(bytes->end(),name.begin(),name.end());
  }
  void Recipient(const SLevelEventRecipient& target) {
    std::uint64_t bits;
    std::memcpy(&bits,&target.time,sizeof(bits));
    U64(bits); Name(target.table); Name(target.name); U32(target.ordinal);
  }
};

struct Reader {
  const std::vector<std::uint8_t>& bytes;
  std::size_t offset = 0;

  bool U32(std::uint32_t* value) {
    if (value == nullptr || offset > bytes.size() ||
        bytes.size() - offset < 4u)
      return false;
    *value = 0;
    for (int shift = 0; shift < 32; shift += 8)
      *value |= static_cast<std::uint32_t>(bytes[offset++]) << shift;
    return true;
  }
  bool U64(std::uint64_t* value) {
    if (value == nullptr || offset > bytes.size() ||
        bytes.size() - offset < 8u)
      return false;
    *value = 0;
    for (int shift = 0; shift < 64; shift += 8)
      *value |= static_cast<std::uint64_t>(bytes[offset++]) << shift;
    return true;
  }
  bool Bytes(std::size_t count, std::vector<std::uint8_t>* value) {
    if (value == nullptr || offset > bytes.size() ||
        bytes.size() - offset < count)
      return false;
    value->assign(bytes.begin() + offset, bytes.begin() + offset + count);
    offset += count;
    return true;
  }
  bool Name(std::string& name,bool allowEmpty=false) {
    std::uint32_t n;
    if (!U32(&n) || (!n && !allowEmpty) || n>=MAX_SYMBOLIC_LENGHT || n>bytes.size()-offset) return false;
    name.assign(reinterpret_cast<const char*>(bytes.data()+offset),n);
    offset+=n;
    return name.find('\0')==std::string::npos;
  }
  bool Recipient(SLevelEventRecipient& target) {
    std::uint64_t bits;
    if (!U64(&bits) || !Name(target.table) || !Name(target.name) || !U32(&target.ordinal)) return false;
    std::memcpy(&target.time,&bits,sizeof(bits));
    return std::isfinite(target.time) && target.time>=.1;
  }
};

bool ValidRecipient(const SLevelEventRecipient& target) {
  const auto nameValid=[](const std::string& name) {
    return !name.empty() && name.size()<MAX_SYMBOLIC_LENGHT && name.find('\0')==std::string::npos;
  };
  return std::isfinite(target.time) && target.time>=.1 && nameValid(target.name) && nameValid(target.table);
}
bool ValidRoutine(const SLevelRoutineEvent& item) {
  return IsUnitRoutineEvent(item.label) && ValidRecipient(item.recipient) &&
      !item.data.empty() && item.data.size()<=s_EventData::BUFF_SIZE;
}

bool DecodeParts(const SLevelContinuation& continuation,
                 SActiveWorldSnapshot* world,
                 SVehicleControlJournalStatistics* statistics) {
  if (world == nullptr || statistics == nullptr ||
      continuation.activeWorld.empty() ||
      !VehicleControlJournal_Validate(continuation.controlJournal) ||
      !continuation.controlJournal.sealed)
    return false;
  SActiveWorldSaveStatus status;
  if (!ActiveWorldSave_Decode(continuation.activeWorld, world, &status) ||
      !VehicleControlJournal_Statistics(continuation.controlJournal,
                                        statistics))
    return false;
  return continuation.controlJournal.finalTick == world->simulationTick &&
         continuation.controlJournal.finalTime == world->simulationTime &&
         continuation.controlJournal.randomAlgorithm == world->rngAlgorithm;
}

void PublishSummary(const SLevelContinuation& continuation,
                    const SActiveWorldSnapshot& world,
                    const SVehicleControlJournalStatistics& statistics,
                    std::size_t containerBytes,
                    SLevelContinuationSummary* summary) {
  std::vector<std::uint8_t> journalBytes;
  VehicleControlJournal_Encode(continuation.controlJournal, &journalBytes);
  summary->sealedJournal = continuation.controlJournal.sealed;
  summary->boundaryMatches =
      continuation.controlJournal.finalTick == world.simulationTick &&
      continuation.controlJournal.finalTime == world.simulationTime;
  summary->sections = static_cast<int>(world.sections.size());
  summary->events = static_cast<int>(world.events.size());
  summary->actionRecords = statistics.actionRecords;
  summary->focusRecords = statistics.focusRecords;
  summary->activeWorldBytes = continuation.activeWorld.size();
  summary->controlJournalBytes = journalBytes.size();
  summary->movementBytes = continuation.movement.size();
  summary->containerBytes = containerBytes;
  summary->simulationTick = world.simulationTick;
  summary->simulationTime = world.simulationTime;
  summary->worldFingerprint = world.worldFingerprint;
  summary->journalFingerprint =
      VehicleControlJournal_Fingerprint(continuation.controlJournal);
  summary->containerFingerprint = continuation.fingerprint;
}

bool NormalizeCompatibleSectionMigrations(
    SimulationContext* context, const SActiveWorldSnapshot& source,
    const SActiveWorldSnapshot& restored,
    std::uint64_t* normalizedFingerprint) {
  if (context == nullptr || normalizedFingerprint == nullptr) return false;
  SActiveWorldSnapshot normalized = restored;
  bool legacyTrain = false;
  if (source.sections.size() + 2 == normalized.sections.size() &&
      normalized.sections.back().kind == EActiveWorldSectionKind::LevelSmoker) {
    std::vector<SmokerCheckpoint> emitters;
    if (!DecodeLevelSmokers(normalized.sections.back().payload,emitters) || !emitters.empty()) return false;
    normalized.sections.pop_back();
    if (normalized.sections.back().kind != EActiveWorldSectionKind::Train) return false;
    std::vector<TrainSectionState> rows;
    if (!DecodeTrainState(normalized.sections.back().payload,rows) || !rows.empty()) return false;
    normalized.sections.pop_back();
    legacyTrain = true;
  }
  if (source.sections.size() != normalized.sections.size()) return false;
  bool peopleMigrated = false;
  bool groupMigrated = false;
  bool missionMigrated = false;
  bool howitzerMigrated = false;
  bool smokeMigrated = false;
  bool portalMigrated = false;
  bool vehicleMigrated = false;
  for (std::size_t index = 0; index < source.sections.size(); ++index) {
    const SActiveWorldSection& expected = source.sections[index];
    SActiveWorldSection& actual = normalized.sections[index];
    if (expected.kind != actual.kind ||
        expected.schemaVersion != actual.schemaVersion ||
        expected.owner != actual.owner)
      return false;
    if (expected.payload == actual.payload) continue;
    if (expected.kind == EActiveWorldSectionKind::People &&
        !peopleMigrated &&
        PeopleActiveWorldState_MatchesStable(context, expected.payload)) {
      // Older PEO1 payloads omit state admitted by newer versions (v1 has no
      // route-geometry identity; v1/v2 have no explicit previous route node).
      peopleMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::Vehicle &&
               !vehicleMigrated &&
               VehicleActiveWorldState_MatchesStable(context, expected.payload)) {
      // An aimed VEH1 v1 gun recovers its angle from its saved frames;
      // the next capture stores that exact angle in version 2.
      vehicleMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::Mission &&
               !missionMigrated &&
               MissionActiveWorldState_MatchesStable(
                   context, expected.payload)) {
      // MSH1 v1 identifies a mission Route only by its symbolic name. MSH1 v2
      // additionally pins the route geometry reconstructed from retail/mod
      // data. A semantically verified v1 save retains its original outer
      // fingerprint after that one compatible migration.
      missionMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::Howitzer &&
               !howitzerMigrated &&
               HowitzerActiveWorldState_MatchesStable(
                   context, expected.payload)) {
      // HWZ1 v1 represents destination-self scheduler sources by a symbolic
      // object name.  Duplicate authored names make that relation ambiguous,
      // so HWZ1 v2+ stores it explicitly.  The owner verifier has proved the
      // restored v2 graph is semantically identical to the legacy payload.
      howitzerMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::Smoke &&
               !smokeMigrated &&
               SmokeActiveWorldState_MatchesStable(context, expected.payload)) {
      // SMK1 v1 included a renderer palette handle in each particle.
      smokeMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::TankGroup && !groupMigrated &&
               expected.payload.size()>=8 && expected.payload[4]==1 &&
               TankGroupState_MatchesStable(context,expected.payload)) {
      groupMigrated = true;
    } else if (expected.kind == EActiveWorldSectionKind::Portal && !portalMigrated &&
               PortalActiveWorldState_MatchesStable(context,expected.payload)) {
      portalMigrated = true;
    } else {
      return false;
    }
    // The live graph has passed the matching legacy semantic verifier;
    // substituting only that payload lets the outer LCN1 fingerprint continue
    // to prove every other boundary remained identical.
    actual.payload = expected.payload;
  }
  if (!legacyTrain && !peopleMigrated && !missionMigrated && !howitzerMigrated && !smokeMigrated && !portalMigrated && !groupMigrated && !vehicleMigrated) return false;
  *normalizedFingerprint =
      ActiveWorldSave_ComputeWorldFingerprint(normalized);
  return true;
}

}  // namespace

bool LevelContinuation_Encode(
    const SLevelContinuation& continuation,
    std::vector<std::uint8_t>* bytes) {
  if (bytes == nullptr || continuation.activeWorld.empty() ||
      continuation.activeWorld.size() > kMaximumPartBytes ||
      continuation.movement.size() > kMaximumPartBytes ||
      !VehicleControlJournal_Validate(continuation.controlJournal) ||
      !continuation.controlJournal.sealed)
    return false;
  SActiveWorldSnapshot world;
  SVehicleControlJournalStatistics statistics;
  if (!DecodeParts(continuation, &world, &statistics)) return false;
  std::vector<std::uint8_t> journalBytes;
  if (!VehicleControlJournal_Encode(continuation.controlJournal,
                                    &journalBytes) ||
      journalBytes.empty() || journalBytes.size() > kMaximumPartBytes)
    return false;
  const bool hasMovement=!continuation.movement.empty();
  const auto& order=continuation.eventOrder;
  std::uint64_t scheduleSize=16+4ull*order.ranks.size();
  const auto& input=order.input;
  const bool hasRoutines=!order.routines.empty();
  const bool hasRepeats=!order.playerRepeats.empty();
  if (hasRepeats) {
    if (!order.hasPlayerContacts || !PlayerButtonRepeats_Valid(order.playerRepeats)) return false;
    scheduleSize+=4+16*order.playerRepeats.size();
  }
  if (!order.hasPlayerContacts && !order.playerContacts.empty()) return false;
  if (order.hasPlayerContacts) {
    if (order.playerContacts.size()>SLevelInputRoutes::maximumEvents) return false;
    scheduleSize+=4;
    for (const auto& contact:order.playerContacts) {
      if (!ValidRecipient(contact)) return false;
      scheduleSize+=20+contact.name.size()+contact.table.size();
    }
  }
  if (hasRoutines || order.hasPlayerContacts) {
    if (!hasMovement || !input.present || order.routines.size()>SLevelInputRoutes::maximumEvents) return false;
    scheduleSize+=4;
    for (const auto& item:order.routines) {
      if (!ValidRoutine(item)) return false;
      scheduleSize+=28+item.recipient.name.size()+item.recipient.table.size()+item.data.size();
    }
  }
  if (input.present) {
    if (!hasMovement || !LevelInputRoutes_Valid(input)) return false;
    scheduleSize+=12+input.exclusiveOwner.size();
    for (const auto& l:input.listeners) scheduleSize+=12+l.owner.size();
    for (const auto& e:input.pending) scheduleSize+=24+e.sender.size()+e.listener.size();
  }
  for (const auto& timer:order.removals) {
    if (!ValidRecipient(timer)) return false;
    scheduleSize+=20+timer.name.size()+timer.table.size();
  }
  if (scheduleSize>kMaximumPartBytes ||
      (hasMovement && scheduleSize+continuation.activeWorld.size()+journalBytes.size()+continuation.movement.size()+28>2*kMaximumPartBytes))
    return false;

  bytes->clear();
  Writer writer = {bytes};
  writer.U32(kMagic);
  writer.U32(hasRepeats ? kPlayerRepeatVersion : order.hasPlayerContacts ? kPlayerContactVersion : hasRoutines ? kRoutineVersion :
             input.present ? kInputRoutesVersion : hasMovement ? kMovementVersion : kVersion);
  writer.U32(static_cast<std::uint32_t>(continuation.activeWorld.size()));
  writer.U32(static_cast<std::uint32_t>(journalBytes.size()));
  if (hasMovement) writer.U32(static_cast<std::uint32_t>(continuation.movement.size()));
  writer.Bytes(continuation.activeWorld);
  writer.Bytes(journalBytes);
  if (hasMovement) {
    writer.Bytes(continuation.movement);
    writer.U64(order.identity);
    writer.U32(static_cast<std::uint32_t>(order.ranks.size()));
    for (auto rank : order.ranks) writer.U32(rank);
    writer.U32(static_cast<std::uint32_t>(order.removals.size()));
    for (const auto& timer:order.removals) writer.Recipient(timer);
    if (input.present) {
      writer.Name(input.exclusiveOwner);
      writer.U32(static_cast<std::uint32_t>(input.listeners.size()));
      for (const auto& l:input.listeners) {
        writer.U32(l.slot); writer.U32(l.mode); writer.Name(l.owner);
      }
      writer.U32(static_cast<std::uint32_t>(input.pending.size()));
      for (const auto& e:input.pending) {
        std::uint64_t bits;
        std::memcpy(&bits,&e.time,sizeof(bits));
        writer.U32(e.label); writer.U32(e.mode); writer.U64(bits);
        writer.Name(e.sender); writer.Name(e.listener);
      }
    }
  }
  if (hasRoutines || order.hasPlayerContacts) {
    writer.U32(static_cast<std::uint32_t>(order.routines.size()));
    for (const auto& item:order.routines) {
      writer.Recipient(item.recipient);
      writer.U32(item.label); writer.U32(static_cast<std::uint32_t>(item.data.size())); writer.Bytes(item.data);
    }
  }
  if (order.hasPlayerContacts) {
    writer.U32(static_cast<std::uint32_t>(order.playerContacts.size()));
    for (const auto& contact:order.playerContacts) writer.Recipient(contact);
  }
  if (hasRepeats) {
    writer.U32(static_cast<std::uint32_t>(order.playerRepeats.size()));
    for (const auto& e:order.playerRepeats) {
      std::uint64_t bits;
      std::memcpy(&bits,&e.time,sizeof(bits));
      writer.U64(bits); writer.U32(e.primary); writer.U32(e.fromPlayer);
    }
  }
  std::uint64_t fingerprint = kHashOffset;
  HashBytes(&fingerprint, bytes->data(), bytes->size());
  writer.U64(fingerprint);
  return true;
}

bool LevelContinuation_Decode(
    const std::vector<std::uint8_t>& bytes,
    SLevelContinuation* continuation) {
  if (continuation == nullptr) return false;
  Reader reader = {bytes};
  std::uint32_t magic = 0;
  std::uint32_t version = 0;
  std::uint32_t activeWorldSize = 0;
  std::uint32_t journalSize = 0;
  std::uint32_t movementSize = 0;
  SLevelContinuation candidate;
  std::vector<std::uint8_t> journalBytes;
  if (!reader.U32(&magic) || !reader.U32(&version) || magic != kMagic ||
      (version < kVersion || version > kPlayerRepeatVersion) || !reader.U32(&activeWorldSize) ||
      !reader.U32(&journalSize) || activeWorldSize == 0u ||
      journalSize == 0u || activeWorldSize > kMaximumPartBytes ||
      journalSize > kMaximumPartBytes ||
      (version>=kMovementVersion && (bytes.size()>2*kMaximumPartBytes || !reader.U32(&movementSize) ||
          !movementSize || movementSize>kMaximumPartBytes)) ||
      !reader.Bytes(activeWorldSize, &candidate.activeWorld) ||
      !reader.Bytes(journalSize, &journalBytes) ||
      (movementSize && !reader.Bytes(movementSize,&candidate.movement)))
    return false;
  if (movementSize) {
    std::uint32_t count;
    if (!reader.U64(&candidate.eventOrder.identity) || !reader.U32(&count) ||
        count>kMaximumPartBytes/4 || (bytes.size()-reader.offset)/4<count) return false;
    candidate.eventOrder.ranks.resize(count);
    for (auto& rank : candidate.eventOrder.ranks) if (!reader.U32(&rank)) return false;
    if (!reader.U32(&count) || count>(bytes.size()-reader.offset)/22) return false;
    for (unsigned i=0;i<count;++i) {
      if (!reader.Recipient(candidate.eventOrder.removals.emplace_back())) return false;
    }
    if (version>=kInputRoutesVersion) {
      auto& input=candidate.eventOrder.input;
      input.present=true;
      if (!reader.Name(input.exclusiveOwner,true) || !reader.U32(&count) || count>SLevelInputRoutes::maximumListeners)
        return false;
      input.listeners.resize(count);
      for (auto& l:input.listeners)
        if (!reader.U32(&l.slot) || !reader.U32(&l.mode) || !reader.Name(l.owner)) return false;
      if (!reader.U32(&count) || count>SLevelInputRoutes::maximumEvents || count>(bytes.size()-reader.offset)/25)
        return false;
      input.pending.resize(count);
      for (auto& e:input.pending) {
        std::uint64_t bits;
        if (!reader.U32(&e.label) || !reader.U32(&e.mode) || !reader.U64(&bits) ||
            !reader.Name(e.sender) || !reader.Name(e.listener,true)) return false;
        std::memcpy(&e.time,&bits,sizeof(bits));
      }
      if (!LevelInputRoutes_Valid(input)) return false;
    }
    if (version>=kRoutineVersion) {
      if (!reader.U32(&count) || (version==kRoutineVersion && !count) || count>SLevelInputRoutes::maximumEvents || count>(bytes.size()-reader.offset)/31)
        return false;
      for (unsigned i=0;i<count;++i) {
        auto& item=candidate.eventOrder.routines.emplace_back();
        std::uint32_t n;
        if (!reader.Recipient(item.recipient) ||
            !reader.U32(&item.label) || !reader.U32(&n) || n>s_EventData::BUFF_SIZE || !reader.Bytes(n,&item.data)) return false;
        if (!ValidRoutine(item)) return false;
      }
    }
    if (version>=kPlayerContactVersion) {
      if (!reader.U32(&count) || count>SLevelInputRoutes::maximumEvents || count>(bytes.size()-reader.offset)/22) return false;
      candidate.eventOrder.hasPlayerContacts=true;
      candidate.eventOrder.playerContacts.resize(count);
      for (auto& contact:candidate.eventOrder.playerContacts) if (!reader.Recipient(contact)) return false;
    }
    if (version>=kPlayerRepeatVersion) {
      if (!reader.U32(&count) || count==0 || count>2) return false;
      auto& repeats=candidate.eventOrder.playerRepeats;
      repeats.resize(count);
      for (auto& e:repeats) {
        std::uint64_t bits;
        std::uint32_t primary,fromPlayer;
        if (!reader.U64(&bits) || !reader.U32(&primary) || primary>1 ||
            !reader.U32(&fromPlayer) || fromPlayer>1) return false;
        std::memcpy(&e.time,&bits,sizeof(bits));
        e.primary=primary!=0;
        e.fromPlayer=fromPlayer!=0;
      }
      if (!PlayerButtonRepeats_Valid(repeats)) return false;
    }
  }
  const std::size_t fingerprintOffset = reader.offset;
  std::uint64_t storedFingerprint = 0;
  if (!reader.U64(&storedFingerprint) || reader.offset != bytes.size())
    return false;
  std::uint64_t computedFingerprint = kHashOffset;
  HashBytes(&computedFingerprint, bytes.data(), fingerprintOffset);
  if (storedFingerprint == 0 || storedFingerprint != computedFingerprint ||
      !VehicleControlJournal_Decode(journalBytes,
                                    &candidate.controlJournal))
    return false;
  candidate.fingerprint = computedFingerprint;
  SActiveWorldSnapshot world;
  SVehicleControlJournalStatistics statistics;
  if (!DecodeParts(candidate, &world, &statistics)) return false;
  *continuation = candidate;
  return true;
}

bool LevelContinuation_Capture(
    SimulationContext* context, std::uint64_t contentFingerprint,
    const std::string& level,
    const SVehicleControlJournal& liveJournal,
    std::vector<std::uint8_t>* bytes,
    SLevelContinuationSummary* summary, std::string* failure,const LevelMovementCapture& captureMovement) {
  if (context == nullptr || bytes == nullptr || summary == nullptr ||
      level.empty() || !VehicleControlJournal_Validate(liveJournal)) {
    SetFailure(failure, "level continuation capture arguments are invalid");
    return false;
  }
  *summary = {};
  SLevelContinuation continuation;
  SActiveWorldRuntimeProbeSummary worldSummary;
  if (!ActiveWorldRuntime_Capture(context, contentFingerprint, level,
                                  &continuation.activeWorld, &worldSummary,
                                  failure))
    return false;
  SActiveWorldSnapshot world;
  SActiveWorldSaveStatus status;
  if (!ActiveWorldSave_Decode(continuation.activeWorld, &world, &status)) {
    SetFailure(failure, status.detail);
    return false;
  }
  if (captureMovement) {
    try {
      continuation.eventOrder=LevelEventOrder_Capture(*context);
      continuation.movement=captureMovement(world);
    }
    catch (const std::exception& error) { SetFailure(failure,error.what()); return false; }
    if (continuation.movement.empty()) {
      SetFailure(failure,"active movement capture returned an empty checkpoint");
      return false;
    }
  }
  continuation.controlJournal = liveJournal;
  if ((!continuation.controlJournal.sealed &&
       !VehicleControlJournal_Seal(&continuation.controlJournal,
                                   world.simulationTick,
                                   world.simulationTime)) ||
      (continuation.controlJournal.sealed &&
       (continuation.controlJournal.finalTick != world.simulationTick ||
        continuation.controlJournal.finalTime != world.simulationTime))) {
    SetFailure(failure,
               "CTJ1 cannot seal at the active-world continuation boundary");
    return false;
  }
  if (!LevelContinuation_Encode(continuation, bytes)) {
    SetFailure(failure, "LCN1 encoding failed");
    return false;
  }
  SLevelContinuation decoded;
  if (!LevelContinuation_Decode(*bytes, &decoded)) {
    SetFailure(failure, "LCN1 canonical round trip failed");
    return false;
  }
  SVehicleControlJournalStatistics statistics;
  if (!DecodeParts(decoded, &world, &statistics)) {
    SetFailure(failure, "LCN1 decoded boundary is invalid");
    return false;
  }
  PublishSummary(decoded, world, statistics, bytes->size(), summary);
  summary->worldMatches = true;
  summary->restoredWorldFingerprint = world.worldFingerprint;
  summary->ready = summary->boundaryMatches &&
                   summary->worldFingerprint != 0 &&
                   summary->journalFingerprint != 0 &&
                   summary->containerFingerprint != 0;
  return summary->ready;
}

bool LevelContinuation_RestoreWorld(
    SimulationContext* context, const std::vector<std::uint8_t>& bytes,
    std::uint64_t expectedContentFingerprint,
    const std::string& expectedLevel,
    SVehicleControlJournal* restoredJournal,
    SLevelContinuationSummary* summary, std::string* failure,const LevelMovementRestore& restoreMovement) {
  if (context == nullptr || expectedContentFingerprint == 0 ||
      expectedLevel.empty() || restoredJournal == nullptr ||
      summary == nullptr) {
    SetFailure(failure, "level continuation restore arguments are invalid");
    return false;
  }
  *summary = {};
  SLevelContinuation continuation;
  if (!LevelContinuation_Decode(bytes, &continuation)) {
    SetFailure(failure, "LCN1 decoding failed");
    return false;
  }
  if (bool(restoreMovement)!=!continuation.movement.empty()) {
    SetFailure(failure,"saved movement mode differs from the running level");
    return false;
  }
  SActiveWorldSnapshot sourceWorld;
  SVehicleControlJournalStatistics statistics;
  if (!DecodeParts(continuation, &sourceWorld, &statistics) ||
      sourceWorld.contentFingerprint != expectedContentFingerprint ||
      sourceWorld.level != expectedLevel ||
      !context->isExist(continuation.controlJournal.target.c_str())) {
    SetFailure(failure,
               "LCN1 content, Level, or symbolic target is incompatible");
    return false;
  }
  SActiveWorldRuntimeProbeSummary restoreSummary;
  {
    // AWS1 reconstructs the Arena owners before their movement references
    // are rebound. Object lifecycle callbacks must not reach their old bodies.
    struct Lease {
      SimulationContext& context;
      ArenaMovement* saved;
      ~Lease() { context.movement=saved; }
    } lease{*context,context->movement};
    if (restoreMovement) context->movement=nullptr;
    if (!ActiveWorldRuntime_Restore(context, continuation.activeWorld,&restoreSummary, failure)) {
      if (failure != nullptr) *failure = "LCN1 world transaction failed: " + *failure;
      return false;
    }
  }
  if (restoreMovement) {
    try {
      if (!LevelEventOrder_Restore(*context,continuation.eventOrder)) {
        SetFailure(failure,"reconstructed Arena has incompatible event targets or order");
        return false;
      }
      if (!restoreMovement(sourceWorld,continuation.movement)) {
        SetFailure(failure,"movement checkpoint is incompatible with this game build or the reconstructed level");
        return false;
      }
    } catch (const std::exception& error) { SetFailure(failure,error.what()); return false; }
  }

  std::vector<std::uint8_t> recapturedBytes;
  SActiveWorldRuntimeProbeSummary recapturedSummary;
  if (!ActiveWorldRuntime_Capture(
          context, sourceWorld.contentFingerprint, sourceWorld.level,
          &recapturedBytes, &recapturedSummary, failure)) {
    if (failure != nullptr)
      *failure = "LCN1 post-restore recapture failed: " + *failure;
    return false;
  }
  SActiveWorldSnapshot restoredWorld;
  SActiveWorldSaveStatus status;
  if (!ActiveWorldSave_Decode(recapturedBytes, &restoredWorld, &status)) {
    SetFailure(failure, status.detail);
    return false;
  }

  PublishSummary(continuation, sourceWorld, statistics, bytes.size(), summary);
  summary->ownerPhases = restoreSummary.ownerPhases;
  summary->referencePhases = restoreSummary.referencePhases;
  summary->eventPhases = restoreSummary.eventPhases;
  std::uint64_t verifiedWorldFingerprint = restoredWorld.worldFingerprint;
  if (verifiedWorldFingerprint != sourceWorld.worldFingerprint) {
    std::uint64_t normalizedFingerprint = 0;
    if (NormalizeCompatibleSectionMigrations(
            context, sourceWorld, restoredWorld, &normalizedFingerprint))
      verifiedWorldFingerprint = normalizedFingerprint;
  }
  summary->restoredWorldFingerprint = verifiedWorldFingerprint;
  summary->worldMatches = verifiedWorldFingerprint ==
                          sourceWorld.worldFingerprint;
  summary->ready = restoreSummary.ready && summary->boundaryMatches &&
                   summary->worldMatches &&
                   summary->ownerPhases == summary->sections &&
                   summary->referencePhases == summary->sections &&
                   summary->eventPhases == summary->events;
  if (!summary->ready) {
    SetFailure(failure, "fresh Level recapture diverged from LCN1");
    return false;
  }
  *restoredJournal = continuation.controlJournal;
  return true;
}
