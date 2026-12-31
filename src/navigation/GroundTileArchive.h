#pragma once
#include "PhysicsWorld.h"
#include <array>
#include <filesystem>
#include <functional>
#include <mutex>

namespace rr2nw::navigation {
// One immutable collision scene. A level can preload static records without
// a writable cache. Each Detour mesh receives an independent native copy.
class GroundTileArchive {
 public:
  using FileSource=std::function<std::filesystem::path(const std::filesystem::path&)>;
  ~GroundTileArchive();
  GroundTileArchive(std::shared_ptr<const physics::WorldDefinition> definition,std::filesystem::path directory,
      FileSource packaged={});
  bool For(const std::shared_ptr<const physics::WorldDefinition>& definition) const;
  const std::filesystem::path& Directory() const { return directory_; }
  std::uint64_t Geometry() const { return signature_; }
  static std::filesystem::path UserDirectory();
  struct Tile { unsigned x,z,polygonLimit; std::uint64_t profile; };
  struct Statistics {
    std::size_t resident=0,bytes=0,packed=0,loose=0,local=0,spilled=0;
    std::uint64_t memoryReads=0,diskReads=0,spilledBytes=0;
  };
  // Payload only. Keep space for the OS, simulation worlds and archive
  // indexes. An isolated worker never claims the whole machine's allowance.
  static std::uint64_t PayloadBudget(std::uint64_t available,std::uint64_t addressSpace,
      bool wide,unsigned worlds);
  // Once per level, before any jobs. Pack membership is independent of
  // residency and of any tiles a player may already have on disk.
  void Preload(const std::vector<std::filesystem::path>& files,std::size_t payloadBudget);
  Statistics Stats() const;
  unsigned PreparedBytes(Tile tile) const; // header + payload, zero for uncooked or private data
  bool Read(Tile tile,unsigned char*& data,int& bytes,unsigned& polygons,bool* bundled=nullptr) const;
  void Write(Tile tile,const unsigned char* data,int bytes) const;
 private:
  friend class GroundBake;
  struct Storage;
  std::unique_ptr<Storage> storage_;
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
  FileSource packaged_;
  std::filesystem::path directory_;
  bool ReadFile(const std::filesystem::path& path,Tile tile,unsigned char*& data,int& bytes,unsigned& polygons) const;
  std::uint64_t signature_=0;
  std::filesystem::path Path(Tile tile) const;
};
}
