#pragma once
#include <cstdint>
#include <string>
#include <vector>

class SimulationContext;
struct SLevelStorageTimer {
  double time=0;
  std::string table, name;
  std::uint32_t ordinal=0;
};

// Arena owner records reconstruct the pending events. This records which
// one the original scheduler would dispatch first when timestamps coincide.
struct SLevelEventOrder {
  std::uint64_t identity = 14695981039346656037ull;
  std::vector<std::uint32_t> ranks;
  std::vector<SLevelStorageTimer> removals;
};

SLevelEventOrder LevelEventOrder_Capture(SimulationContext& context);
bool LevelEventOrder_Restore(SimulationContext& context, const SLevelEventOrder& saved);
