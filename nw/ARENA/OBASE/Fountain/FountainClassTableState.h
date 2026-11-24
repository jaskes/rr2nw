#ifndef RR2NW_FOUNTAIN_CLASS_TABLE_STATE_H
#define RR2NW_FOUNTAIN_CLASS_TABLE_STATE_H
#include <array>
#include <vector>

// Pulls the archived Fountain/FountainAttr table registrars into the recovered
// game-services executable. Static-library registration alone is not enough:
// without an explicit reference the linker may discard Fountain.cpp.
void FountainClassTable_Link();

class SimulationContext;

// Recreates the one May-authored Portal barrier from its already published
// Fountain/FountainAttr tables. This is used only to reconcile derived Portal
// presentation after an older partial-occupancy continuation is applied.
bool FountainClassTable_EnsurePortalArabesk(SimulationContext *context,
                                            double timeStamp);

struct SPortalFountainBranch {
  double phase, xVelocity, yVelocity, zVelocity, radiusA, radiusB, radiusC, lifetime;
  unsigned colorIndex;
};
struct SPortalFountain {
  std::array<double,3> position;
  double lastMove, brightness, slipPeriod, nextMove, nextBranch;
  unsigned visible, audible;
  std::vector<SPortalFountainBranch> branches;
};
bool FountainClassTable_CapturePortalArabesk(SimulationContext& context, SPortalFountain& state);
bool FountainClassTable_RestorePortalArabesk(SimulationContext& context, const SPortalFountain& state);

#endif
