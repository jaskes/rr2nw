#include "RetailVehicleAdmission.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace rr2nw::physics;

namespace {
struct Parked {
  UnitId id;
  Point3 start,forward;
  unsigned wheels;
};

void CheckTrackedShape(PhysicsWorld& world,const BodyHandle& handle,const Pose& pose,Point3 com) {
  const auto model=LegacyModelPlacement(pose,com);
  SpawnRequest probe;
  probe.mode=SpawnMode::Airborne;
  probe.body.unit=100000;
  probe.body.dimensions={.04,.04,.04};
  for (Point3 site: {Point3{0,1.9,-3.5},Point3{1.25,.6,2.8},Point3{0,1.7,.3}}) {
    probe.pose.position=TransformPoint(model,site);
    if (world.CheckPlacement(probe).status!=SpawnStatus::Occupied)
      throw std::runtime_error("missing tracked gun, belt or turret volume");
    auto ignoreSelf=probe;
    ignoreSelf.body.unit=handle.unit;
    if (world.CheckPlacement(ignoreSelf).status!=SpawnStatus::Created)
      throw std::runtime_error("tracked silhouette probe blocked by the surrounding level");
  }
  probe.pose.position=TransformPoint(model,{.7,1.9,-3.5});
  if (world.CheckPlacement(probe).status!=SpawnStatus::Created)
    throw std::runtime_error("gun collider fills the space beside the barrel");
}

void DriveBothTanks(PhysicsWorld& world,const std::vector<Parked>& parked) {
  // First two retail markers are different tank variants in Nedodelkino.
  for (unsigned i=0;i<2;++i) {
    BodyDefinition body;
    const auto handle=world.Find(parked.at(i).id);
    if (!world.ReadDefinition(handle,body) || body.profile!=2003+i || !world.Drive(handle,4,0))
      throw std::runtime_error("expected both tracked vehicles to accept drive intent");
  }
  for (unsigned tick=0;tick<80;++tick) world.Tick();
  for (unsigned i=0;i<2;++i) {
    const auto& p=parked[i];
    const auto handle=world.Find(p.id);
    BodyState state;
    if (!world.Read(handle,state)) throw std::runtime_error("missing driven tracked body");
    const double travel=(state.pose.position.x-p.start.x)*p.forward.x+(state.pose.position.z-p.start.z)*p.forward.z;
    if (travel<4 || !world.Drive(handle,0,0)) throw std::runtime_error("tracked vehicle failed to drive and brake");
    std::cout<<"tracked drive profile="<<2003+i<<" forward_m="<<travel<<'\n';
  }
  for (unsigned tick=0;tick<60;++tick) world.Tick();
  for (unsigned i=0;i<2;++i) {
    BodyState state;
    if (!world.Read(world.Find(parked[i].id),state) ||
        std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z)>.1)
      throw std::runtime_error("tracked vehicle failed to stop");
  }
}
}

void CheckRetailParkedGround(const std::shared_ptr<const WorldDefinition>& definition,
    SimulationContext& context,const std::vector<LegacyUnitProfile>& sources) {
  PhysicsWorld world(definition);
  std::vector<Parked> parked;
  std::map<std::string,unsigned> counts;
  unsigned rejected=0;
  for (const auto& source:sources) {
    if (source.key.family!=LegacyUnitFamily::Taxi || source.dead || source.notCreated) continue;
    if (source.motionSource=="Taxi.parked/Vehicle.CVesselEmv.Emv") continue;
    const UnitId id=parked.size()+1;
    const auto profile=source.attribute=="taxi.attr.vhl_roll" ? PrepareLegacyRollerPlacement(context,source,id) :
        source.attribute=="taxi.attr.war_t07" ? PrepareLegacyJeepPlacement(context,source,id) :
        PrepareLegacyTrackedPlacement(context,source,id);
    ++counts[source.attribute];
    const auto request=GroundSpawnForLegacyModel(source,profile,source.modelOrigin.y-3,source.modelOrigin.y+2);
    const auto spawned=world.Spawn(request);
    if (spawned.status!=SpawnStatus::Created) {
      ++rejected;
      std::cerr<<"parked refused "<<source.attribute<<" occurrence="<<source.key.occurrence<<" status="
          <<int(spawned.status)<<" marker="<<source.modelOrigin.x<<','<<source.modelOrigin.y<<','<<source.modelOrigin.z<<'\n';
      continue;
    }
    BodyState state;
    if (!world.Read(spawned.body,state)) throw std::runtime_error("missing parked vehicle");
    if (profile.body.motion==MotionKind::Tracked && counts[source.attribute]==1)
      CheckTrackedShape(world,spawned.body,state.pose,profile.modelCOM);
    parked.push_back({id,state.pose.position,source.forward,static_cast<unsigned>(profile.body.chassis.axles.size()*2)});
  }
  if (counts!=std::map<std::string,unsigned>{{"taxi.attr.war_t00",33},{"taxi.attr.war_t01",10},
      {"taxi.attr.war_t07",16},{"taxi.attr.vhl_roll",2}})
    throw std::runtime_error("03N initial ground Taxi roster changed");
  if (rejected) throw std::runtime_error("parked ground vehicles rejected: "+std::to_string(rejected));
  const auto start=world.Capture();
  double maxDrift=0;
  const auto idle=[&] {
    for (unsigned tick=0;tick<80;++tick) {
      world.Tick();
      for (const auto& p:parked) {
        BodyState state;
        const auto handle=world.Find(p.id);
        if (!world.Read(handle,state)) throw std::runtime_error("parked vehicle disappeared");
        const auto& pos=state.pose.position;
        const double drift=std::hypot(pos.x-p.start.x,pos.y-p.start.y,pos.z-p.start.z);
        maxDrift=(std::max)(maxDrift,drift);
        if (drift>.02) throw std::runtime_error("parked vehicle moved at rest: "+std::to_string(p.id)+
            " drift="+std::to_string(drift));
        if (p.wheels) {
          std::vector<WheelState> wheels;
          if (!world.ReadWheels(handle,wheels) || wheels.size()!=p.wheels)
            throw std::runtime_error("parked chassis missing wheels");
          unsigned sides[2]={};
          for (unsigned i=0;i<wheels.size();++i)
            if (wheels[i].contact && wheels[i].surface) ++sides[i%2];
          if (!sides[0] || !sides[1] || sides[0]+sides[1]<3) throw std::runtime_error("parked chassis lost ground support");
        }
      }
    }
  };
  idle();
  const auto end=world.Capture();
  if (!world.Restore(start)) throw std::runtime_error("parked roster restore failed");
  idle();
  if (!world.SamePhysicalState(end)) throw std::runtime_error("parked roster replay diverged");
  DriveBothTanks(world,parked);
  const auto stopped=world.Capture();
  if (!world.Restore(end)) throw std::runtime_error("tracked vehicle restore failed");
  DriveBothTanks(world,parked);
  if (!world.SamePhysicalState(stopped)) throw std::runtime_error("tracked vehicle drive replay diverged");
  std::cout<<"parked-ground PASS tanks=43 jeeps=16 rollers=2 max_idle_drift_m="<<maxDrift<<" ticks=80 replay=exact\n";
}
