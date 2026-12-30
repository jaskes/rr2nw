#include "TerrainRoute.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <set>

namespace rr2nw::navigation {
using physics::Point3;

namespace {
// A shorter crossing can keep useful side streets from the original
// sparse request without increasing its share of the global bake queue.
// Only the cook does this. Take one edge-connected ring, nearest the
// approaches first, and keep any wider crossing intact.
void IncludeApproachTiles(const GroundBakeSettings& grid,GroundTileRect bounds,double size,
    GroundTileIndex start,GroundTileIndex goal,std::set<GroundTileIndex>& selected) {
  const auto limit=std::min<std::size_t>(grid.maximumTiles,grid.selectedTiles.size());
  if (selected.size()>=limit || !(grid.tileSize>0 && grid.tileSize<=size)) return;
  const double ratio=grid.tileSize/size;
  std::set<std::pair<unsigned,GroundTileIndex>> neighbors;
  for (const auto fine:grid.selectedTiles) {
    const GroundTileIndex tile{unsigned(fine.x*ratio),unsigned(fine.z*ratio)};
    const auto x=tile.x,z=tile.z;
    if (x>=bounds.width || z>=bounds.height || selected.count(tile)) continue;
    if (!(x && selected.count({x-1,z})) && !selected.count({x+1,z}) &&
        !(z && selected.count({x,z-1})) && !selected.count({x,z+1})) continue;
    const auto distance=[&](GroundTileIndex p) {
      return (std::max(x,p.x)-std::min(x,p.x))+(std::max(z,p.z)-std::min(z,p.z));
    };
    neighbors.emplace(std::min(distance(start),distance(goal)),tile);
  }
  for (const auto& item:neighbors) {
    selected.insert(item.second);
    if (selected.size()==limit) break;
  }
}

std::vector<Point3> Guide(const physics::LegacyTerrain& land,Point3 from,Point3 to,
    double slopeRadians,double maximumAxisGrade,std::optional<double> swimmingHeight,
    const physics::PhysicsWorld* crossings) {
  double unused;
  if (!std::isfinite(slopeRadians) || slopeRadians<0 || slopeRadians>=1.5707963267948966 ||
      !std::isfinite(maximumAxisGrade) || maximumAxisGrade<0 || (swimmingHeight && !std::isfinite(*swimmingHeight)) ||
      !physics::SampleTerrainHeight(land,from.x,from.z,unused) ||
      !physics::SampleTerrainHeight(land,to.x,to.z,unused)) return {};
  const int width=int(land.width),height=int(land.height);
  // Each original square has a diagonal from (0,0) to (1,1), in
  // height-map coordinates. Consecutive faces must share a whole edge.
  const auto faceAt=[&](Point3 p) {
    const double x=p.x/land.cellSize,row=-p.z/land.cellSize;
    const int i=std::min(int(x),width-1),j=std::min(int(row),height-1);
    return 2*(j*width+i)+int(row-j>x-i);
  };
  const auto centre=[&](int face) -> Point3 {
    const int cell=face/2;
    const double u=(face%2 ? 1. : 2.)/3.;
    return {(cell%width+u)*land.cellSize,0.,-(cell/width+1.-u)*land.cellSize};
  };
  const auto elevation=[&](int x,int row) {
    const double y=land.samples[(row%height)*width+x%width]*land.cellSize*land.heightRatio;
    return swimmingHeight ? std::max(y,*swimmingHeight) : y;
  };
  const double rise=land.cellSize*std::tan(slopeRadians);
  const double axisRise=land.cellSize*maximumAxisGrade;
  // Only the offline cook samples static walking surfaces. A face over
  // water can suggest where to build tiles, never a connection in Detour.
  const int count=2*width*height;
  struct Support { double height=0; bool sampled=false,deck=false,usable=false; };
  std::vector<Support> supports(crossings ? count : 0);
  std::set<physics::SurfaceId> fixed;
  double water=0;
  if (crossings) {
    const auto& scene=crossings->Definition()->scene;
    water=*scene.waterHeight;
    for (std::size_t i=0;i<scene.placements.size();++i) {
      if (scene.placements[i].kinematic) continue;
      if (const auto surface=crossings->SurfaceForPlacement(i)) fixed.insert(surface);
    }
  }
  const auto passable=[&](int face) {
    const int cell=face/2,x=cell%width,row=cell/width;
    const double corner=face%2 ? elevation(x,row+1) : elevation(x+1,row);
    const double low=elevation(x,row),high=elevation(x+1,row+1);
    const double a=corner-low,b=high-corner;
    const bool gentle=std::max(std::abs(a),std::abs(b))<=axisRise && a*a+b*b<=rise*rise;
    if (!crossings) return gentle;
    auto& s=supports[face];
    if (s.sampled) return s.usable;
    s.sampled=true;
    const auto p=centre(face);
    physics::SurfaceId surface{};
    if (crossings->SampleWalkingFloor(p.x,p.z,water-physics::PhysicsWorld::ContactSkin,
        crossings->WorldBounds().maximum.y,slopeRadians,s.height,&surface) &&
        fixed.count(surface)) {
      s.deck=true;
      s.usable=true;
    } else {
      s.height=(low+high+corner)/3;
      s.usable=gentle && !physics::PhysicsWorld::FloorIsSubmerged(std::min({low,high,corner}),water);
    }
    return s.usable;
  };
  const int start=faceAt(from),goal=faceAt(to);
  if (!passable(start) || !passable(goal)) return {};
  const auto destination=centre(goal);
  struct Entry { double estimate,distance; int face; };
  const auto later=[](const Entry& a,const Entry& b) {
    return a.estimate!=b.estimate ? a.estimate>b.estimate : a.face>b.face;
  };
  std::priority_queue<Entry,std::vector<Entry>,decltype(later)> pending(later);
  std::vector<double> distance(count,std::numeric_limits<double>::infinity());
  std::vector<int> parent(count,-1);
  distance[start]=0;
  pending.push({0.,0.,start});
  const double diagonalCost=land.cellSize*std::sqrt(2.)/3.,sideCost=land.cellSize*std::sqrt(5.)/3.;
  while (!pending.empty()) {
    const auto entry=pending.top();
    pending.pop();
    if (entry.distance!=distance[entry.face]) continue;
    if (entry.face==goal) {
      std::vector<Point3> points{to};
      bool deck=false;
      for (int face=goal;face!=-1;face=parent[face]) {
        auto p=centre(face);
        physics::SampleTerrainHeight(land,p.x,p.z,p.y);
        if (crossings && supports[face].deck) { p.y=supports[face].height; deck=true; }
        if (swimmingHeight) p.y=std::max(p.y,*swimmingHeight);
        points.push_back(p);
      }
      if (crossings && !deck) return {};
      points.push_back(from);
      std::reverse(points.begin(),points.end());
      return points;
    }
    const auto visit=[&](int next,double cost) {
      const double total=entry.distance+cost;
      if (total>=distance[next] || !passable(next)) return;
      if (crossings && (supports[entry.face].deck || supports[next].deck) &&
          std::abs(supports[entry.face].height-supports[next].height)>cost*std::tan(slopeRadians)) return;
      parent[next]=entry.face;
      distance[next]=total;
      const auto p=centre(next);
      pending.push({total+std::hypot(p.x-destination.x,p.z-destination.z),total,next});
    };
    const int cell=entry.face/2,x=cell%width,row=cell/width,other=entry.face^1;
    visit(other,diagonalCost);
    if (entry.face%2) {
      if (x>0) visit(other-2,sideCost);
      if (row+1<height) visit(other+2*width,sideCost);
    } else {
      if (x+1<width) visit(other+2,sideCost);
      if (row>0) visit(other-2*width,sideCost);
    }
  }
  return {};
}

}

std::vector<Point3> FindTerrainRoute(const physics::LegacyTerrain& land,Point3 from,Point3 to,
    double slopeRadians,double maximumAxisGrade,std::optional<double> swimmingHeight) {
  return Guide(land,from,to,slopeRadians,maximumAxisGrade,swimmingHeight,nullptr);
}

std::optional<GroundTileRect> SelectTerrainCorridor(const physics::WorldDefinition& level,
    const physics::BodyDefinition& walker,Point3 start,Point3 goal,GroundBakeSettings& grid,bool trySmallerTiles,
    const physics::PhysicsWorld* crossings) {
  if (walker.motion!=physics::MotionKind::Character || !std::isfinite(grid.cellSize) || grid.cellSize<=0 ||
      !std::isfinite(grid.cellHeight) || grid.cellHeight<=0 || !grid.maximumTiles) return {};
  // Recast's ledge filter compares heights two cells apart on each axis.
  // A steep face allowed by the capsule can disappear at this resolution.
  const double step=std::floor(std::nextafter(walker.character.stepUp/grid.cellHeight,
      std::numeric_limits<double>::infinity()))*grid.cellHeight;
  if (crossings && (crossings->Definition().get()!=&level || !level.scene.waterHeight || walker.swim.enabled)) return {};
  const auto guide=Guide(level.terrain,start,goal,walker.character.slopeRadians,step/(2*grid.cellSize),
      walker.swim.enabled ? level.scene.waterHeight : std::nullopt,crossings);
  if (guide.empty()) return {};
  const auto& origin=level.bounds.minimum;
  const auto& end=level.bounds.maximum;
  for (const auto p:guide)
    if (p.x<origin.x || p.x>=end.x || p.z<origin.z || p.z>=end.z) return {};
  // Use more cells per tile to cover long outdoor legs. Small doors and
  // stairs retain their original raster resolution.
  for (unsigned cells=trySmallerTiles ? 128 : 256;cells<=512;cells*=2) {
    const double size=cells*grid.cellSize;
    if (size>128.) break;
    const GroundTileRect bounds{0,0,unsigned(std::ceil((end.x-origin.x)/size)),unsigned(std::ceil((end.z-origin.z)/size))};
    const auto tileAt=[&](Point3 p) -> GroundTileIndex {
      return {unsigned((p.x-origin.x)/size),unsigned((p.z-origin.z)/size)};
    };
    for (unsigned padding:{2u,1u,0u}) {
      std::set<GroundTileIndex> selected;
      auto previous=tileAt(guide.front());
      for (const auto p:guide) {
        const auto next=tileAt(p);
        if (previous.x==next.x && previous.z==next.z && !selected.empty()) continue;
        // A single leg can exceed a small caller budget before its tiles
        // have been merged with the rest of the corridor.
        std::vector<GroundTileIndex> band;
        try { band=GroundTileCorridor(bounds,previous,next,padding,grid.maximumTiles); }
        catch (const GroundNavigationError& error) {
          if (error.Reason()!=GroundReason::TileCapacity) throw;
          selected.clear();
          break;
        }
        selected.insert(band.begin(),band.end());
        if (selected.size()>grid.maximumTiles) break;
        previous=next;
      }
      if (selected.empty() || selected.size()>grid.maximumTiles) continue;
      if (crossings) IncludeApproachTiles(grid,bounds,size,tileAt(start),tileAt(goal),selected);
      unsigned minX=bounds.width,maxX=0;
      for (const auto tile:selected) { minX=std::min(minX,tile.x); maxX=std::max(maxX,tile.x); }
      const auto minZ=selected.begin()->z,maxZ=selected.rbegin()->z;
      grid.tileSize=size;
      grid.selectedTiles.assign(selected.begin(),selected.end());
      return GroundTileRect{minX,minZ,maxX-minX+1,maxZ-minZ+1};
    }
  }
  return {};
}
}
