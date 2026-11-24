#pragma once
#include <filesystem>
#include <string>
class CViewScene;
namespace rr2nw::physics { struct LegacyTerrain; }
struct ClockArchiveFile { std::filesystem::path path; bool write=false; };
void InspectAnimatedClock(CViewScene& scene,
                          const rr2nw::physics::LegacyTerrain& terrain,
                          const std::string& identity,const ClockArchiveFile& archive={});
