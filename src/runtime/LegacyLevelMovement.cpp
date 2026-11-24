#include "LegacyLevelMovement.h"
#include "LegacyAnimatedClock.h"
#include "LegacyPhysicsSession.h"
#include "LegacyPeopleMovement.h"
#include "obase/people/People.h"
#include "obase/taxi/Taxi.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include "message/unitmsg.h"
#include <algorithm>
#include <cmath>

using namespace rr2nw::physics;

namespace {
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
  double lastTime;
  std::vector<KR_ObjectID> insideSensors,nextInside;
  Impl(CViewScene& scene,SimulationContext& arena,const char* name,double time)
      :context(arena),geometry(scene),exported(ExportLegacyAnimatedWorld(scene,geometry,time,
          LegacyFlagSheetPolicy::DecorativeNonColliding)),definition(BuildLevelWorld(scene,exported,name)),
       session(definition,context),mechanisms(scene,geometry,exported.mapping,session.World(),time),
       people(definition,session),player(arena.searchObject("Vehicle.Default")),lastTime(time) {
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
  context.movement=this;
}
LegacyLevelMovement::~LegacyLevelMovement() { impl_->context.movement=nullptr; }
const LegacyPhysicsSession& LegacyLevelMovement::PhysicsSession() const { return impl_->session; }
bool LegacyLevelMovement::Owns(const KR_ObjectID& object) const {
  const auto* owner=impl_->session.Binding(object.id);
  return owner && owner->slot==object.getCachePos();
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
bool LegacyLevelMovement::WeaponSight(const KR_ObjectID& shooter,const KR_ObjectID& target,const CFVector3& cannonOffset,
    const CFVector3& aim,CFVector3& muzzle,CFVector3& forward) const {
  BodyHandle source;
  BodyState state;
  if (target==KR_ObjectID::NUL() || !ReadBody(shooter,source,state)) return false;
  const auto& world=impl_->session.World();
  const auto* binding=impl_->session.Binding(shooter.id);
  const auto model=LegacyModelPlacement(state.pose,binding->modelCOM);
  const auto origin=TransformPoint(model,{cannonOffset.x,cannonOffset.y,cannonOffset.z});
  const auto direction=RotateVector(state.pose.rotation,{0,0,1});
  muzzle={origin.x,origin.y,origin.z};
  forward={direction.x,direction.y,direction.z};
  const auto destination=Owns(target) ? world.Find(impl_->session.Binding(target.id)->unit) : BodyHandle{};
  return world.ClearFireLine(source,destination,origin,{aim.x,aim.y,aim.z});
}
bool LegacyLevelMovement::ReadBoatTrim(const KR_ObjectID& actor,BoatTrim& trim) const {
  if (!Owns(actor)) return false;
  const auto& world=impl_->session.World();
  return world.ReadBoatTrim(world.Find(impl_->session.Binding(actor.id)->unit),trim);
}
bool LegacyLevelMovement::Show(People& actor) {
  const auto id=actor.getObjectID();
  return Owns(id) || impl_->session.Activate(ReadLiveUnitProfile(impl_->context,id,LegacyUnitFamily::People),true);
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
bool LegacyLevelMovement::CanBoard(const Vehicle& player,const KR_ObjectID& taxi) const { return impl_->session.CanBoard(player,taxi); }
void LegacyLevelMovement::Board(Vehicle& player,const KR_ObjectID& taxi) { impl_->session.Board(player,taxi); }
bool LegacyLevelMovement::Dismount(Vehicle& player,double time) { return impl_->session.Dismount(player,time); }
bool LegacyLevelMovement::Eject(Vehicle& player,double time) { return impl_->session.Eject(player,time); }
bool LegacyLevelMovement::PlaceAtExit(Vehicle& player,const CFVector3& viewpoint) {
  return impl_->session.PlaceAtExit(player,{viewpoint.x,viewpoint.y,viewpoint.z});
}
void LegacyLevelMovement::StopRoute(People& actor) { impl_->people.Stop(actor.getObjectID().id); }
void LegacyLevelMovement::Tick(double time) {
  if (!std::isfinite(time) || std::abs(time-impl_->lastTime-PhysicsWorld::TickSeconds)>1e-7)
    throw std::logic_error("level movement requires a fixed simulation tick");
  try {
    impl_->mechanisms.PrepareTick();
    auto& world=impl_->session.World();
    const auto* binding=impl_->session.Binding(impl_->player.id);
    auto* object=static_cast<KR_Object*>(impl_->context.queryInterface(impl_->player,IUnknownIID));
    auto* vehicle=dynamic_cast<Vehicle*>(object);
    if (!vehicle || (!vehicle->m_dead && (!binding || binding->slot!=impl_->player.getCachePos())))
      throw std::runtime_error("lost physical player before control");
    CFVector3 start;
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
    impl_->people.Update();
    impl_->session.World().Tick();
    impl_->session.Publish(time);
    impl_->mechanisms.CommitTick();
    if (!vehicle->m_dead) impl_->NotifyPlayerContact(start,*vehicle,time);
    impl_->lastTime=time;
  } catch (...) {
    impl_->mechanisms.FailTick();
    throw;
  }
}
