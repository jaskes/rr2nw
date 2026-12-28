#include "PatrolTurn.h"
#include "PhysicsFingerprint.h"
#include "NavigationArchive.h"
#include <cmath>
#include <fstream>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double circle=6.283185307179586;
constexpr std::uint32_t version=1;
double LegYaw(const Point3& a,const Point3& b) { return std::atan2(b.x-a.x,b.z-a.z); }
double LegSpan(const Point3& a,const Point3& b) { return std::hypot(b.x-a.x,b.z-a.z); }
}
bool IsClimbingBend(const PatrolWindow& lane,const ChassisProfile& chassis) {
  for (unsigned i=0;i<5;++i) {
    const auto& p=lane[i];
    if (!p.marker || p.arc || p.step || !p.terrainOnly || p.requiredSurface || p.use!=VehiclePathUse::Destination)
      return false;
  }
  const auto a=lane[1].marker->position,b=lane[2].marker->position,c=lane[3].marker->position,d=lane[4].marker->position;
  const double l=chassis.SteeringWheelbase(),r=chassis.MinimumTurnRadius();
  const auto ab=LegSpan(a,b),bc=LegSpan(b,c);
  const double turn=std::remainder(LegYaw(a,b)-LegYaw(b,c),circle);
  const double exit=std::remainder(LegYaw(c,d)-LegYaw(b,c),circle);
  // Restrict offline work to short uphill bends with a second change of heading.
  return chassis.reverseSpeed>0 && ab>=2*l && ab<=4*r && bc>=l && bc<=2*r && LegSpan(c,d)>=2*l && c.y-b.y>chassis.suspensionMaximum &&
      std::cos(turn)>0 && std::cos(exit)>0 && std::abs(std::sin(turn))*l>lane[2].radius+lane[3].radius &&
      turn*exit>0 && std::abs(exit)<std::abs(turn);
}

std::uint64_t PatrolTurnKey(std::uint64_t geometry,const BodyDefinition& body,double cruise,const PatrolWindow& gates) {
  archive::Writer out;
  out(version,geometry,BodyProfileFingerprint(body),cruise);
  for (const auto& p:gates)
    out(p.marker->position,p.marker->localOffsetToCenter,p.radius,p.verticalTolerance,p.terrainOnly,p.requiredSurface);
  return archive::Checksum(out.bytes,out.bytes.size());
}
std::filesystem::path PatrolTurnFile(std::uint64_t key) {
  return "patrol-"+std::to_string(key)+".turn";
}
void PatrolTurnCheck::Write(archive::Writer& out) const {
  plan.Write(out);
  if (!fitted.empty()) {
    out(true,start.position,start.rotation,probe.position,probe.rotation);
    WritePath(out,fitted);
  } else out(false);
}
PatrolTurnCheck PatrolTurnCheck::Read(archive::Reader& in,const ChassisProfile& chassis,double radius) {
  PatrolTurnCheck check;
  check.plan=PatrolTurn::Read(in,chassis,radius);
  if (in.Scalar<bool>()) {
    in(check.start.position,check.start.rotation,check.probe.position,check.probe.rotation);
    check.fitted=ReadPath(in);
    archive::Expect(!check.fitted.empty() && check.fitted.size()<=check.plan.legs.size());
    for (std::size_t i=0;i<check.fitted.size();++i) {
      const auto& point=check.fitted[i];
      const auto& leg=check.plan.legs[i];
      archive::Expect(point.marker && point.arc && point.terrainOnly && !point.requiredSurface && !point.step &&
          point.use==(leg.distance<0 ? VehiclePathUse::ReverseArc : VehiclePathUse::ForwardArc) &&
          point.arc->curvature==leg.curvature);
    }
  }
  return check;
}
void PatrolTurn::Write(archive::Writer& out) const {
  out(entry.position,entry.rotation,dx,dz);
  out.Count(legs.size());
  for (const auto& leg:legs) out(leg.curvature,leg.distance);
}
PatrolTurn PatrolTurn::Read(archive::Reader& in,const ChassisProfile& chassis,double radius) {
  PatrolTurn turn;
  in(turn.entry.position,turn.entry.rotation,turn.dx,turn.dz);
  archive::Expect(std::hypot(turn.dx,turn.dz)<=radius*.875+1.e-6);
  const auto count=in.Count(maxLegs);
  archive::Expect(count && chassis.reverseSpeed>0);
  for (unsigned i=0;i<count;++i) {
    auto& leg=turn.legs.emplace_back();
    in(leg.curvature,leg.distance);
    archive::Expect(std::abs(leg.curvature)*chassis.MinimumTurnRadius()<=1.+1.e-8 &&
        std::abs(leg.distance)>.01 && std::abs(leg.distance)<=chassis.SteeringWheelbase()*2);
  }
  archive::Expect(turn.legs.front().distance<0);
  return turn;
}
std::vector<std::uint8_t> PatrolTurn::Encode(std::uint64_t key) const {
  archive::Writer out;
  out(version,key);
  Write(out);
  return out.Seal();
}
std::optional<PatrolTurn> PatrolTurn::Load(const std::filesystem::path& file,std::uint64_t key,
    const ChassisProfile& chassis,double radius) {
  if (file.empty()) return {};
  std::ifstream stream(file,std::ios::binary|std::ios::ate);
  const auto n=stream.tellg();
  if (n<=0 || n>512) return {};
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
  stream.seekg(0);
  if (!stream.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return {};
  try {
    auto in=archive::Reader::Open(bytes);
    if (in.Scalar<std::uint32_t>()!=version || in.Scalar<std::uint64_t>()!=key) return {};
    auto result=Read(in,chassis,radius);
    if (in.pos==in.end) return result;
  } catch(const archive::BadArchive&) {}
  return {};
}
}
