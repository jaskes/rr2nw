#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class CViewScene;
class CViewObjectRef;
class CViewObjectBase;

// C++14 boundary: physics/renderer adapters convert these plain coordinates.
struct SRecoveredMechanismVertex { double x, y, z; };
struct SRecoveredMechanismModifierGeometry {
  enum class Motion { Rigid, Translation };
  std::string name;
  std::vector<std::uint32_t> vertexIndices;
  Motion motion = Motion::Rigid;
  SRecoveredMechanismVertex translationAxis{};
  double minimumTranslation = 0, maximumTranslation = 0;
};
struct SRecoveredMechanismSourceGeometry {
  std::vector<SRecoveredMechanismVertex> vertices;
  std::vector<SRecoveredMechanismModifierGeometry> modifiers;
};
struct SRecoveredMechanismGeometry {
  std::string name;
  int ordinal = 0;
  CViewObjectBase* base = nullptr;
  bool flagSheet = false;
  std::shared_ptr<const SRecoveredMechanismSourceGeometry> source;
};

// Valid until Release. Sampling uses the same formulas as rendering, without
// changing the renderer vertices, derived normals, bounds or Session clock.
const SRecoveredMechanismGeometry* RecoveredStaticMechanism_Geometry(
    const CViewObjectRef* reference);
std::vector<SRecoveredMechanismVertex> RecoveredStaticMechanism_SampleVertices(
    const CViewObjectRef* reference, double authoredTime);

struct SRecoveredMechanismClockLease {
  std::uint64_t generation=0, owner=0;
};
struct SRecoveredMechanismClockAssignment {
  const CViewObjectRef* reference=nullptr;
  double time=0;
};
// One exclusive Level owner supplies the complete binding roster. Acquisition
// and publication validate every entry before changing any renderer clock.
bool RecoveredStaticMechanism_AcquireClock(
    const std::vector<SRecoveredMechanismClockAssignment>& assignments,
    SRecoveredMechanismClockLease* lease);
bool RecoveredStaticMechanism_ClockValid(SRecoveredMechanismClockLease lease) noexcept;
bool RecoveredStaticMechanism_PublishClock(SRecoveredMechanismClockLease lease,
    const double* times,std::size_t count) noexcept;
void RecoveredStaticMechanism_ReleaseClock(SRecoveredMechanismClockLease lease) noexcept;

struct SRecoveredStaticMechanismSummary {
  bool initialized;
  bool diagnosticsRan;
  bool targetLevel;
  bool levelOne;
  bool levelFive;
  int bindingCount;
  int waterwheelBindings;
  int flagBindings;
  int rotatingBindings;
  int doorBindings;
  int pol16Bindings;
  int changedBindings;
  int sampledPoses;
  int restoredModifiers;
  unsigned long long fingerprint;
};

bool RecoveredStaticMechanism_Initialize(
    CViewScene* scene, const char* levelDirectory, double startTime,
    SRecoveredStaticMechanismSummary* summary,
    bool runStartupDiagnostics = false);
void RecoveredStaticMechanism_Release();
const SRecoveredStaticMechanismSummary* RecoveredStaticMechanism_State();
const char* RecoveredStaticMechanism_LastError();
