#pragma once

#include <cstdint>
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
