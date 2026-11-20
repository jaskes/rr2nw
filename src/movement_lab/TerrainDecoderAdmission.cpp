#include "LegacyTerrain.h"
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
void Require(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
void U32(std::vector<unsigned char>& bytes,std::size_t at,std::uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) bytes.at(at+i)=static_cast<unsigned char>(value>>(i*8));
}
void F64(std::vector<unsigned char>& bytes,std::size_t at,double value) {
  static_assert(sizeof(value)==8,"binary64 required");
  std::memcpy(bytes.data()+at,&value,8);
}
void Write(const std::filesystem::path& path,const std::vector<unsigned char>& bytes) {
  std::ofstream stream(path,std::ios::binary|std::ios::trunc);
  stream.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
  Require(bool(stream),"fixture write failed");
}
}

void TerrainDecoderAdmission() {
  const auto directory=std::filesystem::temp_directory_path()/
      ("rr2nw-terrain-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
  Require(std::filesystem::create_directory(directory),"fixture directory already exists");
  struct Lifetime {
    std::filesystem::path directory;
    ~Lifetime() {
      std::error_code ignored;
      std::filesystem::remove(directory/"scene.sce",ignored);
      std::filesystem::remove(directory/"height.spr",ignored);
      std::filesystem::remove(directory,ignored);
    }
  } lifetime{directory};
  std::vector<unsigned char> scene(68,0), sprite(5+512*512,0);
  for (const auto entry : {std::pair<std::size_t,const char*>{0,"TFBF"},{12,"SCEN"},{24,"SCEH"}})
    std::memcpy(scene.data()+entry.first,entry.second,4);
  U32(scene,4,1); U32(scene,8,56); U32(scene,20,44); U32(scene,28,0x10000); U32(scene,32,32);
  F64(scene,48,10); F64(scene,56,0.04); U32(scene,64,5);
  sprite[1]=2; sprite[3]=2; sprite[5]=75;
  auto decode = [&] { return rr2nw::physics::LoadLegacyTerrain(directory/"scene.sce",directory/"height.spr"); };
  Write(directory/"scene.sce",scene); Write(directory/"height.spr",sprite);
  const auto result=decode();
  Require(result.width==512 && result.height==512 && result.cellSize==10 &&
      result.heightRatio==0.04 && result.samples[0]==75,"valid terrain resource decoded incorrectly");
  for (int kind = 0; kind < 7; ++kind) {
    auto badScene=scene, badSprite=sprite;
    switch (kind) {
      case 0: badScene.resize(67); break;
      case 1: U32(badScene,20,43); break;
      case 2: F64(badScene,48,std::numeric_limits<double>::quiet_NaN()); break;
      case 3: F64(badScene,56,-0.1); break;
      case 4: U32(badScene,36,0xffffffff); break;
      case 5: badSprite[4]=1; break;
      case 6: badSprite.pop_back(); break;
    }
    Write(directory/"scene.sce",badScene); Write(directory/"height.spr",badSprite);
    bool rejected=false;
    try { decode(); } catch (const std::runtime_error&) { rejected=true; }
    Require(rejected,"malformed terrain resource accepted");
  }
  std::cout << "PASS terrain-resource-decoder malformed_cases=7\n";
}
