#include "LegacyLevelMovement.h"
#include "ActiveWorldSave.h"
#include "PhysicsArchiveIO.h"
#include "LegacyAnimatedClock.h"
#include "LegacyPhysicsSession.h"
#include "LegacyPeopleMovement.h"
#include "obase/people/People.h"
#include "obase/people/PeopleSubjectState.h"
#include "obase/taxi/Taxi.h"
#include "obase/tank/Tank.h"
#include "obase/group/group.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include "kernel/h/Session.h"
#include "kernel/h/echo.h"
#include "message/unitmsg.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <tuple>

using namespace rr2nw::physics;

namespace {
constexpr std::uint32_t movementArchiveMagic=0x31564f4d; // MOV1
using SensorKey=std::tuple<std::string,double,double,double,double>;
std::optional<SensorKey> ContactSensor(SimulationContext& context,KR_ObjectID id) {
  auto* sensor=static_cast<IDynamicObject*>(context.queryInterface(id,IPlayerContactSphereIID));
  if (!sensor) return {};
  const char* name=context.searchObject(id);
  if (!name || !*name) throw std::runtime_error("campaign contact sensor has no symbolic name");
  const auto p=sensor->getPos();
  return SensorKey{name,p.x,p.y,p.z,sensor->getRadius()};
}
KR_ObjectID FindSensor(SimulationContext& context,const SensorKey& key) {
  const auto& [name,x,y,z,radius]=key;
  ct_SubjectFindData nearby;
  ct_Arena::findFirstSubject(nearby,x,z,x,z);
  auto result=KR_ObjectID::NUL();
  for (int i=0;i<nearby.getCount();++i) {
    const auto found=ContactSensor(context,nearby[i]);
    if (!found || *found!=key) continue;
    archive::Expect(result.isNUL());
    result=nearby[i];
  }
  archive::Expect(!result.isNUL());
  return result;
}
std::shared_ptr<const WorldDefinition> BuildLevelWorld(CViewScene& scene,
    LegacyAnimatedWorldGeometry& exported,const char* level) {
  auto* source=scene.GetTerrain();
  if (!source || !source->GetHeightMap() || !level || !*level)
    throw std::runtime_error("level movement requires the loaded terrain and level identity");
  const int width=source->HeightMapWidth(),height=source->HeightMapHeight();
  if (width<2 || width>512 || height<2 || height>512)
    throw std::runtime_error("loaded terrain dimensions are unsupported");
  auto world=std::make_shared<WorldDefinition>();
  world->identity=level;
  world->scene=std::move(exported.scene);
  world->boxSurfaces=std::move(exported.boxSurfaces);
  auto& terrain=world->terrain;
  terrain.width=width; terrain.height=height;
  terrain.cellSize=source->CellSize(); terrain.heightRatio=source->HeightRatio();
  terrain.samples.assign(source->GetHeightMap(),source->GetHeightMap()+width*height);
  world->bounds={{0,-4096,-height*terrain.cellSize},{width*terrain.cellSize,4096,0}};
  return world;
}
}

struct LegacyLevelMovement::Impl {
  SimulationContext& context;
  LegacyAnimatedGeometry geometry;
  LegacyAnimatedWorldGeometry exported;
  std::shared_ptr<const WorldDefinition> definition;
  LegacyPhysicsSession session;
  LegacyAnimatedClock mechanisms;
  LegacyPeopleMovement people;
  KR_ObjectID player;
  const double initialTime;
  double lastTime;
  LegacyLevelMovement::TickTimes timings;
  std::vector<KR_ObjectID> insideSensors,nextInside;
  Impl(CViewScene& scene,SimulationContext& arena,const char* name,double time)
      :context(arena),geometry(scene),exported(ExportLegacyAnimatedWorld(scene,geometry,time,
          LegacyFlagSheetPolicy::DecorativeNonColliding)),definition(BuildLevelWorld(scene,exported,name)),
       session(definition,context),mechanisms(scene,geometry,exported.mapping,session.World(),time),
       people(definition,session),player(arena.searchObject("Vehicle.Default")),initialTime(time),lastTime(time) {
    session.Publish(time);
  }
  void NotifyPlayerContact(const CFVector3& from,Vehicle& vehicle,double time) {
    const auto to=vehicle.getPos(),travel=to-from;
    const double length2=Abs2(travel);
    ct_SubjectFindData nearby;
    ct_Arena::findFirstSubject(nearby,from.x,from.z,to.x,to.z);
    nextInside.clear();
    KR_ObjectID first=KR_ObjectID::NUL();
    bool firstStillInside=false;
    double firstFraction=2;
    for (int i=0;i<nearby.getCount();++i) {
      const auto id=nearby[i];
      auto* sensor=static_cast<IDynamicObject*>(context.queryInterface(id,IPlayerContactSphereIID));
      if (!sensor) continue;
      const auto center=sensor->getPos(),offset=from-center;
      const double radius=sensor->getRadius()+vehicle.getRadius();
      const bool endsInside=Abs2(to-center)<=radius*radius;
      const double outside=Abs2(offset)-radius*radius;
      if (outside<=0 && std::find(insideSensors.begin(),insideSensors.end(),id)!=insideSensors.end()) {
        if (endsInside) nextInside.push_back(id);
        continue;
      }
      double fraction=0;
      if (outside>0) {
        const double approach=-(offset*travel);
        const double discriminant=approach*approach-length2*outside;
        if (approach<=0 || discriminant<0) continue;
        fraction=outside/(approach+std::sqrt(discriminant));
      }
      if (fraction<=1 && (fraction<firstFraction || (fraction==firstFraction && id.id<first.id))) {
        firstFraction=fraction; first=id; firstStillInside=endsInside;
      }
    }
    if (!first.isNUL()) {
      // The next Arena dispatch can eject or change the level. Only the
      // first newly entered sensor owns a transition on this accepted step.
      KR_Event event(t_EV_ONCOLLISION,time,player,first);
      event.data.open(EDO_WRITE).putObjectID(player).close();
      context.addEvent(event);
      if (firstStillInside) nextInside.push_back(first);
    }
    insideSensors.swap(nextInside);
  }
};

LegacyLevelMovement::LegacyLevelMovement(CViewScene& scene,SimulationContext& context,const char* level,double time) {
  if (context.movement) throw std::logic_error("Arena already has a movement owner");
  impl_=std::make_unique<Impl>(scene,context,level,time);
  std::vector<KR_ObjectID> people;
  if (PeopleSubjectState_ObjectIDs(&context,&people)) for (const auto& id:people) {
    if (!Owns(id)) continue;
    auto* actor=dynamic_cast<People*>(static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID)));
    if (actor) actor->startPhysicalSensing(time,PhysicalUnitId(id));
  }
  context.movement=this;
}
LegacyLevelMovement::~LegacyLevelMovement() { impl_->context.movement=nullptr; }
const LegacyPhysicsSession& LegacyLevelMovement::PhysicsSession() const { return impl_->session; }
double LegacyLevelMovement::NextTickTime() const {
  return impl_->initialTime+double(impl_->session.World().TickNumber()+1)/PhysicsWorld::TicksPerSecond;
}
std::vector<std::uint8_t> LegacyLevelMovement::CaptureArchive(const SActiveWorldSnapshot& arena,std::uint64_t build) const {
  const auto& s=*impl_;
  if (std::abs(arena.simulationTime-s.lastTime)>1.e-7) throw std::logic_error("movement is outside the saved Arena tick");
  archive::Writer out;
  out(movementArchiveMagic,arena.worldFingerprint,s.lastTime);
  std::set<SensorKey> inside;
  for (auto id:s.insideSensors) {
    const auto key=ContactSensor(s.context,id);
    if (key && !inside.insert(*key).second) throw std::logic_error("ambiguous campaign contact sensor");
  }
  out.Count(inside.size());
  for (const auto& [name,x,y,z,radius]:inside) { out.Blob(name); out(x,y,z,radius); }
  out.Blob(s.mechanisms.CaptureArchive(build));
  out.Blob(s.session.CaptureBindings(arena));
  out.Blob(s.people.CaptureRoutes(arena.worldFingerprint));
  return out.Seal();
}
bool LegacyLevelMovement::RestoreArchive(const SActiveWorldSnapshot& arena,const std::vector<std::uint8_t>& bytes,
    std::uint64_t build) {
  auto& s=*impl_;
  try {
    auto in=archive::Reader::Open(bytes);
    archive::Expect(in.Scalar<std::uint32_t>()==movementArchiveMagic && arena.worldFingerprint &&
        in.Scalar<std::uint64_t>()==arena.worldFingerprint);
    const double time=in.Scalar<double>();
    archive::Expect(std::abs(time-arena.simulationTime)<=1.e-7);
    auto player=s.context.searchObject("Vehicle.Default");
    archive::Expect(!player.isNUL());
    std::vector<KR_ObjectID> inside;
    const auto count=in.Count((in.end-in.pos)/(1+sizeof(std::uint32_t)+4*sizeof(double)));
    for (unsigned i=0;i<count;++i) {
      auto name=in.Blob();
      double x,y,z,radius;
      in(x,y,z,radius);
      const auto id=FindSensor(s.context,{name,x,y,z,radius});
      archive::Expect(std::find(inside.begin(),inside.end(),id)==inside.end());
      inside.push_back(id);
    }
    const auto mechanisms=in.Bytes(),bindings=in.Bytes(),routes=in.Bytes();
    archive::Expect(in.pos==in.end);
    std::optional<LegacyPhysicsSession::RestoredBindings> owners;
    std::optional<LegacyPeopleMovement::RestoredRoutes> controllers;
    if (!s.mechanisms.RestoreArchive(mechanisms,build,s.session.ProfilesForRestore(),[&](const PhysicsWorld& candidate) {
      owners=s.session.PrepareBindings(arena,bindings,candidate);
      if (!owners) { echo("Movement restore rejected its Arena bindings"); return false; }
      controllers=s.people.PrepareRoutes(arena.worldFingerprint,routes,candidate,*owners);
      if (!controllers) echo("Movement restore rejected its route controllers");
      return bool(controllers);
    })) return false;
    s.session.CommitBindings(std::move(*owners));
    s.people.CommitRoutes(std::move(*controllers));
    s.player=player; s.lastTime=time;
    s.insideSensors.swap(inside); s.nextInside.clear();
    return true;
  } catch (const archive::BadArchive&) { return false; }
}
bool LegacyLevelMovement::Owns(const KR_ObjectID& object) const {
  return PhysicalUnitId(object)!=0;
}
std::uint64_t LegacyLevelMovement::PhysicalUnitId(const KR_ObjectID& object) const {
  const auto* owner=impl_->session.Binding(object.id);
  return owner && owner->slot==object.getCachePos() ? owner->unit : 0;
}
bool LegacyLevelMovement::ReadBody(const KR_ObjectID& object,BodyHandle& handle,BodyState& state) const {
  if (!Owns(object)) return false;
  auto& world=impl_->session.World();
  handle=world.Find(impl_->session.Binding(object.id)->unit);
  return world.Read(handle,state);
}
unsigned LegacyLevelMovement::RouteDetours(const KR_ObjectID& actor) const {
  return Owns(actor) ? impl_->people.Detours(actor.id) : 0;
}
std::vector<LegacyRouteObservation> LegacyLevelMovement::ObserveRoutes() const {
  return impl_->people.ObserveRoutes();
}
std::vector<rr2nw::navigation::PatrolTurnSource> LegacyLevelMovement::PatrolBends() const {
  return impl_->people.PatrolBends();
}
rr2nw::navigation::PatrolWalks& LegacyLevelMovement::WalkingCoverage() {
  return impl_->people.WalkingCoverage();
}
bool LegacyLevelMovement::WeaponSight(const KR_ObjectID& shooter,const KR_ObjectID& target,const CFVector3& cannonOffset,
    const CFVector3& aim,CFVector3& muzzle,CFVector3& forward,bool* yawMounted) const {
  BodyHandle source;
  BodyState state;
  if (target==KR_ObjectID::NUL() || !ReadBody(shooter,source,state)) return false;
  const auto& world=impl_->session.World();
  const auto* binding=impl_->session.Binding(shooter.id);
  const auto model=LegacyModelPlacement(state.pose,binding->modelCOM);
  if (yawMounted) *yawMounted=binding->gun.skin!=nullptr;
  Point3 offset{cannonOffset.x,cannonOffset.y,cannonOffset.z};
  Point3 bore{0,0,1};
  if (binding->gun.skin) {
    const auto sine=std::sin(binding->gunYaw),cosine=std::cos(binding->gunYaw);
    bore={sine,0,cosine};
    const auto& gun=binding->gun;
    const double x=offset.x-gun.pivotX,z=offset.z-gun.pivotZ;
    offset.x=gun.pivotX+cosine*x+sine*z;
    offset.z=gun.pivotZ+cosine*z-sine*x;
  }
  const auto origin=TransformPoint(model,offset);
  const auto direction=RotateVector(state.pose.rotation,bore);
  muzzle={origin.x,origin.y,origin.z};
  forward={direction.x,direction.y,direction.z};
  const auto destination=Owns(target) ? world.Find(impl_->session.Binding(target.id)->unit) : BodyHandle{};
  return world.ClearFireLine(source,destination,origin,{aim.x,aim.y,aim.z});
}
bool LegacyLevelMovement::TankWeaponSight(const KR_ObjectID& shooter,const KR_ObjectID& target,const ICannon* cannon,
    double range,CFVector3& muzzle,CFVector3& aim) const {
  auto& context=impl_->context;
  auto* tank=dynamic_cast<Tank*>(static_cast<KR_Object*>(context.queryInterface(shooter,IUnknownIID)));
  auto* unit=static_cast<IUnit*>(context.queryInterface(target,IUnitIID));
  auto* object=static_cast<IDynamicObject*>(context.queryInterface(target,IDynamicObjectIID));
  if (!object || !unit || unit->getDamage()<=0) return false;
  // Other IUnit implementations keep their own acquisition rules when a
  // retail script assigns them to a group.
  if (!tank) return cannon==nullptr;
  if (unit->isFriend(tank->m_commander)) return false;
  BodyHandle targetBody;
  BodyState state;
  aim=object->getPos();
  if (ReadBody(target,targetBody,state))
    aim={state.pose.position.x,state.pose.position.y,state.pose.position.z};
  CFMatrix3x4 mount;
  tank->getMatrix(mount);
  const auto visible=[&](const ICannon& gun) {
    CFVector3 forward;
    return WeaponSight(shooter,target,gun.LocalMuzzle(mount),aim,muzzle,forward) && Abs2(aim-muzzle)<=range*range;
  };
  if (cannon) return visible(*cannon);
  for (int i=0;i<tank->m_cannons.getCount();++i) {
    auto* gun=static_cast<ICannon*>(context.queryInterface(tank->m_cannons[i],ICannonIID));
    if (gun && visible(*gun)) return true;
  }
  return false;
}
bool LegacyLevelMovement::ConfirmTrackedShot(const KR_ObjectID& shooter,const ICannon& cannon,double time) {
  if (!Owns(shooter)) return true;
  auto* tank=dynamic_cast<Tank*>(static_cast<KR_Object*>(impl_->context.queryInterface(shooter,IUnknownIID)));
  if (!tank || tank->m_attackedEnemy.isNUL()) return true;
  CFVector3 muzzle,aim;
  if (TankWeaponSight(shooter,tank->m_attackedEnemy,&cannon,200.,muzzle,aim)) return true;
  tank->forgetEnemy(time);
  return false;
}
bool LegacyLevelMovement::ReadBoatTrim(const KR_ObjectID& actor,BoatTrim& trim) const {
  if (!Owns(actor)) return false;
  const auto& world=impl_->session.World();
  return world.ReadBoatTrim(world.Find(impl_->session.Binding(actor.id)->unit),trim);
}
bool LegacyLevelMovement::Show(People& actor) {
  const auto id=actor.getObjectID();
  if (Owns(id)) return true;
  if (!impl_->session.Activate(ReadLiveUnitProfile(impl_->context,id,LegacyUnitFamily::People),true)) return false;
  actor.startPhysicalSensing(Session::m_moment,PhysicalUnitId(id));
  return true;
}
bool LegacyLevelMovement::ReadContacts(const KR_ObjectID& actor,BodyContacts& contacts) const {
  if (!Owns(actor)) return false;
  const auto& world=impl_->session.World();
  return world.ReadContacts(world.Find(impl_->session.Binding(actor.id)->unit),contacts);
}
void LegacyLevelMovement::Place(Taxi& actor) {
  const auto id=actor.getObjectID();
  if (Owns(id)) Remove(id);
  impl_->session.Activate(ReadLiveUnitProfile(impl_->context,id,LegacyUnitFamily::Taxi));
}
void LegacyLevelMovement::Remove(const KR_ObjectID& object) {
  impl_->people.Stop(object.id);
  if (Owns(object) && !impl_->session.Remove(object.id)) throw std::logic_error("lost physical owner at removal");
}
void LegacyLevelMovement::StartRoute(People& actor) { impl_->people.Start(actor); }
PointMotion LegacyLevelMovement::MoveTo(const KR_ObjectID& unit,std::uint64_t sequence,const CFVector3& destination,double radius,PointDuty duty) {
  return impl_->people.MoveTo(unit,sequence,{destination.x,destination.y,destination.z},radius,duty);
}
bool LegacyLevelMovement::LeadAlongRoute(const KR_ObjectID& guide,const KR_ObjectID& companion,GuideSpacing spacing) {
  return impl_->people.LeadAlongRoute(guide,companion,spacing);
}
PointMotion LegacyLevelMovement::ReadPointOrder(const KR_ObjectID& actor,std::uint64_t sequence) const {
  return impl_->people.ReadPointOrder(PhysicalUnitId(actor),sequence);
}
bool LegacyLevelMovement::FollowUnit(const KR_ObjectID& unit,std::uint64_t sequence,const KR_ObjectID& leader,double clearance) {
  return impl_->people.FollowUnit(unit,sequence,leader,clearance);
}
void LegacyLevelMovement::Place(Tank& actor,const CFVector3& marker,double time) {
  impl_->people.Stop(actor.getObjectID().id);
  impl_->session.PlaceTank(actor,ReadLiveUnitProfile(impl_->context,actor.getObjectID(),LegacyUnitFamily::Tank),
      {marker.x,marker.y,marker.z},time);
}
GroupMotion LegacyLevelMovement::MoveGroup(TankGroup& group,bool newOrder) {
  struct Member { Tank* tank; UnitId unit; std::optional<Point3> destination; };
  std::vector<Member> members;
  CFVector3 center(0,0,0);
  CFVector3 assigned(0,0,0);
  bool assignSlots=newOrder;
  for (int i=0;i<group.m_members.getCount();++i) {
    const auto id=group.m_members[i];
    if (!impl_->context.isExist(id)) { group.m_members.del(i--); continue; }
    auto* actor=dynamic_cast<Tank*>(static_cast<KR_Object*>(impl_->context.queryInterface(id,IUnknownIID)));
    if (!actor || !Owns(id)) return GroupMotion::Legacy;
    center+=actor->getPos();
    const auto unit=impl_->session.Binding(id.id)->unit;
    // A poll of an older group command cannot take a newer duty from a
    // member. A fresh commander order deliberately reunites the group.
    if (!newOrder && impl_->people.HasIndividualOrder(unit)) continue;
    const auto destination=impl_->people.OrderedDestination(unit);
    if (destination) assigned+=CFVector3(destination->x,destination->y,destination->z);
    else assignSlots=true;
    members.push_back({actor,unit,destination});
  }
  const auto total=group.m_members.getCount();
  if (!total) return GroupMotion::Legacy;
  group.m_position=center/double(total);
  if (members.empty()) return GroupMotion::Moving;
  const auto goal=group.d_mov.m_crd;
  const Point3 anchor{goal.x,goal.y,goal.z};
  // A casualty can leave valid individual orders whose centre no longer
  // matches the commander's marker. Re-form once, then keep the saved places.
  if (Abs(assigned/double(members.size())-goal)>.001) assignSlots=true;
  if (members.size()==1) members.front().destination=anchor;
  else if (assignSlots) {
    const double dx=goal.x-group.m_position.x,dz=goal.z-group.m_position.z;
    const double distance=std::hypot(dx,dz);
    const Point3 lateral=distance>.001 ? Point3{-dz/distance,0,dx/distance} : Point3{1,0,0};
    const auto side=[&](const Member& m) {
      const auto p=m.tank->getPos();
      return std::make_pair(p.x*lateral.x+p.z*lateral.z,m.unit);
    };
    std::sort(members.begin(),members.end(),[&](const Member& a,const Member& b){return side(a)<side(b);});
    double spacing=0;
    const auto& world=impl_->session.World();
    for (const auto& member:members) {
      GroundObstacle footprint;
      if (!world.ReadObstacle(world.Find(member.unit),footprint)) throw std::logic_error("formation member has no footprint");
      const auto a=footprint.base[0],b=footprint.base[2];
      spacing=(std::max)(spacing,1.+std::hypot(a.x-b.x,a.z-b.z));
    }
    for (std::size_t i=0;i<members.size();++i) {
      const double offset=(double(i)-.5*(members.size()-1))*spacing;
      members[i].destination=Point3{goal.x+lateral.x*offset,goal.y,goal.z+lateral.z*offset};
    }
  }
  bool arrived=int(members.size())==total;
  for (const auto& member:members)
    if (!impl_->people.DriveTo(*member.tank,*member.destination,group.m_attr->m_reachedDelta,group.m_attr->m_speed)) arrived=false;
  return arrived ? GroupMotion::Arrived : GroupMotion::Moving;
}
bool LegacyLevelMovement::CanBoard(const Vehicle& player,const KR_ObjectID& taxi) const { return impl_->session.CanBoard(player,taxi); }
void LegacyLevelMovement::Board(Vehicle& player,const KR_ObjectID& taxi) { impl_->session.Board(player,taxi); }
bool LegacyLevelMovement::Dismount(Vehicle& player,double time) { return impl_->session.Dismount(player,time); }
bool LegacyLevelMovement::Eject(Vehicle& player,double time) { return impl_->session.Eject(player,time); }
bool LegacyLevelMovement::PlaceAtExit(Vehicle& player,const CFVector3& viewpoint) {
  return impl_->session.PlaceAtExit(player,{viewpoint.x,viewpoint.y,viewpoint.z});
}
void LegacyLevelMovement::StopRoute(People& actor) { impl_->people.Stop(actor.getObjectID().id); }
void LegacyLevelMovement::AimWithoutRoute(People& actor,const CFVector3* target) {
  impl_->people.AimWithoutRoute(actor.getObjectID().id,target);
}
std::vector<CFVector3> LegacyLevelMovement::GroundApproach(const KR_ObjectID& actor,const CFVector3& destination,double radius,const CFVector3* blockedToward) {
  const auto* binding=impl_->session.Binding(actor.id);
  if (!binding || binding->slot!=actor.getCachePos()) return {};
  const auto handle=impl_->session.World().Find(binding->unit);
  std::vector<CFVector3> result;
  const auto obstruction=blockedToward ? std::optional<Point3>{{blockedToward->x,blockedToward->y,blockedToward->z}} : std::nullopt;
  for (const auto& p:impl_->people.GroundApproach(handle,{destination.x,destination.y,destination.z},radius,obstruction))
    result.emplace_back(p.x,p.y,p.z);
  return result;
}
LegacyLevelMovement::TickTimes LegacyLevelMovement::LastTickTimes() const { return impl_->timings; }
void LegacyLevelMovement::Tick(double time) { Step(time,nullptr); }
void LegacyLevelMovement::TickSoloPatrol(SoloDriverSample& sample) {
  if (impl_->session.Binding(impl_->player.id) || impl_->session.World().UnitCount()!=1)
    throw std::logic_error("solo patrol requires an isolated physical world");
  Step(NextTickTime(),&sample);
}
void LegacyLevelMovement::Step(double time,SoloDriverSample* solo) {
  if (!std::isfinite(time) || std::abs(time-impl_->lastTime-PhysicsWorld::TickSeconds)>1e-7)
    throw std::logic_error("level movement requires a fixed simulation tick");
  try {
    using Clock=std::chrono::steady_clock;
    using Milliseconds=std::chrono::duration<double,std::milli>;
    const auto startTick=Clock::now();
    impl_->mechanisms.PrepareTick();
    const auto endMechanisms=Clock::now();
    auto& world=impl_->session.World();
    Vehicle* vehicle=nullptr;
    CFVector3 start;
    if (!solo) {
      const auto* binding=impl_->session.Binding(impl_->player.id);
      auto* object=static_cast<KR_Object*>(impl_->context.queryInterface(impl_->player,IUnknownIID));
      vehicle=dynamic_cast<Vehicle*>(object);
      if (!vehicle || (!vehicle->m_dead && (!binding || binding->slot!=impl_->player.getCachePos())))
        throw std::runtime_error("lost physical player before control");
      if (!vehicle->m_dead) start=vehicle->getPos();
      if (vehicle->m_dead) {
        if (binding) throw std::logic_error("deceased player retained a physical body");
      } else if (binding->parkedAttribute) impl_->session.ApplyDriverInput(*vehicle,time);
      else {
        const auto handle=world.Find(binding->unit);
        CFVector3 velocity,jumpImpulse;
        if (!vehicle->ReadWalkingIntent(time,velocity,jumpImpulse) ||
            (Abs(jumpImpulse)>0 && !world.ApplyImpulse(handle,{jumpImpulse.x,jumpImpulse.y,jumpImpulse.z})) ||
            !world.MoveCharacter(handle,{velocity.x,velocity.y,velocity.z}))
          throw std::runtime_error("walking player command refused");
      }
    }
    impl_->session.ApplyTankOrders([&](UnitId unit){return impl_->people.HasOrder(unit);});
    const auto startPeople=Clock::now();
    impl_->people.Update();
    const auto startPhysics=Clock::now();
    impl_->session.World().Tick(solo);
    const auto endPhysics=Clock::now();
    impl_->session.Publish(time);
    impl_->mechanisms.CommitTick();
    if (vehicle && !vehicle->m_dead) impl_->NotifyPlayerContact(start,*vehicle,time);
    impl_->lastTime=time;
    impl_->timings={Milliseconds(startPhysics-startTick).count(),Milliseconds(endPhysics-startPhysics).count(),
        Milliseconds(Clock::now()-startTick).count(),Milliseconds(endMechanisms-startTick).count(),
        Milliseconds(startPhysics-startPeople).count()};
  } catch (...) {
    impl_->mechanisms.FailTick();
    throw;
  }
}
