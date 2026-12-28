#include "PatrolRecording.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace rr2nw::navigation {
using namespace physics;
namespace {
double Squared(Point3 a,Point3 b) {
  const double x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
  return x*x+y*y+z*z;
}
}

std::optional<PatrolRecording> PatrolRecording::Load(const std::filesystem::path& file,std::uint64_t geometry) {
  if (file.empty()) return {};
  std::ifstream stream(file,std::ios::binary|std::ios::ate);
  if (!stream || stream.tellg()<48 || stream.tellg()>8*1024*1024) return {};
  std::vector<std::uint8_t> data(static_cast<std::size_t>(stream.tellg()));
  if (!stream.seekg(0).read(reinterpret_cast<char*>(data.data()),data.size())) return {};
  try {
    auto in=archive::Reader::Open(data);
    if (in.Scalar<std::uint32_t>()!=0x31565244 || in.Scalar<std::uint64_t>()!=geometry) return {};
    PatrolRecording lap;
    in(lap.key_);
    if (in.Scalar<unsigned>()!=PhysicsWorld::TicksPerSecond) return {};
    in(lap.markers_,lap.from_,lap.to_);
    if (lap.markers_<2 || lap.markers_>65536 || lap.from_>=lap.markers_ || lap.to_>=lap.markers_) return {};
    const auto count=in.Count(60000);
    if (!count || in.end-in.pos!=140u*count) return {};
    const auto v=[&]() { return in.Scalar<float>(); };
    const auto triple=[&]() { return Point3{v(),v(),v()}; };
    // A cooked cycle must start at repeatFrom, traverse every directed
    // leg in order and contain the final return to repeatFrom.
    unsigned previous=0;
    for (unsigned i=0;i<count;++i) {
      unsigned from,to;
      in(from,to);
      if (!i) lap.repeat_=from;
      if (from>=lap.markers_ || lap.repeat_>=lap.markers_-1 ||
          (i && from!=previous && from!=previous+1) ||
          to!=(from+1==lap.markers_ ? lap.repeat_ : from+1)) return {};
      previous=from;
      Frame f;
      f.body.pose={triple(),{v(),v(),v(),v()}};
      const auto q=f.body.pose.rotation;
      if (std::abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)>1.e-6) return {};
      f.body.linearVelocity=triple();
      f.body.angularVelocity=triple();
      f.command.phase=i;
      in(f.command.speed,f.command.steering);
      if (std::abs(f.command.steering)>1.) return {};
      for (auto& t:f.tyres) in(t.layer,t.omega,t.steer,t.length);
      // Stops, shunts, unloaded axles and transitions between slabs stay live.
      const unsigned floor=f.tyres[0].layer;
      const auto axis=RotateVector(q,{0,0,1});
      const auto velocity=f.body.linearVelocity;
      const auto forward=axis.x*velocity.x+axis.y*velocity.y+axis.z*velocity.z;
      if (f.command.speed>1 && forward>1. && floor && std::all_of(f.tyres.begin(),f.tyres.end(),
          [floor](const auto& t){return t.layer==floor;})) lap.legs_[{from,to}].push_back(f);
    }
    if (in.pos==in.end && previous+1==lap.markers_ && !lap.legs_.empty()) return lap;
  } catch (const archive::BadArchive&) {}
  return {};
}

std::optional<PatrolRecording::Demand> PatrolRecording::Find(const PhysicsWorld& world,BodyHandle vehicle,
    const BodyState& state,int previous,int next,std::vector<WheelState>& wheels) const {
  const auto leg=legs_.find({previous,next});
  if (leg==legs_.end()) return {};
  // Half a step plus tyre deflection. Do not project the vehicle onto
  // the track. Missing the capture window always keeps the normal driver.
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  if (speed<1.) return {};
  const double reach=std::min(.15,.02+speed*PhysicsWorld::TickSeconds*.5);
  const Frame* nearest=nullptr;
  double best=reach*reach;
  for (const auto& f:leg->second) {
    const double d=Squared(state.pose.position,f.body.pose.position);
    if (d>=best) continue;
    nearest=&f; best=d;
  }
  if (!nearest) return {};
  const auto& body=nearest->body;
  const auto a=state.pose.rotation,b=body.pose.rotation;
  const double dot=std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
  if (dot<std::cos(.005) || Squared(state.linearVelocity,body.linearVelocity)>.01 ||
      Squared(state.angularVelocity,body.angularVelocity)>.0009) return {};

  if (!world.ReadWheels(vehicle,wheels) || wheels.size()!=nearest->tyres.size()) return {};
  for (unsigned i=0;i<wheels.size();++i) {
    const auto& w=wheels[i];
    const auto& t=nearest->tyres[i];
    if (!w.bearing || !w.contact || w.surface!=t.layer || std::abs(w.steering-t.steer)>.02 ||
        std::abs(w.suspensionLength-t.length)>.02 || std::abs(w.angularVelocity-t.omega)>.35) return {};
  }
  return nearest->command;
}
}
