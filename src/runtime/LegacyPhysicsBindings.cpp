#include "LegacyPhysicsSession.h"
#include "ActiveWorldSave.h"
#include "PhysicsArchiveIO.h"
#include "PhysicsFingerprint.h"
#include "obase/people/People.h"
#include "obase/people/PeopleActiveWorldState.h"
#include "obase/taxi/Taxi.h"
#include "obase/taxi/TaxiActiveWorldState.h"
#include "obase/tank/Tank.h"
#include "obase/tank/TankActiveWorldState.h"
class CGRPanel;
#include "h/vehicle.h"
#include "kernel/h/context.h"
#include <algorithm>
#include <set>

namespace rr2nw::physics {
namespace {
constexpr std::uint32_t bnd1=0x31444e42,bnd2=0x32444e42,bnd3=0x33444e42;
struct Owner { LegacyUnitFamily family; KR_ObjectID live; };

// The saved Arena section defines the order, including duplicate Taxi names.
// On load its own codec resolves those entries after rebuilding its objects.
std::vector<Owner> Owners(SimulationContext& context,const SActiveWorldSnapshot& arena,bool includeTanks) {
  std::vector<Owner> result;
  for (const auto& section:arena.sections) {
    std::vector<KR_ObjectID> ids;
    LegacyUnitFamily family;
    switch (section.kind) {
      case EActiveWorldSectionKind::Tank:
        if (!includeTanks) continue;
        family=LegacyUnitFamily::Tank;
        if (!TankActiveWorldState_CollectStableOwners(&context,section.payload,&ids))
          throw std::runtime_error("Tank save roster does not match the Arena");
        break;
      case EActiveWorldSectionKind::People:
        family=LegacyUnitFamily::People;
        if (!PeopleActiveWorldState_CollectStableOwners(&context,section.payload,&ids))
          throw std::runtime_error("People save roster does not match the Arena");
        break;
      case EActiveWorldSectionKind::Taxi:
        family=LegacyUnitFamily::Taxi;
        if (!TaxiActiveWorldState_CollectStableOwners(&context,section.payload,&ids))
          throw std::runtime_error("Taxi save roster does not match the Arena");
        break;
      case EActiveWorldSectionKind::Vehicle:
        family=LegacyUnitFamily::Vehicle;
        ids.push_back(context.searchObject("Vehicle.Default"));
        break;
      default: continue;
    }
    for (auto id:ids) {
      if (id.isNUL()) throw std::runtime_error("missing movement owner in Arena save");
      result.push_back({family,id});
    }
  }
  return result;
}

KR_ObjectID Attribute(ct_Subject& owner) {
  if (auto* actor=dynamic_cast<People*>(&owner)) return actor->m_peopleAttrID;
  if (auto* tank=dynamic_cast<Tank*>(&owner)) return tank->m_tankAttrID;
  if (auto* taxi=dynamic_cast<Taxi*>(&owner)) return taxi->taxiAttributeID();
  return dynamic_cast<Vehicle&>(owner).m_vehicleAttrID;
}
std::string Name(SimulationContext& context,KR_ObjectID id) {
  const char* name=context.searchObject(id);
  if (!name || !*name) throw std::runtime_error("movement attribute has no save name");
  return name;
}
template<class IO,class Binding> void Publication(IO& io,Binding& b) {
  io(b.modelCOM,b.viewOffset,b.soleY,b.terrainOnly,b.fixedGuideway,b.subjectToModelY,
      b.headingOffset,b.turnRate,b.seatHeight,b.published,b.publishedPosition);
}
bool PublishedAtBody(const LegacyBodyBinding& b,const BodyState& body,const CFVector3& subject) {
  const auto p=body.pose.position;
  Point3 expected;
  if (b.family==LegacyUnitFamily::Vehicle)
    expected={p.x+b.viewOffset.x,p.y+b.viewOffset.y,p.z+b.viewOffset.z};
  else {
    const auto model=LegacyModelPlacement(body.pose,b.modelCOM);
    expected={model.transform[0][3],model.transform[1][3]-b.subjectToModelY,model.transform[2][3]};
  }
  const auto saved=b.publishedPosition;
  return std::hypot(expected.x-saved.x,expected.y-saved.y,expected.z-saved.z)<.001 &&
      std::hypot(subject.x-saved.x,subject.y-saved.y,subject.z-saved.z)<.001;
}
}

void LegacyPhysicsSession::ValidatePublishedPositions() const {
  for (const auto& [owner,binding]:bindings_) {
    if (!binding.published) continue;
    BodyState body;
    const auto& subject=ResolveOwner(owner,binding);
    if (!world_.Read(world_.Find(binding.unit),body) || !PublishedAtBody(binding,body,subject.getPosition())) {
      const char* name=context_.searchObject(KR_ObjectID(owner,binding.slot));
      throw std::logic_error("physical save position differs from the published body for "+
          (name ? std::string(name) : std::to_string(owner)));
    }
  }
}

std::vector<std::uint8_t> LegacyPhysicsSession::CaptureBindings(const SActiveWorldSnapshot& arena) const {
  if (!arena.worldFingerprint || !publishedTick_ || *publishedTick_!=arena.simulationTick ||
      world_.TickNumber()!=*publishedTick_ || std::abs(arena.simulationTime-publishedTime_)>1e-7)
    throw std::logic_error("Arena save and physical publication are on different boundaries");
  archive::Writer out;
  const bool gunPoses=std::any_of(bindings_.begin(),bindings_.end(),[](const auto& entry) {
    return entry.second.previousGunYaw!=0 || entry.second.gunYaw!=0;
  });
  out(gunPoses ? bnd3 : bnd2,arena.worldFingerprint,*publishedTick_,publishedTime_,nextUnit_,flightTarget_,
      BodyProfileFingerprint(walkingBody_),standingViewOffset_);
  const auto owners=Owners(context_,arena,true);
  out.Count(owners.size());
  std::set<UnitId> seen;
  for (const auto& owner:owners) {
    const auto* b=Binding(owner.live.id);
    out(bool(b));
    if (!b) continue;
    BodyDefinition body;
    if (b->family!=owner.family || b->slot!=owner.live.getCachePos() ||
        !world_.ReadDefinition(world_.Find(b->unit),body) || !seen.insert(b->unit).second)
      throw std::logic_error("physical save owner has an invalid live binding");
    out(b->unit,body.profile,BodyProfileFingerprint(body));
    auto& subject=ResolveOwner(owner.live.id,*b);
    out.Blob(Name(context_,Attribute(subject)));
    out(bool(b->parkedAttribute));
    if (b->parkedAttribute) out.Blob(Name(context_,*b->parkedAttribute));
    Publication(out,*b);
    if (gunPoses) {
      const bool rotated=b->previousGunYaw!=0 || b->gunYaw!=0;
      out(rotated);
      if (rotated) out(b->previousGunYaw,b->gunYaw);
    }
    if (b->drumSkin && b->published) {
      const auto& draw=static_cast<People&>(subject).m_vehicleAnimation;
      std::array<double,2> angles;
      if (draw.source!=b->drumSkin || !world_.ReadDrumRotation(world_.Find(b->unit),angles) ||
          draw.current[0]!=-angles[1] || draw.current[1]!=-angles[0])
        throw std::logic_error("published drum angles differ from the saved body");
      out(draw.previous[0],draw.previous[1],draw.previousWeight);
    }
  }
  if (seen.size()!=world_.UnitCount() || seen.size()!=bindings_.size())
    throw std::logic_error("Arena save omitted a physical owner");
  return out.Seal();
}

std::optional<LegacyPhysicsSession::RestoredBindings> LegacyPhysicsSession::PrepareBindings(
    const SActiveWorldSnapshot& arena,const std::vector<std::uint8_t>& bytes,const PhysicsWorld& candidate) const {
  using archive::Expect;
  try {
    auto in=archive::Reader::Open(bytes);
    const auto version=in.Scalar<std::uint32_t>();
    Expect((version==bnd1 || version==bnd2 || version==bnd3) && arena.worldFingerprint &&
        in.Scalar<std::uint64_t>()==arena.worldFingerprint);
    RestoredBindings state(this);
    in(state.tick,state.time,state.nextUnit,state.flightTarget);
    Expect(state.tick==arena.simulationTick && candidate.TickNumber()==state.tick &&
        std::abs(arena.simulationTime-state.time)<=1e-7);
    Expect(in.Scalar<std::uint64_t>()==BodyProfileFingerprint(walkingBody_));
    const auto offset=in.Scalar<Point3>();
    Expect(offset.x==standingViewOffset_.x && offset.y==standingViewOffset_.y && offset.z==standingViewOffset_.z);
    const auto owners=Owners(context_,arena,version!=bnd1);
    Expect(in.Count(owners.size())==owners.size());
    std::set<UnitId> seen;
    for (const auto& owner:owners) {
      if (!in.Scalar<bool>()) continue;
      const auto unit=in.Scalar<UnitId>();
      BodyDefinition body;
      Expect(unit && (!state.nextUnit || unit<state.nextUnit) && seen.insert(unit).second &&
          candidate.ReadDefinition(candidate.Find(unit),body));
      Expect(in.Scalar<std::uint32_t>()==body.profile && in.Scalar<std::uint64_t>()==BodyProfileFingerprint(body));
      LegacyBodyBinding binding{unit,owner.family};
      binding.slot=owner.live.getCachePos();
      auto name=in.Blob();
      auto attribute=context_.searchObject(name.c_str());
      Expect(!attribute.isNUL() && Name(context_,attribute)==name);
      binding.attribute=attribute.id;
      auto& subject=ResolveOwner(owner.live.id,binding);
      if (in.Scalar<bool>()) {
        name=in.Blob();
        auto parked=context_.searchObject(name.c_str());
        Expect(!parked.isNUL() && Name(context_,parked)==name && owner.family==LegacyUnitFamily::Vehicle && !state.drivenBody);
        binding.parkedAttribute=parked;
        state.drivenBody=body;
      }
      if (owner.family==LegacyUnitFamily::Vehicle && !binding.parkedAttribute)
        Expect(BodyProfileFingerprint(body)==BodyProfileFingerprint(walkingBody_));
      else {
        const auto profile=templates_.find(name);
        Expect(profile!=templates_.end() && profile->second.family==(binding.parkedAttribute ? LegacyUnitFamily::Taxi : owner.family) &&
            BodyProfileFingerprint(profile->second.movement.body)==BodyProfileFingerprint(body));
      }
      Publication(in,binding);
      if (owner.family==LegacyUnitFamily::People) BindGunMount(owner.live.id,binding);
      if (version==bnd3 && in.Scalar<bool>()) {
        in(binding.previousGunYaw,binding.gunYaw);
        constexpr double pi=3.141592653589793;
        Expect(binding.published && binding.gun.skin && std::abs(binding.previousGunYaw)<=pi && std::abs(binding.gunYaw)<=pi);
      }
      if (binding.published) {
        BodyState physical;
        Expect(candidate.Read(candidate.Find(unit),physical) && PublishedAtBody(binding,physical,subject.getPosition()));
      }
      if (owner.family==LegacyUnitFamily::People && body.motion==MotionKind::Drum) {
        BindDrumSkin(owner.live.id,binding);
        if (binding.published) {
          RestoredBindings::Axles axles{&static_cast<People&>(subject),binding.drumSkin};
          in(axles.previous[0],axles.previous[1],axles.previousWeight);
          Expect(axles.previousWeight>=0 && axles.previousWeight<=1);
          std::array<double,2> angles;
          Expect(candidate.ReadDrumRotation(candidate.Find(unit),angles));
          axles.current={-angles[1],-angles[0]};
          state.axles.push_back(axles);
        }
      }
      Expect(state.bindings.emplace(owner.live.id,binding).second);
    }
    Expect(in.pos==in.end && seen.size()==candidate.UnitCount());
    return state;
  } catch (const archive::BadArchive&) { return {}; }
    catch (const std::runtime_error&) { return {}; }
}

std::map<UnitId,LegacyPhysicsSession::RestoredBindings::RouteOwner> LegacyPhysicsSession::RestoredBindings::RouteOwners() const {
  if (!target) throw std::logic_error("physical owner bindings have already been committed");
  std::map<UnitId,RouteOwner> result;
  for (const auto& [id,binding]:bindings) {
    if (binding.family==LegacyUnitFamily::People)
      result.emplace(binding.unit,RouteOwner{static_cast<People*>(&target->ResolveOwner(id,binding)),nullptr,binding.fixedGuideway});
    else if (binding.family==LegacyUnitFamily::Tank)
      result.emplace(binding.unit,RouteOwner{nullptr,static_cast<Tank*>(&target->ResolveOwner(id,binding)),false});
  }
  return result;
}

void LegacyPhysicsSession::CommitBindings(RestoredBindings&& state) {
  if (state.target!=this || world_.TickNumber()!=state.tick || world_.UnitCount()!=state.bindings.size())
    throw std::logic_error("prepared bindings do not belong to the restored physical world");
  state.target=nullptr;
  for (const auto& [id,binding]:bindings_) ReleaseSkin(id,binding);
  bindings_.swap(state.bindings);
  drivenBody_=std::move(state.drivenBody);
  flightTarget_=state.flightTarget;
  nextUnit_=state.nextUnit;
  publishedTick_=state.tick;
  publishedTime_=state.time;
  for (const auto& [id,binding]:bindings_) {
    if (binding.gun.skin && binding.published) {
      auto& owner=static_cast<People&>(ResolveOwner(id,binding));
      owner.m_vehicleAnimation.PublishGun(binding.gun,owner.m_skin,binding.previousGunYaw,binding.gunYaw);
    }
  }
  for (const auto& axle:state.axles) {
    auto& draw=axle.owner->m_vehicleAnimation;
    draw.Publish(*axle.skin,axle.owner->m_skin,axle.current[0],axle.current[1]);
    std::copy(axle.previous.begin(),axle.previous.end(),draw.previous);
    draw.previousWeight=axle.previousWeight;
  }
}
}
