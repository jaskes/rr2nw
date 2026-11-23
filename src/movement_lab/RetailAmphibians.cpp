#include "RetailAmphibians.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
SpawnRequest Profile(MotionKind kind) {
  SpawnRequest request;
  request.body.unit=1; request.body.motion=kind; request.body.swim.enabled=true;
  request.mode=SpawnMode::Airborne;
  request.pose.rotation={0,std::sqrt(0.5),0,std::sqrt(0.5)};
  if (kind==MotionKind::Character) {
    request.body.shape=ShapeKind::Capsule; request.body.dimensions={0.335,0.705,0.335}; request.body.mass=80;
  } else {
    request.body.dimensions={1,0.4,2}; request.body.mass=1500;
    request.body.chassis.axles={{{0.85,-0.3,-1.5},0.3,0.2},{{0.85,-0.3,1.5},0.3,0.2}};
  }
  return request;
}
struct ShoreCourse { Point3 start,forward; Quaternion rotation; double length; };
ShoreCourse FindCourse(PhysicsWorld& world,const WorldDefinition& definition,const std::vector<BodyDefinition>& profiles) {
  const double water=*definition.scene.waterHeight,cell=definition.terrain.cellSize;
  const unsigned stride=profiles.front().vehicleHull ? 1 : 4;
  double halfWidth=1;
  for (const auto& body:profiles) if (const auto bounds=GroundVehicleBounds(body))
    halfWidth=std::max({halfWidth,-bounds->minimum.x,bounds->maximum.x});
  for (const double cells:{8.,6.,4.}) {
    const double length=cells*cell;
    for (const Point3 forward:{Point3{1,0,0},Point3{0,0,-1},Point3{-1,0,0},Point3{0,0,1}}) {
      const double halfYaw=.5*std::atan2(forward.x,forward.z);
      const Quaternion rotation{0,std::sin(halfYaw),0,std::cos(halfYaw)};
      for (unsigned row=16; row+16<definition.terrain.height; row+=stride)
        for (unsigned column=16; column+16<definition.terrain.width; column+=stride) {
          const double x=column*cell,z=-double(row)*cell;
          const auto heightAt=[&](double distance) {
            double height;
            if (!SampleTerrainHeight(definition.terrain,x+forward.x*distance,z+forward.z*distance,height))
              throw std::runtime_error("shore course outside terrain");
            return height;
          };
          double previous=heightAt(0);
          if (previous>=water-4 || heightAt(length)<=water+4) continue;
          bool clear=true;
          for (double offset=2; offset<=length; offset+=2) {
            const double height=heightAt(offset);
            if (height<previous-1e-6 || height-previous>.8+1e-6) { clear=false; break; }
            const double px=x+forward.x*offset,pz=z+forward.z*offset;
            for (double lateral:{-halfWidth,0.,halfWidth}) {
              const double lx=px+lateral*forward.z,lz=pz-lateral*forward.x;
              double ground=0,top=0;
              SurfaceId surface=0;
              if (!SampleTerrainHeight(definition.terrain,lx,lz,ground) ||
                  std::abs(ground-height)>.4*std::abs(lateral)+.01 ||
                  !world.SampleDriveSurface(lx,lz,ground-1,(std::max)(ground,water)+8,top,&surface) ||
                  (!world.IsTerrainSurface(surface) && top>ground+.1)) { clear=false; break; }
            }
            if (!clear) break;
            previous=height;
          }
          if (!clear) continue;
          for (const auto& body:profiles) {
            auto request=Profile(body.motion);
            request.body=body;
            request.pose={{x,water-2,z},rotation};
            if (world.CheckPlacement(request).status!=SpawnStatus::Created) { clear=false; break; }
            request.mode=SpawnMode::Grounded;
            request.pose.position={x+forward.x*length,previous,z+forward.z*length};
            if (!world.SelectGroundLayer(request,true) ||
                world.CheckPlacement(request).status!=SpawnStatus::Created) { clear=false; break; }
          }
          // Only the endpoints are spawn poses. In between, the actual
          // submerged volume and foot contacts determine body height and pitch.
          if (clear) return {{x,water-2,z},forward,rotation,length};
        }
    }
  }
  throw std::runtime_error("no clear moderate retail shore course found");
}
}
void RunRetailAmphibians(std::shared_ptr<const rr2nw::physics::WorldDefinition> definition,
    std::vector<rr2nw::physics::BodyDefinition> profiles) {
  using namespace rr2nw::physics;
  Require(definition->scene.waterHeight.has_value(),"retail swimming waterline missing");
  PhysicsWorld probe(definition);
  if (profiles.empty()) for (const auto kind:{MotionKind::Character,MotionKind::Wheeled,MotionKind::Tracked})
    profiles.push_back(Profile(kind).body);
  const auto course=FindCourse(probe,*definition,profiles);
  const auto start=course.start,f=course.forward;
  std::cout << "retail-shore course x=" << start.x << " z=" << start.z << " length=" << course.length
            << " forward="<<f.x<<","<<f.z<<" water=" << *definition->scene.waterHeight << std::endl;
  for (const auto& profile:profiles) {
    const auto kind=profile.motion;
    PhysicsWorld world(definition);
    auto request=Profile(kind); request.body=profile; request.pose.position=start;
    request.pose.rotation=course.rotation;
    const auto spawned=world.Spawn(request);
    Require(spawned.status==SpawnStatus::Created,"retail amphibian spawn failed");
    const auto saved=world.Capture();
    auto exercise=[&]() {
      const auto body=world.Find(1);
      unsigned ticks=0;
      for (const int direction : {1,-1}) {
        if (kind==MotionKind::Character) world.MoveCharacter(body,{direction*4.*f.x,0,direction*4.*f.z});
        else world.Drive(body,direction*4.0,0);
        bool arrived=false;
        BodyState previous; world.Read(body,previous);
        for (unsigned i=0; i<2400; ++i) {
          if (profile.vehicleHull) {
            const auto heading=RotateVector(previous.pose.rotation,{0,0,1});
            const auto p=previous.pose.position;
            const double lateral=(p.x-start.x)*f.z-(p.z-start.z)*f.x;
            const double desired=std::atan2(f.x,f.z)-direction*std::atan(lateral/8.);
            const double error=std::remainder(desired-std::atan2(heading.x,heading.z),6.283185307179586);
            Require(world.Drive(body,direction*4.,std::clamp(error,-1.,1.)),"amphibian drive refused");
          }
          world.Tick(); ++ticks;
          BodyState state; bool swimming=false;
          Require(world.Read(body,state) && world.ReadSwimming(body,swimming),"retail amphibian unavailable");
          const auto p=state.pose.position,last=previous.pose.position;
          Require(std::hypot(p.x-last.x,p.y-last.y,p.z-last.z)<0.3,
              "retail shore motion has a position jump");
          previous=state;
          const double along=(p.x-start.x)*f.x+(p.z-start.z)*f.z;
          arrived=direction>0 ? along>=course.length && !swimming : along<=0 && swimming;
          if (arrived) break;
        }
        if (!arrived) {
          const auto p=previous.pose.position;
          bool swimming=false;
          double floor=0,gap=0;
          world.ReadSwimming(body,swimming);
          SampleTerrainHeight(definition->terrain,p.x,p.z,floor);
          std::vector<WheelState> feet;
          world.ReadWheels(body,feet);
          const auto bearing=std::count_if(feet.begin(),feet.end(),[](const WheelState& foot){return foot.bearing;});
          world.ChassisHullClearance(body,direction*8.,profile.chassis.slopeRadians,gap);
          std::cerr<<"retail-shore stalled profile="<<profile.profile<<" direction="<<direction<<" position="
                   <<p.x<<","<<p.y<<","<<p.z<<" terrain="<<floor<<" swimming="<<swimming
                   <<" bearing="<<bearing<<" clearance="<<gap<<'\n';
        }
        Require(arrived,"retail amphibian did not complete shore transition");
      }
      return ticks;
    };
    const auto ticks=exercise(); const auto expected=world.Capture();
    Require(world.Restore(saved),"retail shore restore failed");
    Require(exercise()==ticks && world.SamePhysicalState(expected),"retail shore replay differs");
    std::cout << "retail-amphibian PASS kind=" << int(kind) << " profile="<<profile.profile<<" ticks=" << ticks
              << " shore=both-directions restore=exact\n";
  }
}
