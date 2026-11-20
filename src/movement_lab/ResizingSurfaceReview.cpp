#include "PhysicsWorld.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace rr2nw::physics;

void Require(bool condition,const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
void Ticks(PhysicsWorld& world,unsigned count) { while (count--) world.Tick(); }
BodyState Read(PhysicsWorld& world,UnitId id) {
  BodyState state;
  Require(world.Read(world.Find(id),state),"resizing review: Unit is unavailable");
  return state;
}
Quaternion Yaw(double angle) { return {0,std::sin(angle*0.5),0,std::cos(angle*0.5)}; }
Point3 YawPoint(double angle,Point3 local) {
  return {std::cos(angle)*local.x+std::sin(angle)*local.z,local.y,
      -std::sin(angle)*local.x+std::cos(angle)*local.z};
}
std::shared_ptr<WorldDefinition> Scene(Point3 center,Point3 half,double yaw) {
  auto definition=std::make_shared<WorldDefinition>();
  definition->identity="resizing-surface-independent-review-v1";
  definition->bounds={{-40,-10,-40},{40,30,40}};
  StaticModel floor;
  floor.mesh.vertices={{-30,0,-30},{-30,0,30},{30,0,30},{30,0,-30}};
  floor.mesh.triangles={{0,1,2},{0,2,3}};
  definition->scene.models={floor};
  StaticPlacement placement{};
  for (unsigned axis=0; axis<3; ++axis) placement.transform[axis][axis]=1;
  definition->scene.placements.push_back(placement);
  definition->boxSurfaces.push_back({{center,Yaw(yaw)},half,100});
  return definition;
}
SpawnRequest SmallBox(UnitId id,Point3 position) {
  SpawnRequest request;
  request.body.unit=id;
  request.body.dimensions={0.15,0.15,0.15};
  request.mode=SpawnMode::Airborne;
  request.pose.position=position;
  return request;
}
SpawnRequest Passenger(MotionKind kind,SurfaceId surface) {
  SpawnRequest request;
  request.body.unit=1;
  request.body.motion=kind;
  request.supportMinimumY=2.5;
  request.supportMaximumY=3.5;
  request.requiredSurface=surface;
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule;
    request.body.dimensions={0.335,0.705,0.335};
    request.body.mass=80;
  } else if (kind==MotionKind::Wheeled || kind==MotionKind::Tracked) {
    request.body.dimensions={1,0.4,2};
    request.body.mass=1500;
    request.body.chassis.wheelRadius=0.3;
    request.body.chassis.axles={{0.85,-0.3,-1.5},{0.85,-0.3,1.5}};
  }
  return request;
}

void RotatedOccupancy() {
  constexpr double angle=0.7853981633974483;
  PhysicsWorld world(Scene({0,3,0},{1,1,0.2},angle));
  const auto surface=world.SurfaceForBox(0);
  // The near cap remains at local x=-1; the far cap grows from x=1 to x=3.
  BoxSurfaceUpdate grow{surface,{YawPoint(angle,{1,3,0}),Yaw(angle)},{2,1,0.2}};
  const auto blocker=SmallBox(1,YawPoint(angle,{2,3,0}));
  Require(world.Spawn(blocker).status==SpawnStatus::Created,"rotated growth: blocker fixture failed");
  const auto occupied=world.Capture();
  Require(!world.TryResizeSurfaces({grow}) && world.SamePhysicalState(occupied),
      "rotated growth crossed a Unit or changed state on refusal");
  Require(world.Remove(world.Find(1)),"rotated growth: blocker removal failed");

  // This entire small box lies inside the expanded shape's world AABB, but
  // over a metre away from its narrow OBB in local z. An AABB-only veto fails.
  const auto bystander=SmallBox(2,{1.5,3,0.5});
  Require(world.Spawn(bystander).status==SpawnStatus::Created,"rotated growth: bystander fixture failed");
  Require(world.TryResizeSurfaces({grow}),"rotated growth was blocked by empty space in its world AABB");
  const auto unchanged=Read(world,2);
  Require(unchanged.pose.position.x==bystander.pose.position.x &&
      unchanged.pose.position.y==bystander.pose.position.y && unchanged.pose.position.z==bystander.pose.position.z,
      "rotated resize teleported a nonintersecting Unit");

  const auto released=SmallBox(3,YawPoint(angle,{2.5,3,0}));
  Require(world.CheckPlacement(released).status==SpawnStatus::Occupied,
      "rotated growth did not create its new cap volume");
  world.Tick();
  const BoxSurfaceUpdate shrink{surface,{{0,3,0},Yaw(angle)},{1,1,0.2}};
  Require(world.TryResizeSurfaces({shrink}),"rotated subset shrink was refused");
  Require(world.Spawn(released).status==SpawnStatus::Created,
      "rotated shrink retained collision in the removed volume before Tick");
}

void ImmediateSpawnVisibility() {
  constexpr double angle=0.6;
  PhysicsWorld world(Scene({0,2.5,0},{2,0,0.2},angle));
  const auto surface=world.SurfaceForBox(0);
  auto request=Passenger(MotionKind::Character,surface);
  request.mode=SpawnMode::Airborne;
  request.pose.position={0,2.5,0};
  Require(world.CheckPlacement(request).status==SpawnStatus::Created,"empty barrier fixture is not empty");
  const BoxSurfaceUpdate close{surface,{{0,2.5,0},Yaw(angle)},{2,2,0.2}};
  Require(world.TryResizeSurfaces({close}),"empty barrier could not close");
  const auto closed=world.Capture();
  Require(world.Spawn(request).status==SpawnStatus::Occupied && world.UnitCount()==0 &&
      world.SamePhysicalState(closed),"Spawn entered newly created barrier before Tick");
  world.Tick();
  Require(world.Spawn(request).status==SpawnStatus::Occupied,
      "newly created barrier disappeared during Tick");
  const BoxSurfaceUpdate open{surface,{{0,2.5,0},Yaw(angle)},{2,0,0.2}};
  Require(world.TryResizeSurfaces({open}),"barrier failed to become empty");
  Require(world.Spawn(request).status==SpawnStatus::Created,
      "Spawn sees removed barrier until the next Tick");
}

void LoadedLateralShrink() {
  constexpr double angle=0.7;
  PhysicsWorld world(Scene({0,2,0},{4,1,4},angle));
  const auto surface=world.SurfaceForBox(0);
  Require(world.Spawn(Passenger(MotionKind::Rigid,surface)).status==SpawnStatus::Created,
      "lateral shrink: passenger fixture failed");
  Ticks(world,100);
  const auto before=Read(world,1);
  // Remove one unit from the far local-x cap. Local-z bounds and the top
  // plane are unchanged; world x/z both change, exercising the rotated basis.
  const BoxSurfaceUpdate shrink{surface,{YawPoint(angle,{-0.5,2,0}),Yaw(angle)},{3.5,1,4}};
  Require(world.TryResizeSurfaces({shrink}),"rotated subset shrink rejected a supported passenger");
  Ticks(world,40);
  const auto after=Read(world,1);
  Require(std::abs(after.pose.position.y-before.pose.position.y)<0.01 &&
      std::hypot(after.pose.position.x-before.pose.position.x,after.pose.position.z-before.pose.position.z)<0.01,
      "lateral shrink displaced a passenger on its unchanged top");
}

void LoadedSnapshots(MotionKind kind) {
  constexpr double angle=0.6;
  const std::string context="loaded resize kind="+std::to_string(static_cast<int>(kind))+": ";
  PhysicsWorld world(Scene({0,2,0},{4,1,4},angle));
  const auto surface=world.SurfaceForBox(0);
  const auto spawned=world.Spawn(Passenger(kind,surface));
  Require(spawned.status==SpawnStatus::Created && spawned.surface==surface,context+"spawn failed");
  Ticks(world,100);
  const auto supported=Read(world,1);
  Require(std::abs(supported.linearVelocity.y)<0.05,context+"passenger has not settled");
  if (kind==MotionKind::Wheeled || kind==MotionKind::Tracked) {
    std::vector<WheelState> wheels;
    Require(world.ReadWheels(world.Find(1),wheels) && wheels.size()==4,context+"wheel state unavailable");
    for (const auto& wheel:wheels) Require(wheel.contact,context+"fixture wheel is not supported");
  }
  const auto original=world.Capture();
  const auto originalHandle=world.Find(1);
  const auto removedVolume=SmallBox(2,{2,1.5,0});
  Require(world.CheckPlacement(removedVolume).status==SpawnStatus::Occupied,context+"old volume fixture is clear");

  // Only the bottom moves: the top remains y=3. Save immediately after the
  // shape change, while the backend still holds contacts from the old shape.
  const BoxSurfaceUpdate shorten{surface,{{0,2.5,0},Yaw(angle)},{4,0.5,4}};
  Require(world.TryResizeSurfaces({shorten}),context+"fixed-top shrink refused");
  Require(world.CheckPlacement(removedVolume).status==SpawnStatus::Created,context+"old volume retained collision");
  const auto resized=world.Capture();
  auto rest=[&]() {
    for (unsigned tick=0; tick<40; ++tick) {
      world.Tick();
      const auto state=Read(world,1);
      Require(std::abs(state.pose.position.y-supported.pose.position.y)<0.03 &&
          std::abs(state.linearVelocity.y)<0.1,context+"fixed top imparted false vertical motion");
    }
  };
  rest();
  const auto rested=world.Capture();
  Require(world.Restore(resized) && world.SamePhysicalState(resized),context+"loaded shape/contact restore failed");
  BodyState stale;
  Require(!world.Read(originalHandle,stale),context+"restore preserved an external handle");
  rest();
  Require(world.SamePhysicalState(rested),context+"loaded shape/contact continuation differs");

  const BoxSurfaceUpdate vanish{surface,{{0,3,0},Yaw(angle)},{4,0,4}};
  Require(world.TryResizeSurfaces({vanish}),context+"support could not disappear");
  const auto unsupported=world.Capture();
  auto fall=[&]() {
    Ticks(world,100);
    const auto state=Read(world,1);
    Require(std::abs(state.pose.position.y-(supported.pose.position.y-3))<0.04 &&
        std::abs(state.linearVelocity.y)<0.1,context+"passenger did not land on the floor after support removal");
  };
  fall();
  const auto landed=world.Capture();
  Require(world.Restore(unsupported) && world.SamePhysicalState(unsupported),context+"loaded empty-shape restore failed");
  fall();
  Require(world.SamePhysicalState(landed),context+"support-removal continuation differs");

  Require(world.Restore(original) && world.SamePhysicalState(original),context+"original solid support restore failed");
  Point3 half{};
  Require(world.ReadSurfaceBox(surface,half) && half.x==4 && half.y==1 && half.z==4 &&
      world.CheckPlacement(removedVolume).status==SpawnStatus::Occupied,
      context+"restored shape dimensions and actual occupancy disagree");
  std::cout << "resizing-review loaded-kind=" << static_cast<int>(kind)
            << " original-shape contacts resized-shape empty-shape exact-replay PASS\n";
}

void WheelGrowth(MotionKind kind) {
  constexpr double chassisYaw=0.4;
  for (const unsigned settle:{0u,100u}) {
    const std::string context="wheel resize kind="+std::to_string(static_cast<int>(kind))+
        " settled="+std::to_string(settle)+": ";
    auto definition=Scene({0,2,0},{4,1,4},0.6);
    // A small volume between the axles is below the hull and clear of wheels,
    // despite being inside a conservative whole-vehicle suspension envelope.
    definition->boxSurfaces.push_back({{{0,3.1,0},{}},{0.1,0.1,0.1},100});
    // This cap stays below the loaded wheel's bottom. Testing the constructor's
    // unloaded suspension instead would falsely overlap it before the first Tick.
    const auto underWheel=YawPoint(chassisYaw,{0.85,2.85,-1.5});
    definition->boxSurfaces.push_back({{underWheel,{}},{0.05,0.05,0.05},100});
    definition->boxSurfaces.push_back({{{12,3,0},{}},{0.1,0.1,0.1},100});
    PhysicsWorld world(definition);
    const auto support=world.SurfaceForBox(0);
    auto request=Passenger(kind,support);
    request.pose.rotation=Yaw(chassisYaw);
    Require(world.Spawn(request).status==SpawnStatus::Created,context+"fixture spawn failed");
    Ticks(world,settle);
    const auto state=Read(world,1);
    Require(state.pose.position.y-request.body.dimensions.y>3.1,
        context+"test growth reaches the hull, not just the wheel");
    std::vector<WheelState> wheels;
    Require(world.ReadWheels(world.Find(1),wheels) && wheels.size()==4,context+"wheel state unavailable");
    for (const auto& wheel:wheels) Require(wheel.contact,context+"fixture wheel is unsupported");

    // Keep the bottom fixed; raise the supporting top from y=3 to y=3.1.
    // The hull is still clear, so only actual wheel occupancy can reject it.
    const BoxSurfaceUpdate growIntoWheels{support,{{0,2.05,0},Yaw(0.6)},{4,1.05,4}};
    const auto before=world.Capture();
    Require(!world.TryResizeSurfaces({growIntoWheels}) && world.SamePhysicalState(before),
        context+"growth entered wheel volume or changed state on refusal");

    const BoxSurfaceUpdate betweenAxles{world.SurfaceForBox(1),{{0,3.15,0},{}},{0.1,0.15,0.1}};
    auto lowerPose=Pose{underWheel,{}};
    lowerPose.position.y+=0.025;
    const BoxSurfaceUpdate belowWheel{world.SurfaceForBox(2),lowerPose,{0.05,0.075,0.05}};
    const BoxSurfaceUpdate distant{world.SurfaceForBox(3),{{12,3.1,0},{}},{0.1,0.2,0.1}};
    Require(world.TryResizeSurfaces({betweenAxles,belowWheel,distant}),
        context+"clear growth was blocked by a hull envelope or unloaded wheel pose");
    const auto after=Read(world,1);
    Require(after.pose.position.x==state.pose.position.x && after.pose.position.y==state.pose.position.y &&
        after.pose.position.z==state.pose.position.z,context+"clear resize directly moved the chassis");
  }
  std::cout << "resizing-review wheel-kind=" << static_cast<int>(kind)
            << " initial-loaded settled clear-gap distant-growth PASS\n";
}
}

void CheckResizableSurfaceReview() {
  RotatedOccupancy();
  ImmediateSpawnVisibility();
  LoadedLateralShrink();
  for (const auto kind:{MotionKind::Rigid,MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked})
    LoadedSnapshots(kind);
  WheelGrowth(MotionKind::Wheeled);
  WheelGrowth(MotionKind::Tracked);
  std::cout << "resizing-review rotated-obb occupancy fixed-cap immediate-spawn PASS\n";
}
