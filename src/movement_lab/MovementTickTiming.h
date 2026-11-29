#pragma once
#include "LegacyLevelMovement.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <ostream>
#include <vector>

namespace rr2nw {
// Diagnostic runs own these samples. Wall time never feeds the simulation.
class MovementTickTiming {
  std::array<std::vector<double>,6> samples_;
public:
  template<class Step> void Measure(const LegacyLevelMovement& movement,Step&& step) {
    const auto start=std::chrono::steady_clock::now();
    step();
    const auto elapsed=std::chrono::steady_clock::now()-start;
    const auto time=movement.LastTickTimes();
    samples_[0].push_back(time.controlsMs);
    samples_[1].push_back(time.physicsMs);
    samples_[2].push_back(time.totalMs);
    samples_[3].push_back(std::chrono::duration<double,std::milli>(elapsed).count());
    samples_[4].push_back(time.mechanismsMs);
    // The movement budget includes player input and combat turning alongside navigation.
    samples_[5].push_back(time.controlsMs-time.mechanismsMs+time.physicsMs);
  }
  void Report(std::ostream& out,const char* run) {
    const std::array<const char*,6> names{{"controls","physics","movement","scheduled","mechanisms","physics_and_controls"}};
    for (std::size_t i=0;i<names.size();++i) {
      auto& v=samples_[i];
      if (v.empty()) continue;
      const auto tick=1+std::distance(v.begin(),std::max_element(v.begin(),v.end()));
      std::sort(v.begin(),v.end());
      const auto rank=[&](double fraction) {return v[std::size_t(std::ceil(v.size()*fraction))-1];};
      out<<run<<" timing phase="<<names[i]<<" p50_ms="<<rank(.50)<<" p95_ms="<<rank(.95)
          <<" p99_ms="<<rank(.99)<<" max_ms="<<v.back()<<" slowest_tick="<<tick<<" samples="<<v.size()<<'\n';
    }
  }
};
}
