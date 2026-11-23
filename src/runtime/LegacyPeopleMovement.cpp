#include "LegacyPeopleMovement.h"
#include "LegacyUnitProfilesInternal.h"
#include "GroundNavigation.h"
#include "obase/people/People.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include <algorithm>
#include <cmath>

namespace rr2nw::physics {
using namespace navigation;
namespace {
GroundTileRect RouteTiles(const WorldDefinition& level,const std::vector<VehiclePathPoint>& path,double tile) {
  const auto& b=level.bounds;
  const int columns=int(std::ceil((b.maximum.x-b.minimum.x)/tile));
  const int rows=int(std::ceil((b.maximum.z-b.minimum.z)/tile));
  int x0=columns,z0=rows,x1=0,z1=0;
  for (const auto& point:path) {
    const int x=int(std::floor((point.center.x-b.minimum.x)/tile));
    const int z=int(std::floor((point.center.z-b.minimum.z)/tile));
    if (x<0 || x>=columns || z<0 || z>=rows) throw GroundNavigationError(GroundReason::OutOfBounds,"route node outside the level");
    x0=(std::min)(x0,x); z0=(std::min)(z0,z); x1=(std::max)(x1,x); z1=(std::max)(z1,z);
  }
  x0=(std::max)(0,x0-1); z0=(std::max)(0,z0-1);
  x1=(std::min)(columns-1,x1+1); z1=(std::min)(rows-1,z1+1);
  return {unsigned(x0),unsigned(z0),unsigned(x1-x0+1),unsigned(z1-z0+1)};
}
}

void LegacyPeopleMovement::Start(People& actor) {
  const auto id=actor.getObjectID();
  Stop(id.id);
  if (!actor.m_attr || actor.movementSpeed()<=0) return;
  Route order;
  order.actor=&actor;
  order.source=legacy_profiles::PeopleRoute(*g_arena.getContext(),actor);
  routes_.emplace(id.id,std::move(order));
}

void LegacyPeopleMovement::Stop(std::int32_t owner) {
  const auto found=routes_.find(owner);
  if (found==routes_.end()) return;
  if (const auto* binding=session_.Binding(owner)) {
    const auto handle=session_.World().Find(binding->unit);
    if (found->second.motion==MotionKind::Character) session_.World().MoveCharacter(handle,{});
    else session_.World().Drive(handle,0,0);
  }
  routes_.erase(found);
}

void LegacyPeopleMovement::Prepare(Route& r,const LegacyBodyBinding& binding,BodyHandle handle) {
  auto& world=session_.World();
  BodyDefinition body;
  BodyState state;
  if (!world.ReadDefinition(handle,body) || !world.Read(handle,state))
    throw std::runtime_error("route owner lost its physical body");
  r.motion=body.motion;
  r.speed=r.actor->movementSpeed();
  const auto com=binding.modelCOM;
  r.path.push_back({state.pose.position,1,.8});
  r.nodes.push_back(std::size_t(r.source.previous));
  std::map<std::size_t,std::size_t> visited;
  std::size_t from=r.source.previous,to=r.source.next;
  while (!visited.count(to)) {
    const auto marker=r.source.nodes[to],prior=r.source.nodes[from];
    const double dx=marker.x-prior.x,dz=marker.z-prior.z,len=std::hypot(dx,dz);
    const double fx=len>.001 ? dx/len : 0,fz=len>.001 ? dz/len : 1;
    const double x=marker.x-com.z*fx-com.x*fz,z=marker.z-com.z*fz+com.x*fx;
    double floor=0;
    SurfaceId support=0;
    // Ground route markers may be many metres above a flat floor. Project
    // through the authored layer down to this cell's terrain. The first
    // support encountered retains bridges and roads above the terrain.
    double land=0;
    if (!SampleTerrainHeight(level_->terrain,x,z,land) ||
        !world.SampleDriveSurface(x,z,land-.1,(std::max)(land+.1,marker.y+2),floor,&support))
      throw GroundNavigationError(GroundReason::NoSupport,"route node has no support");
    const bool terrain=world.IsTerrainSurface(support);
    visited.emplace(to,r.path.size());
    r.path.push_back({{x,floor+com.y,z},body.motion==MotionKind::Character ? .35 : 1.,.8,
        terrain ? 0 : support,terrain});
    r.nodes.push_back(to);
    from=to;
    if (++to==r.source.nodes.size()) {
      if (!r.source.repeatFrom) break;
      to=*r.source.repeatFrom;
    }
    if (visited.count(to)) r.repeat=visited.at(to);
  }
  if (r.repeat && *r.repeat==r.path.size()-1) r.repeat.reset();
  if (body.motion==MotionKind::Drum) {
    GroundBakeSettings bake;
    bake.cellSize=.25; bake.cellHeight=.1;
    const auto mesh=BakeGroundNavigation(level_,body,RouteTiles(*level_,r.path,bake.tileSize),bake);
    const auto goals=std::move(r.path);
    const auto nodes=std::move(r.nodes);
    r.path={goals.front()}; r.nodes={nodes.front()};
    std::vector<GroundEndpoint> endpoints;
    for (const auto& point:goals) {
      SpawnRequest request;
      request.body=body;
      request.pose.position=point.center;
      request.supportMinimumY=point.center.y-com.y-3.5;
      request.supportMaximumY=point.center.y-com.y+3.5;
      request.requiredSurface=point.requiredSurface;
      const auto endpoint=ResolveGroundEndpoint(mesh,world,request,2,point.requiredSurface
          ? GroundEndpointUse::Placement : GroundEndpointUse::SurfaceTransit);
      if (endpoint.reason!=GroundReason::None)
        throw GroundNavigationError(endpoint.reason,"route endpoint rejected");
      endpoints.push_back(endpoint);
    }
    const auto repeat=r.repeat;
    for (std::size_t i=1;i<goals.size()+(repeat ? 1 : 0);++i) {
      const bool wrap=i==goals.size();
      const auto target=wrap ? *repeat : i;
      auto search=BeginGroundPath(mesh,endpoints[i-1],endpoints[target]);
      const GroundPathResult* path;
      do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
      if (path->status!=GroundPathStatus::Full || path->corners.size()<2)
        throw GroundNavigationError(path->reason,"incomplete route");
      for (std::size_t j=1;j+1<path->corners.size();++j) {
        const auto p=path->corners[j];
        r.path.push_back({{p.x,p.y+com.y,p.z},.35,.8});
        r.nodes.push_back({});
      }
      if (!wrap) {
        if (repeat && i==*repeat) r.repeat=r.path.size();
        r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
      }
    }
  }
  if (body.motion!=MotionKind::Character)
    r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{1,r.repeat});
  r.prepared=true;
}

void LegacyPeopleMovement::Update() {
  auto& world=session_.World();
  for (auto& entry:routes_) {
    auto& r=entry.second;
    const auto* binding=session_.Binding(entry.first);
    if (!binding || r.finished || r.blocked || world.TickNumber()<r.retryTick) continue;
    const auto handle=world.Find(binding->unit);
    if (!r.prepared) {
      try {
        Prepare(r,*binding,handle);
      } catch (const GroundNavigationError& error) {
        r.blocked=true;
        echo("Movement route %s blocked: %s (%s)",r.source.name.c_str(),error.what(),GroundReasonName(error.Reason()));
        continue;
      }
    }
    const auto before=r.target;
    if (r.vehicle) {
      const auto status=r.vehicle->Update();
      if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("invalid physical route owner");
      if (status==VehicleFollowStatus::Stalled) {
        // Preserve the last reached mission node. A moving body can clear
        // the corridor before the next attempt from the actual stopped pose.
        r.vehicle.reset();
        r.prepared=false;
        r.source.previous=r.actor->m_previousRouteNode;
        r.source.next=r.actor->m_curNode;
        r.path.clear(); r.nodes.clear(); r.repeat.reset(); r.target=1;
        r.retryTick=world.TickNumber()+40;
        continue;
      }
      r.finished=status==VehicleFollowStatus::Arrived;
      r.target=r.vehicle->Next();
    } else {
      BodyState state;
      if (!world.Read(handle,state)) throw std::runtime_error("walking route lost body");
      const auto goal=r.path[r.target].center,p=state.pose.position;
      const double dx=goal.x-p.x,dz=goal.z-p.z,d=std::hypot(dx,dz);
      CharacterSupport contact;
      if (!world.ReadCharacterSupport(handle,contact)) throw std::runtime_error("walking route lost support record");
      const auto& point=r.path[r.target];
      if (d<=point.radius && std::abs(goal.y-p.y)<=point.verticalTolerance && contact.grounded &&
          (!point.requiredSurface || point.requiredSurface==contact.surface) &&
          (!point.terrainOnly || world.IsTerrainSurface(contact.surface))) {
        if (r.target+1<r.path.size()) ++r.target;
        else if (r.repeat) r.target=*r.repeat;
        else r.finished=true;
      }
      const auto target=r.path[r.target].center;
      const double ax=target.x-p.x,az=target.z-p.z,length=std::hypot(ax,az);
      double speed=0;
      if (!r.finished && length>.001) {
        const auto q=state.pose.rotation;
        const double yaw=std::atan2(2*(q.x*q.z+q.w*q.y),1-2*(q.x*q.x+q.y*q.y));
        const double turn=std::remainder(std::atan2(ax,az)-yaw,6.283185307179586);
        const double limit=std::abs(binding->turnRate)*PhysicsWorld::TickSeconds;
        if (!world.SetCharacterHeading(handle,yaw+std::clamp(turn,-limit,limit)))
          throw std::runtime_error("walking route turn refused");
        speed=(std::min)(r.speed,length/PhysicsWorld::TickSeconds)/length;
      }
      if (!world.MoveCharacter(handle,{ax*speed,0,az*speed})) throw std::runtime_error("walking route command refused");
    }
    if (before!=r.target || r.finished) {
      if (r.nodes[before]) r.actor->m_previousRouteNode=int(*r.nodes[before]);
      if (r.target<r.nodes.size() && r.nodes[r.target]) {
        r.actor->m_curNode=int(*r.nodes[r.target]);
        const auto p=r.source.nodes[r.actor->m_curNode];
        r.actor->m_stateNextNode[0]=r.actor->m_nextNode=CFVector3(p.x,p.y,p.z);
      }
    }
  }
}
}
