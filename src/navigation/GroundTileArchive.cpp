#include "GroundTileArchive.h"
#include "PhysicsFingerprint.h"
#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <fstream>

namespace rr2nw::navigation {
namespace {
using namespace physics;
constexpr std::uint64_t offset=14695981039346656037ull;
constexpr unsigned maxTileBytes=8*1024*1024;

void Hash(std::uint64_t& h,const void* p,std::size_t n) {
  const auto* bytes=static_cast<const unsigned char*>(p);
  for (std::size_t i=0;i<n;++i) { h^=bytes[i]; h*=1099511628211ull; }
}
// Header is fixed-width and zero-initialized; native payloads are specific
// to our pinned little-endian Detour build with 64-bit polygon references.
struct Header {
  std::uint64_t magic,world,profile,checksum;
  std::uint32_t x,z,bytes,version;
};
constexpr std::uint64_t magic=0x31454c4954574e52ull;
static_assert(sizeof(Header)==48);
std::uint64_t Checksum(const unsigned char* p,std::size_t size) {
  auto h=offset; Hash(h,p,size); return h;
}

// Detour accepts a native blob and fixes up pointers in place. Check all
// offsets and indices that can be reached by addTile or the ground queries.
struct Sections {
  const unsigned char* p;
  std::size_t remaining;
  template<class T> const T* Take(std::size_t count) {
    if (count>remaining/sizeof(T)) return nullptr;
    const auto bytes=(count*sizeof(T)+3)&~std::size_t(3);
    if (bytes>remaining) return nullptr;
    const auto* start=reinterpret_cast<const T*>(p);
    p+=bytes; remaining-=bytes; return start;
  }
};
bool Valid(const unsigned char* data,int size,GroundTileArchive::Tile tile,unsigned& polygons) {
  Sections parts{data,std::size_t(size)};
  const auto* h=parts.Take<dtMeshHeader>(1);
  if (!h || h->magic!=DT_NAVMESH_MAGIC || h->version!=DT_NAVMESH_VERSION ||
      h->x!=int(tile.x) || h->y!=int(tile.z) || h->layer!=0 || h->offMeshConCount!=0 ||
      h->polyCount<=0 || unsigned(h->polyCount)>tile.polygonLimit || h->offMeshBase!=h->polyCount ||
      h->vertCount<3 || h->vertCount>=65535 || h->detailMeshCount!=h->polyCount ||
      h->maxLinkCount<=0 || h->detailVertCount<0 || h->detailTriCount<=0 ||
      h->bvNodeCount!=2*h->polyCount || !(h->bvQuantFactor>0) || !std::isfinite(h->bvQuantFactor)) return false;
  for (int axis=0;axis<3;++axis)
    if (!std::isfinite(h->bmin[axis]) || !std::isfinite(h->bmax[axis]) || h->bmin[axis]>h->bmax[axis]) return false;
  if (!std::isfinite(h->walkableRadius) || !std::isfinite(h->walkableClimb) || !std::isfinite(h->walkableHeight))
    return false;
  const auto* v=parts.Take<float[3]>(h->vertCount);
  const auto* p=parts.Take<dtPoly>(h->polyCount);
  if (!parts.Take<dtLink>(h->maxLinkCount)) return false;
  const auto* d=parts.Take<dtPolyDetail>(h->detailMeshCount);
  const auto* dv=parts.Take<float[3]>(h->detailVertCount);
  const auto* triangles=parts.Take<unsigned char[4]>(h->detailTriCount);
  const auto* nodes=parts.Take<dtBVNode>(h->bvNodeCount);
  if (!v || !p || !d || !dv || !triangles || !nodes || parts.remaining) return false;
  const auto finite=[](const float (&point)[3]) {
    return std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]);
  };
  for (int i=0;i<h->vertCount;++i) if (!finite(v[i])) return false;
  for (int i=0;i<h->detailVertCount;++i) if (!finite(dv[i])) return false;
  unsigned edgeCount=0,portals=0;
  for (int i=0;i<h->polyCount;++i) {
    const auto& poly=p[i]; const auto& detail=d[i];
    if (poly.getType()!=DT_POLYTYPE_GROUND || poly.vertCount<3 || poly.vertCount>DT_VERTS_PER_POLYGON ||
        detail.vertBase>unsigned(h->detailVertCount) || detail.vertCount>unsigned(h->detailVertCount)-detail.vertBase ||
        detail.triBase>unsigned(h->detailTriCount) || detail.triCount>unsigned(h->detailTriCount)-detail.triBase) return false;
    for (int j=0;j<poly.vertCount;++j) {
      if (poly.verts[j]>=h->vertCount) return false;
      const auto side=poly.neis[j];
      if (side&DT_EXT_LINK) {
        if ((side&~DT_EXT_LINK)>6 || (side&1)) return false;
        ++portals;
      } else if (side>h->polyCount) return false;
    }
    edgeCount+=poly.vertCount;
    for (unsigned j=0;j<detail.triCount;++j) for (int k=0;k<3;++k)
      if (triangles[detail.triBase+j][k]>=poly.vertCount+detail.vertCount) return false;
  }
  if (unsigned(h->maxLinkCount)!=edgeCount+2*portals) return false;
  for (int i=0;i<h->bvNodeCount;++i)
    if (nodes[i].i>=h->polyCount || nodes[i].i<i-h->bvNodeCount) return false;
  polygons=unsigned(h->polyCount);
  return true;
}
}

std::filesystem::path GroundTileArchive::UserDirectory() {
#ifdef _WIN32
  if (const auto* directory=_wgetenv(L"RR2NW_NAV_CACHE")) return directory;
  if (const auto* base=_wgetenv(L"LOCALAPPDATA")) return std::filesystem::path(base)/"RR2NW"/"navigation";
#else
  if (const auto* directory=std::getenv("RR2NW_NAV_CACHE")) return directory;
#endif
  return {};
}
GroundTileArchive::GroundTileArchive(std::shared_ptr<const WorldDefinition> definition,std::filesystem::path directory,
    FileSource packaged):definition_(std::move(definition)),packaged_(std::move(packaged)) {
  if (!definition_ || (directory.empty() && !packaged_)) return;
  signature_=GroundGeometryFingerprint(*definition_);
  if (directory.empty()) return;
  std::error_code ec;
  directory_=std::filesystem::absolute(directory,ec);
  if (ec) { directory_.clear(); return; }
  directory_/="v1-"+std::to_string(signature_);
  std::filesystem::create_directories(directory_,ec);
  if (ec) directory_.clear();
}
bool GroundTileArchive::For(const std::shared_ptr<const WorldDefinition>& definition) const {
  return definition_ && definition_==definition && (packaged_ || !directory_.empty());
}
std::filesystem::path GroundTileArchive::Path(Tile tile) const {
  return directory_/(std::to_string(tile.profile)+"-"+std::to_string(tile.x)+"-"+std::to_string(tile.z)+".nav");
}
bool GroundTileArchive::Read(Tile tile,unsigned char*& data,int& bytes,unsigned& polygons,bool* bundled) const {
  data=nullptr; bytes=0; polygons=0;
  if (bundled) *bundled=false;
  const auto path=Path(tile);
  if (!directory_.empty() && ReadFile(path,tile,data,bytes,polygons)) return true;
  if (!packaged_) return false;
  const auto source=packaged_(path.filename());
  if (source.empty() || !ReadFile(source,tile,data,bytes,polygons)) return false;
  if (bundled) *bundled=true;
  return true;
}
bool GroundTileArchive::ReadFile(const std::filesystem::path& path,Tile tile,
    unsigned char*& data,int& bytes,unsigned& polygons) const {
  std::ifstream in(path,std::ios::binary|std::ios::ate);
  if (!in) return false;
  const auto length=in.tellg();
  in.seekg(0);
  Header h{};
  if (!in.read(reinterpret_cast<char*>(&h),sizeof(h)) || h.magic!=magic || h.version!=DT_NAVMESH_VERSION ||
      h.world!=signature_ || h.profile!=tile.profile || h.x!=tile.x || h.z!=tile.z ||
      h.bytes>maxTileBytes || length!=std::streamoff(sizeof(h)+h.bytes)) return false;
  if (!h.bytes) return h.checksum==offset;
  auto* p=static_cast<unsigned char*>(dtAlloc(h.bytes,DT_ALLOC_PERM));
  if (!p) return false;
  if (!in.read(reinterpret_cast<char*>(p),h.bytes) || Checksum(p,h.bytes)!=h.checksum ||
      !Valid(p,int(h.bytes),tile,polygons)) { dtFree(p); return false; }
  data=p; bytes=int(h.bytes); return true;
}
bool GroundTileArchive::ReadTraffic(Tile tile,const unsigned char* areas,std::size_t spans,
    unsigned char*& data,int& bytes,unsigned& polygons) const {
  if (!spans || spans>trafficTileLimit) return false;
  const std::lock_guard<std::mutex> lock(trafficLock_);
  for (const auto& entry:traffic_) {
    const auto& key=entry.key;
    if (key.x!=tile.x || key.z!=tile.z || key.profile!=tile.profile || key.polygonLimit!=tile.polygonLimit ||
        entry.areas.size()!=spans || std::memcmp(areas,entry.areas.data(),spans)!=0) continue;
    // Detour patches links in place. Each mesh owns an independent copy.
    bytes=int(entry.data.size());
    polygons=entry.polygons;
    data=nullptr;
    if (bytes) {
      data=static_cast<unsigned char*>(dtAlloc(bytes,DT_ALLOC_PERM));
      if (!data) return false;
      std::memcpy(data,entry.data.data(),bytes);
    }
    return true;
  }
  return false;
}
void GroundTileArchive::WriteTraffic(Tile tile,std::vector<unsigned char> areas,const unsigned char* data,
    int bytes,unsigned polygons) const {
  if (areas.empty() || bytes<0 || std::size_t(bytes)>trafficTileLimit ||
      areas.size()>trafficTileLimit-std::size_t(bytes)) return;
  TrafficTile entry{tile,std::move(areas),{},polygons};
  try {
    if (bytes) entry.data.assign(data,data+bytes);
  } catch (const std::bad_alloc&) { return; }
  const std::lock_guard<std::mutex> lock(trafficLock_);
  traffic_[nextTraffic_]=std::move(entry);
  nextTraffic_=(nextTraffic_+1)%traffic_.size();
}
void GroundTileArchive::Write(Tile tile,const unsigned char* data,int bytes) const {
  if (directory_.empty() || bytes<0 || unsigned(bytes)>maxTileBytes) return;
  const auto target=Path(tile);
  // Claim a unique temporary directory atomically, including when two game
  // processes cook the same tile. Readers only ever open the renamed file.
  static std::atomic<std::uint64_t> serial{0};
  const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
  const auto stage=directory_/("tmp-"+std::to_string(clock)+"-"+std::to_string(++serial));
  std::error_code ec;
  if (!std::filesystem::create_directory(stage,ec)) return;
  const auto temp=stage/"tile";
  std::ofstream out(temp,std::ios::binary);
  const Header h{magic,signature_,tile.profile,Checksum(data,bytes),tile.x,tile.z,unsigned(bytes),DT_NAVMESH_VERSION};
  out.write(reinterpret_cast<const char*>(&h),sizeof(h));
  if (bytes) out.write(reinterpret_cast<const char*>(data),bytes);
  out.close();
  if (out) std::filesystem::rename(temp,target,ec);
  std::filesystem::remove(temp,ec);
  std::filesystem::remove(stage,ec);
}
}
