#pragma once

#include <cstdint>
#include <vector>

namespace rr2nw_world {

// Projected positions are relative to the camera centre, with Y down.
// The original scene owns ordering, visibility and clipping.
struct RasterVertex {
  double x, y, inverseZ, u, v, uInverseZ, vInverseZ, shade, red, green, blue;
};

struct PreparedLight {
  const unsigned char* mixTable;
  double fixedBase;
  double numeratorA, numeratorB0, numeratorB1, numeratorC2, numeratorC1, numeratorC0;
  double denominatorA, denominatorB0, denominatorB1, denominatorC2, denominatorC1, denominatorC0;
};

struct Polygon {
  const RasterVertex* vertices;
  int count;
  int type;
  const unsigned char* texture;
  unsigned width, height;
  unsigned color, opacity;
  const unsigned char* blend;
  bool dither, haze;
  const PreparedLight* lights;
  int lightCount;
  int depthShift = 0;
};

struct Tables {
  const unsigned char* gouraud;
  const unsigned char* haze;
  const long* dither;
  int ditherStride;
  float hazeStart, hazeLength;
};

constexpr int width = 2560, height = 1440;
bool Enable(void* window);
// The admission lab uses the retail shaders and compositor with an offscreen
// BGRA target. There is no window, swap chain or extra interactive frame.
struct Inspection {
  unsigned polygons=0, draws=0;
  bool cabin=false;
  float centreX=0, centreY=0, hazeStart=0, hazeLength=0;
  std::uint64_t tables=0;
  // Pixel centres (4.5 + 8*x, 4.5 + 8*y), camera-space depth in metres.
  std::vector<float> depth;
};
bool EnableInspection();
bool CaptureInspection(const unsigned char* overlay,const unsigned char* palette,
                       unsigned char* bgra,unsigned bytes,Inspection& info);
void Shutdown();
bool Available();
bool Recording();
void Begin(int x, int y, const unsigned char* lights);
void Clear(unsigned char color);
void Submit(const Polygon& polygon);
void End(const Tables& tables);
bool Present(const unsigned char* overlay, const unsigned char* palette);
bool Pending();
// Scoped to the ordinary interactive loop. Replays use their own clock.
void BeginInteractiveFrame();
void EndInteractiveFrame();

// Saves take a centre crop in the legacy 640x480 indexed format. The
// caller supplies a copy of the current overlay. CPU frames already contain
// the world and don't need this extra read.
bool HasWorldFrame();
bool CompositePreview(unsigned char* overlay);
void SoftwareFrame();
const wchar_t* Adapter();

// Only requested QA runs record timings or capture the output.
void StartSample(bool gameplay, std::uint64_t tick);
void EndSample(double inputMs, double simulationMs, double sceneMs, double hudMs,
               double presentMs, double tick, const unsigned char* screen,
               const unsigned char* palette);
void TraceRaster(double microseconds);
void TraceStep(std::uint64_t tick, double arena, double controls,
               double people, double physics, double mechanisms, double total);
void TraceDrive(bool forward, std::uint64_t tick);
void TraceBody(std::uint64_t tick, double x, double y, double z);
void TraceEye(double x, double y, double z);
bool Tracing();
void BeginViewport();
void EndViewport();

}  // namespace rr2nw_world
