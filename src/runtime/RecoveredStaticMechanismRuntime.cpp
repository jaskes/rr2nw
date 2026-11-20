#include "RecoveredStaticMechanismRuntime.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <map>
#include <stdexcept>
#include <array>
#include <string>
#include <vector>

#define LAST_H__SCENE
#include "game.h"
#include "kernel/h/session.h"

namespace {

constexpr unsigned long long kHashOffset = 1469598103934665603ull;
constexpr unsigned long long kHashPrime = 1099511628211ull;

enum EMechanismKind {
  MECHANISM_WTR_B05,
  MECHANISM_WTR_F04,
  MECHANISM_FLG_CIV,
  MECHANISM_FLG_VILL,
  MECHANISM_LEVEL1_FLAG,
  MECHANISM_ROTATE_POL_13,
  MECHANISM_ROTATE_TWN_PIKE,
  MECHANISM_ROTATE_SLO_06A,
  MECHANISM_DOOR_POL_03,
  MECHANISM_DOOR_TEL_00,
  MECHANISM_POL_16
};

struct ModifierSnapshot {
  CViewBaseModifier0* modifier = nullptr;
  std::vector<CFVector3> vertices;
};

struct MechanismBinding {
  EMechanismKind kind = MECHANISM_WTR_B05;
  std::string name;
  int ordinal = 0;
  CViewObjectRef* reference = nullptr;
  CViewObjectBase* base = nullptr;
  double speed = 0.0;
  double phase = 0.0;
  CFVector3 axes[6] = {CFVector3(0,0,0),CFVector3(0,0,0),CFVector3(0,0,0),
                       CFVector3(0,0,0),CFVector3(0,0,0),CFVector3(0,0,0)};
  CViewBaseModifier0* modifiers[8] = {};
  std::string modifierNames[8];
  int modifierCount = 0;
  std::vector<ModifierSnapshot> snapshots;
  unsigned long long baselineFingerprint = 0;
  SRecoveredMechanismGeometry geometry;
  bool clockOverride=false;
  double committedTime=0;
};

std::vector<std::unique_ptr<MechanismBinding>> g_bindings;
std::map<CViewObjectBase*,std::shared_ptr<const SRecoveredMechanismSourceGeometry>> g_geometrySources;
std::uint64_t g_bindingGeneration=1, g_nextClockOwner=1, g_clockOwner=0;
std::vector<MechanismBinding*> g_clockBindings;
SRecoveredStaticMechanismSummary g_summary = {};
std::string g_lastError;

bool Fail(const std::string& message) {
  g_lastError = message;
  return false;
}

void HashBytes(unsigned long long& hash, const void* bytes, std::size_t size) {
  const unsigned char* data = static_cast<const unsigned char*>(bytes);
  for (std::size_t index = 0; index < size; ++index) {
    hash ^= data[index];
    hash *= kHashPrime;
  }
}

void HashString(unsigned long long& hash, const char* value) {
  const std::size_t size = value == nullptr ? 0 : std::strlen(value);
  HashBytes(hash, &size, sizeof(size));
  if (size != 0) HashBytes(hash, value, size);
}

bool EqualsAsciiInsensitive(const char* left, const char* right) {
  if (left == nullptr || right == nullptr) return false;
  while (*left != '\0' && *right != '\0') {
    char a = *left++;
    char b = *right++;
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
    if (a != b) return false;
  }
  return *left == *right;
}

const char* DirectoryLeaf(const char* directory) {
  if (directory == nullptr) return "";
  const char* leaf = directory;
  for (const char* cursor = directory; *cursor != '\0'; ++cursor)
    if (*cursor == '\\' || *cursor == '/') leaf = cursor + 1;
  return leaf;
}

double StableRangeSalted(const char* name, int ordinal,
                         unsigned long long salt, double minimum,
                         double maximum) {
  // Static presentation must not advance the authoritative simulation RNG.
  unsigned long long hash = kHashOffset;
  HashString(hash, name);
  HashBytes(hash, &ordinal, sizeof(ordinal));
  HashBytes(hash, &salt, sizeof(salt));
  const double unit =
      static_cast<double>(hash & 0x00ffffffull) / 16777215.0;
  return minimum + (maximum - minimum) * unit;
}

double StableRange(const char* name, int ordinal, double minimum,
                   double maximum) {
  return StableRangeSalted(name, ordinal, 0, minimum, maximum);
}

double StablePhase(const char* name, int ordinal) {
  return StableRangeSalted(name, ordinal, 1, 0.0, 5.0);
}

bool NamedVertex(CViewObjectBase& base, const char* name, int index,
                 CFVector3* value) {
  CNameDecl* declaration = base.Names().vertices.Lookup(name);
  if (declaration == nullptr || index < 0 || index >= declaration->Count() ||
      (*declaration)[index] == nullptr || value == nullptr) {
    g_lastError = std::string("missing named vertex: ") + name + "[" +
                  std::to_string(index) + "]";
    return false;
  }
  *value = *static_cast<CFVector3*>((*declaration)[index]);
  return true;
}

bool Midpoint(CViewObjectBase& base, const char* name, CFVector3* value) {
  CFVector3 first;
  CFVector3 second;
  return NamedVertex(base, name, 0, &first) &&
         NamedVertex(base, name, 1, &second) &&
         ((*value = (first + second) * 0.5), true);
}

bool Difference(CViewObjectBase& base, const char* name, int firstIndex,
                int secondIndex, double scale, CFVector3* value) {
  CFVector3 first;
  CFVector3 second;
  return NamedVertex(base, name, firstIndex, &first) &&
         NamedVertex(base, name, secondIndex, &second) &&
         ((*value = (first - second) * scale), true);
}

bool AddModifier(MechanismBinding& binding, const char* name) {
  if (binding.modifierCount >= 8) {
    g_lastError = std::string("modifier capacity exceeded: ") + name;
    return false;
  }
  CViewBaseModifier0* modifier = binding.base->KFSet().LookupMod0(name);
  if (modifier == nullptr) {
    g_lastError = std::string("missing base modifier: ") + name;
    return false;
  }
  // Update-only modifiers are legal. The shipped flag "Planes" modifier has
  // no vertices of its own and recalculates normals after Point1..Point5 move.
  binding.modifierNames[binding.modifierCount] = name;
  binding.modifiers[binding.modifierCount++] = modifier;
  return true;
}

bool CaptureBinding(MechanismBinding& binding) {
  binding.snapshots.clear();
  for (int index = 0; index < binding.modifierCount; ++index) {
    ModifierSnapshot snapshot;
    snapshot.modifier = binding.modifiers[index];
    const int count = snapshot.modifier->VertexCount();
    snapshot.vertices.reserve(static_cast<std::size_t>(count));
    for (int vertex = 0; vertex < count; ++vertex)
      snapshot.vertices.push_back(snapshot.modifier->Vertex(vertex));
    binding.snapshots.push_back(snapshot);
  }
  return !binding.snapshots.empty();
}

void RestoreBinding(MechanismBinding& binding) {
  for (std::size_t index = 0; index < binding.snapshots.size(); ++index) {
    ModifierSnapshot& snapshot = binding.snapshots[index];
    for (std::size_t vertex = 0; vertex < snapshot.vertices.size(); ++vertex)
      snapshot.modifier->Vertex(static_cast<int>(vertex)) =
          snapshot.vertices[vertex];
  }
  for (std::size_t index = 0; index < binding.snapshots.size(); ++index)
    binding.snapshots[index].modifier->Update();
}

unsigned long long PoseFingerprint(const MechanismBinding& binding) {
  unsigned long long hash = kHashOffset;
  for (std::size_t index = 0; index < binding.snapshots.size(); ++index) {
    const ModifierSnapshot& snapshot = binding.snapshots[index];
    const int count = snapshot.modifier->VertexCount();
    HashBytes(hash, &count, sizeof(count));
    for (int vertex = 0; vertex < count; ++vertex) {
      const CFVector3& value = snapshot.modifier->Vertex(vertex);
      HashBytes(hash, &value, sizeof(value));
    }
  }
  return hash;
}

void WtrB05Pose(MechanismBinding& data,double time) {
  data.modifiers[0]->LoadIdentity()
      .RotateOz(0.4 * std::sin(time * data.speed * 2.0),
                data.axes[0])
      .Update();
  data.modifiers[1]->LoadIdentity()
      .RotateOz(time * data.speed * 1.5, data.axes[1])
      .Update();
  data.modifiers[2]->LoadIdentity()
      .RotateOz(time * data.speed, data.axes[2])
      .Update();
}

void WtrF04Pose(MechanismBinding& data,double time) {
  const double phase = time * data.speed;
  data.modifiers[0]->LoadIdentity().RotateOz(phase, data.axes[0]).Update();
  data.modifiers[1]->LoadIdentity().RotateOz(phase, data.axes[1]).Update();
  data.modifiers[2]->LoadIdentity().RotateOz(phase, data.axes[2]).Update();
  data.modifiers[3]->LoadIdentity()
      .RotateOz(30.0 * 3.14 / 180.0 * std::sin(phase) - phase,
                data.axes[3])
      .RotateOz(phase, data.axes[2])
      .Update();
  data.modifiers[4]->LoadIdentity()
      .RotateOz(-30.0 * 3.14 / 180.0 * std::sin(phase) - phase,
                data.axes[4])
      .RotateOz(phase, data.axes[2])
      .Update();
  data.modifiers[5]->LoadIdentity()
      .Translate(0.34 * data.axes[5] *
                 (-1.0 + std::sin(phase + 0.5 * 3.14)))
      .Update();
  data.modifiers[6]->LoadIdentity()
      .Translate(0.4 * data.axes[5] *
                 (1.0 - std::sin(phase + 0.5 * 3.14)))
      .Update();
  data.modifiers[7]->LoadIdentity()
      .Translate(0.02 * data.axes[5] *
                 std::sin(time * 35.0))
      .Update();
}

void AnimateFlag(MechanismBinding& data,double time,bool village) {
  const double phase = time * data.speed;
  data.modifiers[1]->LoadIdentity()
      .Translate(0.8 * (-5.0 + 2.0 * std::sin(phase + 3.14 * 0.2)) *
                 data.axes[1])
      .Translate(0.9 * std::sin(phase + 3.14 * 0.5) * data.axes[0]);
  data.modifiers[2]->LoadIdentity()
      .Translate((-6.0 + 2.5 * std::sin(phase + 3.14 * 0.8)) *
                 data.axes[1])
      .Translate(std::sin(phase + 3.14 * 0.75) * data.axes[0]);
  data.modifiers[3]->LoadIdentity()
      .Translate(1.1 * (-7.5 + 4.0 * std::sin(phase + 3.14 * 0.1)) *
                 data.axes[1])
      .Translate(1.1 * std::sin(phase) * data.axes[0]);
  data.modifiers[4]->LoadIdentity()
      .Translate((-11.0 + 7.0 * std::sin(phase + 3.14 * 0.4)) *
                 data.axes[1])
      .Translate(std::sin(phase + 3.14 * 0.25) * data.axes[0]);
  if (village)
    data.modifiers[5]->LoadIdentity()
        .Translate((-7.0 + 3.5 * std::sin(phase + 3.14 * 0.35)) *
                   data.axes[1])
        .Translate(std::sin(phase + 3.14 * 0.4) * data.axes[0]);
  data.modifiers[0]->LoadIdentity().Update();
}

void Level1FlagPose(MechanismBinding& data,double time) {
  const double phase = time * data.speed + data.phase;
  data.modifiers[1]->LoadIdentity()
      .Translate(0.8 * (-5.0 + 2.0 * std::sin(phase + 3.14 * 0.2)) *
                 data.axes[1])
      .Translate(0.9 * std::sin(phase + 3.14 * 0.5) * data.axes[0]);
  data.modifiers[2]->LoadIdentity()
      .Translate((-5.5 + 2.5 * std::sin(phase + 3.14 * 0.8)) *
                 data.axes[1])
      .Translate(std::sin(phase + 3.14 * 0.65) * data.axes[0]);
  data.modifiers[3]->LoadIdentity()
      .Translate(1.1 * (-7.5 + 4.5 * std::sin(phase + 3.14 * 0.2)) *
                 data.axes[1])
      .Translate(1.1 * std::sin(phase) * data.axes[0]);
  data.modifiers[4]->LoadIdentity()
      .Translate((-10.0 + 5.5 * std::sin(phase + 3.14 * 0.4)) *
                 data.axes[1])
      .Translate(std::sin(phase + 3.14 * 0.35) * data.axes[0]);
  data.modifiers[0]->LoadIdentity().Update();
}

void RotatePose(MechanismBinding& data,double time) {
  data.modifiers[0]->LoadIdentity()
      .RotateOy(time * data.speed + data.phase,
                data.axes[0])
      .Update();
}

void DoorPose(MechanismBinding& data,double time) {
  const double cycle = time / 60.0;
  const double phase =
      time - std::floor(cycle) * 60.0;
  double scale = 0.0;
  if (phase >= 10.0 && phase <= 40.0) {
    if (phase < 10.5)
      scale = (phase - 10.0) / 0.5;
    else if (phase > 39.5)
      scale = (40.0 - phase) / 0.5;
    else
      scale = 1.0;
  }
  data.modifiers[0]->LoadIdentity()
      .Translate(scale * data.axes[0])
      .Update();
}

void Pol16Pose(MechanismBinding& data,double time) {
  const double cycle = (time + data.phase) / 7.0;
  const double phase = time + data.phase -
                       std::floor(cycle) * 7.0;
  double angle = 0.0;
  if (phase < 1.0)
    angle = 50.0 * 3.14 / 180.0 +
            (phase - 1.0) * 50.0 * 3.14 / 180.0;
  else if (phase < 3.0)
    angle = 150.0 * 3.14 / 180.0 +
            (phase - 3.0) * 100.0 * 3.14 / 180.0 / 2.0;
  else if (phase < 6.0)
    angle = 150.0 * 3.14 / 180.0 -
            (phase - 3.0) * 270.0 * 3.14 / 180.0 / 3.0;
  else
    angle = -120.0 * 3.14 / 180.0 +
            (phase - 6.0) * 120.0 * 3.14 / 180.0;
  const double armPhase =
      time * data.speed + data.phase;
  data.modifiers[0]->LoadIdentity()
      .RotateOy(angle, data.axes[0])
      .Update();
  data.modifiers[1]->LoadIdentity()
      .RotateOx(armPhase, data.axes[1])
      .RotateOy(angle, data.axes[0])
      .Update();
  data.modifiers[2]->LoadIdentity()
      .RotateOx(-armPhase, data.axes[1])
      .RotateOy(angle, data.axes[0])
      .Update();
}

void ApplyPose(MechanismBinding& data,double time) {
  switch (data.kind) {
    case MECHANISM_WTR_B05: WtrB05Pose(data,time); break;
    case MECHANISM_WTR_F04: WtrF04Pose(data,time); break;
    case MECHANISM_FLG_CIV: AnimateFlag(data,time,false); break;
    case MECHANISM_FLG_VILL: AnimateFlag(data,time,true); break;
    case MECHANISM_LEVEL1_FLAG: Level1FlagPose(data,time); break;
    case MECHANISM_ROTATE_POL_13:
    case MECHANISM_ROTATE_TWN_PIKE:
    case MECHANISM_ROTATE_SLO_06A: RotatePose(data,time); break;
    case MECHANISM_DOOR_POL_03:
    case MECHANISM_DOOR_TEL_00: DoorPose(data,time); break;
    case MECHANISM_POL_16: Pol16Pose(data,time); break;
  }
}

void MechanismCallback(CViewObjectBaseSet*,CViewObjectBase*,CViewObjectRef* reference) {
  auto* binding=static_cast<MechanismBinding*>(reference->GetUserAttrib());
  if (binding) ApplyPose(*binding,binding->clockOverride ? binding->committedTime : Session::m_viewTime);
}

bool ConfigureBinding(MechanismBinding& binding) {
  switch (binding.kind) {
    case MECHANISM_WTR_B05:
      binding.speed = 1.0;
      return Midpoint(*binding.base, "Axis0", &binding.axes[0]) &&
             Midpoint(*binding.base, "Axis1", &binding.axes[1]) &&
             Midpoint(*binding.base, "Axis2", &binding.axes[2]) &&
             AddModifier(binding, "Pendulum") &&
             AddModifier(binding, "Wheel1") &&
             AddModifier(binding, "Wheel2");
    case MECHANISM_WTR_F04:
      binding.speed = StableRange(binding.name.c_str(), binding.ordinal, 4.0,
                                  6.0);
      return Midpoint(*binding.base, "TWheel", &binding.axes[0]) &&
             Midpoint(*binding.base, "BWheel", &binding.axes[1]) &&
             Midpoint(*binding.base, "Kardan", &binding.axes[2]) &&
             NamedVertex(*binding.base, "Porsh1B", 0, &binding.axes[3]) &&
             NamedVertex(*binding.base, "Porsh2B", 0, &binding.axes[4]) &&
             Difference(*binding.base, "Porsh", 0, 1, 1.0,
                        &binding.axes[5]) &&
             AddModifier(binding, "TWheel") &&
             AddModifier(binding, "BWheel") &&
             AddModifier(binding, "Kardan") &&
             AddModifier(binding, "Porsh1B") &&
             AddModifier(binding, "Porsh2B") &&
             AddModifier(binding, "Porsh1T") &&
             AddModifier(binding, "Porsh2T") &&
             AddModifier(binding, "Tube");
    case MECHANISM_FLG_CIV:
    case MECHANISM_FLG_VILL: {
      binding.speed = StableRange(binding.name.c_str(), binding.ordinal, 6.0,
                                  8.0);
      const double axisScale =
          binding.kind == MECHANISM_FLG_VILL ? 2.0 : 1.0;
      if (!Difference(*binding.base, "Axis0", 0, 1, axisScale,
                      &binding.axes[0]) ||
          !Difference(*binding.base, "Axis1", 0, 1, 0.2,
                      &binding.axes[1]) ||
          !AddModifier(binding, "Planes") ||
          !AddModifier(binding, "Point1") ||
          !AddModifier(binding, "Point2") ||
          !AddModifier(binding, "Point3") ||
          !AddModifier(binding, "Point4"))
        return false;
      return binding.kind != MECHANISM_FLG_VILL ||
             AddModifier(binding, "Point5");
    }
    case MECHANISM_LEVEL1_FLAG:
      binding.speed = StableRange(binding.name.c_str(), binding.ordinal, 6.0,
                                  8.0);
      binding.phase = StablePhase(binding.name.c_str(), binding.ordinal);
      return Difference(*binding.base, "Axis0", 0, 1, 1.0,
                        &binding.axes[0]) &&
             Difference(*binding.base, "Axis1", 0, 1, 0.2,
                        &binding.axes[1]) &&
             AddModifier(binding, "Planes") &&
             AddModifier(binding, "Point1") &&
             AddModifier(binding, "Point2") &&
             AddModifier(binding, "Point3") &&
             AddModifier(binding, "Point4");
    case MECHANISM_ROTATE_POL_13:
    case MECHANISM_ROTATE_TWN_PIKE:
    case MECHANISM_ROTATE_SLO_06A: {
      double minimum = 0.5;
      double maximum = 1.0;
      if (binding.kind == MECHANISM_ROTATE_POL_13) {
        minimum = 1.0;
        maximum = 2.0;
      } else if (binding.kind == MECHANISM_ROTATE_SLO_06A) {
        maximum = 2.0;
      }
      binding.speed = StableRange(binding.name.c_str(), binding.ordinal,
                                  minimum, maximum);
      binding.phase = StablePhase(binding.name.c_str(), binding.ordinal);
      return Midpoint(*binding.base, "Axis0", &binding.axes[0]) &&
             AddModifier(binding, "Body");
    }
    case MECHANISM_DOOR_POL_03:
      return Difference(*binding.base, "Axis0", 0, 1, 1.0,
                        &binding.axes[0]) &&
             AddModifier(binding, "Door");
    case MECHANISM_DOOR_TEL_00:
      return Difference(*binding.base, "Axis0", 1, 0, 1.0,
                        &binding.axes[0]) &&
             AddModifier(binding, "Door");
    case MECHANISM_POL_16:
      binding.phase = StablePhase(binding.name.c_str(), binding.ordinal);
      binding.speed = StableRange(binding.name.c_str(), binding.ordinal, 2.0,
                                  4.0);
      return Midpoint(*binding.base, "Body", &binding.axes[0]) &&
             Midpoint(*binding.base, "Arms", &binding.axes[1]) &&
             AddModifier(binding, "Body") &&
             AddModifier(binding, "LArm") &&
             AddModifier(binding, "RArm");
  }
  return false;
}

bool CaptureGeometry(MechanismBinding& binding) {
  binding.geometry.name=binding.name;
  binding.geometry.ordinal=binding.ordinal;
  binding.geometry.base=binding.base;
  binding.geometry.flagSheet=binding.kind==MECHANISM_FLG_CIV ||
      binding.kind==MECHANISM_FLG_VILL || binding.kind==MECHANISM_LEVEL1_FLAG;
  const auto existing=g_geometrySources.find(binding.base);
  if (existing!=g_geometrySources.end()) {
    if (existing->second->modifiers.size()!=static_cast<std::size_t>(binding.modifierCount))
      return Fail("shared mechanism base has incompatible modifier roster");
    for (int i=0; i<binding.modifierCount; ++i)
      if (existing->second->modifiers[i].name!=binding.modifierNames[i])
        return Fail("shared mechanism base has incompatible modifier names");
    binding.geometry.source=existing->second;
    return true;
  }
  auto source=std::make_shared<SRecoveredMechanismSourceGeometry>();
  std::map<const CFVector3*,std::uint32_t> vertexIndices;
  for (int v=0; v<binding.base->NumVertices(); ++v) {
    const auto* point=binding.base->GetVertexPtr(v);
    vertexIndices.emplace(point,static_cast<std::uint32_t>(v));
    source->vertices.push_back({point->x,point->y,point->z});
  }
  std::vector<bool> baselineAssigned(source->vertices.size(),false);
  for (int m=0; m<binding.modifierCount; ++m) {
    auto& modifier=*binding.modifiers[m];
    SRecoveredMechanismModifierGeometry geometry;
    geometry.name=binding.modifierNames[m];
    for (int v=0; v<modifier.VertexCount(); ++v) {
      const auto found=vertexIndices.find(&modifier.Vertex(v));
      if (found==vertexIndices.end()) return Fail("modifier vertex is outside its decoded base");
      const auto index=found->second;
      geometry.vertexIndices.push_back(index);
      const auto& original=modifier.Vertex0(v);
      auto& baseline=source->vertices[index];
      if (baselineAssigned[index] && (baseline.x!=original.x || baseline.y!=original.y || baseline.z!=original.z))
        return Fail("overlapping modifiers disagree on their immutable vertex baseline");
      baseline={original.x,original.y,original.z};
      baselineAssigned[index]=true;
    }
    // Lifetime evidence belongs beside the authored formulas. Only the four
    // mechanical cap translations need intervals; flag sheets remain explicit.
    if (binding.kind==MECHANISM_DOOR_POL_03 || binding.kind==MECHANISM_DOOR_TEL_00) {
      geometry.motion=SRecoveredMechanismModifierGeometry::Motion::Translation;
      geometry.translationAxis={binding.axes[0].x,binding.axes[0].y,binding.axes[0].z};
      geometry.minimumTranslation=0; geometry.maximumTranslation=1;
    } else if (binding.kind==MECHANISM_WTR_F04 && m>=5) {
      geometry.motion=SRecoveredMechanismModifierGeometry::Motion::Translation;
      geometry.translationAxis={binding.axes[5].x,binding.axes[5].y,binding.axes[5].z};
      geometry.minimumTranslation=m==5 ? -0.68 : m==6 ? 0 : -0.02;
      geometry.maximumTranslation=m==5 ? 0 : m==6 ? 0.8 : 0.02;
    }
    source->modifiers.push_back(std::move(geometry));
  }
  binding.geometry.source=source;
  g_geometrySources.emplace(binding.base,std::move(source));
  return true;
}

// Owns both arrays deleted by the legacy base destructors. The only live
// pointers in this modifier address the private scratch vector; all figure
// and BSP-cluster update lists stay empty. This reuses legacy arithmetic and
// LoadIdentity semantics without changing any renderer geometry or caches.
class ScratchModifier final:public CViewBaseModifier0 {
 public:
  ScratchModifier()=default;
  ScratchModifier(const ScratchModifier&)=delete;
  ScratchModifier& operator=(const ScratchModifier&)=delete;
  void Initialize(const SRecoveredMechanismModifierGeometry& geometry,
                  std::vector<CFVector3>& vertices) {
    m_nVertices=static_cast<int>(geometry.vertexIndices.size());
    m_ppVerticesUpdate=new CFVector3*[m_nVertices];
    m_pVertices0=new CFVector3[m_nVertices];
    for (int v=0; v<m_nVertices; ++v) {
      m_ppVerticesUpdate[v]=&vertices.at(geometry.vertexIndices[v]);
      // Every modifier is initialized before ApplyPose starts. These vertices
      // still contain the shared immutable bind-time baseline, not a draw pose.
      m_pVertices0[v]=*m_ppVerticesUpdate[v];
    }
  }
};

const MechanismBinding* FindBinding(const CViewObjectRef* reference) {
  for (const auto& binding:g_bindings)
    if (binding->reference==reference) return binding.get();
  return nullptr;
}

std::vector<SRecoveredMechanismVertex> SampleVertices(
    const MechanismBinding& original,double authoredTime) {
  if (!std::isfinite(authoredTime)) throw std::runtime_error("non-finite authored mechanism time");
  std::vector<CFVector3> vertices;
  vertices.reserve(original.geometry.source->vertices.size());
  for (const auto& point:original.geometry.source->vertices)
    vertices.emplace_back(point.x,point.y,point.z);
  std::array<ScratchModifier,8> modifiers;
  MechanismBinding scratch;
  scratch.kind=original.kind; scratch.speed=original.speed; scratch.phase=original.phase;
  scratch.modifierCount=original.modifierCount;
  for (int i=0; i<6; ++i) scratch.axes[i]=original.axes[i];
  for (int m=0; m<scratch.modifierCount; ++m) {
    modifiers[m].Initialize(original.geometry.source->modifiers[m],vertices);
    scratch.modifiers[m]=&modifiers[m];
  }
  ApplyPose(scratch,authoredTime);
  std::vector<SRecoveredMechanismVertex> result;
  result.reserve(vertices.size());
  for (const auto& point:vertices) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
      throw std::runtime_error("non-finite sampled mechanism vertex");
    result.push_back({point.x,point.y,point.z});
  }
  return result;
}

bool BindNamedReferences(CViewScene& scene, const char* name,
                         EMechanismKind kind, int expectedCount) {
  CNameDecl* declaration = scene.ObjRefNames().Lookup(name);
  if (declaration == nullptr || declaration->Count() != expectedCount)
    return Fail(std::string("scene reference roster mismatch: ") + name);
  for (int ordinal = 0; ordinal < declaration->Count(); ++ordinal) {
    CViewObjectRef* reference =
        static_cast<CViewObjectRef*>((*declaration)[ordinal]);
    if (reference == nullptr || reference->Model() == nullptr ||
        reference->Model()->NumBaseSets() <= 0 ||
        reference->Model()->BaseSet(0).NumBases() <= 0 ||
        reference->GetAnimationCallback() != nullptr ||
        reference->GetUserAttrib() != nullptr)
      return Fail(std::string("scene reference already owned or invalid: ") +
                  name);
    std::unique_ptr<MechanismBinding> binding(new MechanismBinding());
    binding->kind = kind;
    binding->name = name;
    binding->ordinal = ordinal;
    binding->reference = reference;
    binding->base = &reference->Model()->BaseSet(0).Base(0);
    if (!ConfigureBinding(*binding) || !CaptureBinding(*binding) || !CaptureGeometry(*binding)) {
      if (g_lastError.empty())
        g_lastError = std::string("mechanism model contract mismatch: ") +
                      name;
      return false;
    }
    binding->baselineFingerprint = PoseFingerprint(*binding);
    if (kind == MECHANISM_WTR_B05 || kind == MECHANISM_WTR_F04)
      ++g_summary.waterwheelBindings;
    else if (kind == MECHANISM_FLG_CIV || kind == MECHANISM_FLG_VILL ||
             kind == MECHANISM_LEVEL1_FLAG)
      ++g_summary.flagBindings;
    else if (kind == MECHANISM_ROTATE_POL_13 ||
             kind == MECHANISM_ROTATE_TWN_PIKE ||
             kind == MECHANISM_ROTATE_SLO_06A)
      ++g_summary.rotatingBindings;
    else if (kind == MECHANISM_DOOR_POL_03 ||
             kind == MECHANISM_DOOR_TEL_00)
      ++g_summary.doorBindings;
    else if (kind == MECHANISM_POL_16)
      ++g_summary.pol16Bindings;
    g_bindings.push_back(std::move(binding));
  }
  return true;
}

void AttachAll() {
  for (std::size_t index = 0; index < g_bindings.size(); ++index) {
    MechanismBinding& binding = *g_bindings[index];
    binding.reference->SetUserAttrib(&binding);
    binding.reference->SetAnimationCallback(MechanismCallback);
  }
}

void RestoreAll() {
  for (std::size_t index = 0; index < g_bindings.size(); ++index)
    RestoreBinding(*g_bindings[index]);
}

bool Probe(double startTime) {
  const double savedViewTime = Session::m_viewTime;
  std::vector<unsigned long long> firstPoses;
  firstPoses.reserve(g_bindings.size());
  unsigned long long fingerprint = kHashOffset;
  std::vector<bool> changed(g_bindings.size(), false);
  const double offsets[] = {0.0, 0.5, 10.25, 20.0, 39.75};
  for (std::size_t sample = 0;
       sample < sizeof(offsets) / sizeof(offsets[0]); ++sample) {
    RestoreAll();
    Session::m_viewTime = startTime + offsets[sample];
    for (std::size_t index = 0; index < g_bindings.size(); ++index) {
      MechanismBinding& binding = *g_bindings[index];
      // A shared model is transformed immediately before each reference draw.
      // Fingerprint that per-reference callback boundary instead of the final
      // pose left behind by the last reference that shares the base.
      ApplyPose(binding,Session::m_viewTime);
      const unsigned long long pose = PoseFingerprint(binding);
      if (sample == 0) {
        firstPoses.push_back(pose);
        HashString(fingerprint, g_bindings[index]->name.c_str());
        HashBytes(fingerprint, &g_bindings[index]->ordinal,
                  sizeof(g_bindings[index]->ordinal));
      } else if (!changed[index] && pose != firstPoses[index]) {
        changed[index] = true;
        ++g_summary.changedBindings;
      }
      HashBytes(fingerprint, &pose, sizeof(pose));
      ++g_summary.sampledPoses;
    }
  }

  RestoreAll();
  bool restored = true;
  for (std::size_t index = 0; index < g_bindings.size(); ++index)
    if (PoseFingerprint(*g_bindings[index]) !=
        g_bindings[index]->baselineFingerprint)
      restored = false;
  Session::m_viewTime = savedViewTime;
  if (!restored || g_summary.changedBindings !=
                       static_cast<int>(g_bindings.size()))
    return Fail("static mechanism live-pose or rollback proof failed");
  g_summary.fingerprint = fingerprint;
  for (const auto& binding : g_bindings)
    g_summary.restoredModifiers += binding->modifierCount;
  g_summary.diagnosticsRan = true;
  return fingerprint != 0;
}

}  // namespace

bool RecoveredStaticMechanism_Initialize(
    CViewScene* scene, const char* levelDirectory, double startTime,
    SRecoveredStaticMechanismSummary* summary,
    bool runStartupDiagnostics) {
  RecoveredStaticMechanism_Release();
  g_lastError.clear();
  if (summary == nullptr) return Fail("mechanism summary is unavailable");
  *summary = SRecoveredStaticMechanismSummary{};
  if (!std::isfinite(startTime))
    return Fail("mechanism start time is not finite");
  g_summary.levelOne =
      EqualsAsciiInsensitive(DirectoryLeaf(levelDirectory), "Level.01D") ||
      EqualsAsciiInsensitive(DirectoryLeaf(levelDirectory), "Level.01N");
  g_summary.levelFive =
      EqualsAsciiInsensitive(DirectoryLeaf(levelDirectory), "Level.05D");
  g_summary.targetLevel = g_summary.levelOne || g_summary.levelFive;
  if (!g_summary.targetLevel) {
    g_summary.initialized = true;
    *summary = g_summary;
    return true;
  }
  bool bound = scene != nullptr;
  if (bound && g_summary.levelOne) {
    bound = BindNamedReferences(*scene, "flag_fly", MECHANISM_LEVEL1_FLAG, 1) &&
            BindNamedReferences(*scene, "flag_rbt", MECHANISM_LEVEL1_FLAG, 1) &&
            BindNamedReferences(*scene, "flag_tnk", MECHANISM_LEVEL1_FLAG, 1) &&
            BindNamedReferences(*scene, "pol_13", MECHANISM_ROTATE_POL_13, 1) &&
            BindNamedReferences(*scene, "twn_pike", MECHANISM_ROTATE_TWN_PIKE, 19) &&
            BindNamedReferences(*scene, "slo_06a", MECHANISM_ROTATE_SLO_06A, 7) &&
            BindNamedReferences(*scene, "pol_03", MECHANISM_DOOR_POL_03, 3) &&
            BindNamedReferences(*scene, "tel_00", MECHANISM_DOOR_TEL_00, 14) &&
            BindNamedReferences(*scene, "pol_16", MECHANISM_POL_16, 50);
  } else if (bound) {
    bound = BindNamedReferences(*scene, "wtr_b05", MECHANISM_WTR_B05, 3) &&
            BindNamedReferences(*scene, "wtr_f04", MECHANISM_WTR_F04, 8) &&
            BindNamedReferences(*scene, "flg_civ", MECHANISM_FLG_CIV, 1) &&
            BindNamedReferences(*scene, "flg_vill", MECHANISM_FLG_VILL, 1);
  }
  if (!bound) {
    if (scene == nullptr) g_lastError = "drawable scene is unavailable";
    const std::string error = g_lastError;
    RecoveredStaticMechanism_Release();
    g_lastError = error;
    return false;
  }
  g_summary.bindingCount = static_cast<int>(g_bindings.size());
  const int expectedBindings = g_summary.levelOne ? 97 : 13;
  if (g_summary.bindingCount != expectedBindings) {
    g_lastError = "bounded mechanism roster proof failed";
    const std::string error = g_lastError;
    RecoveredStaticMechanism_Release();
    g_lastError = error;
    return false;
  }
  AttachAll();
  if (runStartupDiagnostics && !Probe(startTime)) {
    if (g_lastError.empty()) g_lastError = "bounded mechanism proof failed";
    const std::string error = g_lastError;
    RecoveredStaticMechanism_Release();
    g_lastError = error;
    return false;
  }
  g_summary.initialized = true;
  *summary = g_summary;
  return true;
}

void RecoveredStaticMechanism_Release() {
  // Expire leases before any reference or binding can be destroyed. Exhausted
  // generation zero stays invalid instead of permitting an ABA token reuse.
  if (g_bindingGeneration) ++g_bindingGeneration;
  g_clockOwner=0;
  g_clockBindings.clear();
  for (std::size_t index = 0; index < g_bindings.size(); ++index) {
    MechanismBinding& binding = *g_bindings[index];
    RestoreBinding(binding);
    if (binding.reference != nullptr &&
        binding.reference->GetUserAttrib() == &binding) {
      binding.reference->SetAnimationCallback(nullptr);
      binding.reference->SetUserAttrib(nullptr);
    }
  }
  g_bindings.clear();
  g_geometrySources.clear();
  g_summary = SRecoveredStaticMechanismSummary{};
}

const SRecoveredMechanismGeometry* RecoveredStaticMechanism_Geometry(
    const CViewObjectRef* reference) {
  const auto* binding=FindBinding(reference);
  return binding ? &binding->geometry : nullptr;
}

std::vector<SRecoveredMechanismVertex> RecoveredStaticMechanism_SampleVertices(
    const CViewObjectRef* reference,double authoredTime) {
  const auto* binding=FindBinding(reference);
  if (!binding) throw std::runtime_error("unknown recovered mechanism reference");
  return SampleVertices(*binding,authoredTime);
}

bool RecoveredStaticMechanism_AcquireClock(
    const std::vector<SRecoveredMechanismClockAssignment>& assignments,
    SRecoveredMechanismClockLease* lease) {
  if (!lease || !g_summary.initialized || !g_bindingGeneration || !g_nextClockOwner ||
      g_clockOwner || assignments.size()!=g_bindings.size()) return false;
  std::vector<MechanismBinding*> bindings;
  bindings.reserve(assignments.size());
  for (const auto& assignment:assignments) {
    if (!std::isfinite(assignment.time)) return false;
    MechanismBinding* found=nullptr;
    for (const auto& binding:g_bindings)
      if (binding->reference==assignment.reference) { found=binding.get(); break; }
    if (!found || found->clockOverride || found->reference->GetUserAttrib()!=found ||
        found->reference->GetAnimationCallback()!=MechanismCallback) return false;
    for (const auto* existing:bindings) if (existing==found) return false;
    bindings.push_back(found);
  }
  // Every allocation/check precedes publication; swap and scalar stores cannot
  // fail. Bindings keep their original callback and userdata ownership.
  g_clockBindings.swap(bindings);
  g_clockOwner=g_nextClockOwner++;
  for (std::size_t i=0; i<g_clockBindings.size(); ++i) {
    g_clockBindings[i]->committedTime=assignments[i].time;
    g_clockBindings[i]->clockOverride=true;
  }
  *lease={g_bindingGeneration,g_clockOwner};
  return true;
}

bool RecoveredStaticMechanism_ClockValid(SRecoveredMechanismClockLease lease) noexcept {
  if (!lease.generation || !lease.owner || !g_summary.initialized ||
      lease.generation!=g_bindingGeneration || lease.owner!=g_clockOwner ||
      g_clockBindings.size()!=g_bindings.size()) return false;
  for (const auto* binding:g_clockBindings)
    if (!binding->clockOverride || binding->reference->GetUserAttrib()!=binding ||
        binding->reference->GetAnimationCallback()!=MechanismCallback) return false;
  return true;
}

bool RecoveredStaticMechanism_PublishClock(SRecoveredMechanismClockLease lease,
    const double* times,std::size_t count) noexcept {
  if (!RecoveredStaticMechanism_ClockValid(lease) || count!=g_clockBindings.size() ||
      (count && !times)) return false;
  for (std::size_t i=0; i<count; ++i) if (!std::isfinite(times[i])) return false;
  for (std::size_t i=0; i<count; ++i) g_clockBindings[i]->committedTime=times[i];
  return true;
}

void RecoveredStaticMechanism_ReleaseClock(SRecoveredMechanismClockLease lease) noexcept {
  if (!lease.generation || !lease.owner || lease.generation!=g_bindingGeneration || lease.owner!=g_clockOwner) return;
  for (auto* binding:g_clockBindings) binding->clockOverride=false;
  g_clockBindings.clear(); g_clockOwner=0;
}

const SRecoveredStaticMechanismSummary* RecoveredStaticMechanism_State() {
  return g_summary.initialized ? &g_summary : nullptr;
}

const char* RecoveredStaticMechanism_LastError() {
  return g_lastError.c_str();
}
