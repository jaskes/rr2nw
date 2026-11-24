#pragma once
#include "GroundVehicleFollower.h"
#include "PhysicsArchiveIO.h"

namespace rr2nw::navigation {
inline void WritePath(physics::archive::Writer& out,const std::vector<VehiclePathPoint>& path) {
  out.Count(path.size());
  for (const auto& p:path) {
    out(p.center,p.radius,p.verticalTolerance,p.requiredSurface,p.terrainOnly,std::uint8_t(p.use),bool(p.marker));
    if (p.marker) out(p.marker->position,p.marker->localOffsetToCenter);
    out(bool(p.step));
    if (p.step) out(p.step->center,p.step->heading);
    if (p.use==VehiclePathUse::ForwardArc || p.use==VehiclePathUse::ReverseArc) {
      const auto& arc=p.arc.value();
      out(arc.axleEnd,arc.heading,arc.curvature);
    }
  }
}
inline std::vector<VehiclePathPoint> ReadPath(physics::archive::Reader& in) {
  using physics::archive::Expect;
  // Three coordinates, two tolerances, a surface, two flags and two tags.
  const auto count=in.Count((in.end-in.pos)/48);
  std::vector<VehiclePathPoint> path;
  for (unsigned i=0;i<count;++i) {
    auto& p=path.emplace_back();
    in(p.center,p.radius,p.verticalTolerance,p.requiredSurface,p.terrainOnly);
    const auto use=in.Scalar<std::uint8_t>();
    Expect(use<=std::uint8_t(VehiclePathUse::ReverseArc) && p.radius>0 && p.verticalTolerance>=0);
    p.use=VehiclePathUse(use);
    if (in.Scalar<bool>()) { auto& m=p.marker.emplace(); in(m.position,m.localOffsetToCenter); }
    if (in.Scalar<bool>()) { auto& step=p.step.emplace(); in(step.center,step.heading); }
    if (p.use==VehiclePathUse::ForwardArc || p.use==VehiclePathUse::ReverseArc) {
      auto& arc=p.arc.emplace();
      in(arc.axleEnd,arc.heading,arc.curvature);
    }
  }
  return path;
}
inline void WriteIndex(physics::archive::Writer& out,std::optional<std::size_t> index) {
  out(bool(index));
  if (index) out.Count(*index);
}
inline std::optional<std::size_t> ReadIndex(physics::archive::Reader& in,std::size_t count) {
  if (!in.Scalar<bool>()) return {};
  const auto index=in.Scalar<std::uint32_t>();
  physics::archive::Expect(index<count);
  return index;
}
}
