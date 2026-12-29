#pragma once
#include "GroundNavigation.h"
#include <filesystem>
#include <map>

namespace rr2nw::navigation {

// A cooked walking leg specifies only which tiles to query. No polygon,
// movement command, occupancy result or waypoint survives from the cook.
class PatrolWalks {
 public:
  static PatrolWalks Load(const std::filesystem::path& path,std::uint64_t geometry);
  void BeginCook() { cooking_=true; }
  void RejectCoverage() { if (cooking_) rejected_=true; }
  std::vector<std::uint8_t> Encode() const;
  std::size_t Size() const { return entries_.size(); }
  bool Active() const { return cooking_ || !entries_.empty(); }
  struct Leg {
    physics::Point3 from,to,modelCOM;
    double soleY,radius;
    bool terrainOnly;
  };
  std::optional<GroundTileRect> Select(const physics::PhysicsWorld& world,
      physics::BodyHandle handle,const physics::BodyDefinition& body,
      const Leg& leg,physics::Point3 start,physics::Point3 goal,GroundBakeSettings& grid);

 private:
  struct Entry {
    physics::Point3 start;
    double tileSize;
    std::vector<GroundTileIndex> tiles;
  };
  std::uint64_t geometry_=0;
  std::map<std::uint64_t,Entry> entries_;
  bool cooking_=false,rejected_=false;
};
}
