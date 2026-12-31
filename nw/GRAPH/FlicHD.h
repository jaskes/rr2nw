#pragma once

#include <cstdio>
#include <chrono>

namespace rr2nw_flic {
class Sequence;

// One presentation schedule for the original player and its optional picture.
// Never tick the game or advance a frame from a timer callback.
class Cadence {
 public:
  Cadence() noexcept;
  ~Cadence();
  Cadence(const Cadence&)=delete;
  Cadence& operator=(const Cadence&)=delete;
  void Wait() noexcept;
 private:
  void* timer_;
  std::chrono::steady_clock::time_point start_;
  int frames_=0;
};

// One optional picture track per PlayFlic. FLC still owns the indexed image,
// script clock, palette, overlays, transitions, sounds and skip decisions.
class Picture {
 public:
  Picture(std::FILE* original,const char* name,int frames,int width,int height,
          Sequence* sequence=nullptr) noexcept;
  ~Picture();
  Picture(const Picture&)=delete;
  Picture& operator=(const Picture&)=delete;
  void Begin(int index,unsigned char* screen,int width,int height) noexcept;
  void End() noexcept;
 private:
  friend class Sequence;
  struct Decoder;
  Decoder* decoder_=nullptr;
};

// The longest retail presentation contains four movie actions, including
// two separate plays of the same track. Prime them before starting narration.
class Sequence {
 public:
  Sequence()=default;
  ~Sequence();
  Sequence(const Sequence&)=delete;
  Sequence& operator=(const Sequence&)=delete;
  void Prepare(std::FILE* original,const char* name,int frames,int width,int height) noexcept;
  bool Full() const noexcept { return used_==capacity; }
 private:
  friend class Picture;
  static constexpr int capacity=sizeof(void*)==8 ? 4 : 1;
  Picture::Decoder* prepared_[capacity]{};
  int used_=0;
};

// Consumed exactly once during GRDumpScreen. The restored indexed image is
// ready for the standard presentation if the high resolution blit fails.
constexpr int width=1920, height=1440;
const unsigned char* Composite(unsigned char* screen,int w,int h,
                               const unsigned char* bgrx) noexcept;
void Presented(bool hd,int x,int y,int w,int h) noexcept;

} // namespace rr2nw_flic
