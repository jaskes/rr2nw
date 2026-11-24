#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "VehicleControlJournal.h"
#include "LevelEventOrder.h"

class SimulationContext;
struct SActiveWorldSnapshot;
using LevelMovementCapture=std::function<std::vector<std::uint8_t>(const SActiveWorldSnapshot&)>;
using LevelMovementRestore=std::function<bool(const SActiveWorldSnapshot&,const std::vector<std::uint8_t>&)>;

struct SLevelContinuationSummary {
  bool ready = false;
  bool sealedJournal = false;
  bool boundaryMatches = false;
  bool worldMatches = false;
  int sections = 0;
  int events = 0;
  int ownerPhases = 0;
  int referencePhases = 0;
  int eventPhases = 0;
  std::uint32_t actionRecords = 0;
  std::uint32_t focusRecords = 0;
  std::size_t activeWorldBytes = 0;
  std::size_t controlJournalBytes = 0;
  std::size_t movementBytes = 0;
  std::size_t containerBytes = 0;
  std::uint64_t simulationTick = 0;
  double simulationTime = 0.0;
  std::uint64_t worldFingerprint = 0;
  std::uint64_t restoredWorldFingerprint = 0;
  std::uint64_t journalFingerprint = 0;
  std::uint64_t containerFingerprint = 0;
};

struct SLevelContinuation {
  std::vector<std::uint8_t> activeWorld;
  SVehicleControlJournal controlJournal;
  std::uint64_t fingerprint = 0;
  std::vector<std::uint8_t> movement;
  SLevelEventOrder eventOrder;
};

bool LevelContinuation_Encode(
    const SLevelContinuation& continuation,
    std::vector<std::uint8_t>* bytes);
bool LevelContinuation_Decode(
    const std::vector<std::uint8_t>& bytes,
    SLevelContinuation* continuation);

bool LevelContinuation_Capture(
    SimulationContext* context, std::uint64_t contentFingerprint,
    const std::string& level,
    const SVehicleControlJournal& liveJournal,
    std::vector<std::uint8_t>* bytes,
    SLevelContinuationSummary* summary, std::string* failure,
    const LevelMovementCapture& captureMovement={});

// Restores the admitted world and proves it by a non-mutating recapture. The
// decoded sealed journal is returned for the platform control owner to adopt.
// A caller that needs cross-component rollback must capture and restore a
// target-session backup, as RecoveredGameServicesRuntime does.
bool LevelContinuation_RestoreWorld(
    SimulationContext* context, const std::vector<std::uint8_t>& bytes,
    std::uint64_t expectedContentFingerprint,
    const std::string& expectedLevel,
    SVehicleControlJournal* restoredJournal,
    SLevelContinuationSummary* summary, std::string* failure,
    const LevelMovementRestore& restoreMovement={});
