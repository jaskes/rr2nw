#include "GuidewayRecording.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double degrees=3.14159265358979323846/180;
std::filesystem::path RecordingFile(const std::filesystem::path& directory,Point3 marker,Quaternion attitude) {
  const auto axis=RotateVector(attitude,{0,0,1});
  const auto heading=std::atan2(axis.x,axis.z);
  const int sector=(int(std::round(heading/(15*degrees)))+24)%24;
  return directory/("guideway-v2-"+std::to_string(std::llround(1000*marker.x))+"-"+
      std::to_string(std::llround(1000*marker.y))+"-"+std::to_string(std::llround(1000*marker.z))+"-"+
      std::to_string(sector)+".poses");
}
bool ReadPose(std::istream& in,Pose& pose) {
  auto& p=pose.position; auto& q=pose.rotation;
  return (in>>p.x>>p.y>>p.z>>q.x>>q.y>>q.z>>q.w) &&
      std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
      std::abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)<1.e-6;
}
void WritePose(std::ostream& out,const Pose& pose) {
  const auto p=pose.position; const auto q=pose.rotation;
  out<<p.x<<' '<<p.y<<' '<<p.z<<' '<<q.x<<' '<<q.y<<' '<<q.z<<' '<<q.w<<'\n';
}
}
void GuidewayRecording::Observe(Pose actual) {
  const auto& last=stops.empty() ? approach : stops.back();
  const auto a=last.rotation,b=actual.rotation;
  const auto p=last.position,q=actual.position;
  if (stops.size()<4096 && (std::hypot(p.x-q.x,p.y-q.y,p.z-q.z)>.6 ||
      std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w)<std::cos(2*degrees))) stops.push_back(actual);
}
bool GuidewayRecording::Simplify(const PhysicsWorld& world,BodyHandle unit,Pose end) {
  if (stops.size()>=4096) return false;
  stops.push_back(end);
  auto from=approach;
  std::vector<Pose> path;
  for (std::size_t first=0;first<stops.size();) {
    // Keep the farthest safe sample. A little tracking clearance is
    // preferred; either endpoint can already lie very close to a frame.
    std::size_t next=stops.size();
    while (next>first && !world.ClearHoverMotion(unit,from,stops[next-1],.01)) --next;
    if (next==first) {
      if (!world.ClearHoverMotion(unit,from,stops[first])) return false;
      ++next;
    }
    from=stops[next-1];
    path.push_back(from);
    if (path.size()>64) return false;
    first=next;
  }
  stops=std::move(path);
  return true;
}
namespace {
bool ReadRecordingFile(const std::filesystem::path& file,Pose start,GuidewayRecording& recording) {
  if (file.empty()) return false;
  std::ifstream in(file,std::ios::binary|std::ios::ate);
  if (!in || in.tellg()>64*1024) return false;
  in.seekg(0);
  GuidewayRecording result;
  unsigned count=0;
  if (!(in>>count) || !count || count>64 || !ReadPose(in,result.approach) ||
      std::hypot(result.approach.position.x-start.position.x,result.approach.position.y-start.position.y,
          result.approach.position.z-start.position.z)>1.) return false;
  const auto a=result.approach.rotation,b=start.rotation;
  if (std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w)<std::cos(2*degrees)) return false;
  result.stops.resize(count);
  for (auto& pose:result.stops) if (!ReadPose(in,pose)) return false;
  in>>std::ws;
  if (!in.eof()) return false;
  recording=std::move(result);
  return true;
}
}
bool ReadGuidewayRecording(const std::filesystem::path& directory,Point3 marker,Pose start,GuidewayRecording& recording,
    const GuidewayFileSource& packaged) {
  const auto name=RecordingFile({},marker,start.rotation);
  if (packaged && ReadRecordingFile(packaged(name),start,recording)) return true;
  return !directory.empty() && ReadRecordingFile(directory/name,start,recording);
}
bool WriteGuidewayRecording(const std::filesystem::path& directory,Point3 marker,const GuidewayRecording& recording) {
  if (directory.empty() || recording.stops.empty() || recording.stops.size()>64) return false;
  const auto target=RecordingFile(directory,marker,recording.approach.rotation);
  static std::atomic<unsigned> serial{0};
  const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
  const auto stage=directory/("tmp-guideway-"+std::to_string(clock)+"-"+std::to_string(++serial));
  std::error_code ec;
  if (!std::filesystem::create_directory(stage,ec)) return false;
  const auto temp=stage/"path";
  std::ofstream out(temp);
  out<<std::setprecision(std::numeric_limits<double>::max_digits10)<<recording.stops.size()<<'\n';
  WritePose(out,recording.approach);
  for (const auto& pose:recording.stops) WritePose(out,pose);
  out.close();
  if (out) std::filesystem::rename(temp,target,ec);
  const bool saved=bool(out) && !ec;
  std::filesystem::remove(temp,ec);
  std::filesystem::remove(stage,ec);
  return saved;
}
}
