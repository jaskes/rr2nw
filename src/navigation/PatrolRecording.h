#pragma once
#include "PhysicsWorld.h"
#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace rr2nw::navigation {
// A single free-running circuit. Phase is re-acquired from the same
// directed leg and the physical state, never advanced by wall time.
class PatrolRecording {
 public:
  struct Demand { unsigned phase; double speed,steering; };
  static std::optional<PatrolRecording> Load(const std::filesystem::path& file,std::uint64_t geometry);
  std::uint64_t Key() const { return key_; }
  unsigned From() const { return from_; }
  unsigned To() const { return to_; }
  unsigned Markers() const { return markers_; }
  unsigned RepeatFrom() const { return repeat_; }
  std::optional<Demand> Find(const physics::PhysicsWorld& world,physics::BodyHandle vehicle,
      const physics::BodyState& state,int previous,int next,std::vector<physics::WheelState>& wheels) const;
 private:
  struct Tyre { unsigned layer; float omega,steer,length; };
  struct Frame {
    physics::BodyState body;
    Demand command;
    std::array<Tyre,4> tyres;
  };
  unsigned from_=0,to_=0,markers_=0,repeat_=0;
  std::uint64_t key_=0;
  std::map<std::pair<unsigned,unsigned>,std::vector<Frame>> legs_;
};
struct RecordedLeg {
  const PatrolRecording* lap=nullptr;
  int previous=-1,next=-1;
  enum class Decision { NoMatch, Fallback, Limited, Applied };
  Decision decision=Decision::NoMatch;
  unsigned phase=0;
};
}
