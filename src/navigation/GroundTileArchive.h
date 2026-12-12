#pragma once
#include "PhysicsWorld.h"
#include <array>
#include <filesystem>
#include <mutex>

namespace rr2nw::navigation {
// A directory of cooked Detour tiles for one immutable collision scene.
// Empty directory disables persistent storage. Tile buffers use Detour's
// active allocation scope, identical to freshly cooked navigation data.
class GroundTileArchive {
 public:
  GroundTileArchive(std::shared_ptr<const physics::WorldDefinition> definition,std::filesystem::path directory);
  bool For(const std::shared_ptr<const physics::WorldDefinition>& definition) const;
  const std::filesystem::path& Directory() const { return directory_; }
  static std::filesystem::path UserDirectory();
  struct Tile { unsigned x,z,polygonLimit; std::uint64_t profile; };
  bool Read(Tile tile,unsigned char*& data,int& bytes,unsigned& polygons) const;
  void Write(Tile tile,const unsigned char* data,int bytes) const;
 private:
  friend class GroundBake;
  // A temporary tile is valid only for the same walkable spans after
  // vehicles and mechanisms have been carved. Never put it on disk.
  static constexpr std::size_t trafficTileLimit=128u*1024;
  bool ReadTraffic(Tile tile,const unsigned char* areas,std::size_t spans,
      unsigned char*& data,int& bytes,unsigned& polygons) const;
  void WriteTraffic(Tile tile,std::vector<unsigned char> areas,const unsigned char* data,int bytes,
      unsigned polygons) const;
  struct TrafficTile {
    Tile key{};
    std::vector<unsigned char> areas,data;
    unsigned polygons=0;
  };
  mutable std::mutex trafficLock_;
  mutable std::array<TrafficTile,16> traffic_;
  mutable std::size_t nextTraffic_=0;
  std::shared_ptr<const physics::WorldDefinition> definition_;
  std::filesystem::path directory_;
  std::uint64_t signature_=0;
  std::filesystem::path Path(Tile tile) const;
};
}
