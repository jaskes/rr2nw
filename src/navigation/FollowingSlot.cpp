#include "FollowingSlot.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
// Try the rear slot first, then the rear quarters and the flanks. The
// projections include both bodies even when their noses point different ways.
constexpr Point3 bearings[]={{0,0,-1},{-.70710678,0,-.70710678},{.70710678,0,-.70710678},
    {-1,0,0},{1,0,0}};
static_assert(sizeof(bearings)/sizeof(*bearings)==FollowingSlot::Count);
double Extent(const GroundObstacle& hull,Point3 center,double dx,double dz) {
  double reach=0;
  for (auto p:hull.base) reach=std::max(reach,(p.x-center.x)*dx+(p.z-center.z)*dz);
  return reach;
}

std::optional<Point3> FollowSlot(const PhysicsWorld& world,const BodyDefinition& body,const BodyState& self,
    const GroundObstacle& own,BodyHandle leaderHandle,const BodyState& leader,const GroundObstacle& other,double gap,unsigned index) {
  const auto forward=RotateVector(leader.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  const double x=bearings[index].x*std::cos(yaw)+bearings[index].z*std::sin(yaw);
  const double z=bearings[index].z*std::cos(yaw)-bearings[index].x*std::sin(yaw);
  const auto p=leader.pose.position;
  const double distance=gap+Extent(other,p,x,z)+Extent(own,self.pose.position,-x,-z);
  SpawnRequest probe;
  probe.body=body;
  probe.pose=self.pose;
  auto& marker=probe.pose.position;
  marker={p.x+x*distance,p.y,p.z+z*distance};
  const auto& bounds=world.WorldBounds();
  if (!(marker.x>=bounds.minimum.x && marker.x<=bounds.maximum.x && marker.z>=bounds.minimum.z && marker.z<=bounds.maximum.z))
    return {};
  if (body.motion==MotionKind::Boat) {
    if (!world.Definition()->scene.waterHeight) return {};
    probe.mode=SpawnMode::Waterborne;
    marker.y=*world.Definition()->scene.waterHeight;
  } else if (body.motion==MotionKind::Hover) {
    probe.mode=SpawnMode::Airborne;
    double land=0;
    if (!SampleTerrainHeight(world.Definition()->terrain,marker.x,marker.z,land)) return {};
    marker.y=std::max(p.y,land+(self.pose.position.y-own.base[0].y)+gap);
  } else {
    const double slope=IsChassis(body.motion) ? body.chassis.slopeRadians :
        body.motion==MotionKind::Drum ? body.drum.slopeRadians : body.character.slopeRadians;
    const double rise=distance*std::tan(slope)+.25;
    probe.supportMaximumY=other.base[0].y+rise;
    if (!world.SelectGroundLayer(probe,false) || std::abs(*probe.centerSupportY-other.base[0].y)>rise) return {};
    marker.y=*probe.centerSupportY;
  }
  const auto placement=world.CheckPlacement(probe);
  // An endpoint enclosed by a thick triangle shell can fit without touching
  // any face. A formation position must also share open space with the leader.
  if (placement.status!=SpawnStatus::Created ||
      !world.ClearSegment(leaderHandle,world.Find(body.unit),leader.pose.position,placement.pose.position)) return {};
  return marker;
}
}

std::optional<FollowingSlot> FindFollowingSlot(const PhysicsWorld& world,BodyHandle follower,BodyHandle leader,
    double clearance,unsigned first) {
  BodyState self,other;
  BodyDefinition body;
  GroundObstacle ownHull,leadHull;
  if (follower.unit==leader.unit || !(clearance>0) || !std::isfinite(clearance) ||
      !world.Read(follower,self) || !world.ReadDefinition(follower,body) || !world.ReadObstacle(follower,ownHull) ||
      !world.Read(leader,other) || !world.ReadObstacle(leader,leadHull)) return {};
  for (unsigned i=0;i<FollowingSlot::Count;++i) {
    const auto index=(first+i)%FollowingSlot::Count;
    const auto goal=FollowSlot(world,body,self,ownHull,leader,other,leadHull,clearance,index);
    if (goal) return FollowingSlot{*goal,index};
  }
  return {};
}
}
