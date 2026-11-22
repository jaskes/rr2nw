#include "LegacyMovementProfiles.h"
#include "LegacyUnitProfilesInternal.h"
#include <cmath>
#include <set>

#define LAST_H__SCENE
#include "game.h"

namespace rr2nw::physics {
LegacyMovementProfile PrepareLegacyRollerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool npc=source.key.family==LegacyUnitFamily::People &&
      source.attribute=="peop.attr.vhl_roll" && source.model=="sk.peop.vhl_roll" &&
      source.motionSource=="People.ON_OBJ";
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi &&
      source.attribute=="taxi.attr.vhl_roll" && source.model=="sk.taxi.vhl_roll" &&
      source.motionSource=="Taxi.parked/Vehicle.CVesselWheels";
  constexpr std::uint64_t baseline=1302390176287153327ULL;
  if ((!npc && !taxi) || !source.modelOriginKnown || !unit || source.bounds.vertexFingerprint!=baseline)
    throw std::runtime_error("unsupported Roller placement source");
  auto* model=legacy_profiles::SkinModel(context,source.model);
  LegacyUnitProfile decoded;
  legacy_profiles::Geometry(decoded,model);
  if (decoded.bounds.vertexFingerprint!=baseline)
    throw std::runtime_error("Roller collision must be prepared from the decoded rest pose");
  auto& base=model->BaseSet(0).Base(0);
  if (base.NumBodies()!=13) throw std::runtime_error("unexpected Roller model topology");
  const Point3 com{0,1.55,-.55};
  const auto points=[&](std::initializer_list<int> bodies) {
    std::vector<Point3> result;
    std::set<const CFVector3*> seen;
    for (int index:bodies) {
      const auto& body=base.GetBody(index);
      for (int f=0;f<body.ViewFigureCount();++f) {
        const auto& face=body.Figure(f);
        for (int v=0;v<face.VertexCount();++v) {
          const auto& p=face.Vertex(v);
          if (seen.insert(&p).second)
            result.push_back(LegacyModelToPhysicsLocal({p.x-com.x,p.y-com.y,p.z-com.z}));
        }
      }
    }
    return result;
  };
  const std::array<SupportDrum,2> drums={{{-.05,-3.35,1.5,2},{-.65,3.7,.9,1}}};
  for (unsigned i=0;i<drums.size();++i) {
    const auto vertices=points({i==0 ? 7 : 6});
    const auto& d=drums[i];
    if (vertices.size()!=20) throw std::runtime_error("unexpected Roller drum topology");
    for (const auto& p:vertices)
      if (std::abs(std::abs(p.x)-d.halfWidth)>1e-6 ||
          std::abs(std::hypot(p.y-d.y,p.z-d.z)-d.radius)>1e-6)
        throw std::runtime_error("Roller cylinder does not match decoded drum");
  }
  LegacyMovementProfile result{"roller_rest",{},com};
  result.body.unit=unit;
  result.body.profile=2001;
  result.body.shape=ShapeKind::DrumHull;
  result.body.mass=4000; // Same physical machine for mission and parked versions.
  result.body.drumHull=PrepareDrumHull({points({3}),points({4}),points({5}),
      points({0,1,2,8}),points({9})},drums);
  return result;
}
}
