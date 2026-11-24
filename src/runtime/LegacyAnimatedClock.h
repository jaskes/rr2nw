#pragma once

#include "LegacyAnimatedWorld.h"

namespace rr2nw::physics {

struct LegacyAnimatedClockState {
  std::uint64_t acceptedSteps=0;
  double authoredTime=0;
};

struct LegacyAnimatedClockTick { std::size_t advanced=0, held=0; };

// Same-process, same-Level checkpoint, including physics AND authored clocks.
// Captured only after CommitTick; no partial batch/clock state is serializable.
class LegacyAnimatedClockSnapshot {
 public:
  bool Empty() const { return !data_; }
 private:
  struct Data;
  std::shared_ptr<const Data> data_;
  friend class LegacyAnimatedClock;
};

// Owned by one Level, destroyed before its scene/mechanism bindings and world.
// The initial world must be exported at initialTime. This is the sole writer
// of its mapped animated surfaces and renderer clock override.
class LegacyAnimatedClock {
 public:
  LegacyAnimatedClock(CViewScene& scene,const LegacyAnimatedGeometry& geometry,
                      const LegacyAnimatedWorldMapping& mapping,PhysicsWorld& world,
                      double initialTime);
  ~LegacyAnimatedClock();
  LegacyAnimatedClock(const LegacyAnimatedClock&)=delete;
  LegacyAnimatedClock& operator=(const LegacyAnimatedClock&)=delete;

  // Level sequence: PrepareTick -> world.Tick -> CommitTick. No rendering or
  // other mapped-surface commands are allowed inside that publication interval.
  // ANY exception stops both rendering and ticking until paired Restore or
  // teardown. Prepare is atomic per mechanism, not across the entire Level:
  // a later fatal batch can leave earlier physical batches staged/changed.
  // Keeping the last renderer phase is not rollback or permission to draw.
  LegacyAnimatedClockTick PrepareTick();
  void CommitTick();
  // Level's catch path after PrepareTick/world.Tick/CommitTick failure. Stops
  // reuse without publishing staged clocks; recovery requires combined Restore.
  void FailTick() noexcept;

  // Always the last committed phase, including Prepared/Faulted. This accessor
  // is diagnostic; it does not authorize rendering across an uncommitted tick.
  LegacyAnimatedClockState Read(std::uint32_t sourcePlacement) const;
  LegacyAnimatedClockSnapshot Capture() const;
  bool Restore(const LegacyAnimatedClockSnapshot& snapshot);
  bool SameState(const LegacyAnimatedClockSnapshot& snapshot) const;
  // Durable paired state. A fresh Level keeps its own renderer lease and
  // accepts restored clocks only if the staged physical surfaces match them.
  std::vector<std::uint8_t> CaptureArchive(std::uint64_t buildIdentity) const;
  bool RestoreArchive(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
      const PhysicsWorld::BodyProfileLookup& lookup,const PhysicsWorld::RestoreCheck& beforeCommit={});

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace rr2nw::physics
