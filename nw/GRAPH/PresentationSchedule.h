#pragma once

#include <chrono>
#include <cstdint>

namespace rr2nw_world {

// Only presentation uses this clock. A missed slot must never advance or
// discard simulation ticks. Deadlines stay on one timeline after a late frame.
class PresentationSchedule {
 public:
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;
  static constexpr std::chrono::nanoseconds Period() {
    return std::chrono::nanoseconds(16666667);
  }

  Time Begin(Time start) {
    if (next_ == Time{}) next_ = start + Period();
    return next_;
  }

  std::uint64_t Presented(Time actual) {
    // Never queue catch-up frames in a burst. Keep at least half an
    // interval available for the next input sample and its rendering.
    next_ += Period();
    const auto earliest = actual + Period()/2;
    if (next_ >= earliest) return 0;
    const auto slots = 1 + (earliest - next_ - std::chrono::nanoseconds(1)) / Period();
    next_ += Period()*slots;
    return static_cast<std::uint64_t>(slots);
  }

 private:
  Time next_{};
};

}  // namespace rr2nw_world
