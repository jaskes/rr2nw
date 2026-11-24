#include "GroundVehicleFollower.h"

#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;

std::optional<WalkerWallApproach> FindWalkerWallApproach(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const BodyState& state,const VehiclePathPoint& point) {
  if (!body.chassis.articulatedPads || !point.marker || point.use!=VehiclePathUse::Destination) return {};
  const auto bounds=GroundVehicleBounds(body);
  if (!bounds) return {};
  const double radius=std::hypot(std::max(-bounds->minimum.x,bounds->maximum.x),
      std::max(-bounds->minimum.z,bounds->maximum.z));
  const auto p=state.pose.position;
  const auto q=state.pose.rotation;
  const auto goal=point.CenterAt(q);
  const double dx=goal.x-p.x,dz=goal.z-p.z,distance=std::hypot(dx,dz);
  if (distance<=point.radius || distance>radius+point.radius) return {};
  const double slope=body.chassis.slopeRadians;
  auto local=RotateVector({-q.x,-q.y,-q.z,q.w},{dx,0,dz});
  local.y=0;
  SurfaceId wall=0;
  double gap=0;
  Point3 normal{};
  if (!world.ChassisHullClearance(handle,local,slope,gap,nullptr,&wall,&normal) || !wall || world.IsTerrainSurface(wall)) return {};
  auto away=RotateVector(q,normal);
  const double length=std::hypot(away.x,away.z);
  if (length<.1) return {};
  away={away.x/length,0,away.z/length};
  SpawnRequest request;
  request.body=body;
  const auto fitPose=[&](Point3 center,double yaw)->std::optional<Pose> {
    request.pose={center,{0,std::sin(yaw/2),0,std::cos(yaw/2)}};
    request.supportMaximumY=center.y+body.chassis.suspensionMaximum;
    if (!world.SelectGroundLayer(request,point.terrainOnly)) return {};
    request.requiredSurface=point.requiredSurface;
    const auto fit=world.CheckPlacement(request);
    if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-center.y)>point.verticalTolerance) return {};
    return fit.pose;
  };
  const auto forward=RotateVector(q,{0,0,1});
  const double heading=std::atan2(forward.x,forward.z),outward=std::atan2(away.x,away.z);
  constexpr double pi=3.141592653589793;
  // Try the current stance first, then headings on either side of the wall
  // normal. An oblique stance can fit where a full quarter turn cannot.
  constexpr unsigned headings=16;
  std::array<double,headings+1> turns{};
  for (unsigned i=0;i<headings;++i) turns[i+1]=std::remainder(outward+2*pi*i/headings-heading,2*pi);
  std::stable_sort(turns.begin()+1,turns.end(),[](double a,double b){return std::abs(a)<std::abs(b);});
  auto retreat=RotateVector({-q.x,-q.y,-q.z,q.w},{radius*away.x,0,radius*away.z});
  retreat.y=0;
  double room=0;
  if (!world.ChassisHullClearance(handle,retreat,slope,room)) return {};
  for (const double turn:turns) {
    const double yaw=heading+turn;
    const auto center=point.CenterAt({0,std::sin(yaw/2),0,std::cos(yaw/2)});
    // The regular follower still measures the original marker. Qualify a pose
    // inside its radius, leaving a little room for closed-loop tracking.
    Point3 arrival=center;
    if (!fitPose(arrival,yaw)) {
      arrival.x+=.8*point.radius*away.x;
      arrival.z+=.8*point.radius*away.z;
      if (!fitPose(arrival,yaw)) continue;
    }
    for (double d=0;d<=room;d+=.5) {
      const Point3 site{p.x+d*away.x,p.y,p.z+d*away.z};
      // Use the same half-metre support spacing in a turn and in translation.
      const unsigned samples=unsigned(std::ceil(radius*std::abs(turn)/.5));
      auto pose=fitPose(site,heading);
      // Foot placement determines the chassis height and attitude. Sweep the
      // hull between those poses to catch obstructions between sampled yaws.
      const auto advance=[&](Point3 target,double facing) {
        const auto next=fitPose(target,facing);
        if (!next || !world.ClearHullMotion(handle,*pose,*next)) return false;
        pose=next;
        return true;
      };
      bool clear=pose.has_value();
      for (unsigned i=1;clear && i<=samples;++i) clear=advance(site,heading+turn*i/samples);
      if (!clear) continue;
      const double span=std::hypot(arrival.x-site.x,arrival.z-site.z);
      const unsigned steps=unsigned(std::ceil(span/.5));
      for (unsigned i=1;clear && i<=steps;++i) {
        const double t=double(i)/steps;
        clear=advance({site.x+t*(arrival.x-site.x),site.y+t*(arrival.y-site.y),site.z+t*(arrival.z-site.z)},yaw);
      }
      if (!clear) continue;
      VehiclePathPoint staging{site,.1,point.verticalTolerance,point.requiredSurface,point.terrainOnly};
      staging.step=WalkerStep{site,heading};
      return WalkerWallApproach{staging,{arrival,yaw}};
    }
  }
  return {};
}
}
