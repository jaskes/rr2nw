#include "LegacyUnitProfiles.h"
#include "GameEntryRuntimeState.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredModRuntime.h"
#include "LevelContinuation.h"
#include "ZavShutdownState.h"

#include <iostream>
#include <algorithm>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"
#include "h/super.h"
#include "kernel/h/context.h"
#include "storage/h/subject.h"
#include "obase/taxi/Taxi.h"
#include "suavik.h"

namespace {
using namespace rr2nw::physics;
void Require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}
std::vector<std::uint8_t> Capture() {
  std::vector<std::uint8_t> bytes;
  SLevelContinuationSummary summary;
  if (!RecoveredGameServices_CaptureLevelContinuation(&bytes, &summary))
    throw std::runtime_error(RecoveredGameServices_LastLevelContinuationError());
  Require(summary.ready, "continuation capture not ready");
  return bytes;
}
std::string OwnerSignature(const char* family, const std::string& name, Point3 origin) {
  std::ostringstream text;
  text << family << '\t' << std::quoted(name) << '\t'
       << std::setprecision(std::numeric_limits<double>::max_digits10)
       << origin.x << ',' << origin.y << ',' << origin.z;
  return text.str();
}
struct ExpectedOwners { const char* family; std::vector<std::string>* signatures; };
bool CollectExpected(KR_ObjectID id, void* data) {
  auto& expected = *static_cast<ExpectedOwners*>(data);
  const char* name = g_super.m_context->searchObject(id);
  auto* object = static_cast<KR_Object*>(g_super.m_context->queryInterface(id, IUnknownIID));
  auto* subject = dynamic_cast<ct_Subject*>(object);
  Require(name && subject, "invalid independently enumerated subject");
  const auto origin = subject->getPosition();
  expected.signatures->push_back(OwnerSignature(expected.family, name, {origin.x, origin.y, origin.z}));
  return true;
}
void CheckOwnerCoverage(const std::vector<LegacyUnitProfile>& profiles) {
  std::vector<std::string> expected, actual;
  for (const char* family : {"People", "Tank", "Vehicle", "Taxi"}) {
    const auto table = g_arena.searchSeanceClassTable(family);
    ExpectedOwners collector{family, &expected};
    if (table != ct_NULLID) g_arena.userFind(table, CollectExpected, &collector);
  }
  for (const auto& profile : profiles) {
    actual.push_back(OwnerSignature(LegacyUnitFamilyName(profile.key.family),
                                    profile.key.name, profile.subjectOrigin));
    std::ostringstream first, resolved;
    WriteLegacyUnitProfileCatalog(first, {profile});
    WriteLegacyUnitProfileCatalog(resolved,
        {ExtractLegacyUnitProfile(*g_super.m_context, profile.key)});
    Require(first.str() == resolved.str(), "occurrence key resolved a different source owner");
  }
  std::sort(expected.begin(), expected.end());
  std::sort(actual.begin(), actual.end());
  Require(expected == actual, "catalogue lost or aliased same-named live owners");
}
bool CollectIds(KR_ObjectID id, void* data) {
  static_cast<std::vector<KR_ObjectID>*>(data)->push_back(id);
  return true;
}
bool CheckTaxiCurrentOrientation() {
  const auto table = g_arena.searchSeanceClassTable("Taxi");
  std::vector<KR_ObjectID> ids;
  if (table != ct_NULLID) g_arena.userFind(table, CollectIds, &ids);
  if (ids.empty()) return false;
  std::sort(ids.begin(), ids.end(), [](const KR_ObjectID& a, const KR_ObjectID& b) {
    return a.id < b.id;
  });
  auto* object = static_cast<KR_Object*>(g_super.m_context->queryInterface(ids.front(), IUnknownIID));
  auto* taxi = dynamic_cast<Taxi*>(object);
  Require(taxi != nullptr, "Taxi orientation fixture has wrong owner type");
  // The smallest current ID has occurrence zero for its own name.
  const LegacyUnitKey key{LegacyUnitFamily::Taxi, g_super.m_context->searchObject(ids.front()), 0};
  const auto before = Capture();
  {
    struct RestoreDirection {
      Taxi& taxi;
      CFMatrix3x4 original;
      ~RestoreDirection() { taxi.SetDir(original); }
    } restore{*taxi, taxi->GetDir()};
    CFMatrix3x4 changed = taxi->m_taxiDir;
    changed.RotateOyL(0.37);
    // SetDir changes the renderer's matrix without changing m_taxiDir.
    // Reading that cached placement matrix would fail these assertions.
    taxi->SetDir(changed);
    const auto changedState = Capture();
    const auto profile = ExtractLegacyUnitProfile(*g_super.m_context, key);
    Require(profile.modelRight.x == changed.m[0][0] &&
        profile.modelRight.y == changed.m[1][0] && profile.modelRight.z == changed.m[2][0] &&
        profile.modelUp.x == changed.m[0][1] && profile.modelUp.y == changed.m[1][1] &&
        profile.modelUp.z == changed.m[2][1] && profile.modelBack.x == changed.m[0][2] &&
        profile.modelBack.y == changed.m[1][2] && profile.modelBack.z == changed.m[2][2] &&
        profile.forward.x == -changed.m[0][2] && profile.forward.y == -changed.m[1][2] &&
        profile.forward.z == -changed.m[2][2], "Taxi profile used stale placement orientation");
    Require(changedState == Capture(), "Taxi profile extraction changed the altered fixture");
  }
  Require(before == Capture(), "Taxi orientation regression did not restore continuation bytes");
  return true;
}
}

int main(int argc, char** argv) {
  if (argc != 2) { std::cerr << "expected retail Level directory\n"; return 1; }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); RecoveredModRuntime_Release(); } } lifetime;
  try {
    using namespace rr2nw::physics;
    RecoveredGameServices_UseRuntime();
    Require(ZAV_InitGraph(nullptr) && ZAV_InitLevel(argv[1]), "Level initialization failed");
    PIN_InitEverything(); SUA_InitEverything(); ZAV_BeginLoop();
    Require(RecoveredGameServices_IsReady() && g_super.m_context, "session not ready");
    const auto before = Capture();
    const auto profiles = BuildLegacyUnitProfiles(*g_super.m_context);
    Require(!profiles.empty(), "empty startup profile catalogue");
    CheckOwnerCoverage(profiles);
    std::ostringstream first, repeated;
    WriteLegacyUnitProfileCatalog(first, profiles);
    WriteLegacyUnitProfileCatalog(repeated, BuildLegacyUnitProfiles(*g_super.m_context));
    Require(first.str() == repeated.str(), "profile extraction is not repeatable");
    bool unknownRejected = false, invalidOccurrenceRejected = false;
    try {
      (void)ExtractLegacyUnitProfile(*g_super.m_context,
          {static_cast<LegacyUnitFamily>(255), profiles.front().key.name});
    } catch (const std::invalid_argument&) { unknownRejected = true; }
    auto invalidKey = profiles.front().key;
    invalidKey.occurrence = (std::numeric_limits<std::uint32_t>::max)();
    try {
      (void)ExtractLegacyUnitProfile(*g_super.m_context, invalidKey);
    } catch (const std::runtime_error&) { invalidOccurrenceRejected = true; }
    Require(unknownRejected && invalidOccurrenceRejected, "unknown family or nonexistent occurrence was accepted");
    Require(before == Capture(), "profile extraction changed live continuation bytes");
    const bool taxiRotationChecked = CheckTaxiCurrentOrientation();
    Require(before == Capture(), "Taxi orientation regression changed original startup state");
    const auto converted = LegacyModelToPhysicsLocal({2,3,-4});
    Require(converted.x == -2 && converted.y == 3 && converted.z == 4,
        "legacy forward basis conversion failed");
    std::cout << first.str() << "unit-source PASS count=" << profiles.size()
              << " mutable_state=unchanged repeat=exact taxi_rotation="
              << (taxiRotationChecked ? "checked" : "absent")
              << " calibration=unresolved level=" << argv[1] << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "unit-source FAIL " << error.what() << '\n';
    return 1;
  }
}
