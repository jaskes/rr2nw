#pragma once

#include <array>
#include <cstdio>
#include <vector>

namespace rr2nw_world {
using PanelHash=std::array<unsigned char,32>;
PanelHash IdentifyPanel(std::FILE* source) noexcept;

// The selector and retention mask affect only the archived static PNL runs.
// Control sprites, dynamic gauge sectors and the .crh are always drawn normally.
struct PanelRetention {
  const unsigned char* keep=nullptr;
  unsigned char* preview=nullptr;
};
PanelRetention SelectCockpit(const PanelHash& key) noexcept;
void TraceCockpit(const PanelHash& key,double speed,int rounds,int capacity,bool reticle) noexcept;
struct CockpitMaterial {
  std::vector<unsigned char> rgba,keep;
};
bool ReadCockpit(const PanelHash& key,CockpitMaterial& result);
}  // namespace rr2nw_world
