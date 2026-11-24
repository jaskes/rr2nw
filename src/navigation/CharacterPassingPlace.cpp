#include "GroundCharacterFollower.h"

#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
std::optional<CharacterPassingPlace> FindCharacterPassingPlace(const PhysicsWorld& world,
    BodyHandle pedestrian,const GroundObstacle& vehicle,Point3 direction,bool turning) {
  BodyState state;
  BodyDefinition body;
  CharacterSupport support;
  if (!world.Read(pedestrian,state) || !world.ReadDefinition(pedestrian,body) ||
      !world.ReadCharacterSupport(pedestrian,support) || !support.grounded) return {};
  const double length=std::hypot(direction.x,direction.z);
  if (!std::isfinite(length) || length<.01) return {};
  const Point3 forward{direction.x/length,0,direction.z/length};
  const Point3 side{forward.z,0,-forward.x};
  const auto start=state.pose.position;
  const auto project=[&](Point3 p,Point3 axis) { return (p.x-start.x)*axis.x+(p.z-start.z)*axis.z; };
  double left=project(vehicle.base[0],side),right=left,front=project(vehicle.base[0],forward),back=front;
  for (auto corner:vehicle.base) {
    left=std::min(left,project(corner,side)); right=std::max(right,project(corner,side));
    back=std::min(back,project(corner,forward)); front=std::max(front,project(corner,forward));
  }
  if (turning) {
    const double center=.5*(left+right);
    const double radius=.5*std::hypot(right-left,front-back);
    left=center-radius; right=center+radius;
  }
  const double radius=body.dimensions.x,margin=radius+.35;
  if (left>=margin || right<=-margin) return {};
  std::array<double,2> offsets{left-margin,right+margin};
  if (std::abs(offsets[0])>std::abs(offsets[1])) std::swap(offsets[0],offsets[1]);
  SpawnRequest request;
  request.body=body;
  request.maximumSlopeRadians=body.character.slopeRadians;
  request.terrainOnly=world.IsTerrainSurface(support.surface);
  request.requiredSurface=request.terrainOnly ? 0 : support.surface;
  // A crossing is admitted only on the pedestrian's deck. Check the fitted
  // capsule along both walking legs, including the gap between samples.
  const auto walk=[&](Point3 from,Point3 to)->std::optional<Point3> {
    const double span=std::hypot(to.x-from.x,to.z-from.z);
    const unsigned steps=unsigned(std::ceil(span/std::clamp(radius,.25,1.)));
    Point3 last=from;
    for (unsigned i=1;i<=steps;++i) {
      const double t=double(i)/steps;
      request.pose.position={from.x+t*(to.x-from.x),last.y,from.z+t*(to.z-from.z)};
      const double ground=last.y-body.dimensions.y-radius;
      const double rise=span/steps*std::tan(body.character.slopeRadians)+radius*(1/std::cos(body.character.slopeRadians)-1)+.02;
      request.supportMinimumY=ground-rise-body.character.stepDown;
      request.supportMaximumY=ground+rise+body.character.stepUp;
      const auto fit=world.CheckPlacement(request);
      if (fit.status!=SpawnStatus::Created || !world.ClearCharacterSweep(pedestrian,last,fit.pose.position)) return {};
      last=fit.pose.position;
    }
    return last;
  };
  // If there is no room directly beside the meeting point, walk back in
  // the direction of oncoming traffic and check both sides of that lane.
  const double stride=std::max(1.,2*radius),reach=front-back+2*margin;
  for (double along=0;along<=reach;along+=stride) {
    const Point3 via{start.x+along*forward.x,start.y,start.z+along*forward.z};
    const auto corner=along>0 ? walk(start,via) : std::nullopt;
    for (double offset:offsets) {
      const Point3 target{via.x+offset*side.x,via.y,via.z+offset*side.z};
      if (const auto end=walk(start,target)) return CharacterPassingPlace{start,*end,forward};
      if (corner) {
        if (const auto end=walk(*corner,target)) return CharacterPassingPlace{*corner,*end,forward};
      }
    }
  }
  return {};
}
}
