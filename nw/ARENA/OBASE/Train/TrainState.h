#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "obase/smoke/LevelSmokerState.h"

class SimulationContext;

struct TrainSectionState {
  std::string name, attribute, route, commander, child;
  std::uint64_t geometry = 0;
  double distance = 0, wait = 0, health = 0, gap = 0, lastMove = 0, nextMove = 0;
  std::map<int,double> pauses;
  std::vector<SmokerCheckpoint> emitters;
};

// Records have unique script identities and at most one preceding and one following section.
bool DecodeTrainState(const std::vector<std::uint8_t>& bytes, std::vector<TrainSectionState>& records);
bool CaptureTrainState(SimulationContext* context, std::vector<std::uint8_t>& bytes);
bool ReadTrainSections(SimulationContext* context, std::vector<TrainSectionState>& records);
void ClearTrainSections(SimulationContext* context);
bool CreateTrainSections(SimulationContext* context, const std::vector<TrainSectionState>& records);
bool ApplyTrainSections(SimulationContext* context, const std::vector<TrainSectionState>& records);
