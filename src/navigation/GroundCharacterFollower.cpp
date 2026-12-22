#include "GroundCharacterFollower.h"
#include "GroundVehicleFollower.h"
#include "CharacterSwimming.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
namespace {
constexpr double dt=PhysicsWorld::TickSeconds;
constexpr unsigned stallTicks=80,recoveryTicks=400;
bool MissingGeometry(GroundReason reason) {
  return reason==GroundReason::NoPolygon || reason==GroundReason::UnknownCoverage;
}
}
std::optional<Point3> FindWalkingBypass(const PhysicsWorld& world,BodyHandle walker,
    BodyHandle blocker,const VehiclePathPoint& goal) {
  BodyState other,state;
  CharacterSupport foot;
  SpawnRequest probe;
  auto& body=probe.body;
  if (walker.unit==blocker.unit || !world.Read(blocker,other) || !world.Read(walker,state) ||
      !world.ReadDefinition(walker,body) || body.motion!=MotionKind::Character ||
      !world.ReadCharacterSupport(walker,foot) || !foot.grounded) return {};
  const auto v=other.linearVelocity,w=other.angularVelocity;
  if (std::hypot(v.x,v.y,v.z)>=.15 || std::hypot(w.x,w.y,w.z)>=.05) return {};
  if (goal.terrainOnly ? !world.IsTerrainSurface(foot.surface) :
      !goal.requiredSurface || goal.requiredSurface!=foot.surface) return {};

  // A rectangle cut from the navigation mesh can cover free space next
  // to a parked hull. Bound this local check before querying either leg.
  const auto p=state.pose.position,q=goal.center;
  const double dx=q.x-p.x,dz=q.z-p.z,length=std::hypot(dx,dz);
  const double radius=body.dimensions.x;
  constexpr unsigned offsets=6;
  const double step=2*std::min(1.,radius);
  if (length<=radius || length>2*offsets*step) return {};

  probe.terrainOnly=goal.terrainOnly;
  probe.requiredSurface=goal.requiredSurface;
  probe.maximumSlopeRadians=body.character.slopeRadians;
  probe.pose.position=q;
  const double floor=q.y-body.dimensions.y-radius;
  const double band=radius*std::tan(body.character.slopeRadians)+.025;
  probe.supportMinimumY=floor-band;
  probe.supportMaximumY=floor+band;
  if (world.CheckPlacement(probe).status!=SpawnStatus::Created ||
      FitWalkingLeg(world,walker,probe,p,q)) return {};

  for (unsigned i=1;i<=offsets;++i) for (double side:{1.,-1.}) {
    const double scale=side*i*step/length;
    const auto bend=FitWalkingLeg(world,walker,probe,p,{p.x+scale*dz,p.y,p.z-scale*dx});
    if (!bend) continue;
    const auto end=FitWalkingLeg(world,walker,probe,*bend,q);
    if (end && std::abs(end->y-q.y)<=goal.verticalTolerance) return bend;
  }
  return {};
}

double WalkingApproachSpeed(double maximumSpeed,double acceleration,double distance) {
  const double dv=acceleration*dt;
  return std::min(maximumSpeed,std::sqrt(dv*dv+2*acceleration*distance)-dv);
}

bool SelectWalkingPatrolFloor(const PhysicsWorld& world,const BodyDefinition& body,
    Point3 from,double terrainY,double markerY,VehiclePathPoint& point) {
  if (body.motion!=MotionKind::Character || !point.terrainOnly || point.requiredSurface || point.marker) return false;
  const auto p=point.center;
  // A marker can sit below an awning. Look at most one step above it.
  const double low=terrainY-.1,high=std::max(terrainY+.1,markerY+body.character.stepUp);
  double floor=0;
  SurfaceId support=0;
  if (!world.SampleWalkingFloor(p.x,p.z,low,high,body.character.slopeRadians,floor,&support)) {
    // A steep terrain triangle can cut through only part of the disc.
    // Use the raw face for layer identity only. The capsule must still
    // fit on walkable ground without switching to another surface.
    return world.SampleDriveSurface(p.x,p.z,low,high,floor,&support) && world.IsTerrainSurface(support) &&
        FitWalkingMarker(world,body,from,point,WalkingMarkerPolicy::KeepLayer);
  }
  point.center.y+=floor-terrainY;
  point.terrainOnly=world.IsTerrainSurface(support);
  point.requiredSurface=point.terrainOnly ? 0 : support;
  return true;
}

bool FitWalkingMarker(const PhysicsWorld& world,const BodyDefinition& body,
    Point3 from,VehiclePathPoint& point,WalkingMarkerPolicy policy) {
  if (body.motion!=MotionKind::Character || (!point.terrainOnly && !point.requiredSurface) || point.radius<=0) return false;
  if (point.marker) {
    point.center=point.marker->position;
    point.marker.reset();
  }
  const double capsuleRadius=body.dimensions.x;
  const double floor=point.center.y-body.dimensions.y-capsuleRadius;
  const double grade=std::tan(body.character.slopeRadians);
  const double band=capsuleRadius*grade+.025;
  SpawnRequest request;
  request.body=body;
  request.pose.position=point.center;
  request.terrainOnly=point.terrainOnly;
  request.requiredSurface=point.requiredSurface;
  request.maximumSlopeRadians=body.character.slopeRadians;
  request.supportMinimumY=floor-band;
  request.supportMaximumY=floor+band;
  const auto direct=world.CheckLevelPlacement(request).status;
  if (direct==SpawnStatus::Created) return false;

  // A ray can see the requested floor where a standing capsule would overlap
  // the slab beside it. Look for a stance inside the marker, nearest ring first.
  const double bearing=std::atan2(from.z-point.center.z,from.x-point.center.x);
  const auto water=world.Definition()->scene.waterHeight;
  auto& p=request.pose.position;
  const auto searchRings=[&](const auto& accept) {
    for (double fraction:{.5,.875}) {
      const double offset=point.radius*fraction;
      for (int sector:{0,1,-1,2,-2,3,-3,4}) {
        const double angle=bearing+sector*.7853981633974483;
        p.x=point.center.x+offset*std::cos(angle);
        p.z=point.center.z+offset*std::sin(angle);
        if (!accept()) continue;
        point.marker=VehicleRouteMarker{point.center,{}};
        point.center.x=p.x;
        point.center.z=p.z;
        return true;
      }
    }
    return false;
  };
  const auto originalLayer=[&]() {
    const auto fit=world.CheckLevelPlacement(request);
    if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-point.center.y)>point.verticalTolerance) return false;
    if (!water || body.swim.enabled) return true;
    double y;
    return world.SampleDriveSurface(p.x,p.z,request.supportMinimumY,request.supportMaximumY,y,nullptr,
        point.requiredSurface,point.terrainOnly,std::cos(body.character.slopeRadians)) &&
        !PhysicsWorld::FloorIsSubmerged(y,*water);
  };
  if (searchRings(originalLayer)) return true;

  // An ON_OBJ ray can reach terrain through a seam too narrow for a capsule.
  // Only an inferred layer may move onto a tread within a reversible step.
  if (policy!=WalkingMarkerPolicy::ObjectPatrol || !point.terrainOnly || point.requiredSurface ||
      direct!=SpawnStatus::Occupied) return false;
  const double step=std::min(body.character.stepUp,body.character.stepDown);
  const double reach=std::min(step,point.verticalTolerance);
  const auto pavement=[&]() {
    SurfaceId paving=0;
    double top=0;
    if (!world.SampleWalkingFloor(p.x,p.z,floor,floor+reach,body.character.slopeRadians,top,&paving) ||
        !paving || world.IsTerrainSurface(paving) || top<=floor ||
        (water && !body.swim.enabled && PhysicsWorld::FloorIsSubmerged(top,*water))) return false;
    request.terrainOnly=false;
    request.requiredSurface=paving;
    request.supportMinimumY=top-band;
    request.supportMaximumY=top+band;
    const auto fit=world.CheckLevelPlacement(request);
    if (fit.status!=SpawnStatus::Created || fit.surface!=paving ||
        std::abs(fit.pose.position.y-point.center.y)>std::min(step+PhysicsWorld::ContactSkin,point.verticalTolerance))
      return false;
    point.center.y+=top-floor;
    point.terrainOnly=false;
    point.requiredSurface=paving;
    return true;
  };
  p=point.center;
  return pavement() || searchRings(pavement);
}
namespace {
// At this pace the walker travels one radius in the time it would take
// to fall half a radius. Use the same cap through touchdown.
double DescentSpeed(const BodyDefinition& body,double pace) {
  return std::min(pace,std::sqrt(9.81*body.dimensions.x));
}
}
std::optional<WalkingDescent> FindWalkingDescent(const PhysicsWorld& world,BodyHandle walker,
    const BodyDefinition& body,Point3 p,Point3 target,double pace,std::optional<GroundBoundary> edge) {
  const double radius=body.dimensions.x;
  std::optional<Point3> departure;
  SurfaceId support=0;
  if (edge) {
    const auto floor=edge->floor;
    if (std::hypot(floor.x-p.x,floor.z-p.z)<=radius) return {};
    SpawnRequest request;
    request.body=body;
    request.pose.position=floor;
    request.maximumSlopeRadians=body.character.slopeRadians;
    request.supportMinimumY=floor.y-.1;
    request.supportMaximumY=floor.y+.1;
    const auto fit=world.CheckPlacement(request);
    if (fit.status!=SpawnStatus::Created) return {};
    p=fit.pose.position;
    departure=p;
    support=fit.surface;
  }
  const double dx=target.x-p.x,dz=target.z-p.z,length=std::hypot(dx,dz);
  // Limit a single descent to three quarters of standing height and
  // never deliberately drop below the destination.
  const double drop=std::min(p.y-target.y,1.5*(radius+body.dimensions.y));
  if (length<=radius || drop<=body.character.stepDown) return {};
  const double slow=DescentSpeed(body,pace);
  const auto direction=edge ? edge->outward : Point3{dx/length,0,dz/length};
  const auto landing=world.PreviewWalkingDescent(walker,{slow*direction.x,0,slow*direction.z},p.y-drop,length,departure);
  if (!landing) return {};
  return WalkingDescent{slow,*landing,departure,support};
}
std::optional<WalkingDescent> PlanWalkingDescent(const PhysicsWorld& world,BodyHandle walker,
    const BodyDefinition& body,Point3 from,Point3 target,double pace,const GroundNavMesh& mesh,
    const GroundPathResult& path,const GroundEndpoint& goal) {
  if (body.motion!=MotionKind::Character || from.y-target.y<=body.character.stepDown ||
      path.status!=GroundPathStatus::Partial || path.reason!=GroundReason::None ||
      path.corners.empty() || path.meshIdentity!=mesh.Report().identity ||
      goal.reason!=GroundReason::None || goal.meshIdentity!=path.meshIdentity) return {};
  const auto distance=[](Point3 a,Point3 b) { return std::hypot(a.x-b.x,a.z-b.z); };
  const double before=distance(from,target);
  // Prefer an immediate drop, then a straight continuation of the corridor.
  const auto direct=FindWalkingDescent(world,walker,body,from,target,pace);
  if (direct && distance(direct->landing,target)<before) return direct;
  const double radius=body.dimensions.x;
  const auto edge=path.corners.back();
  const auto remaining=distance(edge,target);
  if (remaining>radius && remaining<before) {
    const GroundBoundary straight{edge,{(target.x-edge.x)/remaining,0,(target.z-edge.z)/remaining}};
    const auto step=FindWalkingDescent(world,walker,body,from,target,pace,straight);
    if (step && distance(step->landing,target)+radius<before) return step;
  }
  // On one convex polygon, any boundary is accessible from the entry.
  // Replacing a corner in a longer corridor could cut through a wall.
  if (path.corridor.size()!=1) return {};
  std::optional<WalkingDescent> best;
  double score=std::numeric_limits<double>::infinity();
  for (const auto& side:mesh.WalkingBoundaries(path)) {
    const auto trial=FindWalkingDescent(world,walker,body,from,target,pace,side);
    if (!trial) continue;
    const auto a=*trial->departure,b=trial->landing;
    double cost=distance(from,a)+distance(a,b)+distance(b,target);
    if (cost>=score) continue;
    // A side exit can lead away from the goal. Only take it if the
    // loaded mesh already contains a complete onward walk.
    if (distance(b,target)+radius>=before) {
      SpawnRequest request;
      request.body=body;
      request.pose.position=b;
      request.maximumSlopeRadians=body.character.slopeRadians;
      const double floor=b.y-body.dimensions.y-radius;
      request.supportMinimumY=floor-.1;
      request.supportMaximumY=floor+.1;
      const auto start=ResolveGroundEndpoint(mesh,world,request,radius);
      if (start.reason!=GroundReason::None) continue;
      auto search=BeginGroundPath(mesh,start,goal,{512,256,256});
      const auto& onward=AdvanceGroundPath(search,256);
      if (onward.status!=GroundPathStatus::Full) continue;
      cost=distance(from,a)+distance(a,b)+distance(b,start.point)+distance(goal.point,target);
      for (std::size_t i=1;i<onward.corners.size();++i)
        cost+=distance(onward.corners[i-1],onward.corners[i]);
    }
    if (cost<score) { score=cost; best=trial; }
  }
  return best;
}
std::optional<double> WalkingRouteSpeed(const PhysicsWorld& world,BodyHandle walker,const BodyState& state,
    const CharacterSupport& foot,Point3 target,double pace) {
  const auto p=state.pose.position;
  if (!foot.grounded) {
    // Preserve takeoff pace during a descent. Briefly losing contact on a
    // normal run does not start a new descent or impose its approach cap.
    if (target.y>=p.y) return pace;
    const auto takeoff=world.WalkingCommandSpeed(walker);
    // The first unsupported substep can still have zero vertical speed.
    // Ignore float conversion noise in an unchanged command.
    return takeoff>0 && takeoff<pace*(1-std::numeric_limits<float>::epsilon()) ? takeoff : pace;
  }
  if (HasWalkingApproach(world,walker,state,foot,target)) return pace;
  BodyDefinition body;
  if (target.y>=p.y || !world.ReadDefinition(walker,body) || body.motion!=MotionKind::Character) return {};
  const auto step=FindWalkingDescent(world,walker,body,p,target,pace);
  if (!step) return {};
  return step->speed;
}
bool HasWalkingApproach(const PhysicsWorld& world,BodyHandle walker,const BodyState& state,
    const CharacterSupport& foot,Point3 target) {
  BodyDefinition body;
  if (!world.ReadDefinition(walker,body) || body.motion!=MotionKind::Character || !foot.grounded || foot.normal.y<=0)
    return false;
  const auto p=state.pose.position;
  const double dx=target.x-p.x,dz=target.z-p.z,length=std::hypot(dx,dz);
  if (length<.001) return true;
  const auto& gait=body.character;
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.z);
  const double radius=body.dimensions.x;
  const double horizon=std::min(length,radius+speed*dt+speed*speed/(2*gait.acceleration));
  // At a crease the capsule can still touch the previous triangle while
  // its centre is already over the next one. Anchor the first height band
  // on the supporting layer under the centre. At a lip the contact plane
  // remains the reference if the centre projects beyond that layer.
  double floor=foot.point.y-((p.x-foot.point.x)*foot.normal.x+(p.z-foot.point.z)*foot.normal.z)/foot.normal.y;
  const double grade=std::tan(gait.slopeRadians),up=std::cos(gait.slopeRadians);
  const double offset=std::hypot(p.x-foot.point.x,p.z-foot.point.z);
  if (offset>.001) {
    const double band=offset*grade+.025;
    const bool terrain=world.IsTerrainSurface(foot.surface);
    world.SampleDriveSurface(p.x,p.z,foot.point.y-band,foot.point.y+band,floor,nullptr,
        terrain ? 0 : foot.surface,terrain,up);
  }
  const auto water=world.Definition()->scene.waterHeight;
  const auto canEnter=[&](double y) {
    return body.swim.enabled || !water || !PhysicsWorld::FloorIsSubmerged(y,*water);
  };
  const double forwardX=dx/length,forwardZ=dz/length;
  for (double at=0;at<horizon;) {
    const double next=std::min(horizon,at+radius);
    const double rise=(next-at)*grade;
    const double x=p.x+forwardX*next,z=p.z+forwardZ*next;
    double faceY;
    Point3 normal;
    if (!world.SampleDriveSurface(x,z,
        floor-std::max(gait.stepDown,rise)-.025,floor+std::max(gait.stepUp,rise)+.025,
        faceY,nullptr,0,false,0,nullptr,&normal) || !canEnter(faceY)) return false;
    if (normal.y<up) {
      // Measure across the riser. An oblique path can stay on a narrow
      // joint longer than the capsule radius while a tread is beside it.
      constexpr double skin=PhysicsWorld::ContactSkin;
      const double low=floor-gait.stepDown-skin,high=floor+gait.stepUp+skin;
      const double side=forwardX*normal.x+forwardZ*normal.z;
      const double reach=std::copysign(radius/std::hypot(normal.x,normal.z),side);
      const double nx=normal.x*reach,nz=normal.z*reach;
      double landing;
      Point3 across;
      if (!world.SampleDriveSurface(x+nx,z+nz,low,high,landing,nullptr,0,false,0,nullptr,&across)) return false;
      const bool corner=across.y<up;
      if (corner) {
        // A transverse seam can hide the tread on the far side. Only
        // consider a second bevel and stay within the same footprint.
        const double cross=nx*across.z-nz*across.x,dot=nx*across.x+nz*across.z;
        if (std::abs(cross)<=std::abs(dot)) return false;
        const double along=nx*forwardZ-nz*forwardX;
        const double turn=std::copysign(1.,along);
        constexpr double diagonal=.7071067811865475;
        if (!world.SampleDriveSurface(x+(nx-turn*nz)*diagonal,z+(nz+turn*nx)*diagonal,
            low,high,landing,nullptr,0,false,up)) return false;
      }
      if (faceY<low || faceY>std::max(floor,landing)+skin || !canEnter(landing)) return false;
      if (corner || faceY<std::min(floor,landing)-skin) {
        // Adjacent slabs can have a recessed joint. Its bottom must support
        // both the step down from this side and the step up to the far side.
        double bottom;
        if (!world.SampleWalkingFloor(x,z,std::max(low,landing-gait.stepUp-skin),faceY+skin,gait.slopeRadians,bottom) ||
            !canEnter(bottom)) return false;
      }
      // At a shallow crossing angle several forward samples can hit the
      // same descending bevel. The lower tread beside the path is not yet
      // under the capsule. Keep the upper reference until the path leaves it.
      faceY=side>0 ? std::max(floor,landing) : landing;
    }
    floor=faceY;
    at=next;
  }
  return true;
}

GroundCharacterFollower::GroundCharacterFollower(PhysicsWorld& world,const GroundNavMesh& mesh,BodyHandle body,
    const GroundNavMesh* localMesh)
    :world_(world),mesh_(mesh),localMesh_(localMesh),body_(body) {}

GroundCharacterFollower::~GroundCharacterFollower() {
  if (status_==FollowStatus::Moving) world_.MoveCharacter(body_,{});
}
void GroundCharacterFollower::Stop(FollowStatus status,GroundReason reason) {
  world_.MoveCharacter(body_,{});
  status_=status;
  reason_=reason;
  search_.reset();
}
bool GroundCharacterFollower::Begin(std::uint64_t sequence,GroundDestination destination) {
  if (sequence<=sequence_) return false;
  Stop(FollowStatus::Idle);
  sequence_=sequence;
  destination_=destination;
  retries_=0;
  firstStall_.reset();
  lastTick_.reset();
  return Plan();
}
bool GroundCharacterFollower::Retry(std::uint64_t sequence) {
  if (sequence!=sequence_ || status_!=FollowStatus::Stalled) return false;
  if (retries_>=3 || world_.TickNumber()-*firstStall_>=recoveryTicks) {
    Stop(FollowStatus::Blocked);
    return false;
  }
  ++retries_;
  return Plan();
}
bool GroundCharacterFollower::Plan() {
  usingLocalMesh_=false;
  auto reason=SearchOn(mesh_);
  if (MissingGeometry(reason)) {
    const auto local=SearchLocal();
    if (!MissingGeometry(local)) reason=local;
  }
  if (reason==GroundReason::None) return true;
  Stop(FollowStatus::Rejected,reason);
  return false;
}
GroundReason GroundCharacterFollower::SearchLocal() {
  if (!localMesh_ || localMesh_==&mesh_ || usingLocalMesh_) return GroundReason::UnknownCoverage;
  const auto reason=SearchOn(*localMesh_);
  usingLocalMesh_=reason==GroundReason::None;
  return reason;
}
GroundReason GroundCharacterFollower::SearchOn(const GroundNavMesh& mesh) {
  BodyState state;
  const auto start=ResolveWalkingDeparture(mesh,world_,body_);
  if (start.reason!=GroundReason::None) return start.reason;
  if (!world_.ReadDefinition(body_,profile_) || !world_.Read(body_,state)) return GroundReason::InvalidProfile;
  SpawnRequest request;
  request.body=profile_;
  request.pose=state.pose;
  request.maximumSlopeRadians=profile_.character.slopeRadians;
  request.pose.position.x=destination_.x;
  request.pose.position.z=destination_.z;
  request.supportMinimumY=destination_.minimumSupportY;
  request.supportMaximumY=destination_.maximumSupportY;
  request.requiredSurface=destination_.requiredSurface;
  request.terrainOnly=destination_.terrainOnly;
  if (!std::isfinite(destination_.radius) || destination_.radius<0) return GroundReason::InvalidInput;
  arrival_.reset();
  if (destination_.radius>0) arrival_.emplace(GroundArrivalArea{world_,request,destination_.radius});
  // An exact order allows only conversion to Detour float coordinates.
  const double snap=2*std::numeric_limits<float>::epsilon()*
      (1+std::max(std::abs(destination_.x),std::abs(destination_.z)));
  const auto goal=arrival_ ?
      ResolveGroundEndpoint(mesh,world_,request,arrival_->radius,GroundEndpointUse::ArrivalArea) :
      ResolveGroundEndpoint(mesh,world_,request,snap);
  if (goal.reason!=GroundReason::None) return goal.reason;
  search_.reset(); // Release the old query's allocation budget before starting another.
  search_.emplace(BeginGroundPath(mesh,start,goal));
  corner_=0;
  bestDistance_=std::numeric_limits<double>::infinity();
  status_=FollowStatus::Planning;
  return GroundReason::None;
}
FollowStatus GroundCharacterFollower::Update() {
  const auto tick=world_.TickNumber();
  if ((status_==FollowStatus::Planning || status_==FollowStatus::Moving || status_==FollowStatus::Stalled)
      && world_.Find(body_.unit).generation!=body_.generation) {
    Stop(FollowStatus::Rejected,GroundReason::IdentityMismatch);
    return status_;
  }
  if (lastTick_==tick) return status_;
  lastTick_=tick;
  if (firstStall_ && (status_==FollowStatus::Stalled || status_==FollowStatus::Planning ||
      status_==FollowStatus::Moving) && tick-*firstStall_>=recoveryTicks) Stop(FollowStatus::Blocked);
  if (status_!=FollowStatus::Planning && status_!=FollowStatus::Moving) return status_;
  BodyState state;
  CharacterSupport support;
  if (!world_.Read(body_,state) || !world_.ReadCharacterSupport(body_,support)) {
    Stop(FollowStatus::Rejected,GroundReason::IdentityMismatch);
    return status_;
  }
  const auto& path=AdvanceGroundPath(*search_,256,arrival_ ? &*arrival_ : nullptr);
  if (path.status==GroundPathStatus::Pending) return status_;
  if (path.status==GroundPathStatus::Partial) {
    const auto local=SearchLocal();
    if (local==GroundReason::None) return status_;
    if (!MissingGeometry(local)) {
      Stop(FollowStatus::Rejected,local);
      return status_;
    }
  }
  if (path.status!=GroundPathStatus::Full || path.corners.empty()) {
    Stop(path.status==GroundPathStatus::Partial ? FollowStatus::Partial : FollowStatus::Rejected,path.reason);
    return status_;
  }
  if (status_==FollowStatus::Planning) {
    // At a ramp toe the fitted start can be offset from the live centre.
    // Walk that first part of the corridor before turning toward corner one.
    const auto p=path.corners.front();
    corner_=path.corners.size()>1 && std::hypot(p.x-state.pose.position.x,p.z-state.pose.position.z)<.001 ? 1 : 0;
    progressTick_=tick;
    status_=FollowStatus::Moving;
  }
  const bool final=corner_+1==path.corners.size();
  const auto p=state.pose.position;
  const bool exact=final && !arrival_;
  const double dx=(exact ? destination_.x : path.corners[corner_].x)-p.x;
  const double dz=(exact ? destination_.z : path.corners[corner_].z)-p.z;
  const double distance=std::hypot(dx,dz);
  const auto& movement=profile_.character;
  const double epsilon=std::clamp(.01*(profile_.dimensions.x+profile_.dimensions.y),.001,.02);
  // A close corner may still be outside the order. Keep moving until the
  // physical centre enters the original disc, even at its very edge.
  const bool outside=final && arrival_ && std::hypot(p.x-destination_.x,p.z-destination_.z)>destination_.radius;
  const double radius=final ? std::max(2*epsilon,.5*profile_.dimensions.x) : 2*epsilon;
  const bool atCorner=!outside && distance<=radius;
  const double speed=std::hypot(std::hypot(state.linearVelocity.x,state.linearVelocity.z),state.linearVelocity.y);
  bool swimming=false;
  if (profile_.swim.enabled) world_.ReadSwimming(body_,swimming);
  const double maxSpeed=swimming ? profile_.swim.speed : movement.speed;
  const bool atSwimCorner=!final && swimming &&
      std::abs(state.pose.position.y-profile_.dimensions.x-profile_.dimensions.y-path.corners[corner_].y)<=profile_.dimensions.x;
  if (atCorner && speed<=.05*maxSpeed && (support.grounded || atSwimCorner)) {
    if (!final) {
      ++corner_;
      progressTick_=tick;
      bestDistance_=std::numeric_limits<double>::infinity();
      world_.MoveCharacter(body_,{});
      return status_;
    }
    if (support.point.y>=destination_.minimumSupportY && support.point.y<=destination_.maximumSupportY &&
        (!destination_.requiredSurface || support.surface==destination_.requiredSurface) &&
        (!destination_.terrainOnly || world_.IsTerrainSurface(support.surface))) {
      Stop(FollowStatus::Arrived);
      return status_;
    }
  }
  if (distance<=bestDistance_-std::max(4*epsilon,.2*profile_.dimensions.x)) {
    bestDistance_=distance;
    progressTick_=tick;
    // Once there is grounded forward progress a full body width away from
    // the obstruction, the recovered route may take arbitrarily long.
    if (firstStall_ && support.grounded &&
        std::hypot(state.pose.position.x-stallPosition_.x,state.pose.position.z-stallPosition_.z)
            >=2*profile_.dimensions.x) {
      firstStall_.reset();
      retries_=0;
    }
  }
  const bool noFloor=!swimming && support.grounded && !atCorner &&
      !HasWalkingApproach(world_,body_,state,support,{state.pose.position.x+dx,state.pose.position.y,state.pose.position.z+dz});
  if (noFloor || tick-progressTick_>=stallTicks) {
    if (!firstStall_) {
      firstStall_=tick;
      stallPosition_=state.pose.position;
    }
    Stop(retries_>=3 ? FollowStatus::Blocked : FollowStatus::Stalled,noFloor ? GroundReason::NoSupport : GroundReason::None);
    return status_;
  }
  Point3 intent{};
  if (!atCorner && distance>0) {
    const double acceleration=swimming ? profile_.swim.acceleration : movement.acceleration;
    const double targetSpeed=WalkingApproachSpeed(maxSpeed,acceleration,distance);
    intent={dx*targetSpeed/distance,0,dz*targetSpeed/distance};
  }
  if (swimming) intent.y=SurfaceSwimSpeed(profile_.swim,*world_.Definition()->scene.waterHeight,state.pose.position.y);
  if (!world_.MoveCharacter(body_,intent)) Stop(FollowStatus::Rejected,GroundReason::InvalidInput);
  return status_;
}
}
