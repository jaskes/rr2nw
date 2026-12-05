#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "kernel/h/krtypes.h"

class SimulationContext;
class Smoker;
namespace active_world_wire { class Reader; class Writer; }

struct SmokerCheckpoint {
  std::string name, attribute;
  double x = 0, y = 0, z = 0;
  double start = 0, brightness = 0, nextMove = 0, removeTime = 0;
  int count = 0;
  bool visible = false;
};

// Coordinates identify the effect anchor. Train owns its local offsets,
// while map scenery stores world coordinates.
bool ReadSmokerCheckpoint(SimulationContext* context, Smoker& smoker, SmokerCheckpoint& state);
bool ApplySmokerCheckpoint(SimulationContext* context, Smoker& smoker, const SmokerCheckpoint& state);
void WriteSmokerCheckpoint(active_world_wire::Writer& out, const SmokerCheckpoint& state);
bool DecodeSmokerCheckpoint(active_world_wire::Reader& in, SmokerCheckpoint& state);
bool ReadSelfEvent(SimulationContext* context, KR_ObjectID owner, int label, double& when);

bool CaptureLevelSmokers(SimulationContext* context, std::vector<std::uint8_t>& payload);
bool DecodeLevelSmokers(const std::vector<std::uint8_t>& payload, std::vector<SmokerCheckpoint>& rows);
void ClearLevelSmokers(SimulationContext* context);
bool RestoreLevelSmokers(SimulationContext* context, const std::vector<SmokerCheckpoint>& rows);
