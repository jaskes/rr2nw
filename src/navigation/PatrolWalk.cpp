#include "PatrolWalk.h"
#include "PhysicsArchiveIO.h"
#include "PhysicsFingerprint.h"
#include "TerrainRoute.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr std::uint32_t format=0x314b4c57; // WLK1
constexpr unsigned maxEntries=1024,maxTiles=256;

std::uint64_t LegKey(const BodyDefinition& body,const PatrolWalks::Leg& leg,SurfaceId layer,
    const GroundBakeSettings& grid) {
  archive::Writer out;
  out(BodyProfileFingerprint(body),leg.from,leg.to,leg.modelCOM,leg.soleY,leg.radius,leg.terrainOnly,
      layer,grid.cellSize,grid.cellHeight,grid.tileSize,grid.maximumTiles);
  return archive::Checksum(out.bytes,out.bytes.size());
}
}

PatrolWalks PatrolWalks::Load(const std::filesystem::path& path,std::uint64_t geometry) {
  PatrolWalks result;
  result.geometry_=geometry;
  if (path.empty()) return result;
  std::ifstream file(path,std::ios::binary|std::ios::ate);
  const auto length=file.tellg();
  if (length<24 || length>3*1024*1024) return result;
  std::vector<std::uint8_t> data(static_cast<std::size_t>(length));
  if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()),data.size())) return result;
  try {
    auto in=archive::Reader::Open(data);
    archive::Expect(in.Scalar<std::uint32_t>()==format && in.Scalar<std::uint64_t>()==geometry);
    for (auto n=in.Count(maxEntries);n;--n) {
      const auto key=in.Scalar<std::uint64_t>();
      auto [it,added]=result.entries_.try_emplace(key);
      archive::Expect(added);
      auto& entry=it->second;
      in(entry.start,entry.tileSize);
      const auto count=in.Count(maxTiles);
      archive::Expect(count && entry.tileSize>0 && entry.tileSize<=128);
      entry.tiles.resize(count);
      for (unsigned i=0;i<count;++i) {
        auto& p=entry.tiles[i];
        in(p.x,p.z);
        archive::Expect(!i || entry.tiles[i-1]<p);
      }
    }
    archive::Expect(in.pos==in.end);
  } catch (const archive::BadArchive&) { result.entries_.clear(); }
  return result;
}

std::vector<std::uint8_t> PatrolWalks::Encode() const {
  // A lap completed using the ordinary fallback does not validate the hint.
  if (rejected_) throw std::runtime_error("walking patrol rejected its proposed coverage");
  archive::Writer out;
  out(format,geometry_);
  out.Count(entries_.size());
  for (const auto& [key,entry]:entries_) {
    out(key,entry.start,entry.tileSize);
    out.Count(entry.tiles.size());
    for (const auto p:entry.tiles) out(p.x,p.z);
  }
  return out.Seal();
}

std::optional<GroundTileRect> PatrolWalks::Select(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const Leg& leg,Point3 start,Point3 goal,GroundBakeSettings& grid) {
  if (!Active() || body.motion!=MotionKind::Character || body.swim.enabled || !grid.obstacles.empty()) return {};
  CharacterSupport support;
  if (!world.ReadCharacterSupport(handle,support) || !support.grounded || !world.IsTerrainSurface(support.surface))
    return {};
  const auto key=LegKey(body,leg,support.surface,grid);
  auto it=entries_.find(key);
  if (it==entries_.end()) {
    // The isolated lab is the only caller of BeginCook. Test a candidate
    // on the same three complete laps used to record a regular patrol.
    if (!cooking_ || world.UnitCount()!=1 || entries_.size()>=maxEntries) return {};
    auto candidate=grid;
    if (!SelectTerrainCorridor(*world.Definition(),body,start,goal,candidate,false,&world) ||
        candidate.selectedTiles.size()>maxTiles) return {};
    it=entries_.emplace(key,Entry{start,candidate.tileSize,std::move(candidate.selectedTiles)}).first;
  }
  const auto& entry=it->second;
  const auto size=entry.tileSize;
  if (entry.tiles.size()>grid.maximumTiles || (size!=256*grid.cellSize && size!=512*grid.cellSize) ||
      std::hypot(start.x-entry.start.x,start.z-entry.start.z)>leg.radius ||
      std::abs(start.y-entry.start.y)>body.character.stepUp) return {};
  const auto& bounds=world.WorldBounds();
  const auto& lo=bounds.minimum;
  const auto& hi=bounds.maximum;
  const auto covered=[&](Point3 point) {
    if (!(point.x>=lo.x && point.z>=lo.z && point.x<hi.x && point.z<hi.z)) return false;
    const GroundTileIndex tile{unsigned((point.x-lo.x)/size),unsigned((point.z-lo.z)/size)};
    return std::binary_search(entry.tiles.begin(),entry.tiles.end(),tile);
  };
  if (!covered(start) || !covered(goal)) return {};
  auto left=entry.tiles.front().x,right=left;
  for (const auto& tile:entry.tiles) {
    if (lo.x+tile.x*size>=hi.x || lo.z+tile.z*size>=hi.z) return {};
    left=std::min(left,tile.x);
    right=std::max(right,tile.x);
  }
  const auto top=entry.tiles.front().z;
  grid.tileSize=size;
  grid.selectedTiles=entry.tiles;
  return GroundTileRect{left,top,right-left+1,entry.tiles.back().z-top+1};
}
}
