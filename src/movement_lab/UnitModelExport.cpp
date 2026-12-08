#include "LegacyUnitProfiles.h"
#include "GameEntryRuntimeState.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredModRuntime.h"
#include "LevelContinuation.h"
#include "ZavShutdownState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// Skin owns the already decoded model and exposes ISkinIID, not IUnknownIID.
#include "obase/skin/Skin.h"
#include "obase/skin/SkinResourceState.h"
#include "obase/Recrcen/RecruitCenterSubjectState.h"
#include "h/super.h"
#include "suavik.h"

namespace {
using namespace rr2nw::physics;
using Ref = std::array<int, 2>;
using VertexMap = std::map<const void*, Ref>;
using FaceMap = std::map<const void*, std::vector<std::array<int, 3>>>;

void Require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error("unit model export: " + message);
}
void String(std::ostream& out, const std::string& value) {
  // Losslessly encode legacy bytes; do not guess the asset string code page.
  constexpr char hex[] = "0123456789abcdef";
  out << '"';
  for (const unsigned char ch : value) {
    if (ch == '"' || ch == '\\') out << '\\' << static_cast<char>(ch);
    else if (ch < 32 || ch >= 127)
      out << "\\u00" << hex[ch >> 4] << hex[ch & 15];
    else out << static_cast<char>(ch);
  }
  out << '"';
}
template<class V> void Point(std::ostream& out, const V& value) {
  Require(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z),
          "nonfinite coordinate");
  out << '[' << value.x << ',' << value.y << ',' << value.z << ']';
}
template<class Values> void Indices(std::ostream& out, const Values& values) {
  out << '[';
  bool comma = false;
  for (const auto value : values) { if (comma) out << ','; out << value; comma = true; }
  out << ']';
}
std::vector<std::uint8_t> Capture() {
  std::vector<std::uint8_t> bytes;
  SLevelContinuationSummary summary;
  Require(RecoveredGameServices_CaptureLevelContinuation(&bytes, &summary) && summary.ready,
          RecoveredGameServices_LastLevelContinuationError());
  return bytes;
}
std::string Catalog(const std::vector<LegacyUnitProfile>& profiles) {
  std::ostringstream out;
  WriteLegacyUnitProfileCatalog(out, profiles);
  return out.str();
}
Skin& Resolve(const std::string& name) {
  KR_ObjectID id;
  CViewObjectModel* model = nullptr;
  Require(SkinResourceState_ResolveLoadedModel(g_super.m_context, name.c_str(), &id, &model),
          "unresolved loaded Skin " + name);
  auto* skinInterface = static_cast<ISkin*>(g_super.m_context->queryInterface(id, ISkinIID));
  auto* skin = dynamic_cast<Skin*>(skinInterface);
  Require(skin && &skin->m_model == model, "inconsistent Skin interface " + name);
  return *skin;
}

void Names(std::ostream& out, CNameDecls& names, const VertexMap* vertices,
           const FaceMap* faces) {
  out << '[';
  for (int i = 0; i < names.Count(); ++i) {
    if (i) out << ',';
    auto& name = names[i];
    out << "{\"name\":"; String(out, name.Name());
    out << ",\"count\":" << name.Count() << ",\"resolved_count\":" << name.ResolvedCount();
    if (!vertices && !faces) {
      out << ",\"membership\":null,\"reason\":\"cluster geometry membership has no public accessor\"}";
      continue;
    }
    out << ",\"members\":[";
    for (int member = 0; member < name.Count(); ++member) {
      if (member) out << ',';
      const void* address = name[member];
      if (vertices) {
        const auto found = vertices->find(address);
        if (found == vertices->end()) out << "null";
        else Indices(out, found->second);
      } else {
        const auto found = faces->find(address);
        if (found == faces->end()) out << "null";
        else {
          out << '[';
          for (std::size_t f = 0; f < found->second.size(); ++f) {
            if (f) out << ',';
            Indices(out, found->second[f]);
          }
          out << ']';
        }
      }
    }
    out << "]}";
  }
  out << ']';
}

void Modifier(std::ostream& out, CViewBaseModifier& modifier,
              CViewBaseModifier0* original, const VertexMap& vertices) {
  out << "\"members\":[";
  for (int v = 0; v < modifier.VertexCount(); ++v) {
    if (v) out << ',';
    const auto found = vertices.find(&modifier.Vertex(v));
    Require(found != vertices.end(), "highest-detail modifier vertex outside exported bases");
    Indices(out, found->second);
  }
  out << "],\"original_vertices\":";
  if (!original) { out << "null"; return; }
  out << '[';
  for (int v = 0; v < original->VertexCount(); ++v) {
    if (v) out << ',';
    Point(out, original->Vertex0(v));
  }
  out << ']';
}
void Animation(std::ostream& out, Skin& skin, const VertexMap& vertices) {
  Require(skin.m_aniCnt >= 0 && skin.m_aniCnt <= 4096 &&
      skin.m_aniCnt0 >= 0 && skin.m_aniCnt0 <= 4096 &&
      skin.m_animProgSP >= 0 && skin.m_animProgSP <= skin.m_animProgCnt &&
      skin.m_animProgSP <= 4096, "invalid Skin animation counts");
  out << "{\"automatic\":" << (skin.m_isAutoAnim ? "true" : "false")
      << ",\"runtime_reduction_count\":" << skin.m_reducNum
      << ",\"exported_reduction\":0,\"modifier_names_available\":false,\"modifiers\":[";
  bool comma = false;
  for (int kind = 0; kind < 2; ++kind) {
    const int count = kind ? skin.m_aniCnt0 : skin.m_aniCnt;
    Require(count == 0 || (skin.m_reducNum > 0 &&
        (kind ? skin.m_array0 != nullptr : skin.m_array != nullptr)), "missing modifier array");
    for (int slot = 0; slot < count; ++slot) {
      if (comma) out << ',';
      comma = true;
      const int index = slot * skin.m_reducNum;
      const bool used = kind ? skin.m_array0[index].m_use : skin.m_array[index].m_use;
      out << "{\"kind\":"; String(out, kind ? "baseline" : "incremental");
      out << ",\"slot\":" << slot << ",\"used\":" << (used ? "true" : "false");
      if (used) {
        auto* original = kind ? skin.m_array0[index].m_fs : nullptr;
        CViewBaseModifier* modifier = kind ? original : skin.m_array[index].m_fs;
        Require(modifier != nullptr, "used animation slot has no modifier");
        out << ','; Modifier(out, *modifier, original, vertices);
      }
      out << '}';
    }
  }
  out << "],\"program\":[";
  Require(skin.m_animProgSP == 0 || skin.m_animProg, "missing animation program");
  for (int command = 0; command < skin.m_animProgSP; ++command) {
    if (command) out << ',';
    const auto& info = skin.m_animProg[command];
    Require(info.m_acellCnt >= 0 && info.m_acellCnt <= AnimateInfo::ANIMATE_CELL_CNT,
            "invalid animation cell count");
    out << "{\"command\":" << command << ",\"cells\":[";
    for (int c = 0; c < info.m_acellCnt; ++c) {
      if (c) out << ',';
      const auto& cell = info.m_acell[c];
      for (const double value : {cell.A, cell.w, cell.F, cell.split, cell.asplit, cell.offset})
        Require(std::isfinite(value), "nonfinite animation scalar");
      out << "{\"type\":" << cell.m_type << ",\"modifier_slot\":" << cell.m_animNum
          << ",\"axis\":"; Point(out, cell.m_axis);
      out << ",\"direction\":"; Point(out, cell.m_dir);
      out << ",\"A\":" << cell.A << ",\"w\":" << cell.w << ",\"F\":" << cell.F
          << ",\"split\":" << cell.split << ",\"asplit\":" << cell.asplit
          << ",\"offset\":" << cell.offset << '}';
    }
    out << "]}";
  }
  out << "]}";
}

struct ModelCounts { unsigned vertices = 0, faces = 0, viewFaces = 0; };
ModelCounts ExportModel(std::ostream& out, std::ostream& obj, const std::string& name,
    const std::string& level, unsigned frames, const std::vector<LegacyUnitProfile>& references) {
  auto& skin = Resolve(name);
  auto& model = skin.m_model;
  VertexMap vertices;
  FaceMap faces;
  std::vector<unsigned> offsets;
  ModelCounts counts;
  for (int set = 0; set < model.NumBaseSets(); ++set) {
    Require(model.BaseSet(set).NumBases() > 0, "empty base set");
    auto& base = model.BaseSet(set).Base(0);
    offsets.push_back(counts.vertices);
    Require(base.NumVertices() >= 0 && base.NumVertices() <= 1000000, "invalid vertex count");
    for (int v = 0; v < base.NumVertices(); ++v)
      Require(vertices.emplace(base.GetVertexPtr(v), Ref{set, v}).second, "aliased base vertices");
    counts.vertices += static_cast<unsigned>(base.NumVertices());
    for (int b = 0; b < base.NumBodies(); ++b) {
      const auto& body = base.GetBody(b);
      for (int f = 0; f < body.FigureCount(); ++f)
        faces[&body.Figure(f)].push_back({set, b, f});
    }
  }
  Require(counts.vertices > 0, "empty model " + name);
  const auto& evidence = references.front();
  out << "{\"schema\":1,\"model\":"; String(out, name);
  out << ",\"level\":"; String(out, level);
  out << ",\"frames\":" << frames
      << ",\"pose_scope\":\"decoded pose at export boundary; no render or animation sampling\""
      << ",\"basis\":\"legacy local: +Y up, -Z forward\""
      << ",\"string_encoding\":\"legacy bytes represented as Latin-1 code points\""
      << ",\"vertex_fingerprint\":"; String(out, std::to_string(evidence.bounds.vertexFingerprint));
  out << ",\"bounds\":{\"min\":"; Point(out, evidence.bounds.minimum);
  out << ",\"max\":"; Point(out, evidence.bounds.maximum);
  out << "},\"references\":[";
  for (std::size_t i = 0; i < references.size(); ++i) {
    if (i) out << ',';
    const auto& p = references[i];
    out << "{\"family\":"; String(out, LegacyUnitFamilyName(p.key.family));
    if (p.liveOwner==-1) {
      out << ",\"attribute\":"; String(out,p.attribute);
      out << ",\"motion_source\":"; String(out,p.motionSource);
      out << ",\"source\":\"attribute\"}";
      continue;
    }
    out << ",\"name\":"; String(out, p.key.name);
    out << ",\"occurrence\":" << p.key.occurrence << ",\"attribute\":"; String(out, p.attribute);
    out << ",\"not_created\":" << (p.notCreated ? "true" : "false")
        << ",\"model_origin_known\":" << (p.modelOriginKnown ? "true" : "false");
    out << ",\"motion_source\":"; String(out, p.motionSource);
    out << ",\"subject_origin\":"; Point(out, p.subjectOrigin);
    out << ",\"model_origin\":"; if (p.modelOriginKnown) Point(out, p.modelOrigin); else out << "null";
    out << ",\"model_forward\":"; if (p.modelOriginKnown) Point(out, p.forward); else out << "null";
    out << '}';
  }
  out << "],\"bases\":[";
  obj << "# Decoded legacy model; +Y up, -Z forward. All source polygons, including collision-only faces.\n";
  for (int set = 0; set < model.NumBaseSets(); ++set) {
    auto& base = model.BaseSet(set).Base(0);
    if (set) out << ',';
    out << "{\"base_set\":" << set << ",\"reduction\":0,\"vertices\":[";
    for (int v = 0; v < base.NumVertices(); ++v) {
      if (v) out << ',';
      const auto point = base.GetVertex(v);
      Point(out, point);
      obj << "v " << point.x << ' ' << point.y << ' ' << point.z << '\n';
    }
    out << "],\"bodies\":[";
    for (int b = 0; b < base.NumBodies(); ++b) {
      if (b) out << ',';
      const auto& body = base.GetBody(b);
      Require(body.ViewFigureCount() >= 0 && body.ViewFigureCount() <= body.FigureCount(),
              "invalid visible face range");
      out << "{\"body\":" << b << ",\"view_count\":" << body.ViewFigureCount()
          << ",\"first_bump\":" << body.FirstBumpFigure()
          << ",\"first_cut\":" << body.FirstCutFigure() << ",\"faces\":[";
      for (int f = 0; f < body.FigureCount(); ++f) {
        if (f) out << ',';
        const auto& face = body.Figure(f);
        Require(face.VertexCount() >= 3 && face.VertexCount() <= CViewFigure::MAX_VERTICES,
                "invalid polygon vertex count");
        std::vector<int> corners;
        for (int v = 0; v < face.VertexCount(); ++v) {
          const auto found = vertices.find(&face.Vertex(v));
          Require(found != vertices.end() && found->second[0] == set, "face vertex outside owning base");
          corners.push_back(found->second[1]);
        }
        out << "{\"index\":" << f << ",\"view\":" << (f < body.ViewFigureCount() ? "true" : "false")
            << ",\"vertices\":"; Indices(out, corners);
        out << ",\"normal\":"; Point(out, face.Normal()); out << '}';
        obj << "g base_" << set << "_body_" << b << (f < body.ViewFigureCount() ? "_view\n" : "_auxiliary\n");
        obj << 'f';
        for (const auto v : corners) obj << ' ' << offsets[set] + static_cast<unsigned>(v) + 1;
        obj << '\n';
        ++counts.faces;
        if (f < body.ViewFigureCount()) ++counts.viewFaces;
      }
      out << "]}";
    }
    out << "],\"named_vertices\":"; Names(out, base.Names().vertices, &vertices, nullptr);
    out << ",\"named_figures\":"; Names(out, base.Names().figures, nullptr, &faces);
    out << ",\"named_clusters\":"; Names(out, base.Names().clusters, nullptr, nullptr);
    out << '}';
  }
  out << "],\"animation\":"; Animation(out, skin, vertices);
  out << ",\"counts\":{\"vertices\":" << counts.vertices << ",\"faces\":" << counts.faces
      << ",\"view_faces\":" << counts.viewFaces << "}}\n";
  Require(counts.vertices == evidence.bounds.vertices, "profile and exported vertex counts differ");
  return counts;
}
unsigned Frames(const char* value) {
  const std::string text(value);
  Require(!text.empty() && text.size() <= 4 &&
      std::all_of(text.begin(), text.end(), [](char ch) { return ch >= '0' && ch <= '9'; }),
      "frames must be an integer from 0 to 4000");
  const auto frames = static_cast<unsigned>(std::stoul(text));
  Require(frames <= 4000, "frames must be at most 4000");
  return frames;
}
}  // namespace

int main(int argc, char** argv) {
  const bool archetypes=argc==4 && std::string(argv[3])=="--archetypes";
  if (!archetypes && (argc < 3 || argc > 9 || argc % 2 == 0)) {
    std::cerr << "usage: rr2nw_unit_model_export <retail-Level-dir> <output-dir> [--archetypes | [--mission-center name [--mission-project name]] [--frames count]]\n";
    return 1;
  }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); RecoveredModRuntime_Release(); } } lifetime;
  try {
    unsigned frames = 0;
    bool haveFrames = false;
    std::string center, project;
    for (int arg = 3; !archetypes && arg < argc; arg += 2) {
      const std::string option(argv[arg]);
      if (option == "--frames" && !haveFrames) {
        frames = Frames(argv[arg + 1]);
        haveFrames = true;
      } else if (option == "--mission-center" && center.empty() && *argv[arg + 1]) {
        center = argv[arg + 1];
      } else if (option == "--mission-project" && project.empty() && *argv[arg + 1]) {
        project = argv[arg + 1];
      } else {
        throw std::runtime_error("invalid or repeated export option: " + option);
      }
    }
    Require(project.empty() || !center.empty(), "--mission-project requires --mission-center");
    const auto output = std::filesystem::absolute(argv[2]);
    Require(!std::filesystem::exists(output / "manifest.json"),
            "output already has a completed manifest; choose a fresh directory");
    RecoveredGameServices_UseRuntime();
    Require(ZAV_InitGraph(nullptr) && ZAV_InitLevel(argv[1]), "Level initialization failed");
    PIN_InitEverything(); SUA_InitEverything(); ZAV_BeginLoop();
    Require(RecoveredGameServices_IsReady() && g_super.m_context, "session not ready");
    RecruitCenterMissionProbeSummary mission{};
    if (!center.empty()) {
      bool staged = false;
      const bool ready = project.empty()
          ? RecruitCenterSubjectState_StageMissionExecutionProbeForCenter(
              g_super.m_context, Session::m_viewTime, center.c_str(), &staged, &mission)
          : RecruitCenterSubjectState_StageMissionExecutionProbeForProject(
              g_super.m_context, Session::m_viewTime, center.c_str(), project.c_str(), &staged, &mission);
      Require(ready && staged, "failed to stage mission at " + center + ": " + RecruitCenterSubjectState_LastError());
      Require(project.empty() || project == mission.projectName, "unexpected mission selected");
    }
    const double start = Session::m_viewTime;
    for (unsigned tick = 1; tick <= frames; ++tick)
      Require(RecoveredGameServices_RunFrameAt(start + tick * 0.025),
              RecoveredGameServices_LastFrameFailure());
    const auto before = Capture();
    const auto readProfiles=[&] {
      auto& context=*g_super.m_context;
      if (!archetypes) return BuildLegacyUnitProfiles(context);
      auto result=BuildLegacyPeopleArchetypes(context);
      const auto taxis=BuildLegacyTaxiArchetypes(context);
      result.insert(result.end(),taxis.begin(),taxis.end());
      return result;
    };
    const auto profiles = readProfiles();
    const auto catalog = Catalog(profiles);
    std::map<std::string, std::vector<LegacyUnitProfile>> models;
    unsigned noModel = 0;
    for (const auto& profile : profiles) {
      if (profile.model.empty()) { ++noModel; continue; }
      Require(profile.bounds.available, "named model has no bounds");
      models[profile.model].push_back(profile);
    }
    Require(!models.empty(), "no model in current unit roster");
    std::filesystem::create_directories(output);
    std::ostringstream manifest;
    manifest << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "{\"schema\":1,\"level\":"; String(manifest, argv[1]);
    if (!center.empty()) {
      manifest << ",\"mission_center\":"; String(manifest, center);
      manifest << ",\"mission_project\":"; String(manifest, mission.projectName);
    }
    manifest << ",\"frames\":" << frames << (archetypes ? ",\"attribute_records\":" : ",\"unit_records\":") << profiles.size()
        << (archetypes ? ",\"attributes_without_model\":" : ",\"units_without_model\":") << noModel << ",\"models\":[";
    unsigned index = 0;
    for (const auto& entry : models) {
      if (index) manifest << ',';
      std::ostringstream stem;
      stem << "model_" << std::setw(3) << std::setfill('0') << index++;
      std::ofstream json(output / (stem.str() + ".json"), std::ios::binary);
      std::ofstream obj(output / (stem.str() + ".obj"), std::ios::binary);
      Require(json.good() && obj.good(), "cannot open output model files");
      json << std::setprecision(std::numeric_limits<double>::max_digits10);
      obj << std::setprecision(std::numeric_limits<double>::max_digits10);
      const auto counts = ExportModel(json, obj, entry.first, argv[1], frames, entry.second);
      json.close(); obj.close();
      Require(json.good() && obj.good(), "model output write failed");
      manifest << "{\"model\":"; String(manifest, entry.first);
      manifest << ",\"json\":"; String(manifest, stem.str() + ".json");
      manifest << ",\"obj\":"; String(manifest, stem.str() + ".obj");
      manifest << ",\"vertices\":" << counts.vertices << ",\"faces\":" << counts.faces << '}';
    }
    Require(before == Capture(), "export changed continuation bytes");
    Require(catalog == Catalog(readProfiles()),
            "export changed unit profile or decoded model vertices");
    manifest << "],\"continuation_unchanged\":true,\"profiles_unchanged\":true}\n";
    std::ofstream destination(output / "manifest.json", std::ios::binary);
    destination << manifest.str(); destination.close();
    Require(destination.good(), "manifest write failed");
    std::cout << "unit-model-export PASS models=" << models.size() << (archetypes ? " attributes=" : " units=") << profiles.size()
              << " frames=" << frames << " continuation=unchanged profiles=unchanged\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "unit-model-export FAIL " << error.what() << '\n';
    return 1;
  }
}
