#include "LegacyPeopleMovement.h"
#include "LegacyUnitProfilesInternal.h"
#include "obase/people/People.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace rr2nw::physics {
using namespace navigation;
namespace {
void FaceCharacter(PhysicsWorld& world,BodyHandle handle,const BodyState& state,double dx,double dz,double turnRate) {
  if (std::hypot(dx,dz)<.001) return;
  const auto forward=RotateVector(state.pose.rotation,{0,0,1});
  const double yaw=std::atan2(forward.x,forward.z);
  const double turn=std::remainder(std::atan2(dx,dz)-yaw,6.283185307179586);
  const double limit=std::abs(turnRate)*PhysicsWorld::TickSeconds;
  if (!world.SetCharacterHeading(handle,yaw+std::clamp(turn,-limit,limit)))
    throw std::runtime_error("walking turn refused");
}
GroundTileRect RouteTiles(const WorldDefinition& level,const std::vector<VehiclePathPoint>& path,
    std::size_t count,double tile,double margin) {
  const auto& b=level.bounds;
  const int columns=int(std::ceil((b.maximum.x-b.minimum.x)/tile));
  const int rows=int(std::ceil((b.maximum.z-b.minimum.z)/tile));
  int x0=columns,z0=rows,x1=0,z1=0;
  for (std::size_t i=0;i<count;++i) {
    const auto& point=path[i];
    const int x=int(std::floor((point.center.x-b.minimum.x)/tile));
    const int z=int(std::floor((point.center.z-b.minimum.z)/tile));
    if (x<0 || x>=columns || z<0 || z>=rows) throw GroundNavigationError(GroundReason::OutOfBounds,"route node outside the level");
    const double localX=point.center.x-b.minimum.x,localZ=point.center.z-b.minimum.z;
    x0=(std::min)(x0,int(std::floor((localX-margin)/tile)));
    z0=(std::min)(z0,int(std::floor((localZ-margin)/tile)));
    x1=(std::max)(x1,int(std::floor((localX+margin)/tile)));
    z1=(std::max)(z1,int(std::floor((localZ+margin)/tile)));
  }
  x0=(std::max)(0,x0); z0=(std::max)(0,z0);
  x1=(std::min)(columns-1,x1); z1=(std::min)(rows-1,z1);
  return {unsigned(x0),unsigned(z0),unsigned(x1-x0+1),unsigned(z1-z0+1)};
}
}

LegacyPeopleMovement::LegacyPeopleMovement(std::shared_ptr<const WorldDefinition> level,LegacyPhysicsSession& session)
    :level_(std::move(level)),archive_(level_,GroundTileArchive::UserDirectory()),session_(session) {}

void LegacyPeopleMovement::Start(People& actor) {
  const auto id=actor.getObjectID();
  Stop(id.id);
  if (!actor.m_attr || actor.movementSpeed()<=0) return;
  Route order;
  order.actor=&actor;
  order.source=legacy_profiles::PeopleRoute(*g_arena.getContext(),actor);
  if (const auto* name=std::getenv("RR2NW_ROUTE_TRACE")) order.trace=order.source.name==name;
  routes_.emplace(id.id,std::move(order));
}

void LegacyPeopleMovement::Stop(std::int32_t owner) {
  const auto found=routes_.find(owner);
  if (found==routes_.end()) return;
  if (const auto* binding=session_.Binding(owner)) {
    const auto handle=session_.World().Find(binding->unit);
    if (found->second.motion==MotionKind::Character) session_.World().MoveCharacter(handle,{});
    else if (found->second.motion==MotionKind::Hover) {
      BodyState state;
      if (session_.World().Read(handle,state)) session_.World().Fly(handle,{{},state.pose.rotation,true});
    }
    else session_.World().Drive(handle,0,0);
  }
  routes_.erase(found);
}

unsigned LegacyPeopleMovement::Detours(std::int32_t owner) const {
  const auto found=routes_.find(owner);
  return found==routes_.end() ? 0 : found->second.detours;
}

const GroundNavMesh& LegacyPeopleMovement::RouteMesh(const BodyDefinition& body,GroundTileRect area,
    const GroundBakeSettings& settings) {
  for (auto it=meshes_.begin();it!=meshes_.end();++it) {
    if (it->Covers(body,area,&session_.World())) {
      meshes_.splice(meshes_.begin(),meshes_,it);
      return meshes_.front();
    }
  }
  // Every entry uses this level's immutable geometry and the same resolution.
  // Reserve at least half the resident pool for the next bake.
  std::size_t retained=0;
  for (const auto& mesh:meshes_) retained+=mesh.Report().residentBytes;
  while (meshes_.size()>=8 || retained>settings.residentBytes/2) {
    retained-=meshes_.back().Report().residentBytes;
    meshes_.pop_back();
  }
  meshes_.push_front(BakeGroundNavigation(level_,body,area,settings,{},&archive_,&session_.World()));
  const auto& report=meshes_.front().Report();
  echo("Movement navigation profile %u tiles %u loaded %u bytes %u time_ms %.1f",body.profile,
      report.tiles,report.loadedTiles,unsigned(report.residentBytes),report.milliseconds);
  return meshes_.front();
}

void LegacyPeopleMovement::WaitForPassage(Route& r,BodyHandle handle) {
  auto& world=session_.World();
  r.blocked=true;
  GroundObstacle vehicle;
  if (r.blocker.unit && world.ReadObstacle(r.blocker,vehicle)) r.waitingFor=vehicle;
  BodyState state;
  BodyDefinition body;
  if (!world.Read(handle,state) || !world.ReadDefinition(handle,body))
    throw std::runtime_error("waiting route lost its physical body");
  const auto a=state.pose.position,b=r.source.nodes.at(r.actor->m_curNode);
  const auto bounds=GroundVehicleBounds(body);
  const double margin=bounds ? std::hypot(bounds->maximum.x-bounds->minimum.x,bounds->maximum.z-bounds->minimum.z) :
      2*body.dimensions.x;
  r.waitingRegion={{(std::min)(a.x,b.x)-margin,world.WorldBounds().minimum.y,(std::min)(a.z,b.z)-margin},
      {(std::max)(a.x,b.x)+margin,world.WorldBounds().maximum.y,(std::max)(a.z,b.z)+margin}};
  r.waitingObstacles=world.PassageObstacleBounds(r.waitingRegion,r.motion==MotionKind::Boat ? handle.unit : 0);
  r.retryTick=world.TickNumber()+40;
}

void LegacyPeopleMovement::Retry(Route& route,BodyHandle handle) {
  auto& world=session_.World();
  if (route.vehicle && route.vehicle->Next()<route.path.size()) {
    BodyState state;
    BodyDefinition body;
    double gap=0; UnitId blocker=0; SurfaceId surface=0;
    if (world.Read(handle,state) && world.ReadDefinition(handle,body) && world.ChassisHullClearance(handle,8,
        body.motion==MotionKind::Drum ? body.drum.slopeRadians : body.chassis.slopeRadians,gap,&blocker,&surface)) {
      const auto p=state.pose.position,t=route.path[route.vehicle->Next()].center;
      route.bumper=route.vehicle->Obstruction();
      if (!route.bumper.unit && !route.bumper.surface) route.bumper={blocker,0,false};
      // A kerb encountered during the detour does not remove the parked
      // vehicle from the road. Keep its live footprint until the marker.
      if (route.bumper.unit) route.blocker=world.Find(route.bumper.unit);
      echo("Movement route %s stalled at %.2f %.2f %.2f aiming %.2f %.2f %.2f forward_gap %.2f blocker %llu surface %u",
          route.source.name.c_str(),p.x,p.y,p.z,t.x,t.y,t.z,gap,static_cast<unsigned long long>(blocker),surface);
      if (route.trace && IsChassis(body.motion)) {
        double back=0;
        UnitId behind=0;
        SurfaceId rearSurface=0;
        if (world.ChassisHullClearance(handle,-8,body.chassis.slopeRadians,back,&behind,&rearSurface))
          echo("Movement route trace %s rear_gap %.2f blocker %llu surface %u",route.source.name.c_str(),
              back,static_cast<unsigned long long>(behind),rearSurface);
        std::vector<WheelState> wheels;
        if (world.ReadWheels(handle,wheels)) {
          std::ostringstream contact;
          for (const auto& wheel:wheels) if (wheel.bearing)
            contact<<" ["<<wheel.surface<<' '<<wheel.forceArm.x<<' '<<wheel.forceArm.z<<']';
          const auto q=state.pose.rotation;
          const auto& goal=route.path[route.vehicle->Next()];
          const auto center=goal.CenterAt(q);
          echo("Movement route trace %s body_up_y %.3f goal_dxz %.3f goal_dy %.3f radius %.2f surface %u terrain %d loaded supports [surface x z]%s",
              route.source.name.c_str(),1-2*(q.x*q.x+q.z*q.z),std::hypot(center.x-p.x,center.z-p.z),
              center.y-p.y,goal.radius,goal.requiredSurface,int(goal.terrainOnly),contact.str().c_str());
        }
      }
    }
  }
  route.vehicle.reset();
  if (route.motion==MotionKind::Character) world.MoveCharacter(handle,{});
  route.prepared=false;
  route.source.previous=route.actor->m_previousRouteNode;
  route.source.next=route.actor->m_curNode;
  route.path.clear(); route.nodes.clear(); route.repeat.reset(); route.target=1;
  route.retryTick=world.TickNumber()+40;
  if (++route.detourAttempts>3) {
    WaitForPassage(route,handle);
    echo("Movement route %s blocked at node %d after three detours",route.source.name.c_str(),route.actor->m_curNode);
  }
}

void LegacyPeopleMovement::Prepare(Route& r,const LegacyBodyBinding& binding,BodyHandle handle) {
  auto& world=session_.World();
  BodyDefinition body;
  BodyState state;
  if (!world.ReadDefinition(handle,body) || !world.Read(handle,state))
    throw std::runtime_error("route owner lost its physical body");
  r.motion=body.motion;
  if (binding.fixedGuideway) r.hover.SetPassageDirectory(archive_.Directory());
  r.speed=r.actor->movementSpeed();
  const auto com=binding.modelCOM;
  const double rideHeight=com.y-binding.soleY;
  r.path.push_back({state.pose.position,1,.8});
  r.nodes.push_back(std::size_t(r.source.previous));
  std::map<std::size_t,std::size_t> visited;
  std::size_t from=r.source.previous,to=r.source.next;
  while (!visited.count(to)) {
    const auto marker=r.source.nodes[to],prior=r.source.nodes[from];
    const double dx=marker.x-prior.x,dz=marker.z-prior.z,len=std::hypot(dx,dz);
    const double fx=len>.001 ? dx/len : 0,fz=len>.001 ? dz/len : 1;
    const double x=marker.x-com.z*fx-com.x*fz,z=marker.z-com.z*fz+com.x*fx;
    visited.emplace(to,r.path.size());
    if (body.motion==MotionKind::Hover) {
      const Point3 center=binding.fixedGuideway ? Point3{marker.x,marker.y+binding.subjectToModelY,marker.z} :
          Point3{x,marker.y+binding.subjectToModelY+com.y,z};
      r.path.push_back({center,.55,.55});
    } else if (body.motion==MotionKind::Boat) {
      if (!level_->scene.waterHeight) throw GroundNavigationError(GroundReason::NoSupport,"no water on this level");
      const auto water=*level_->scene.waterHeight;
      r.path.push_back({{x,water+binding.subjectToModelY+com.y,z},.65,.8});
      r.path.back().marker=VehicleRouteMarker{marker,LegacyModelToPhysicsLocal(com)};
    } else {
      // The first support below an ON_OBJ marker retains bridges above terrain.
      double land=0,floor=0;
      SurfaceId support=0;
      if (!SampleTerrainHeight(level_->terrain,x,z,land))
        throw GroundNavigationError(GroundReason::NoSupport,"route node has no support");
      if (binding.terrainOnly) floor=land;
      else if (!world.SampleDriveSurface(x,z,land-.1,(std::max)(land+.1,marker.y+2),floor,&support))
        throw GroundNavigationError(GroundReason::NoSupport,"route node has no support");
      const bool terrain=binding.terrainOnly || world.IsTerrainSurface(support);
      r.path.push_back({{x,floor+rideHeight,z},body.motion==MotionKind::Character ? .35 : 1.,.8,
          terrain ? 0 : support,terrain});
      if (body.motion!=MotionKind::Character)
        r.path.back().marker=VehicleRouteMarker{marker,LegacyModelToPhysicsLocal(com)};
    }
    r.nodes.push_back(to);
    from=to;
    if (++to==r.source.nodes.size()) {
      if (!r.source.repeatFrom) break;
      to=*r.source.repeatFrom;
    }
    if (visited.count(to)) r.repeat=visited.at(to);
  }
  if (r.repeat && *r.repeat==r.path.size()-1) r.repeat.reset();
  if (body.motion==MotionKind::Drum || r.detourAttempts) {
    GroundBakeSettings bake;
    bake.cellSize=.25; bake.cellHeight=.1;
    if (body.motion==MotionKind::Character) {
      bake.cellSize=body.dimensions.x<1 ? .125 : .25;
      bake.cellHeight=.05; bake.tileSize=32;
    }
    // Keep the authored rolling course through terrain creases. A stopped
    // suspension vehicle needs a bypass only to its next mission node.
    const bool wholeCourse=body.motion==MotionKind::Drum;
    const std::size_t count=wholeCourse ? r.path.size() : 2;
    double margin=bake.tileSize;
    GroundObstacle blockerBounds;
    const auto bounds=GroundVehicleBounds(body);
    const bool avoidUnit=r.blocker.unit && world.ReadObstacle(r.blocker,blockerBounds);
    bool avoidSurface=false;
    if (!avoidUnit && body.motion==MotionKind::Wheeled && bounds && r.bumper.surface &&
        world.ReadSurfaceObstacle(r.bumper.surface,blockerBounds)) {
      // A post can obstruct a bumper even when the navmesh admits the
      // centreline. Keep extended decks and building complexes in the mesh.
      const auto box=blockerBounds.Envelope();
      const double length=bounds->maximum.z-bounds->minimum.z;
      avoidSurface=box.maximum.x-box.minimum.x<=length && box.maximum.z-box.minimum.z<=length;
    }
    const bool avoid=avoidUnit || avoidSurface;
    if (!wholeCourse || avoid) {
      double reach=body.dimensions.x;
      if (bounds) {
        reach=std::hypot((std::max)(-bounds->minimum.x,bounds->maximum.x),
            (std::max)(-bounds->minimum.z,bounds->maximum.z));
        if (!wholeCourse) { bake.cellSize=reach>=4 ? .5 : .25; bake.tileSize=32; }
      }
      margin=(std::max)(8.,2*reach)*r.detourAttempts;
    }
    std::optional<GroundNavMesh> bypass;
    const auto retreat=avoid ? FindVehicleRetreat(world,handle,body,state,
        avoidUnit ? VehicleObstruction{r.blocker.unit,0,r.bumper.behind} : r.bumper) : std::nullopt;
    if (avoid) {
      auto local=bake;
      local.obstacle=blockerBounds;
      bypass=BakeGroundNavigation(level_,body,RouteTiles(*level_,r.path,2,bake.tileSize,margin),local,{},&archive_,&world);
    }
    const auto& mesh=bypass && !wholeCourse ? *bypass :
        RouteMesh(body,RouteTiles(*level_,r.path,count,bake.tileSize,wholeCourse ? bake.tileSize : margin),bake);
    const auto goals=std::move(r.path);
    const auto nodes=std::move(r.nodes);
    r.path={goals.front()}; r.nodes={nodes.front()};
    if (retreat) { r.path.push_back(*retreat); r.nodes.push_back({}); }
    const auto resolve=[&](const GroundNavMesh& sector,std::size_t i) {
      const auto& point=!i && retreat ? *retreat : goals[i];
      SpawnRequest request;
      request.body=body;
      request.pose.position=point.center;
      request.supportMinimumY=point.center.y-rideHeight-3.5;
      request.supportMaximumY=point.center.y-rideHeight+3.5;
      request.requiredSurface=point.requiredSurface;
      if (i && point.terrainOnly && !world.SelectGroundLayer(request,true))
        throw GroundNavigationError(GroundReason::NoSupport,"route endpoint outside terrain");
      if (i==0) {
        CharacterSupport contact;
        SurfaceId under=0;
        double y=0;
        if (!retreat && world.ReadCharacterSupport(handle,contact) && contact.grounded)
          under=contact.surface;
        else
          world.SampleDriveSurface(point.center.x,point.center.z,request.supportMinimumY,request.supportMaximumY,y,&under);
        if (under) {
          request.terrainOnly=world.IsTerrainSurface(under);
          request.requiredSurface=request.terrainOnly ? 0 : under;
        }
      }
      if (body.motion==MotionKind::Character) request.maximumSlopeRadians=body.character.slopeRadians;
      const auto endpoint=ResolveGroundEndpoint(sector,world,request,2,body.motion==MotionKind::Character
          ? GroundEndpointUse::Placement : GroundEndpointUse::SurfaceTransit);
      if (endpoint.reason!=GroundReason::None) {
        const auto message=std::string(i ? "destination " : "current position ")+std::to_string(nodes[i].value())+
            " at "+std::to_string(point.center.x)+","+std::to_string(point.center.y)+","+std::to_string(point.center.z)+
            " surface "+std::to_string(request.requiredSurface);
        throw GroundNavigationError(endpoint.reason,message.c_str());
      }
      return endpoint;
    };
    std::vector<GroundEndpoint> endpoints;
    for (std::size_t i=0;i<count;++i) endpoints.push_back(resolve(mesh,i));
    const auto repeat=r.repeat;
    for (std::size_t i=1;i<count+(wholeCourse && repeat ? 1 : 0);++i) {
      const bool wrap=i==goals.size();
      const auto target=wrap ? *repeat : i;
      auto search=i==1 && wholeCourse && bypass ? BeginGroundPath(*bypass,resolve(*bypass,0),resolve(*bypass,target)) :
          BeginGroundPath(mesh,endpoints[i-1],endpoints[target]);
      const GroundPathResult* path;
      do { path=&AdvanceGroundPath(search,256); } while (path->status==GroundPathStatus::Pending);
      if (r.trace && path->status==GroundPathStatus::Partial && !path->corners.empty()) {
        const auto& start=endpoints[i-1];
        const auto& goal=endpoints[target];
        const auto end=path->corners.back();
        echo("Movement route trace %s partial from %.2f %.2f %.2f surface %u to %.2f %.2f %.2f surface %u; reached %.2f %.2f %.2f after %u expansions",
            r.source.name.c_str(),start.point.x,start.point.y,start.point.z,start.surface,goal.point.x,goal.point.y,goal.point.z,
            goal.surface,end.x,end.y,end.z,path->expansions);
      }
      if (i==1 && bypass && path->status==GroundPathStatus::Partial && path->reason==GroundReason::None)
        throw GroundNavigationError(GroundReason::Occupied,"obstruction disconnects the route");
      if (path->status!=GroundPathStatus::Full || path->corners.empty())
        throw GroundNavigationError(path->reason,"incomplete route");
      if (i==1 && bypass) echo("Movement route %s planned past unit %llu surface %u to node %d with %u corners retreat_m %.2f",
          r.source.name.c_str(),static_cast<unsigned long long>(r.blocker.unit),r.bumper.surface,int(*nodes[target]),unsigned(path->corners.size()),
          retreat ? std::hypot(retreat->center.x-state.pose.position.x,retreat->center.z-state.pose.position.z) : 0.);
      for (std::size_t j=1;j+1<path->corners.size();++j) {
        const auto p=path->corners[j];
        r.path.push_back({{p.x,p.y+rideHeight,p.z},.35,.8,0,false,VehiclePathUse::Transit});
        r.nodes.push_back({});
      }
      if (!wrap) {
        if (repeat && i==*repeat) r.repeat=r.path.size();
        r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
      }
    }
    for (std::size_t i=count;i<goals.size();++i) {
      if (repeat && i==*repeat) r.repeat=r.path.size();
      r.path.push_back(goals[i]); r.nodes.push_back(nodes[i]);
    }
    if (r.detourAttempts && r.path.size()>goals.size()) ++r.detours;
  }
  if (r.trace && r.detourAttempts) for (std::size_t i=0;i<r.path.size() && (i<2 || !r.nodes[i-1]);++i) {
    const auto p=r.path[i].center;
    echo("Movement route trace %s point %u at %.2f %.2f %.2f reverse %d",r.source.name.c_str(),unsigned(i),p.x,p.y,p.z,int(r.path[i].use==VehiclePathUse::Retreat));
  }
  if (body.motion!=MotionKind::Character && body.motion!=MotionKind::Hover && body.motion!=MotionKind::Boat)
    r.vehicle=std::make_unique<GroundVehicleFollower>(world,handle,r.path,r.speed,VehiclePathTraversal{1,r.repeat});
  r.bestDistance=std::numeric_limits<double>::infinity();
  r.progressTick=world.TickNumber();
  r.prepared=true;
}

void LegacyPeopleMovement::Update() {
  auto& world=session_.World();
  for (auto& entry:routes_) {
    auto& r=entry.second;
    const auto* binding=session_.Binding(entry.first);
    if (!binding) continue;
    const auto handle=world.Find(binding->unit);
    CFVector3 aim;
    bool hold=false;
    const bool tracking=r.motion==MotionKind::Character && r.actor->trackPhysicalTarget(aim,hold);
    if (tracking) {
      BodyState state;
      if (!world.Read(handle,state)) throw std::runtime_error("walking shooter lost body");
      FaceCharacter(world,handle,state,aim.x-state.pose.position.x,aim.z-state.pose.position.z,binding->turnRate);
      if (hold) {
        if (!world.MoveCharacter(handle,{})) throw std::runtime_error("walking shooter could not stop");
        r.progressTick=world.TickNumber();
        continue;
      }
    }
    if (r.finished || world.TickNumber()<r.retryTick) continue;
    if (r.blocked) {
      if (!r.waitingFor && r.waitingObstacles.empty()) continue;
      GroundObstacle current;
      const auto nearby=[](Point3 a,Point3 b){ return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z)<.5; };
      const bool carMoved=r.waitingFor && (!world.ReadObstacle(r.blocker,current) ||
          !std::equal(current.base.begin(),current.base.end(),r.waitingFor->base.begin(),nearby));
      const bool obstacleMoved=!r.waitingObstacles.empty() &&
          r.waitingObstacles!=world.PassageObstacleBounds(r.waitingRegion,r.motion==MotionKind::Boat ? binding->unit : 0);
      if (!carMoved && !obstacleMoved) { r.retryTick=world.TickNumber()+40; continue; }
      r.waitingFor.reset(); r.waitingObstacles.clear();
      r.blocked=false; r.prepared=false; r.detourAttempts=r.motion==MotionKind::Boat ? 0 : 1;
      r.source.previous=r.actor->m_previousRouteNode;
      r.source.next=r.actor->m_curNode;
      r.path.clear(); r.nodes.clear(); r.repeat.reset(); r.target=1;
    }
    if (!r.prepared) {
      try {
        Prepare(r,*binding,handle);
      } catch (const GroundNavigationError& error) {
        const bool retry=error.Reason()==GroundReason::Occupied || (r.blocker.unit && error.Reason()==GroundReason::NoPolygon) ||
            (r.detourAttempts && error.Reason()==GroundReason::UnknownCoverage);
        echo("Movement route %s %s: %s (%s)",r.source.name.c_str(),retry ? "retrying" : "blocked",
            error.what(),GroundReasonName(error.Reason()));
        if (retry) Retry(r,handle);
        else if (error.Reason()==GroundReason::NoPolygon || error.Reason()==GroundReason::NoSupport ||
            error.Reason()==GroundReason::None) WaitForPassage(r,handle);
        else r.blocked=true;
        continue;
      }
    }
    const auto before=r.target;
    const auto advance=[&] {
      if (r.target+1<r.path.size()) ++r.target;
      else if (r.repeat) r.target=*r.repeat;
      else r.finished=true;
    };
    if (r.vehicle) {
      const auto status=r.vehicle->Update();
      if (r.trace && r.detourAttempts && world.TickNumber()%20==0 && r.vehicle->Next()<r.path.size()) {
        BodyState actual;
        if (world.Read(handle,actual)) {
          const auto p=actual.pose.position;
          const auto q=actual.pose.rotation;
          const double yaw=std::atan2(2*(q.x*q.z+q.w*q.y),1-2*(q.x*q.x+q.y*q.y));
          const auto speed=actual.linearVelocity.x*std::sin(yaw)+actual.linearVelocity.z*std::cos(yaw);
          echo("Movement route trace %s tick %llu target %u x %.3f z %.3f yaw %.3f speed %.3f shunt %d",r.source.name.c_str(),
              static_cast<unsigned long long>(world.TickNumber()),unsigned(r.vehicle->Next()),p.x,p.z,yaw,speed,int(r.vehicle->Shunting()));
        }
      }
      if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("invalid physical route owner");
      if (status==VehicleFollowStatus::Stalled) {
        Retry(r,handle);
        continue;
      }
      r.finished=status==VehicleFollowStatus::Arrived;
      r.target=r.vehicle->Next();
    } else if (r.motion==MotionKind::Hover) {
      const auto loaded=r.hover.LoadedPassages();
      const auto status=r.hover.Update(world,handle,r.path[r.target].center,r.speed,binding->fixedGuideway,
          binding->fixedGuideway ? LegacyModelToPhysicsLocal(binding->modelCOM) : Point3{0,0,0});
      if (r.hover.LoadedPassages()!=loaded)
        echo("Movement route %s using cooked guideway to node %d",r.source.name.c_str(),r.actor->m_curNode);
      if (status==HoverStatus::Invalid) throw std::runtime_error("invalid airborne route owner");
      if (status==HoverStatus::Arrived) advance();
    } else if (r.motion==MotionKind::Boat) {
      const auto status=r.ship.Update(world,handle,r.path[r.target],r.speed);
      if (status==VehicleFollowStatus::Stalled) {
        WaitForPassage(r,handle);
        echo("Movement route %s blocked: no water passage to node %d",r.source.name.c_str(),r.actor->m_curNode);
        continue;
      }
      if (status==VehicleFollowStatus::Invalid) throw std::runtime_error("ship drive refused");
      if (status==VehicleFollowStatus::Arrived) advance();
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
        advance();
        r.bestDistance=std::numeric_limits<double>::infinity();
        r.progressTick=world.TickNumber();
      } else if (d+.05<r.bestDistance) {
        r.bestDistance=d;
        r.progressTick=world.TickNumber();
      } else if (world.TickNumber()-r.progressTick>=80) {
        Retry(r,handle);
        continue;
      }
      const auto target=r.path[r.target].center;
      const double ax=target.x-p.x,az=target.z-p.z,length=std::hypot(ax,az);
      double speed=0;
      if (!r.finished && length>.001) {
        if (!tracking) FaceCharacter(world,handle,state,ax,az,binding->turnRate);
        speed=(std::min)(r.speed,length/PhysicsWorld::TickSeconds)/length;
      }
      if (!world.MoveCharacter(handle,{ax*speed,0,az*speed})) throw std::runtime_error("walking route command refused");
    }
    if (before!=r.target || r.finished) {
      if (r.nodes[before]) {
        r.actor->m_previousRouteNode=int(*r.nodes[before]);
        if (r.blocker.unit) echo("Movement route %s reached node %d after obstruction by unit %llu",
            r.source.name.c_str(),r.actor->m_previousRouteNode,static_cast<unsigned long long>(r.blocker.unit));
        r.detourAttempts=0;
        r.blocker={};
        r.bumper={};
      }
      if (!r.finished && r.target<r.nodes.size()) {
        auto next=r.target;
        while (!r.nodes[next]) {
          if (++next==r.nodes.size()) next=r.repeat.value();
        }
        r.actor->m_curNode=int(*r.nodes[next]);
        const auto p=r.source.nodes[r.actor->m_curNode];
        r.actor->m_stateNextNode[0]=r.actor->m_nextNode=CFVector3(p.x,p.y,p.z);
      }
    }
  }
}
}
