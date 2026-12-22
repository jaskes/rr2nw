#include "RetailVehicleAdmission.h"
#include "LegacyPhysicsSession.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

using namespace rr2nw::physics;

namespace {
std::shared_ptr<WorldDefinition> PlanarRamp(double grade) {
  auto site=std::make_shared<WorldDefinition>();
  site->identity="planar ramp";
  site->bounds={{-120,-60,-120},{120,120,120}};
  StaticModel ramp;
  ramp.mesh.vertices={{-100,-100*grade,-100},{0,0,100},{100,100*grade,-100}};
  ramp.mesh.triangles={{0,1,2}};
  site->scene.models.push_back(std::move(ramp));
  StaticPlacement surface{};
  for (unsigned axis=0;axis<3;++axis) surface.transform[axis][axis]=1;
  site->scene.placements.push_back(surface);
  return site;
}
void CheckMountBankTransition(const LegacyMovementProfile& profile) {
  auto site=std::make_shared<WorldDefinition>();
  site->identity="cross slope changing grade";
  site->bounds={{-20,-20,-20},{20,20,20}};
  StaticModel bank;
  for (double z:{-12.,0.,12.}) for (double x:{-12.,0.,12.})
    bank.mesh.vertices.push_back({x,-x*(x<0 ? .125 : .25)+z*(z<0 ? .125 : .5),z});
  for (unsigned row:{0u,3u}) for (unsigned c:{row,row+1})
    bank.mesh.triangles.insert(bank.mesh.triangles.end(),{{c,c+3,c+1},{c+1,c+3,c+4}});
  site->scene.models.push_back(std::move(bank));
  StaticPlacement road{};
  for (unsigned i=0;i<3;++i) road.transform[i][i]=1;
  site->scene.placements.push_back(road);
  PhysicsWorld world(site);

  for (int eighths:{-5,3}) {
    const double yaw=eighths*std::acos(-1.)/8;
    SpawnRequest request;
    request.body=profile.body;
    request.pose={{-.5,2,-.5},{0,std::sin(yaw/2),0,std::cos(yaw/2)}};
    request.supportMinimumY=-6; request.supportMaximumY=6;
    request.maximumSlopeRadians=profile.body.chassis.slopeRadians;
    const auto spawn=world.Spawn(request);
    BodyState initial,state;
    if (spawn.status!=SpawnStatus::Created || !world.Read(spawn.body,initial))
      throw std::runtime_error(std::string(profile.name)+" could not stand across the change of grade");
    std::vector<WheelState> feet;
    for (unsigned tick=0;tick<160;++tick) {
      world.Tick();
      if (!world.Read(spawn.body,state) || !world.ReadWheels(spawn.body,feet))
        throw std::runtime_error("lost the parked mount");
      std::vector<Point3> supports;
      for (const auto& foot:feet) if (foot.bearing) supports.push_back(foot.forceArm);
      const auto p=state.pose.position;
      if (!SupportsProjectedCenter(std::move(supports)) ||
          std::hypot(p.x-initial.pose.position.x,p.z-initial.pose.position.z)>.12)
        throw std::runtime_error(std::string(profile.name)+" lost its stance across the change of grade");
    }
    if (!world.Remove(spawn.body)) throw std::runtime_error("could not clear the bank");
  }
}
struct Parked {
  UnitId id;
  Point3 start,forward;
  unsigned wheels;
  int owner;
};

double SkidClearance(const PhysicsWorld& world,const Pose& pose,Point3 com) {
  const auto model=LegacyModelPlacement(pose,com);
  double worst=0;
  // Independent witnesses from the decoded mesh: both edges of each rail.
  for (double x:{-.8732310985,-.8018025271,.8018025271,.8732310985})
    for (double z:{-4.2359126453,-6.9465497539}) {
      const auto p=TransformPoint(model,{x,0,z});
      double floor;
      if (!world.SampleDriveSurface(p.x,p.z,p.y-.15,p.y+.15,floor))
        throw std::runtime_error("aircraft skid has no nearby world surface");
      worst=std::max(worst,std::abs(p.y-floor));
    }
  return worst;
}

void FlyFromParking(PhysicsWorld& world,UnitId unit,Point3 com) {
  const auto handle=world.Find(unit);
  BodyState initial,state;
  if (!world.Read(handle,initial)) throw std::runtime_error("parked aircraft missing");
  FlightIntent intent;
  intent.attitude=initial.pose.rotation;
  const auto stage=[&](Point3 velocity,unsigned ticks,bool powered=true) {
    intent.velocity=velocity; intent.powered=powered;
    if (!world.Fly(handle,intent)) throw std::runtime_error("parked aircraft rejected flight intent");
    for (unsigned i=0;i<ticks;++i) world.Tick();
    if (!world.Read(handle,state)) throw std::runtime_error("aircraft disappeared in flight");
  };
  stage({0,3,0},60);
  const double rise=state.pose.position.y-initial.pose.position.y;
  if (rise<3) throw std::runtime_error("aircraft failed to lift off its skids");
  stage({0,0,3},80);
  const double travel=std::hypot(state.pose.position.x-initial.pose.position.x,state.pose.position.z-initial.pose.position.z);
  if (travel<4.5) throw std::runtime_error("aircraft failed to leave its parking position");
  stage({0,0,0},60);
  SpawnRequest landing;
  if (!world.ReadDefinition(handle,landing.body)) throw std::runtime_error("missing aircraft profile");
  landing.pose={state.pose.position,initial.pose.rotation};
  landing.supportMinimumY=initial.pose.position.y-4;
  landing.supportMaximumY=initial.pose.position.y+1;
  const auto probe=world.CheckPlacement(landing);
  std::vector<HullOverlap> contacts;
  if (probe.status!=SpawnStatus::Occupied || !world.InspectHullOverlaps(handle,probe.pose,contacts))
    throw std::runtime_error("expected an obstructed fitted landing pose, status="+std::to_string(int(probe.status)));
  const auto obstruction=std::find_if(contacts.begin(),contacts.end(),[](const HullOverlap& hit){ return hit.surface && hit.depth>0; });
  if (obstruction==contacts.end()) throw std::runtime_error("uneven landing rejected without a hull intersection with the level");
  std::cout<<"parked uneven landing surface="<<obstruction->surface<<" overlap_m="<<obstruction->depth<<'\n';
  stage({0,0,-3},80);
  stage({0,0,0},60);
  const double miss=std::hypot(state.pose.position.x-initial.pose.position.x,state.pose.position.z-initial.pose.position.z);
  landing.pose.position=state.pose.position;
  if (miss>.1 || world.CheckPlacement(landing).status!=SpawnStatus::Created)
    throw std::runtime_error("aircraft failed to return over the original pad");
  stage({0,-1,0},220);
  stage({0,0,0},80,false);
  const auto gap=SkidClearance(world,state.pose,com);
  const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z);
  std::cout<<"parked flight rise_m="<<rise<<" travel_m="<<travel<<" return_error_m="<<miss
      <<" rejected_landing=Occupied landed_skid_error_m="<<gap<<" rest_speed="<<speed<<'\n';
  if (gap>.005 || speed>.05) throw std::runtime_error("aircraft failed to settle on its skids");
}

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

void WalkPlayer(LegacyPhysicsSession& session,const LegacyUnitProfile& source) {
  auto& world=session.World();
  const auto* binding=session.Binding(source.liveOwner);
  if (!binding || !source.wheelSphere) throw std::runtime_error("missing active player binding");
  const auto handle=world.Find(binding->unit);
  BodyDefinition body;
  BodyState state;
  if (!world.ReadDefinition(handle,body) || body.shape!=ShapeKind::Capsule || body.dimensions.y!=0 ||
      body.dimensions.x!=source.wheelSphere->radius || !world.Read(handle,state))
    throw std::runtime_error("on-foot collision sphere differs from active legacy vessel");
  const auto start=state.pose.position;
  const double speed=3;
  if (!world.MoveCharacter(handle,{source.forward.x*speed,0,source.forward.z*speed}))
    throw std::runtime_error("player rejected movement");
  const auto eye=source.vesselOrigin,center=source.wheelSphere->center;
  double peak=start.y,largestStep=0;
  unsigned brakeTicks=0,airTicks=0;
  CharacterSupport support;
  for (unsigned tick=0;tick<160 && brakeTicks<20;++tick) {
    const auto pos=state.pose.position;
    if (brakeTicks || (pos.x-start.x)*source.forward.x+(pos.z-start.z)*source.forward.z>=6) {
      ++brakeTicks;
      if (!world.MoveCharacter(handle,{})) throw std::runtime_error("player rejected stop");
    }
    const auto last=state.pose.position;
    world.Tick();
    Point3 view;
    if (!world.Read(handle,state) || !session.ReadPlayerView(source.liveOwner,view) ||
        !world.ReadCharacterSupport(handle,support)) throw std::runtime_error("walking player read failed");
    const auto p=state.pose.position;
    double floor;
    if (!world.SampleDriveSurface(p.x,p.z,p.y-5,p.y,floor) || p.y-floor<body.dimensions.x-.005)
      throw std::runtime_error("player sphere penetrated the starting structure or terrain");
    if (!support.grounded) ++airTicks;
    peak=std::max(peak,p.y);
    // The real route crosses a raised model edge. A verified fall may add
    // kinetic energy to the horizontal walk, including a deflection on contact.
    const double step=std::hypot(p.x-last.x,p.y-last.y,p.z-last.z);
    largestStep=std::max(largestStep,step);
    if (step>std::sqrt(speed*speed+2*9.81*(peak-p.y))*PhysicsWorld::TickSeconds+.005 ||
        std::abs(view.y-p.y-(eye.y-center.y))>1e-8 ||
        std::hypot(view.x-p.x-(eye.x-center.x),view.z-p.z-(eye.z-center.z))>1e-8)
      throw std::runtime_error("discontinuous player movement or camera offset");
  }
  const double travel=std::hypot(state.pose.position.x-start.x,state.pose.position.z-start.z);
  std::cout<<"player walk_m="<<travel<<" sphere_radius="<<body.dimensions.x<<" eye_above_center="<<eye.y-center.y
      <<" air_ticks="<<airTicks<<" largest_tick_m="<<largestStep<<'\n';
  if (brakeTicks!=20 || !airTicks || !support.grounded || !world.IsTerrainSurface(support.surface) ||
      std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z)>.05)
    throw std::runtime_error("player did not walk and stop");
}
}

void CheckRetailHeavyWalker(LegacyPhysicsSession& session,const LegacyUnitProfile& source) {
  auto& world=session.World();
  const auto* binding=session.Binding(source.liveOwner);
  if (!binding) throw std::runtime_error("missing heavy walker binding");
  const auto id=binding->unit;
  BodyState initial;
  if (!world.Read(world.Find(id),initial)) throw std::runtime_error("missing heavy walker on uneven ground");
  const auto model=LegacyModelPlacement(initial.pose,binding->modelCOM);
  SpawnRequest probe;
  probe.mode=SpawnMode::Airborne;
  probe.body.dimensions={.03,.03,.03};
  probe.body.unit=100000;
  for (double x:{-4.8,4.8}) for (double z:{-3.25,3.51}) {
    probe.pose.position=TransformPoint(model,{x,.6,z});
    if (world.CheckPlacement(probe).status!=SpawnStatus::Occupied)
      throw std::runtime_error("heavy walker has a missing foot");
    auto withoutWalker=probe;
    withoutWalker.body.unit=id;
    if (world.CheckPlacement(withoutWalker).status!=SpawnStatus::Created)
      throw std::runtime_error("heavy walker foot probe intersects the environment");
  }
  probe.pose.position=TransformPoint(model,{0,1,0});
  if (world.CheckPlacement(probe).status!=SpawnStatus::Created)
    throw std::runtime_error("heavy walker collision fills the space between its legs");
  const auto checkpoint=world.Capture();
  const auto drive=[&] {
    const auto handle=world.Find(id);
    if (!world.Drive(handle,3,0)) throw std::runtime_error("heavy walker rejected drive");
    BodyState state;
    unsigned minimumContacts=8;
    for (unsigned tick=0;tick<180;++tick) {
      if (tick==100 && !world.Drive(handle,0,0)) throw std::runtime_error("heavy walker rejected brake");
      world.Tick();
      std::vector<WheelState> contacts;
      if (!world.ReadWheels(handle,contacts) || contacts.size()!=8) throw std::runtime_error("missing heavy walker supports");
      unsigned sides[2]{},ends[2]{},count=0;
      for (unsigned i=0;i<contacts.size();++i) if (contacts[i].contact && contacts[i].surface) {
        ++sides[i%2]; ++ends[i/4]; ++count;
      }
      minimumContacts=std::min(minimumContacts,count);
      if (!sides[0] || !sides[1] || !ends[0] || !ends[1] || count<3)
        throw std::runtime_error("heavy walker lost supporting ground");
    }
    if (!world.Read(handle,state)) throw std::runtime_error("missing stopped heavy walker");
    const auto p=state.pose.position,start=initial.pose.position;
    const double travel=(p.x-start.x)*source.forward.x+(p.z-start.z)*source.forward.z;
    const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z);
    std::cout<<"heavy walker forward_m="<<travel<<" minimum_ground_contacts="<<minimumContacts<<" rest_speed="<<speed<<'\n';
    if (travel<5 || speed>.1) throw std::runtime_error("heavy walker failed to walk and stop on uneven ground");
  };
  drive();
  const auto end=world.Capture();
  if (!world.Restore(checkpoint)) throw std::runtime_error("heavy walker reset failed");
  drive();
  if (!world.SamePhysicalState(end)) throw std::runtime_error("heavy walker restore changed the populated world");
  const auto handle=world.Find(id);
  LegacyMovementProfile other{};
  other.modelCOM=binding->modelCOM;
  other.soleY=binding->soleY;
  if (!world.ReadDefinition(handle,other.body)) throw std::runtime_error("missing walker profile");
  other.body.unit=probe.body.unit;
  if (!session.Remove(source.liveOwner) || session.Binding(source.liveOwner) || world.Read(handle,initial))
    throw std::runtime_error("despawn retained a binding or a usable body handle");
  const auto empty=world.Capture();
  auto wrongSlot=source;
  ++wrongSlot.liveSlot;
  bool staleRejected=false;
  try { session.Activate(wrongSlot); } catch (const std::runtime_error&) { staleRejected=true; }
  if (!staleRejected || session.Binding(source.liveOwner) || !world.SamePhysicalState(empty))
    throw std::runtime_error("stale Arena slot acquired a physics body");
  const auto checkRefusal=[&](const LegacyUnitProfile& candidate,SpawnStatus reason) {
    const auto unchanged=world.Capture();
    try { session.Activate(candidate); }
    catch (const LegacySpawnFailure& failure) {
      if (failure.status!=reason) throw;
      if (session.Binding(source.liveOwner) || !world.SamePhysicalState(unchanged))
        throw std::runtime_error("refused respawn changed the world or reserved an owner");
      return;
    }
    throw std::runtime_error("invalid respawn was accepted");
  };
  // A marker below solid terrain may still be fitted to the native ground.
  // Move both the subject and the model beyond any support on the level.
  auto invalid=source;
  const auto& bounds=world.WorldBounds();
  const double shift=bounds.maximum.x-bounds.minimum.x;
  invalid.modelOrigin.x+=shift;
  invalid.subjectOrigin.x+=shift;
  checkRefusal(invalid,SpawnStatus::NoSupport);
  // The scripted actor may have moved since the initial pose was captured.
  // Occupy its actual return pose to test rollback after owner registration.
  const auto site=GroundSpawnAtLegacyMarker(world,source,other);
  if (!site) throw std::runtime_error("missing walker return site");
  const auto occupied=world.Spawn(*site);
  if (occupied.status!=SpawnStatus::Created) throw std::runtime_error("could not occupy the walker return site");
  checkRefusal(source,SpawnStatus::Occupied);
  if (!world.Remove(occupied.body)) throw std::runtime_error("walker blocker was not removed");
  session.Activate(source);
  const auto* replacement=session.Binding(source.liveOwner);
  if (!replacement || replacement->unit<=id || !world.Read(world.Find(replacement->unit),initial))
    throw std::runtime_error("respawn failed to acquire a fresh live body");
}

void CheckRetailMountSlope(const LegacyMovementProfile& profile) {
  CheckMountBankTransition(profile);
  PhysicsWorld world(PlanarRamp(.25));
  SpawnRequest request;
  request.body=profile.body;
  request.supportMaximumY=.3;
  if (!world.SelectGroundLayer(request,false)) throw std::runtime_error("mount ramp missing");
  for (unsigned i=0;i<16;++i) {
    const double yaw=i*std::acos(-1.)/8;
    request.pose.rotation={0,std::sin(yaw/2),0,std::cos(yaw/2)};
    const auto placed=world.Spawn(request);
    const auto label=std::string(profile.name)+" ramp heading "+std::to_string(i*22.5);
    if (placed.status!=SpawnStatus::Created) throw std::runtime_error(label+" refused grounded spawn");
    for (unsigned tick=0;tick<100;++tick) world.Tick();
    BodyState start,end;
    if (!world.Read(placed.body,start) || !world.Drive(placed.body,3,0)) throw std::runtime_error(label+" drive refused");
    for (unsigned tick=0;tick<120;++tick) world.Tick();
    std::vector<WheelState> feet;
    if (!world.Read(placed.body,end) || !world.ReadWheels(placed.body,feet) ||
        std::none_of(feet.begin(),feet.end(),[](const WheelState& foot){return foot.bearing;}) ||
        RotateVector(end.pose.rotation,{0,1,0}).y<=.85) throw std::runtime_error(label+" lost footing");
    const double travel=(end.pose.position.x-start.pose.position.x)*std::sin(yaw)+
        (end.pose.position.z-start.pose.position.z)*std::cos(yaw);
    if (travel<=5 || !world.Remove(placed.body)) throw std::runtime_error(label+" failed powered departure");
  }
  std::cout<<"mount-ramp "<<profile.name<<" grade=0.25 headings=16 PASS"<<std::endl;
}

namespace {
void CheckCartClimb(const LegacyMovementProfile& profile,double grade,unsigned accelerationTicks) {
  // Exercise the decoded radii and gearing on the same grade, independently
  // of route choice. The ramp rises along +X in both directions of drive.
  PhysicsWorld world(PlanarRamp(grade));
  for (int gear:{-1,1}) {
    SpawnRequest request;
    request.body=profile.body;
    request.maximumSlopeRadians=profile.body.chassis.slopeRadians;
    request.supportMaximumY=.3;
    const double halfYaw=gear*std::acos(-1.)/4;
    request.pose.rotation={0,std::sin(halfYaw),0,std::cos(halfYaw)};
    if (!world.SelectGroundLayer(request,false)) throw std::runtime_error("cart ramp missing");
    const auto car=world.Spawn(request);
    if (car.status!=SpawnStatus::Created) throw std::runtime_error("cart ramp spawn failed");
    for (unsigned tick=0;tick<40;++tick) world.Tick();
    if (!world.Drive(car.body,gear*4.,0)) throw std::runtime_error("cart drive refused");
    for (unsigned tick=0;tick<accelerationTicks;++tick) world.Tick();
    BodyState start,end;
    if (!world.Read(car.body,start)) throw std::runtime_error("missing cart on ramp");
    for (unsigned tick=0;tick<80;++tick) world.Tick();
    if (!world.Read(car.body,end)) throw std::runtime_error("lost cart on ramp");
    const auto a=start.pose.position,b=end.pose.position;
    const double pace=((b.x-a.x)+grade*(b.y-a.y))/std::hypot(1.,grade)*PhysicsWorld::TicksPerSecond/80;
    std::cout<<"cart-ramp "<<profile.name<<" grade="<<grade<<" gear="<<gear<<" mean_mps="<<pace<<std::endl;
    if (!(std::abs(pace-4.)<=.25)) throw std::runtime_error("cart failed sustained climb");
    if (!world.Drive(car.body,0.,0.)) throw std::runtime_error("cart brake refused");
    for (unsigned tick=0;tick<80;++tick) world.Tick();
    BodyState stopped;
    if (!world.Read(car.body,stopped)) throw std::runtime_error("lost braking cart");
    const auto at=stopped.pose.position,v=stopped.linearVelocity;
    if (!(std::hypot(at.x-b.x,at.y-b.y,at.z-b.z)<=1. && std::hypot(v.x,v.y,v.z)<=.05))
      throw std::runtime_error("cart failed to stop on ramp");
    if (!world.Remove(car.body)) throw std::runtime_error("could not clear the ramp");
  }
}
}

void CheckRetailCartSlope(const LegacyMovementProfile& profile) {
  CheckCartClimb(profile,.65,160);
  // At the upper grade the mill needs seven seconds to reach 4 m/s.
  if (std::string_view(profile.name)=="mill_cart") CheckCartClimb(profile,.80,280);
}

void CheckRetailRotorSlopes(SimulationContext& context) {
  std::set<unsigned> tested;
  unsigned feasible=0,staticPass=0,flightPass=0;
  for (const auto& source:BuildLegacyTaxiArchetypes(context)) {
    if (source.motionSource.find("Vehicle.CVesselEmv.")==std::string::npos) continue;
    const auto profile=SelectLegacyParkedProfile(context,source,1);
    if (!profile || !profile->body.flight.liftingRotor || !tested.insert(profile->body.profile).second) continue;
    for (double grade:{0.,.125,.25,.35}) for (int heading=0;heading<360;heading+=45) {
      PhysicsWorld world(PlanarRamp(grade));
      const double halfAngle=heading*std::acos(-1.)/360;
      SpawnRequest pad;
      pad.body=profile->body;
      pad.pose={{0,20,0},{0,std::sin(halfAngle),0,std::cos(halfAngle)}};
      pad.supportMaximumY=20;
      if (!world.SelectGroundLayer(pad,false)) throw std::runtime_error("reference ramp missing");
      const auto fit=world.CheckPlacement(pad);
      std::cout<<source.model<<" grade="<<grade<<" heading="<<heading<<" fit="<<int(fit.status);
      if (fit.status!=SpawnStatus::Created) { std::cout<<'\n'; continue; }
      ++feasible;
      const auto parked=world.Spawn(pad);
      // Both aircraft face the same way over the same plane. Separate the
      // two starting points along a contour so they cannot touch.
      auto air=pad;
      air.body.unit=2; air.mode=SpawnMode::Airborne; air.pose.position.z=30;
      const auto flying=world.Spawn(air);
      FlightIntent down;
      down.attitude=air.pose.rotation; down.velocity.y=-profile->body.flight.climbSpeed;
      if (parked.status!=SpawnStatus::Created || flying.status!=SpawnStatus::Created || !world.Fly(flying.body,down))
        throw std::runtime_error("reference aircraft failed to start");
      for (unsigned tick=0;tick<560;++tick) world.Tick();
      BodyState firstParked,firstFlown;
      if (!world.Read(parked.body,firstParked) || !world.Read(flying.body,firstFlown))
        throw std::runtime_error("missing aircraft before engine shutdown");
      down.powered=false;
      if (!world.Fly(flying.body,down)) throw std::runtime_error("reference rotor could not shut down");
      for (unsigned tick=0;tick<40;++tick) world.Tick();
      const auto stable=[&](BodyHandle craft,Point3 before,double z,double maxDrift) {
        BodyState state;
        if (!world.Read(craft,state)) throw std::runtime_error("missing reference aircraft");
        const auto up=RotateVector(state.pose.rotation,{0,1,0});
        const auto fitted=RotateVector(fit.pose.rotation,{0,1,0});
        const double alignment=up.x*fitted.x+up.y*fitted.y+up.z*fitted.z;
        const double drift=std::hypot(state.pose.position.x,state.pose.position.z-z);
        const double speed=std::hypot(state.linearVelocity.x,state.linearVelocity.y,state.linearVelocity.z);
        const auto p=state.pose.position;
        const double travel=std::hypot(p.x-before.x,p.y-before.y,p.z-before.z);
        const bool support=world.ReadRotorGround(craft)==FlightGround::Supported;
        std::cout<<" drift_m="<<drift<<" alignment="<<alignment<<" speed_mps="<<speed<<" rest_m="<<travel<<" support="<<support;
        const bool settled=support && drift<maxDrift && speed<.1 && travel<.3 && alignment>=std::cos(5*std::acos(-1.)/180);
        if (!settled) {
          const auto& q=state.pose.rotation;
          std::cout<<" center="<<p.x<<','<<p.y<<','<<p.z<<" rotation="<<q.x<<','<<q.y<<','<<q.z<<','<<q.w;
        }
        return settled;
      };
      std::cout<<" parked";
      staticPass+=stable(parked.body,firstParked.pose.position,0,.3);
      std::cout<<" flown";
      flightPass+=stable(flying.body,firstFlown.pose.position,30,1.);
      std::cout<<'\n';
    }
  }
  std::cout<<"rotor-reference profiles="<<tested.size()<<" cases="<<32*tested.size()<<" feasible="<<feasible
           <<" parked="<<staticPass<<" flown="<<flightPass<<std::endl;
  if (tested.empty() || feasible!=32*tested.size() || staticPass!=feasible || flightPass!=feasible)
    throw std::runtime_error("retail rotor failed to hold a feasible reference landing pose");
}

void CheckRetailParkedGround(const std::shared_ptr<const WorldDefinition>& definition,
    SimulationContext& context,const std::vector<LegacyUnitProfile>& sources) {
  LegacyPhysicsSession session(definition,context);
  auto& world=session.World();
  std::vector<Parked> parked;
  std::map<std::string,unsigned> counts;
  const LegacyUnitProfile* player=nullptr;
  unsigned dormant=0;
  UnitId aircraft=0;
  Point3 aircraftCOM{};
  double maxSkidGap=0;
  for (const auto& source:sources) {
    const auto* binding=session.Binding(source.liveOwner);
    if (source.dead || source.notCreated) {
      if (binding) throw std::runtime_error("dormant actor acquired physics");
      ++dormant;
      continue;
    }
    if (!binding || binding->family!=source.key.family) throw std::runtime_error("active owner lost its binding");
    if (source.key.family==LegacyUnitFamily::Vehicle) {
      if (player) throw std::runtime_error("duplicate active player");
      player=&source; continue;
    }
    if (source.key.family!=LegacyUnitFamily::Taxi) throw std::runtime_error("unexpected active owner at initial 03N boundary");
    const UnitId id=binding->unit;
    const auto handle=world.Find(id);
    BodyDefinition body;
    ++counts[source.attribute];
    BodyState state;
    if (!world.Read(handle,state) || !world.ReadDefinition(handle,body)) throw std::runtime_error("missing parked vehicle");
    if (body.motion==MotionKind::Tracked && counts[source.attribute]==1)
      CheckTrackedShape(world,handle,state.pose,binding->modelCOM);
    if (body.motion==MotionKind::Hover) {
      maxSkidGap=std::max(maxSkidGap,SkidClearance(world,state.pose,binding->modelCOM));
      if (!aircraft) { aircraft=id; aircraftCOM=binding->modelCOM; }
    }
    parked.push_back({id,state.pose.position,source.forward,static_cast<unsigned>(body.chassis.axles.size()*2),source.liveOwner});
  }
  if (counts!=std::map<std::string,unsigned>{{"taxi.attr.war_t00",33},{"taxi.attr.war_t01",10},
      {"taxi.attr.war_t07",16},{"taxi.attr.vhl_roll",2},{"taxi.attr.war_t06",32}})
    throw std::runtime_error("03N initial Taxi roster changed");
  if (!player || dormant!=99 || world.UnitCount()!=94) throw std::runtime_error("incomplete active 03N bootstrap");
  if (maxSkidGap>.005) throw std::runtime_error("aircraft skid placement error exceeds 5 mm");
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
  BodyDefinition passenger;
  if (!world.ReadDefinition(world.Find(session.Binding(player->liveOwner)->unit),passenger))
    throw std::runtime_error("missing player profile for passenger placement");
  passenger.unit=100000;
  unsigned exits=0;
  for (const auto& p:parked) {
    SpawnRequest exit;
    const auto handle=world.Find(p.id);
    BodyState car;
    if (!world.Read(handle,car)) throw std::runtime_error("lost parked vehicle before exit query");
    const auto seat=PassengerCenterAtSeat(world,car.pose,*session.Binding(p.owner),session.Binding(player->liveOwner)->viewOffset,passenger);
    const auto status=world.FindPassengerExit(handle,passenger,seat,{1,0,0},exit);
    if (status!=SpawnStatus::Created)
      throw std::runtime_error("no clear parking exit for unit "+std::to_string(p.id)+" status="+std::to_string(int(status)));
    const auto spawned=world.Spawn(exit);
    if (spawned.status!=SpawnStatus::Created || !world.Remove(spawned.body))
      throw std::runtime_error("parked exit did not accept a real passenger at unit "+
          std::to_string(p.id)+" status="+std::to_string(int(spawned.status)));
    ++exits;
  }
  std::cout<<"retail parking exits="<<exits<<'\n';
  if (!world.Restore(start)) throw std::runtime_error("parked roster restore failed");
  idle();
  if (!world.SamePhysicalState(end)) throw std::runtime_error("parked roster replay diverged");
  DriveBothTanks(world,parked);
  FlyFromParking(world,aircraft,aircraftCOM);
  WalkPlayer(session,*player);
  const auto stopped=world.Capture();
  if (!world.Restore(end)) throw std::runtime_error("tracked vehicle restore failed");
  DriveBothTanks(world,parked);
  FlyFromParking(world,aircraft,aircraftCOM);
  WalkPlayer(session,*player);
  if (!world.SamePhysicalState(stopped)) throw std::runtime_error("tracked vehicle drive replay diverged");
  std::cout<<"parked-ground PASS players=1 tanks=43 jeeps=16 rollers=2 aircraft=32 dormant=99 max_skid_error_m="<<maxSkidGap
      <<" max_idle_drift_m="<<maxDrift<<" idle_ticks=80 replay=exact\n";
}
