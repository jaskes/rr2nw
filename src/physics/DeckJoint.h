#pragma once
#include "PhysicsWorld.h"
#include <cmath>

namespace rr2nw::physics {
struct DeckContact {
  SurfaceId surface;
  double height;
  Point3 normal;
};

// A ray on the shared edge of two placements can miss both triangles.
// Require walkable faces on opposite sides within the contact skin. Project
// both onto the query axis so a road on a grade is still one deck.
inline std::optional<DeckContact> SampleDeckJoint(const PhysicsWorld& world,double x,double z,
    double low,double high,double minimumUp,SurfaceId required=0) {
  constexpr double skin=PhysicsWorld::ContactSkin;
  const auto side=[&](double dx,double dz)->std::optional<DeckContact> {
    DeckContact hit{};
    if (!world.SampleDriveSurface(x+dx,z+dz,low,high,hit.height,&hit.surface,0,false,minimumUp,nullptr,&hit.normal) ||
        world.IsTerrainSurface(hit.surface) || hit.normal.y<=0) return {};
    hit.height+=(dx*hit.normal.x+dz*hit.normal.z)/hit.normal.y;
    if (hit.height<low || hit.height>high) return {};
    return hit;
  };
  const auto pair=[&](double dx,double dz)->std::optional<DeckContact> {
    const auto a=side(dx,dz);
    if (!a) return {};
    const auto b=side(-dx,-dz);
    if (!b || a->surface==b->surface || std::abs(a->height-b->height)>skin) return {};
    return b->surface==required ? b : a;
  };
  const auto matches=[&](const auto& hit){return hit && (!required || hit->surface==required);};
  if (const auto hit=pair(skin,0);matches(hit)) return hit;
  if (const auto hit=pair(0,skin);matches(hit)) return hit;
  // At a four-way intersection both axes can follow cracks. Check all
  // four corners so two diagonally opposed ledges cannot fill a hole.
  const double d=skin*std::sqrt(.5);
  const auto a=pair(d,d);
  if (!a) return {};
  const auto b=pair(d,-d);
  if (!b || std::abs(a->height-b->height)>skin) return {};
  if (matches(a)) return a;
  if (matches(b)) return b;
  return {};
}
}
