#include "GroundNavigation.h"
#include "GroundCharacterFollower.h"
#include "LegacyMovementProfiles.h"
#include "LegacyAnimatedWorld.h"
#include "RecoveredDrawableSceneRuntime.h"
#include "GameEntryRuntimeState.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredModRuntime.h"
#include "ZavShutdownState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#define LAST_H__SCENE
#include "game.h"
#include "h/super.h"
#include "suavik.h"

namespace {
using namespace rr2nw::physics;
using namespace rr2nw::navigation;
constexpr std::uint64_t kMiB=1024u*1024u;
constexpr GroundTileRect kSector{10,42,4,4}; // X640..896,Z-2432..-2176 in5120m world.
constexpr GroundTileRect kDenseSector{80,36,2,2}; // Same footprint as the 64 m tile (40,18).

void Require(bool condition,const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
void String(std::ostream& out,const std::string& value) {
  out << '"';
  constexpr char hex[]="0123456789abcdef";
  for (unsigned char c:value) {
    if (c=='"'||c=='\\') out << '\\' << char(c);
    else if (c<32) out << "\\u00" << hex[c>>4] << hex[c&15];
    else out << char(c);
  }
  out << '"';
}
void Point(std::ostream& out,Point3 value) { out << '[' << value.x << ',' << value.y << ',' << value.z << ']'; }
void EndLine(std::ofstream& out) { out << "}\n"; out.flush(); Require(bool(out),"report write failed"); }
std::vector<std::uint8_t> Continuation() {
  std::vector<std::uint8_t> bytes; SLevelContinuationSummary summary;
  Require(RecoveredGameServices_CaptureLevelContinuation(&bytes,&summary)&&summary.ready,
      RecoveredGameServices_LastLevelContinuationError());
  return bytes;
}
struct ProcessMemory { std::uint64_t privateBytes=0,peakCommit=0,freeVA=0,largestFree=0; };
ProcessMemory MeasureMemory() {
  PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb=sizeof(counters);
  Require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters))!=FALSE,
      "process memory query failed");
  ProcessMemory result{counters.PrivateUsage,counters.PeakPagefileUsage,0,0};
  std::uintptr_t address=0; MEMORY_BASIC_INFORMATION region{};
  while (VirtualQuery(reinterpret_cast<const void*>(address),&region,sizeof(region))) {
    if (region.State==MEM_FREE) {
      result.freeVA+=region.RegionSize;
      result.largestFree=(std::max)(result.largestFree,std::uint64_t(region.RegionSize));
    }
    const auto next=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
    if (next<=address) break;
    address=next;
  }
  return result;
}
void MemoryGate(std::ofstream& out,const char* phase,const ProcessMemory& baseline,std::size_t transientPeak=0) {
  const auto memory=MeasureMemory();
  // Windows' lifetime peak can include an earlier bootstrap peak; subtracting
  // current pre-navigation private commit is conservative, never a reset peak.
  const auto delta=memory.peakCommit>baseline.privateBytes ? memory.peakCommit-baseline.privateBytes : 0;
  out << "{\"kind\":\"process_memory\",\"phase\":"; String(out,phase);
  out << ",\"private_bytes\":" << memory.privateBytes << ",\"lifetime_peak_commit_bytes\":" << memory.peakCommit
      << ",\"conservative_peak_delta_bytes\":" << delta << ",\"free_va_bytes\":" << memory.freeVA
      << ",\"largest_free_va_bytes\":" << memory.largestFree << ",\"tile_scratch_peak_bytes\":" << transientPeak;
  EndLine(out);
  Require(delta<=256*kMiB,"physics/navigation process peak exceeded Delivery256MiB growth gate");
  Require(memory.freeVA>=512*kMiB+transientPeak,"x86 virtual-address headroom below512MiB plus transient bake scratch");
}
struct Fixture {
  Point3 start,goal,wall;
  std::array<Point3,3> vertices;
  bool detour=false;
  const char* Name() const { return detour ? "wall_detour" : "approach"; }
};
Fixture FixedFixture(std::uint32_t profile) {
  if (profile==1001) return {{714.66666666666663,61.25,-2324.9047619047619},
      {714.66666666666663,61.25,-2331.9047619047619},
      {714.66666666666663,61.25,-2334.9047619047619},
      {{{708,71.25,-2334.9047619047619},{708,61.25,-2334.9047619047619},{728,61.25,-2334.9047619047619}}}};
  Require(profile==1002,"unexpected retail navigation profile");
  return {{793.95000000000005,61.25,-2375.5396825396824},
      {781.95000000000005,61.25,-2375.5396825396824},
      {776,61.25,-2375.5396825396824},
      {{{776,84.25,-2388.2380952380954},{776,61.25,-2350.1428571428573},{776,61.25,-2388.2380952380954}}}};
}
Fixture FixedDetour() {
  auto fixture=FixedFixture(1001);
  fixture.detour=true;
  fixture.goal={702,61.25,-2350};
  // The direct segment intersects the imported wall at this X, independently of Detour.
  const double t=(fixture.wall.z-fixture.start.z)/(fixture.goal.z-fixture.start.z);
  fixture.wall.x=fixture.start.x+t*(fixture.goal.x-fixture.start.x);
  Require(t>0&&t<1&&fixture.wall.x>708&&fixture.wall.x<728,"direct segment missed the fixed wall");
  return fixture;
}
std::size_t WallTriangle(const WorldDefinition& definition,const Fixture& fixture) {
  Require(!definition.scene.placements.empty(),"fixed wall placement absent");
  const auto& placement=definition.scene.placements[0];
  const auto& mesh=definition.scene.models.at(placement.model).mesh;
  // The source wall is identified by three world vertices in original winding.
  // Excluding unrelated clip-plane records can renumber its triangle.
  for (std::size_t i=0;i<mesh.triangles.size();++i) {
    const auto& t=mesh.triangles[i];
    const std::array<std::uint32_t,3> indices{t.a,t.b,t.c};
    if (std::equal(indices.begin(),indices.end(),fixture.vertices.begin(),[&](std::uint32_t index,Point3 expected) {
      const auto p=TransformPoint(placement,mesh.vertices.at(index));
      return std::abs(p.x-expected.x)<1e-8 && std::abs(p.y-expected.y)<1e-8 && std::abs(p.z-expected.z)<1e-8;
    })) return i;
  }
  throw std::runtime_error("fixed imported wall witness changed; fixture reselection is forbidden");
}
SpawnRequest Request(const BodyDefinition& body,Point3 foot) {
  SpawnRequest request; request.body=body;
  request.pose.position={foot.x,foot.y+body.dimensions.x+body.dimensions.y,foot.z};
  request.supportMinimumY=foot.y-.08; request.supportMaximumY=foot.y+.08;
  request.maximumSlopeRadians=body.character.slopeRadians; request.maximumSupportGap=.02;
  return request;
}
const char* Status(GroundPathStatus status) {
  switch(status) {
    case GroundPathStatus::Pending:return "Pending";
    case GroundPathStatus::Full:return "Full";
    case GroundPathStatus::Partial:return "Partial";
    default:return "Rejected";
  }
}
void Endpoint(std::ofstream& out,const char* profile,const Fixture& fixture,const char* role,Point3 requested,const GroundEndpoint& endpoint) {
  out << "{\"kind\":\"endpoint\",\"profile\":"; String(out,profile);
  out << ",\"route\":"; String(out,fixture.Name());
  out << ",\"role\":"; String(out,role); out << ",\"requested_support\":"; Point(out,requested);
  out << ",\"reason\":"; String(out,GroundReasonName(endpoint.reason));
  out << ",\"polygon\":"; String(out,std::to_string(endpoint.polygon));
  out << ",\"surface\":" << endpoint.surface << ",\"projected\":";
  if (endpoint.reason==GroundReason::None) Point(out,endpoint.point); else out << "null";
  EndLine(out);
}
GroundPathResult Query(std::ofstream& out,const LegacyMovementProfile& profile,const GroundNavMesh& mesh,
    const PhysicsWorld& world,const Fixture& fixture,unsigned repetition) {
  const auto start=ResolveGroundEndpoint(mesh,world,Request(profile.body,fixture.start));
  const auto goal=ResolveGroundEndpoint(mesh,world,Request(profile.body,fixture.goal));
  Endpoint(out,profile.name,fixture,"start",fixture.start,start); Endpoint(out,profile.name,fixture,"goal",fixture.goal,goal);
  Require(start.reason==GroundReason::None&&goal.reason==GroundReason::None,"fixed endpoint resolution failed");
  auto search=BeginGroundPath(mesh,start,goal);
  GroundPathResult result;
  for (unsigned call=0;call<257;++call) {
    const auto& current=AdvanceGroundPath(search,256);
    if (current.status!=GroundPathStatus::Pending) { result=current; break; }
  }
  out << "{\"kind\":\"path\",\"profile\":"; String(out,profile.name);
  out << ",\"route\":"; String(out,fixture.Name());
  out << ",\"repetition\":" << repetition << ",\"status\":"; String(out,Status(result.status));
  out << ",\"reason\":"; String(out,GroundReasonName(result.reason));
  out << ",\"native_details\":" << result.nativeDetails << ",\"expansions\":" << result.expansions
      << ",\"corridor\":[";
  for (std::size_t i=0;i<result.corridor.size();++i) {
    if (i) out << ',';
    String(out,std::to_string(result.corridor[i]));
  }
  out << "],\"corners\":[";
  for (std::size_t i=0;i<result.corners.size();++i) { if (i) out << ','; Point(out,result.corners[i]); }
  out << ']'; EndLine(out);
  Require(result.status==GroundPathStatus::Full&&result.reason==GroundReason::None&&result.nativeDetails==0,
      "fixed witnessed route was not Full; Partial is not an Unreachable proof");
  const auto occupied=ResolveGroundEndpoint(mesh,world,Request(profile.body,fixture.wall));
  Endpoint(out,profile.name,fixture,"known_wall",fixture.wall,occupied);
  Require(occupied.reason==GroundReason::Occupied,"known imported wall did not reject occupied endpoint");
  if (fixture.detour) Require(result.corners.size()>=3,"route through imported wall has no turn");
  const bool full=mesh.Report().fullWorldCoverage;
  const Point3 outside{full ? -1.0 : 632.0,fixture.start.y,fixture.start.z};
  const auto unknown=ResolveGroundEndpoint(mesh,world,Request(profile.body,outside));
  Endpoint(out,profile.name,fixture,"outside_sector",outside,unknown);
  Require(unknown.reason==(full ? GroundReason::OutOfBounds : GroundReason::UnknownCoverage),
      "wrong reason outside the baked area");
  return result;
}
void SamePath(const GroundPathResult& a,const GroundPathResult& b) {
  Require(a.status==b.status&&a.reason==b.reason&&a.nativeDetails==b.nativeDetails&&a.expansions==b.expansions&&
      a.corridor==b.corridor&&a.corners.size()==b.corners.size(),"identical bake/query changed path result");
  for (std::size_t i=0;i<a.corners.size();++i)
    Require(a.corners[i].x==b.corners[i].x&&a.corners[i].y==b.corners[i].y&&a.corners[i].z==b.corners[i].z,
        "identical bake/query changed corner coordinates");
}
std::vector<Point3> Follow(std::ostream& trace,const LegacyMovementProfile& profile,
    const GroundNavMesh& mesh,PhysicsWorld& world,const Fixture& fixture,unsigned repetition) {
  const auto checkpoint=world.Capture();
  const auto spawn=world.Spawn(Request(profile.body,fixture.start));
  Require(spawn.status==SpawnStatus::Created,"physical route start did not spawn");
  world.Tick();
  std::vector<Point3> positions;
  {
    GroundCharacterFollower follower(world,mesh,spawn.body);
    const GroundDestination destination{fixture.goal.x,fixture.goal.z,fixture.goal.y-.08,fixture.goal.y+.08};
    Require(follower.Begin(1,destination),"could not plan physical route from live character");
    BodyState state;
    Require(world.Read(spawn.body,state),"missing start state");
    bool crossedWallPlane=false;
    for (unsigned i=0;i<(fixture.detour ? 800u : 400u);++i) {
      const auto status=follower.Update();
      CharacterSupport support;
      Require(world.ReadCharacterSupport(spawn.body,support),"missing support sample");
      positions.push_back(state.pose.position);
      const double error=std::hypot(state.pose.position.x-fixture.goal.x,state.pose.position.z-fixture.goal.z);
      const auto velocity=state.linearVelocity;
      const double speed=std::hypot(std::hypot(velocity.x,velocity.z),velocity.y);
      trace << profile.name << ',' << repetition << ',' << world.TickNumber() << ',' << int(status) << ','
            << state.pose.position.x << ',' << state.pose.position.y << ',' << state.pose.position.z << ','
            << speed << ',' << error << ',' << support.surface << ',' << support.point.y << ',' << fixture.Name() << '\n';
      Require(trace.good()&&support.grounded&&std::abs(support.point.y-fixture.start.y)<.08,
          "character lost the witnessed floor on the fixed approach");
      if (status==FollowStatus::Arrived) {
        Require(error<=.5*profile.body.dimensions.x&&speed<=.05*profile.body.character.speed,
            "arrival outside position or speed tolerance");
        Require(!fixture.detour||crossedWallPlane,"route ended without passing an end of the wall");
        std::cout << "physical route PASS profile=" << profile.name << " route=" << fixture.Name() << " ticks=" << i
                  << " goal_error_m=" << error << " speed_m_s=" << speed << '\n';
        break;
      }
      Require(status==FollowStatus::Planning||status==FollowStatus::Moving,"physical route terminated before arrival");
      world.Tick();
      const auto previous=state.pose.position;
      Require(world.Read(spawn.body,state),"moving character disappeared");
      const auto current=state.pose.position;
      if (fixture.detour && previous.z>fixture.wall.z && current.z<=fixture.wall.z) {
        const double t=(fixture.wall.z-previous.z)/(current.z-previous.z);
        const double x=previous.x+t*(current.x-previous.x);
        const double radius=profile.body.dimensions.x;
        Require(x+radius<=708+.002||x-radius>=728-.002,"physical capsule cut through the imported wall");
        crossedWallPlane=true;
      }
      const auto delta=std::hypot(std::hypot(previous.x-state.pose.position.x,previous.z-state.pose.position.z),
                                  previous.y-state.pose.position.y);
      Require(delta<=profile.body.character.speed*PhysicsWorld::TickSeconds+.002,"unexplained single-tick displacement");
    }
    Require(follower.Status()==FollowStatus::Arrived,"physical route exceeded tick budget");
  }
  Require(world.Restore(checkpoint)&&world.SamePhysicalState(checkpoint),"physical route rollback failed");
  return positions;
}
void EmptyNavigation() {
  const auto memory=ReadGroundNavigationMemory();
  Require(memory.scratchBytes==0&&memory.residentBytes==0&&memory.queryBytes==0&&memory.trackedAllocations==0,
      "navigation allocations remained after mesh/search destruction");
}
} // namespace

int main(int argc,char** argv) {
  const bool full=argc==5&&std::string(argv[4])=="--full";
  const bool dense=argc==4&&std::string(argv[3])=="--dense";
  const bool follow=(argc==4&&!dense)||full;
  if (argc!=3&&!dense&&!follow) { std::cerr << "expected Level.03N directory, output JSONL [--dense | physical route CSV [--full]]\n"; return 1; }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); RecoveredModRuntime_Release(); } } lifetime;
  std::ofstream out;
  try {
    static_assert(sizeof(void*)==4,"retail sector admission must exercise Win32 memory limits");
    const auto directory=std::filesystem::absolute(argv[1]);
    const auto output=std::filesystem::absolute(argv[2]); // ZAV_InitLevel changes cwd.
    std::ofstream physicalTrace;
    if (follow) {
      const auto csv=std::filesystem::absolute(argv[3]).lexically_normal();
      Require(csv!=output.lexically_normal(),"trace and report must have distinct paths");
      std::filesystem::create_directories(csv.parent_path());
      physicalTrace.open(csv);
      Require(physicalTrace.good(),"cannot open physical route trace");
      physicalTrace << std::setprecision(17) << "profile,repetition,tick,status,x,y,z,speed,goal_error,surface,support_y,route\n";
    }
    Require(directory.filename()=="Level.03N","only the fixed Level.03N sector is admitted");
    if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
    out.open(output,std::ios::trunc); Require(bool(out),"cannot open JSONL report");
    out << std::setprecision(17); std::cout << std::setprecision(17);
    RecoveredGameServices_UseRuntime();
    Require(ZAV_InitGraph(nullptr)&&ZAV_InitLevel(directory.string().c_str()),"Level initialization failed");
    PIN_InitEverything(); SUA_InitEverything(); ZAV_BeginLoop();
    Require(RecoveredGameServices_IsReady()&&g_super.m_context,"runtime services not ready");
    const auto before=Continuation();
    const auto baseline=MeasureMemory();
    const auto sources=BuildLegacyUnitProfiles(*g_super.m_context);
    struct Choice { LegacyMovementProfile profile; const LegacyUnitProfile* source; };
    std::vector<Choice> choices; std::set<std::uint32_t> selected;
    for (const auto& source:sources) {
      if (source.attribute!="peop.attr.man_hc" && source.attribute!="peop.attr.war_t05") continue;
      const auto profile=SelectLegacyMovementProfile(source,70000+selected.size());
      if (profile&&selected.insert(profile->body.profile).second) choices.push_back({*profile,&source});
    }
    Require(choices.size()==2&&selected.count(1001)&&selected.count(1002),"both exact source capsule profiles are required");
    auto& scene=*RecoveredDrawableScene_Get(); LegacyAnimatedGeometry animation(scene);
    auto exported=ExportLegacyAnimatedWorld(scene,animation,Session::m_viewTime,LegacyFlagSheetPolicy::DecorativeNonColliding);
    auto definition=std::make_shared<WorldDefinition>();
    definition->scene=std::move(exported.scene); definition->boxSurfaces=std::move(exported.boxSurfaces);
    definition->terrain=LoadLegacyTerrain(directory/"1.sce",directory/"covh7.spr");
    const auto& terrain=definition->terrain;
    Require(terrain.width==512&&terrain.height==512&&terrain.cellSize==10&&terrain.heightRatio==.125,
        "fixed sector requires the proved5120m Level.03N terrain");
    definition->identity=directory.string()+"/fixed-navigation-sector-authored-start";
    definition->bounds={{0,-4096,-5120},{5120,4096,0}};
    Require(definition->boxSurfaces.empty()&&std::none_of(definition->scene.placements.begin(),definition->scene.placements.end(),
        [](const auto& placement) { return placement.kinematic; }),"dynamic geometry requires a separate navigation gate");
    std::uint64_t sharedTriangles=0,placedTriangles=0;
    for (const auto& model:definition->scene.models) sharedTriangles+=model.mesh.triangles.size();
    for (const auto& placement:definition->scene.placements)
      placedTriangles+=definition->scene.models.at(placement.model).mesh.triangles.size();
    // Collision polygons only. The trailing convex-clip plane records are not mesh faces.
    Require(definition->scene.models.size()==115&&definition->scene.placements.size()==6527&&sharedTriangles==12899,
        "fixed source scene geometry inventory changed: models="+std::to_string(definition->scene.models.size())+
        " placements="+std::to_string(definition->scene.placements.size())+" shared triangles="+std::to_string(sharedTriangles));
    out << "{\"kind\":\"world\",\"directory\":"; String(out,directory.string());
    out << ",\"identity\":"; String(out,definition->identity);
    const GroundTileRect rect=full ? GroundTileRect{0,0,80,80} : (dense ? kDenseSector : kSector);
    out << ",\"tile_rect\":[" << rect.x << ',' << rect.z << ',' << rect.width << ',' << rect.height << "],\"terrain_triangles\":524288"
        << ",\"shared_model_triangles\":" << sharedTriangles << ",\"instanced_scene_triangles\":" << placedTriangles
        << ",\"models\":" << definition->scene.models.size() << ",\"placements\":" << definition->scene.placements.size()
        << ",\"world_time\":" << Session::m_viewTime
        << ",\"fixture_reselection\":false,\"full_world_bake\":" << (full?"true":"false")
        << ",\"physical_follower\":" << (follow?"true":"false");
    EndLine(out);
    PhysicsWorld physics(definition);
    MemoryGate(out,"world_created",baseline);
    for (const auto& choice:choices) {
      const auto& profile=choice.profile; const auto& source=*choice.source;
      const auto fixture=FixedFixture(profile.body.profile);
      const std::array<Fixture,2> routes{fixture,FixedDetour()};
      if (!dense) WallTriangle(*definition,routes[1]);
      GroundBakeSettings settings; settings.cellSize=profile.body.profile==1002 ? .25 : .125;
      if (dense) settings.tileSize=32;
      settings.maximumTiles=rect.width*rect.height;
      out << "{\"kind\":\"profile\",\"name\":"; String(out,profile.name);
      out << ",\"attribute\":"; String(out,source.attribute); out << ",\"model\":"; String(out,source.model);
      out << ",\"source_name\":"; String(out,source.key.name); out << ",\"source_occurrence\":" << source.key.occurrence;
      out << ",\"source_fingerprint_u64\":"; String(out,std::to_string(source.bounds.vertexFingerprint));
      out << ",\"not_created\":" << source.notCreated << ",\"source_origin\":"; Point(out,source.modelOrigin);
      out << ",\"source_forward\":"; Point(out,source.forward); out << ",\"model_com\":"; Point(out,profile.modelCOM);
      out << ",\"capsule_dimensions\":"; Point(out,profile.body.dimensions);
      out << ",\"mass\":" << profile.body.mass << ",\"speed\":" << profile.body.character.speed
          << ",\"acceleration\":" << profile.body.character.acceleration << ",\"slope_rad\":" << profile.body.character.slopeRadians
          << ",\"step_up\":" << profile.body.character.stepUp << ",\"step_down\":" << profile.body.character.stepDown
          << ",\"cell_size\":" << settings.cellSize << ",\"cell_height\":" << settings.cellHeight
          << ",\"maximum_polygons_per_tile\":" << settings.maximumPolygonsPerTile
          << ",\"tile_size\":" << settings.tileSize << ",\"physical_padding\":0.001";
      if (!dense) out << ",\"wall_placement\":0,\"wall_triangle\":" << WallTriangle(*definition,fixture);
      EndLine(out);
      std::uint64_t firstHash=0;
      std::array<GroundPathResult,2> firstPaths;
      std::array<std::vector<Point3>,2> firstRuns;
      const unsigned bakes=full ? 1 : 2;
      for (unsigned repetition=0;repetition<bakes;++repetition) {
        {
          const auto progress=[&](const GroundBakeReport& soFar) {
            if (!full) return;
            out << "{\"kind\":\"progress\",\"profile\":"; String(out,profile.name);
            out << ",\"completed_tiles\":" << soFar.tiles << ",\"polygons\":" << soFar.polygons
                << ",\"resident_bytes\":" << soFar.residentBytes << ",\"elapsed_ms\":" << soFar.milliseconds;
            EndLine(out);
          };
          const auto mesh=BakeGroundNavigation(definition,profile.body,rect,settings,progress);
          const auto& report=mesh.Report();
          Require(report.fullWorldCoverage==full&&report.tiles==settings.maximumTiles&&report.sourceTriangles==placedTriangles+524288,
              "bake scope/source count changed");
          out << "{\"kind\":\"bake\",\"profile\":"; String(out,profile.name);
          out << ",\"repetition\":" << repetition << ",\"content_hash_u64\":"; String(out,std::to_string(report.contentHash));
          out << ",\"tiles\":" << report.tiles << ",\"empty_tiles\":" << report.emptyTiles << ",\"polygons\":" << report.polygons
              << ",\"native_reference_bytes\":" << report.nativeReferenceBytes << ",\"process_pointer_bytes\":" << sizeof(void*)
              << ",\"maximum_tile_polygons\":" << report.maximumTilePolygons << ",\"columns\":" << report.columns
              << ",\"triangle_visits\":" << report.triangleVisits << ",\"rasterized_triangle_visits\":" << report.rasterizedTriangles
              << ",\"walkable_before_ledges\":" << report.walkableBeforeLedges << ",\"ledge_filtered\":" << report.ledgeFilteredSpans
              << ",\"radius_cells\":" << report.radiusCells << ",\"height_cells\":" << report.heightCells
              << ",\"climb_cells\":" << report.climbCells << ",\"border_cells\":" << report.borderCells
              << ",\"scratch_peak_bytes\":" << report.scratchPeakBytes << ",\"resident_bytes\":" << report.residentBytes
              << ",\"build_ms\":" << report.milliseconds;
          EndLine(out);
          MemoryGate(out,"sector_baked",baseline,report.scratchPeakBytes);
          if (!repetition) firstHash=report.contentHash;
          else Require(report.contentHash==firstHash,"sector rebake changed the tile data");
          if (dense) {
            Require(report.emptyTiles==0&&report.polygons>0,"dense sector lost geometry");
          } else {
            for (std::size_t i=0;i<routes.size();++i) {
              auto path=Query(out,profile,mesh,physics,routes[i],repetition);
              if (full) SamePath(path,Query(out,profile,mesh,physics,routes[i],1));
              if (!repetition) firstPaths[i]=std::move(path);
              else SamePath(firstPaths[i],path);
              if (follow) {
                auto run=Follow(physicalTrace,profile,mesh,physics,routes[i],repetition);
                auto& firstRun=firstRuns[i];
                if (!repetition) firstRun=std::move(run);
                else Require(firstRun.size()==run.size()&&std::equal(firstRun.begin(),firstRun.end(),run.begin(),
                    [](Point3 a,Point3 b){return a.x==b.x&&a.y==b.y&&a.z==b.z;}),"physical trajectory replay diverged");
              }
            }
          }
          std::cout << (dense ? "dense-bake" : "sector-query") << " PASS profile=" << profile.name << " repetition=" << repetition
              << " polygons=" << report.polygons << " rasterized=" << report.rasterizedTriangles
              << " scratch_peak=" << report.scratchPeakBytes << " build_ms=" << report.milliseconds << '\n';
        }
        EmptyNavigation();
      }
    }
    Require(physics.UnitCount()==0&&physics.TickNumber()==0,"read-only navigation consumer mutated physics simulation");
    Require(before==Continuation(),"navigation changed live campaign continuation");
    MemoryGate(out,"completed",baseline);
    out << "{\"kind\":\"result\",\"pass\":true,\"profiles\":2,\"legacy_continuation\":\"unchanged\",\"scope\":";
    String(out,full ? "full_level" : (dense ? "dense_sector_bake" : "fixed_sector"));
    out << ",\"physical_follower\":" << (follow?"true":"false"); EndLine(out);
    std::cout << "retail-ground-navigation PASS profiles=2 live_state=unchanged report=" << std::quoted(output.string()) << '\n';
    return 0;
  } catch (const std::exception& error) {
    if (out) {
      out << "{\"kind\":\"result\",\"pass\":false,\"error\":"; String(out,error.what());
      if (const auto* navigation=dynamic_cast<const GroundNavigationError*>(&error)) {
        out << ",\"reason\":"; String(out,GroundReasonName(navigation->Reason()));
      }
      out << "}\n"; out.flush();
    }
    std::cerr << "retail-ground-navigation FAIL " << error.what() << '\n'; return 1;
  }
}
