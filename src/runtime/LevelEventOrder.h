#pragma once
#include <cstdint>
#include <string>
#include <vector>

class SimulationContext;
struct SLevelEventRecipient {
  double time=0;
  std::string table, name;
  std::uint32_t ordinal=0;
};
struct SLevelRoutineEvent {
  SLevelEventRecipient recipient;
  std::uint32_t label=0;
  std::vector<std::uint8_t> data;
};

struct SInputListener {
  std::uint32_t slot=0, mode=0;
  std::string owner;
};
struct SInputSubscriptionEvent {
  std::uint32_t label=0, mode=0;
  double time=0;
  std::string sender, listener;
};
struct SLevelInputRoutes {
  static constexpr std::uint32_t maximumListeners=15;
  static constexpr std::uint32_t maximumEvents=8192;
  bool present=false;
  std::string exclusiveOwner;
  std::vector<SInputListener> listeners;
  std::vector<SInputSubscriptionEvent> pending;
};
bool LevelInputRoutes_Valid(const SLevelInputRoutes& routes);
SLevelInputRoutes LevelInputRoutes_Capture(SimulationContext& context);
bool LevelInputRoutes_Restore(SimulationContext& context,const SLevelInputRoutes& routes);

// The vehicle owns the button flags. The scheduler owns the next repeat,
// including the one which clears a released button.
struct SPlayerButtonRepeat {
  double time=0;
  bool primary=false,fromPlayer=false;
};
bool PlayerButtonRepeats_Valid(const std::vector<SPlayerButtonRepeat>& repeats);

// Arena owner records reconstruct the pending events. This records which
// one the original scheduler would dispatch first when timestamps coincide.
struct SLevelEventOrder {
  std::uint64_t identity = 14695981039346656037ull;
  std::vector<std::uint32_t> ranks;
  std::vector<SLevelEventRecipient> removals;
  std::vector<SLevelRoutineEvent> routines;
  bool hasPlayerContacts=false;
  std::vector<SLevelEventRecipient> playerContacts;
  std::vector<SPlayerButtonRepeat> playerRepeats;
  SLevelInputRoutes input;
};

SLevelEventOrder LevelEventOrder_Capture(SimulationContext& context);
bool LevelEventOrder_Restore(SimulationContext& context, const SLevelEventOrder& saved);
