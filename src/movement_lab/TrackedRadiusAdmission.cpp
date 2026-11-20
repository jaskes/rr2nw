#include "BackendFixture.h"
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <string>

namespace {
using namespace rr2nw::admission;
constexpr float kMass=4000,kCenterY=2,kNeutralLength=.3f;
constexpr unsigned kTicks=80;
struct Rig {
  World world;
  JPH::BodyID body;
  JPH::Ref<JPH::VehicleConstraint> vehicle;
  JPH::TrackedVehicleController* control=nullptr;
  Rig(float rearRadius,float frontRadius) {
    const auto floor=world.Add(new JPH::BoxShape(JPH::Vec3(1000,1,1000)),JPH::RVec3(0,-1,0));
    body=world.Add(new JPH::BoxShape(JPH::Vec3(2.5f,.5f,4.5f)),JPH::RVec3(0,kCenterY,0),
        JPH::EMotionType::Dynamic,JPH::EMotionQuality::LinearCast,kMass);
    auto& bodies=world.physics.GetBodyInterface();
    bodies.SetFriction(floor,.8f); bodies.SetFriction(body,.8f);
    JPH::VehicleConstraintSettings settings;
    settings.mMaxPitchRollAngle=JPH::DegreesToRadians(80);
    auto* drive=new JPH::TrackedVehicleControllerSettings;
    settings.mController=drive;
    drive->mTransmission.mMode=JPH::ETransmissionMode::Manual;
    const float stiffness=kMass*9.81f/(4*.15f);
    for(unsigned axle=0;axle<2;++axle) for(unsigned side=0;side<2;++side) {
      auto* wheel=new JPH::WheelSettingsTV;
      wheel->mRadius=axle==0?rearRadius:frontRadius; wheel->mWidth=.5f;
      wheel->mPosition={side==0?1.5f:-1.5f,wheel->mRadius+kNeutralLength-kCenterY,axle==0?-3.0f:3.0f};
      wheel->mEnableSuspensionForcePoint=true;
      wheel->mSuspensionForcePoint=wheel->mPosition-JPH::Vec3(0,kNeutralLength,0);
      wheel->mSuspensionMinLength=.15f; wheel->mSuspensionMaxLength=.45f;
      wheel->mSuspensionSpring={JPH::ESpringMode::StiffnessAndDamping,stiffness,2*std::sqrt(stiffness*(kMass/4))};
      wheel->mLateralFriction=.5f;
      drive->mTracks[side].mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
      settings.mWheels.push_back(wheel);
    }
    for(auto& track:drive->mTracks) {
      track.mDrivenWheel=track.mWheels.back(); track.mDifferentialRatio=1;
      track.mMaxBrakeTorque=1000;
    }
    {
      JPH::BodyLockWrite lock(world.physics.GetBodyLockInterface(),body);
      Require(lock.Succeeded(),"tracked radius: body lock failed");
      lock.GetBody().GetMotionProperties()->SetLinearDamping(0);
      lock.GetBody().GetMotionProperties()->SetAngularDamping(0);
      vehicle=new JPH::VehicleConstraint(lock.GetBody(),settings);
    }
    vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterCastCylinder(kDynamic,0));
    world.physics.AddConstraint(vehicle); world.physics.AddStepListener(vehicle);
    control=static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
    control->GetTransmission().Set(0,0);
    control->SetDriverInput(0,1,1,0);
  }
  ~Rig(){world.physics.RemoveStepListener(vehicle);world.physics.RemoveConstraint(vehicle);}
};
struct Observation { double speed=0,energy=0,impulse=0,absoluteImpulse=0; };
Observation Read(const Rig& rig) {
  const auto* body=rig.vehicle->GetVehicleBody();
  const auto velocity=body->GetLinearVelocity();
  Observation value;
  value.speed=velocity.GetZ();
  value.energy=.5*kMass*velocity.LengthSq()+kMass*9.81*(body->GetPosition().GetY()-kCenterY);
  const auto* motion=body->GetMotionProperties();
  const auto principal=(body->GetRotation()*motion->GetInertiaRotation()).Conjugated()*body->GetAngularVelocity();
  const auto inverseInertia=motion->GetInverseInertiaDiagonal();
  for(unsigned axis=0;axis<3;++axis) value.energy+=.5*principal[axis]*principal[axis]/inverseInertia[axis];
  for(const auto& track:rig.control->GetTracks()) value.energy+=.5*track.mInertia*track.mAngularVelocity*track.mAngularVelocity;
  for(const auto* wheel:rig.vehicle->GetWheels()) {
    Require(wheel->HasContact(),"tracked radius: lost floor contact");
    const double compression=.45-wheel->GetSuspensionLength();
    value.energy+=.5*(kMass*9.81/(4*.15))*compression*compression;
    const auto impulse=wheel->GetLongitudinalLambda();
    value.impulse+=impulse; value.absoluteImpulse+=std::abs(impulse);
  }
  return value;
}
void Run(float rear,float front,float direction,bool brake,bool diagnostics) {
  Rig rig(rear,front);
  rig.world.Step(160);
  for(auto& track:rig.control->GetTracks()) {
    track.mAngularDamping=0;
    const auto radius=rig.vehicle->GetWheel(track.mDrivenWheel)->GetSettings()->mRadius;
    track.mAngularVelocity=brake?0:direction*6/radius;
  }
  for(auto* wheel:rig.vehicle->GetWheels()) static_cast<JPH::WheelTV*>(wheel)->CalculateAngularVelocity(*rig.vehicle);
  rig.world.physics.GetBodyInterface().SetLinearAndAngularVelocity(rig.body,JPH::Vec3(0,0,direction*6),JPH::Vec3::sZero());
  rig.control->SetDriverInput(0,1,1,brake?1.0f:0.0f);
  const auto initial=Read(rig);
  if(!brake) for(const auto* wheel:rig.vehicle->GetWheels())
    Require(std::abs(wheel->GetSettings()->mRadius*wheel->GetAngularVelocity()-direction*6)<1e-5,
        "tracked radius: initial rolling velocities disagree");
  auto last=initial;
  double impulse=0,absoluteImpulse=0,distance=0,maxEnergyDeviation=0;
  for(unsigned tick=0;tick<kTicks;++tick) {
    rig.world.Step();
    const auto next=Read(rig);
    impulse+=next.impulse; absoluteImpulse+=next.absoluteImpulse;
    distance+=(last.speed+next.speed)*.5*kStep;
    maxEnergyDeviation=(std::max)(maxEnergyDeviation,std::abs(next.energy-initial.energy));
    last=next;
  }
  if(diagnostics) std::cout<<"radii="<<rear<<','<<front<<" direction="<<direction<<" brake="<<brake
      <<" v="<<last.speed<<" impulse="<<impulse<<" absoluteImpulse="<<absoluteImpulse
      <<" energyChange="<<last.energy-initial.energy<<" maxEnergyDeviation="<<maxEnergyDeviation<<'\n';
  if(brake) {
    // The torque is specified at the driven (front) wheel. Both tracks brake.
    const double expectedImpulse=-direction*2*1000/front*(kTicks*kStep);
    Require(std::abs(impulse/expectedImpulse-1)<1e-6,"tracked radius: brake impulse violates driven-wheel torque");
    Require(std::abs(last.speed-(initial.speed+expectedImpulse/kMass))<.0001,
        "tracked radius: brake momentum differs from torque budget");
    const double expectedWork=-direction*2*1000/front*distance;
    // Float velocity integration and spring damping contribute small residuals.
    Require(std::abs(last.energy-initial.energy-expectedWork)<5,
        "tracked radius: brake energy differs from analytic work");
  } else {
    Require(std::abs(last.speed-initial.speed)<1e-5,"tracked radius: coast generated false drag");
    Require(absoluteImpulse<.03,"tracked radius: no-slip coast generated opposing impulses");
    Require(maxEnergyDeviation<.1,"tracked radius: no-slip coast changed mechanical energy");
  }
}
}
int main(int argc,char** argv) {
  try {
    const bool diagnostics=argc==2 && std::string(argv[1])=="--diagnostics";
    Require(argc==1 || diagnostics,"usage: tracked-radius-admission [--diagnostics]");
    Registration registration;
    std::cout<<std::setprecision(10);
    const float pairs[][2]={{.9f,.9f},{1.5f,1.5f},{.9f,1.5f},{1.5f,.9f}};
    for(const auto& pair:pairs) for(float direction:{-1.0f,1.0f}) for(bool brake:{false,true}) {
      try {Run(pair[0],pair[1],direction,brake,diagnostics);}
      catch(const std::exception& error) {
        std::cerr<<"radii="<<pair[0]<<','<<pair[1]<<" direction="<<direction<<" brake="<<brake<<' '<<error.what()<<'\n';
        return 1;
      }
    }
    std::cout<<"PASS tracked-radius admission cases=16 equal-and-mixed forward-reverse coast-brake\n";
    return 0;
  } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
