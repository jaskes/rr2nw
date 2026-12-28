#include "GroundCharacterFollower.h"

#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
template<class Extents,class Walk,class CanPark>
std::optional<GroundPassingPlace> FindPlace(Point3 start,const GroundObstacle& vehicle,Point3 direction,
    bool turning,const Extents& ownExtents,const Walk& walk,const CanPark& canPark) {
  const double length=std::hypot(direction.x,direction.z);
  if (!std::isfinite(length) || length<.01) return {};
  const Point3 forward{direction.x/length,0,direction.z/length};
  const Point3 side{forward.z,0,-forward.x};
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

  const auto margin=ownExtents(side);
  std::array<double,2> offsets{left-margin.second-.35,right-margin.first+.35};
  if (offsets[0]>=0 || offsets[1]<=0) return {};
  if (std::abs(offsets[0])>std::abs(offsets[1])) std::swap(offsets[0],offsets[1]);
  const auto longitudinal=ownExtents(forward);
  const double reachBehind=std::max(front-back,longitudinal.second-longitudinal.first);
  if (back>longitudinal.second+.35 || front+reachBehind<longitudinal.first) return {};
  const double rearClearance=longitudinal.second+.35;
  // If there is no room directly beside the meeting point, walk back in
  // the direction of oncoming traffic and check both sides of that lane.
  const double stride=std::max(1.,margin.second-margin.first);
  const double reach=front-back+margin.second-margin.first+.7;
  // Past a bend, the far shoulder may still be walled off while the
  // near one lies across the priority lane. Test one more pair of paths
  // only where the turn frees space. Allow a wide walker two strides.
  const double pastTurn=reach+std::max(front-back,2*stride);
  unsigned openings=0;
  for (double along=0;along<=reach || (openings<2 && along<=pastTurn);along+=stride) {
    const Point3 via{start.x+along*forward.x,start.y,start.z+along*forward.z};
    const auto shoulder=[&](double offset) { return Point3{via.x+offset*side.x,via.y,via.z+offset*side.z}; };
    const std::array<Point3,2> targets{shoulder(offsets[0]),shoulder(offsets[1])};
    const std::array<bool,2> clear{canPark(targets[0]),canPark(targets[1])};
    const unsigned count=unsigned(clear[0])+unsigned(clear[1]);
    if (along>reach && count<=openings) continue;
    openings=count;
    std::optional<Point3> corner;
    bool triedCorner=along==0;
    for (std::size_t i=0;i<targets.size();++i) {
      if (!clear[i]) continue;
      const auto target=targets[i];
      if (const auto end=walk(start,target)) return GroundPassingPlace{start,*end,forward,rearClearance};
      // Both shoulders share this approach, including a failed fit.
      // Only try it if a legal berth cannot be reached directly.
      if (!triedCorner) {
        corner=walk(start,via);
        triedCorner=true;
      }
      if (corner) {
        if (const auto end=walk(*corner,target)) return GroundPassingPlace{*corner,*end,forward,rearClearance};
      }
    }
    if (along>reach) break;
  }
  return {};
}
}

std::optional<GroundPassingPlace> FindCharacterPassingPlace(const PhysicsWorld& world,
    BodyHandle pedestrian,const GroundObstacle& vehicle,Point3 direction,bool turning) {
  BodyState state;
  BodyDefinition body;
  CharacterSupport support;
  if (!world.Read(pedestrian,state) || !world.ReadDefinition(pedestrian,body) ||
      !world.ReadCharacterSupport(pedestrian,support) || !support.grounded) return {};
  const auto start=state.pose.position;
  const double radius=body.dimensions.x;
  SpawnRequest request;
  request.body=body;
  request.maximumSlopeRadians=body.character.slopeRadians;
  request.terrainOnly=world.IsTerrainSurface(support.surface);
  request.requiredSurface=request.terrainOnly ? 0 : support.surface;
  // A crossing is admitted only on the pedestrian's deck. Check the fitted
  // capsule along both walking legs, including the gap between samples.
  const auto walk=[&](Point3 from,Point3 to)->std::optional<Point3> {
    return FitWalkingLeg(world,pedestrian,request,from,to);
  };
  return FindPlace(start,vehicle,direction,turning,[&](Point3) { return std::make_pair(-radius,radius); },walk,
      [](Point3) { return true; });
}

static std::pair<double,double> ProjectFootprint(const GroundObstacle& own,Point3 start,Point3 axis) {
  std::pair<double,double> span{0,0};
  for (const auto& corner:own.base) {
    const double d=(corner.x-start.x)*axis.x+(corner.z-start.z)*axis.z;
    span.first=std::min(span.first,d); span.second=std::max(span.second,d);
  }
  return span;
}
double PassingSightDistance(const GroundObstacle& vehicle) {
  const auto bounds=vehicle.Envelope();
  return 4*std::hypot(bounds.maximum.x-bounds.minimum.x,bounds.maximum.z-bounds.minimum.z);
}
bool ClearPassingCourse(const GroundObstacle& own,Point3 start,Point3 target,const GroundObstacle& vehicle,
    const std::vector<Point3>& priorityCourse,double yawChange,double parkingRadius) {
  // At the planned heading the arrival disc expands every projection
  // by its radius. A parked vehicle is measured at its actual pose.
  const double clearance=.15+parkingRadius;
  const auto length=[](Point3 a,Point3 b){return std::hypot(a.x-b.x,a.z-b.z);};
  const double halfWidth=.5*length(vehicle.base[1],vehicle.base[2]);
  const double halfLength=.5*length(vehicle.base[0],vehicle.base[1]);
  for (std::size_t i=1;i<priorityCourse.size();++i) {
    const auto a=priorityCourse[i-1],b=priorityCourse[i];
    const double span=length(a,b);
    if (span<.01) continue;
    const Point3 forward{(b.x-a.x)/span,0,(b.z-a.z)/span},side{forward.z,0,-forward.x};
    const auto overlaps=[&](Point3 axis,double low,double high) {
      const double d=(target.x-a.x)*axis.x+(target.z-a.z)*axis.z;
      const double c=std::cos(yawChange),s=std::sin(yawChange);
      const auto ends=ProjectFootprint(own,start,{c*axis.x-s*axis.z,0,s*axis.x+c*axis.z});
      return d+ends.second>low-clearance && d+ends.first<high+clearance;
    };
    // A shoulder on the incoming straight may be in the middle of the
    // outgoing lane. Keep the stationary body clear through the bend.
    if (overlaps(forward,-halfLength,span+halfLength) && overlaps(side,-halfWidth,halfWidth)) return false;
  }
  return true;
}
std::optional<GroundPassingPlace> FindWalkerPassingPlace(const PhysicsWorld& world,BodyHandle walker,
    const GroundObstacle& vehicle,Point3 direction,bool turning,const std::vector<Point3>& priorityCourse) {
  BodyState state;
  BodyDefinition body;
  GroundObstacle own;
  std::vector<WheelState> feet;
  if (!world.Read(walker,state) || !world.ReadDefinition(walker,body) || !body.chassis.articulatedPads ||
      !world.ReadObstacle(walker,own) || !world.ReadWheels(walker,feet)) return {};
  const auto support=std::find_if(feet.begin(),feet.end(),[](const auto& foot){return foot.bearing && foot.surface;});
  if (support==feet.end()) return {};
  if (own.top<=vehicle.base[0].y || vehicle.top<=own.base[0].y) return {};
  const auto start=state.pose.position;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  const Quaternion heading{0,std::sin(yaw/2),0,std::cos(yaw/2)};
  const bool terrainOnly=std::all_of(feet.begin(),feet.end(),[&](const auto& foot) {
    return !foot.bearing || world.IsTerrainSurface(foot.surface);
  });
  const auto extents=[&](Point3 axis){return ProjectFootprint(own,start,axis);};
  // Hold the actual heading while stepping aside. Fit both feet and sweep
  // the chassis between successive fitted poses, including changes of grade.
  const auto walk=[&](Point3 from,Point3 to)->std::optional<Point3> {
    // A collision-free line can still be too close to another unit
    // for the chassis to start moving. Try the other shoulder or a via.
    if (from.x==start.x && from.z==start.z) {
      const double x=to.x-from.x,z=to.z-from.z;
      const Point3 local{x*forward.z-z*forward.x,0,x*forward.x+z*forward.z};
      if (!world.CanStartChassisTravel(walker,local)) return {};
    }
    const double length=std::hypot(to.x-from.x,to.z-from.z);
    const unsigned steps=std::max(1u,unsigned(std::ceil(length/.5)));
    Pose last=state.pose;
    const double rise=.5*std::tan(body.chassis.slopeRadians)+body.chassis.suspensionMaximum;
    SpawnRequest request;
    request.body=body;
    if (from.x!=start.x || from.z!=start.z) {
      request.pose={from,heading};
      request.supportMaximumY=from.y;
      if (!world.SelectGroundLayer(request,terrainOnly)) return {};
      const auto corner=world.CheckPlacement(request);
      if (corner.status!=SpawnStatus::Created || std::abs(corner.pose.position.y-from.y)>.01) return {};
      last=corner.pose;
    }
    for (unsigned i=1;i<=steps;++i) {
      const double t=double(i)/steps;
      request.pose={{from.x+t*(to.x-from.x),last.position.y,from.z+t*(to.z-from.z)},heading};
      request.supportMaximumY=last.position.y;
      // Fit the first sample and every waypoint from scratch.
      if (i>1 && i<steps) request.previousWalkerUp=RotateVector(last.rotation,{0,1,0});
      else request.previousWalkerUp.reset();
      if (!world.SelectGroundLayer(request,terrainOnly)) return {};
      const auto fit=world.CheckPlacement(request);
      if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-last.position.y)>rise ||
          !world.ClearHullMotion(walker,last,fit.pose)) return {};
      last=fit.pose;
    }
    return last.position;
  };
  const auto outsideCourse=[&](Point3 target){return ClearPassingCourse(own,start,target,vehicle,priorityCourse);};
  return FindPlace(start,vehicle,direction,turning,extents,walk,outsideCourse);
}
}
