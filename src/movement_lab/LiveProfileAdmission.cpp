#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#include "LiveProfileDetails.h"
#include "AnimatedGeometryDescriptorAdmission.h"
#include "AnimatedWorldAdmission.h"
#include "AnimatedClockAdmission.h"
#include "LegacyTerrain.h"

#define LAST_H__SCENE
#include "game.h"
#include "h/super.h"
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include "obase/taxi/Taxi.h"
#include "suavik.h"

#include "GameEntryRuntimeState.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredDrawableSceneRuntime.h"
#include "RecoveredModRuntime.h"
#include "ZavShutdownState.h"

void PortalCallback(CViewObjectBaseSet*,CViewObjectBase*,CViewObjectRef*);

namespace {
struct Roster { std::vector<KR_ObjectID> ids; };
bool Collect(KR_ObjectID id, void* data) {
  static_cast<Roster*>(data)->ids.push_back(id);
  return true;
}

void Fields(ct_Attribute& attribute) {
  // Explicit relevant typed schema, through the engine's existing reflection.
  // Optional fields stay absent; no fabricated defaults for another family.
  const char* fields[] = {"m_type","m_onLand","m_skinName","m_skin","m_dynamic",
    "m_routeName","m_speed","m_rollSpeed","m_centerHeight","m_maxDeep","m_allwaysVertical",
    "m_enableRadius","m_maxRadius","m_radius","m_radius0","m_centerOffsetY","m_bornY",
    "m_viewDist","m_maxOutDist","m_cannonSpeed","m_stopIfAttack","m_initialDamage",
    "m_isRaceCar","m_axel0","m_axel1","m_axel2","m_axel3","massa","maxPower",
    "maxSpeed","maxRotSpeed","m_obstH","m_maxViewDist","m_isCannon",
    "m_attrForVehicleName","m_taxiName","m_yOffset"};
  for (const auto* name : fields) {
    auto* item = attribute.searchItem(name);
    if (!item) continue;
    char value[512] = {};
    item->getString(value);
    std::cout << '\t' << name << '=' << std::quoted(value);
  }
}

void Bounds(CViewObjectModel* model) {
  if (!model) { std::cout << "\tmodel=absent"; return; }
  CFVector3 low(1e100,1e100,1e100), high(-1e100,-1e100,-1e100);
  unsigned count = 0;
  for (int set = 0; set < model->NumBaseSets(); ++set) {
    auto& base = model->BaseSet(set).Base(0);
    for (int v = 0; v < base.NumVertices(); ++v) {
      const auto p = base.GetVertex(v);
      low.x=(std::min)(low.x,p.x); low.y=(std::min)(low.y,p.y); low.z=(std::min)(low.z,p.z);
      high.x=(std::max)(high.x,p.x); high.y=(std::max)(high.y,p.y); high.z=(std::max)(high.z,p.z);
      ++count;
    }
  }
  std::cout << "\tmodel_vertices=" << count << "\tmodel_min=" << low.x << ',' << low.y << ',' << low.z
            << "\tmodel_max=" << high.x << ',' << high.y << ',' << high.z;
}

void Table(const char* name) {
  auto* context = g_super.m_context;
  const auto table = g_arena.searchSeanceClassTable(name);
  Roster roster;
  if (table != ct_NULLID) g_arena.userFind(table,Collect,&roster);
  std::sort(roster.ids.begin(),roster.ids.end(),[&](KR_ObjectID a,KR_ObjectID b) {
    const std::string left = context->searchObject(a), right = context->searchObject(b);
    return left != right ? left < right : a.id < b.id;
  });
  std::cout << "roster\ttable=" << name << "\tcount=" << roster.ids.size() << '\n';
  for (const auto id : roster.ids) {
    auto* object = static_cast<KR_Object*>(context->queryInterface(id,IUnknownIID));
    if (!object) throw std::runtime_error("unresolved live roster object");
    std::cout << "object\ttable=" << name << "\tname=" << std::quoted(context->searchObject(id));
    if (auto* attribute = dynamic_cast<ct_Attribute*>(object)) Fields(*attribute);
    if (auto* dynamic = static_cast<IDynamicObject*>(context->queryInterface(id,IDynamicObjectIID))) {
      const auto p = dynamic->getPos();
      std::cout << "\tposition=" << p.x << ',' << p.y << ',' << p.z
                << "\tradius=" << dynamic->getRadius() << "\tspeed=" << dynamic->getMoveSpeed();
    }
    if (!PrintPeopleDetails(object)) PrintTankDetails(object);
    std::cout << '\n';
  }
}
}

void PrintProfileBounds(CViewObjectModel* model) { Bounds(model); }

int main(int argc, char** argv) {
  const bool withPack=argc>=4 && std::string(argv[argc-2])=="--mod-dir";
  const char* pack=withPack ? argv[argc-1] : "";
  if (withPack) argc-=2;
  const std::string mode=argc>=3 ? argv[2] : "";
  const bool clockOnly=mode=="--animation-clock";
  const bool disk=argc==5 && clockOnly && (std::string(argv[3])=="--write-archive" || std::string(argv[3])=="--read-archive");
  if (argc!=2 && !(argc==3 && (clockOnly || mode=="--animations")) && !disk) {
    std::fputs("expected Level [--animations | --animation-clock [--write-archive|--read-archive file]] [--mod-dir path]\n",stderr); return EXIT_FAILURE;
  }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); RecoveredModRuntime_Release(); } } lifetime;
  try {
    ClockArchiveFile archive;
    if (disk) archive={std::filesystem::absolute(argv[4]),std::string(argv[3])=="--write-archive"};
    const auto directory=std::filesystem::absolute(argv[1]);
    RecoveredGameServices_UseRuntime();
    std::string active=argv[1];
    if (withPack || RecoveredModRuntime_HasCampaignInstall()) {
      const auto path=withPack ? std::filesystem::absolute(pack).string() : std::string{};
      char physical[4096]{};
      if (!RecoveredModRuntime_Configure(directory.parent_path().string().c_str(),path.c_str()) ||
          !RecoveredModRuntime_ActivateLevel(directory.filename().string().c_str(),physical,sizeof(physical)))
        throw std::runtime_error(RecoveredModRuntime_LastError());
      active=physical;
    }
    if (!ZAV_InitGraph(nullptr) || !ZAV_InitLevel(active.c_str())) throw std::runtime_error("game Level initialization failed");
    PIN_InitEverything();
    SUA_InitEverything();
    ZAV_BeginLoop();
    if (!RecoveredGameServices_IsReady() || !g_super.m_context) throw std::runtime_error("services not ready");
    const double start = Session::m_viewTime;
    for (unsigned tick = 1; tick <= 40; ++tick)
      if (!RecoveredGameServices_RunFrameAt(start+tick*0.025))
        throw std::runtime_error(std::string("fixed startup frame failed: ")+RecoveredGameServices_LastFrameFailure());
    std::cout << std::setprecision(12) << "live-catalog\tscope=after_40_fixed_ticks_current_pose_bounds\tlevel=" << std::quoted(argv[1]) << '\n';
    PrintVehicleDynamics();
    for (const char* table : {"PeopleAttr","TankAttr","VehicleAttr","TaxiAttr","People","Tank","Taxi","Vehicle"})
      Table(table);
    unsigned animated = 0, portalCallbacks = 0, extraCollisionModels = 0;
    bool retractingDoors=false;
    auto& scene = *RecoveredDrawableScene_Get();
    for (const auto& placement : scene.StaticPlacements()) {
      if (placement.object->GetAnimationCallback()) ++animated;
      if (placement.object->GetAnimationCallback() == PortalCallback) ++portalCallbacks;
      auto* model = placement.object->Model();
      for (int set = 0; set < model->NumBaseSets(); ++set)
        if (model->BaseSet(set).Base(0).BumpFiguresCount()) { ++extraCollisionModels; break; }
    }
    std::cout << "static-live\tanimated_placements=" << animated << "\tportal_noop_callbacks=" << portalCallbacks
              << "\textra_collision_placements=" << extraCollisionModels << '\n';
    auto& names = scene.ObjRefNames();
    for (int i = 0; i < names.Count(); ++i) {
      auto& declaration = names[i];
      unsigned count = 0;
      for (int j = 0; j < declaration.Count(); ++j) {
        auto* object = static_cast<CViewObjectRef*>(declaration[j]);
        if (object && object->GetAnimationCallback() && object->GetAnimationCallback() != PortalCallback) ++count;
      }
      if (count) std::cout << "static-animation\tname=" << std::quoted(declaration.Name()) << "\tcount=" << count << '\n';
      if (count && std::string(declaration.Name())=="pol_03") retractingDoors=true;
    }
    if (!clockOnly) InspectAnimatedGeometryDescriptors(scene);
    if (!mode.empty()) {
      const auto terrain=rr2nw::physics::LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
      if (clockOnly) InspectAnimatedClock(scene,terrain,directory.string(),archive);
      else {
        InspectAnimatedWorld(scene,terrain,directory.string());
        if (retractingDoors) {
          InspectAnimatedWorld(scene,terrain,directory.string(),9.5,40);
          InspectAnimatedWorld(scene,terrain,directory.string(),39.0,40);
        }
      }
    }
    InspectAnimatedGeometry(scene);
    std::cout << "live-catalog PASS (startup roster, not maximum campaign population)\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "live-catalog FAIL " << error.what() << " issues=" << RecoveredGameServices_Issues() << '\n';
    return EXIT_FAILURE;
  }
}
