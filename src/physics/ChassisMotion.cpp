#include "ChassisMotion.h"
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
struct UnitsOnly final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer!=0; }
};
}
bool IsChassis(MotionKind kind) { return kind==MotionKind::Wheeled || kind==MotionKind::Tracked; }
JPH::Vec3 ChassisForcePoint(const ChassisProfile& p,JPH::Vec3Arg attachment) {
  return attachment-JPH::Vec3(0,float(p.suspensionMaximum-p.restCompression),0);
}
bool ValidChassis(const BodyDefinition& body) {
  const auto& p=body.chassis;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  if (body.shape!=ShapeKind::Box || p.axles.size()<2 || p.axles.size()>6 ||
      !within(p.wheelRadius,0.05,10) || !within(p.wheelWidth,0.02,5) ||
      !within(p.suspensionMinimum,0.01,10) || !within(p.suspensionMaximum,p.suspensionMinimum+0.02,12) ||
      !within(p.restCompression,0.01,p.suspensionMaximum-p.suspensionMinimum-0.01) ||
      !within(p.speed,0.1,100) || !within(p.reverseSpeed,0,100) || !within(p.acceleration,0.1,100) ||
      !within(p.brakeAcceleration,0.1,100) || !within(p.steeringRadians,0.01,1.2) ||
      !within(p.trackLateralFriction,0.01,4) || !within(p.pivotTurnRate,0.1,4)) return false;
  double sum=0;
  double previous=-1e9;
  for (const auto& axle : p.axles) {
    if (!within(axle.x,0.05,body.dimensions.x-p.wheelWidth*0.5) ||
        !within(axle.y,-body.dimensions.y,body.dimensions.y) ||
        !within(axle.z,-body.dimensions.z+p.wheelRadius,body.dimensions.z-p.wheelRadius) ||
        std::abs(axle.y-p.axles.front().y)>1e-6 || axle.z-previous<2*p.wheelRadius) return false;
    sum+=axle.z;
    previous=axle.z;
  }
  return std::abs(sum)<1e-6 && p.axles.front().y-p.suspensionMinimum-p.wheelRadius<-body.dimensions.y;
}
bool SameChassis(const ChassisProfile& a,const ChassisProfile& b) {
  if (a.wheelRadius!=b.wheelRadius || a.wheelWidth!=b.wheelWidth || a.suspensionMinimum!=b.suspensionMinimum ||
      a.suspensionMaximum!=b.suspensionMaximum || a.restCompression!=b.restCompression || a.speed!=b.speed ||
      a.reverseSpeed!=b.reverseSpeed || a.acceleration!=b.acceleration || a.brakeAcceleration!=b.brakeAcceleration ||
      a.steeringRadians!=b.steeringRadians || a.trackLateralFriction!=b.trackLateralFriction ||
      a.pivotTurnRate!=b.pivotTurnRate || a.axles.size()!=b.axles.size()) return false;
  for (std::size_t i=0; i<a.axles.size(); ++i)
    if (a.axles[i].x!=b.axles[i].x || a.axles[i].y!=b.axles[i].y || a.axles[i].z!=b.axles[i].z) return false;
  return true;
}

ChassisMotion::ChassisMotion(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition)
    : physics(world),profile(definition) {
  const auto& p=profile.chassis;
  const bool tracked=profile.motion==MotionKind::Tracked;
  const auto count=static_cast<unsigned>(p.axles.size()*2);
  JPH::VehicleConstraintSettings settings;
  settings.mUserData=profile.unit;
  settings.mMaxPitchRollAngle=JPH::DegreesToRadians(80);
  auto* tv=tracked ? new JPH::TrackedVehicleControllerSettings : nullptr;
  auto* wv=tracked ? nullptr : new JPH::WheeledVehicleControllerSettings;
  settings.mController=tracked ? static_cast<JPH::VehicleControllerSettings*>(tv) : wv;
  auto& engine=tracked ? tv->mEngine : wv->mEngine;
  // The tracked clutch limits track speed by engine RPM. Zero idle prevents
  // torque from restarting a fully stopped track after changing direction.
  engine.mMinRPM=100;
  engine.mMaxRPM=10000;
  engine.mMaxTorque=float(profile.mass*p.acceleration*p.wheelRadius);
  engine.mNormalizedTorque.Clear();
  engine.mNormalizedTorque.AddPoint(0,1); engine.mNormalizedTorque.AddPoint(1,1);
  auto& transmission=tracked ? tv->mTransmission : wv->mTransmission;
  transmission.mMode=JPH::ETransmissionMode::Manual;
  transmission.mGearRatios={1}; transmission.mReverseGearRatios={-1};
  transmission.mClutchStrength=float(profile.mass);
  const float stiffness=float(profile.mass*9.81/(count*p.restCompression));
  const float damping=2*std::sqrt(stiffness*float(profile.mass/count));
  double front=-1e9;
  for (const auto& axle : p.axles) front=(std::max)(front,axle.z);
  for (unsigned axle=0; axle<p.axles.size(); ++axle)
    for (unsigned side=0; side<2; ++side) {
      const auto position=p.axles[axle];
      JPH::WheelSettings* wheel=tracked ? static_cast<JPH::WheelSettings*>(new JPH::WheelSettingsTV) : new JPH::WheelSettingsWV;
      wheel->mPosition=JPH::Vec3(float((side==0 ? 1 : -1)*position.x),float(position.y),float(position.z));
      wheel->mEnableSuspensionForcePoint=true;
      wheel->mSuspensionForcePoint=ChassisForcePoint(p,wheel->mPosition);
      wheel->mRadius=float(p.wheelRadius); wheel->mWidth=float(p.wheelWidth);
      wheel->mSuspensionMinLength=float(p.suspensionMinimum); wheel->mSuspensionMaxLength=float(p.suspensionMaximum);
      wheel->mSuspensionSpring=JPH::SpringSettings(JPH::ESpringMode::StiffnessAndDamping,stiffness,damping);
      if (tracked) {
        // A skid-steered chassis must be able to slide sideways while turning.
        static_cast<JPH::WheelSettingsTV*>(wheel)->mLateralFriction=float(p.trackLateralFriction);
        tv->mTracks[side].mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
      }
      else {
        auto* tire=static_cast<JPH::WheelSettingsWV*>(wheel);
        tire->mMaxSteerAngle=position.z==front ? float(p.steeringRadians) : 0;
        tire->mMaxBrakeTorque=float(profile.mass*p.brakeAcceleration*p.wheelRadius/count);
      }
      settings.mWheels.push_back(wheel);
    }
  if (tracked) {
    for (auto& track : tv->mTracks) {
      track.mDrivenWheel=track.mWheels.back();
      track.mDifferentialRatio=1;
      track.mMaxBrakeTorque=float(profile.mass*p.brakeAcceleration*p.wheelRadius*0.5);
    }
  } else {
    wv->mDifferentials.resize(p.axles.size());
    for (unsigned axle=0; axle<p.axles.size(); ++axle) {
      auto& differential=wv->mDifferentials[axle];
      differential.mLeftWheel=int(axle*2); differential.mRightWheel=int(axle*2+1);
      differential.mDifferentialRatio=1;
      differential.mEngineTorqueRatio=1.0f/float(p.axles.size());
    }
  }
  {
    JPH::BodyLockWrite lock(physics.GetBodyLockInterface(),body);
    if (!lock.Succeeded()) throw std::runtime_error("chassis body unavailable");
    vehicle=new JPH::VehicleConstraint(lock.GetBody(),settings);
  }
  // One wheel volume for runtime suspension, initial fitting and occupancy.
  // A sphere probe misses the lowered tire edge when the chassis has camber.
  auto* tester=new JPH::VehicleCollisionTesterCastCylinder(1,0);
  tester->SetObjectLayerFilter(&support);
  vehicle->SetVehicleCollisionTester(tester);
  physics.AddConstraint(vehicle);
  try { physics.AddStepListener(vehicle); }
  catch (...) { physics.RemoveConstraint(vehicle); throw; }
}
ChassisMotion::~ChassisMotion() { physics.RemoveStepListener(vehicle); physics.RemoveConstraint(vehicle); }

void ChassisMotion::ReadWheels(std::vector<WheelState>& output,bool beforeFirstTick) const {
  output.clear();
  const auto* body=vehicle->GetVehicleBody();
  const auto transform=body->GetWorldTransform();
  for (unsigned index=0; index<vehicle->GetWheels().size(); ++index) {
    const auto* wheel=vehicle->GetWheel(index);
    float length=wheel->GetSuspensionLength();
    bool contact=wheel->HasContact();
    if (beforeFirstTick) {
      // The native constraint fills contacts at the first solver step. The
      // first render uses the same collision tester without advancing time.
      const auto* settings=wheel->GetSettings();
      JPH::Body* ground=nullptr;
      JPH::SubShapeID subshape;
      JPH::RVec3 position;
      JPH::Vec3 normal;
      contact=vehicle->GetVehicleCollisionTester()->Collide(physics,*vehicle,index,
          transform*settings->mPosition,transform.Multiply3x3(settings->mSuspensionDirection),
          body->GetID(),ground,subshape,position,normal,length);
    }
    output.push_back({wheel->GetRotationAngle(),wheel->GetAngularVelocity(),wheel->GetSteerAngle(),length,contact});
  }
}

bool ChassisMotion::OverlapsWheels(const JPH::Shape& shape,const JPH::RMat44& transform,bool beforeFirstTick) const {
  const auto* body=vehicle->GetVehicleBody();
  const auto bodyTransform=body->GetWorldTransform();
  const auto base=bodyTransform.GetTranslation();
  const auto scale=JPH::Vec3::sReplicate(1);
  // Dispatch uses float transforms. Subtract a shared nearby origin before
  // conversion, retaining world-coordinate precision on double-precision builds.
  auto relativeShape=transform.GetRotation();
  relativeShape.SetTranslation(JPH::Vec3(transform.GetTranslation()-base));
  const auto shapeBounds=shape.GetWorldSpaceBounds(relativeShape,scale);

  // Reject distant mechanisms before any suspension casts or cylinder tests.
  // Every possible wheel center is on its suspension segment; a sphere about
  // that segment bounds the cylinder for every steering and spin angle.
  JPH::AABox wheelRange;
  for (const auto* wheel:vehicle->GetWheels()) {
    const auto* settings=wheel->GetSettings();
    wheelRange.Encapsulate(settings->mPosition);
    wheelRange.Encapsulate(settings->mPosition+settings->mSuspensionDirection*settings->mSuspensionMaxLength);
  }
  const auto& p=profile.chassis;
  wheelRange.ExpandBy(JPH::Vec3::sReplicate(float(std::hypot(p.wheelRadius,p.wheelWidth*0.5))));
  if (!shapeBounds.Overlaps(wheelRange.Transformed(bodyTransform.GetRotation()))) return false;

  std::vector<WheelState> initial;
  if (beforeFirstTick) ReadWheels(initial,true);
  const JPH::CylinderShape cylinder(float(p.wheelWidth*0.5),float(p.wheelRadius),0);
  for (unsigned index=0; index<vehicle->GetWheels().size(); ++index) {
    // Jolt's native transform includes chassis tilt, wheel steering and spin.
    // The cylinder's Y axis is the wheel axle, matching Jolt's vehicle samples.
    auto wheelTransform=vehicle->GetWheelWorldTransform(index,JPH::Vec3::sAxisY(),JPH::Vec3::sAxisX());
    if (beforeFirstTick) {
      const auto* settings=vehicle->GetWheel(index)->GetSettings();
      wheelTransform.SetTranslation(bodyTransform*(settings->mPosition+
          settings->mSuspensionDirection*float(initial[index].suspensionLength)));
    }
    auto relativeWheel=wheelTransform.GetRotation();
    relativeWheel.SetTranslation(JPH::Vec3(wheelTransform.GetTranslation()-base));
    if (!shapeBounds.Overlaps(cylinder.GetWorldSpaceBounds(relativeWheel,scale))) continue;
    JPH::ClosestHitCollisionCollector<JPH::CollideShapeCollector> hit;
    JPH::CollisionDispatch::sCollideShapeVsShape(&shape,&cylinder,scale,scale,
        relativeShape,relativeWheel,{},{},{},hit);
    if (hit.HadHit() && hit.mHit.mPenetrationDepth>0.0005f) return true;
  }
  return false;
}

double ChassisMotion::ClearSpeed(double requested) const {
  if (requested==0) return 0;
  const auto& p=profile.chassis;
  const auto* body=vehicle->GetVehicleBody();
  const auto forward=body->GetRotation()*JPH::Vec3::sAxisZ();
  const float sign=requested<0 ? -1.0f : 1.0f;
  const float velocity=(std::max)(0.0f,body->GetLinearVelocity().Dot(forward)*sign);
  const float deceleration=(std::max)(0.5f,(std::min)(float(p.brakeAcceleration),7.0f)-std::abs(physics.GetGravity().Dot(forward)));
  // Both neighbours may be approaching. Reserve two stopping distances.
  const float distance=velocity*velocity/deceleration+0.4f;
  const auto direction=forward*(sign*distance);
  const float bottom=float(p.axles.front().y-p.suspensionMaximum-p.wheelRadius);
  const float halfHeight=(float(profile.dimensions.y)-bottom)*0.5f;
  // Include the suspension/wheels in the neighbour envelope, not only the hull.
  JPH::BoxShape envelope(JPH::Vec3(float(profile.dimensions.x),halfHeight,float(profile.dimensions.z)),0.001f);
  auto transform=body->GetWorldTransform();
  transform.SetTranslation(transform*JPH::Vec3(0,float(profile.dimensions.y)-halfHeight,0));
  JPH::RShapeCast cast(&envelope,JPH::Vec3::sReplicate(1),transform,direction);
  JPH::ShapeCastSettings settings;
  settings.mExtraConvexRadius=0.05f;
  settings.mReturnDeepestPoint=true;
  JPH::AllHitCollisionCollector<JPH::CastShapeCollector> hits;
  JPH::IgnoreSingleBodyFilter self(body->GetID());
  physics.GetNarrowPhaseQuery().CastShape(cast,settings,body->GetPosition(),hits,{},UnitsOnly{},self);
  for (const auto& hit : hits.mHits) {
    // A contact behind us must not prevent backing away.
    if (hit.mFraction==0 && hit.mPenetrationAxis.Dot(direction)<=0) continue;
    return 0;
  }
  return requested;
}

bool ChassisMotion::PivotClear() const {
  const auto* body=vehicle->GetVehicleBody();
  const auto& p=profile.chassis;
  const float bottom=float(p.axles.front().y-p.suspensionMaximum-p.wheelRadius);
  const float halfHeight=(float(profile.dimensions.y)-bottom)*0.5f;
  // Conservative full-turn envelope: a close neighbour requires moving away
  // before pivoting. Static obstacles remain physical contacts, not supports.
  JPH::CylinderShape envelope(halfHeight,float(std::hypot(profile.dimensions.x,profile.dimensions.z)+0.05),0.001f);
  auto transform=body->GetWorldTransform();
  transform.SetTranslation(transform*JPH::Vec3(0,float(profile.dimensions.y)-halfHeight,0));
  JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hits;
  JPH::IgnoreSingleBodyFilter self(body->GetID());
  physics.GetNarrowPhaseQuery().CollideShape(&envelope,JPH::Vec3::sReplicate(1),transform,{},body->GetPosition(),hits,{},UnitsOnly{},self);
  return !hits.HadHit();
}

void ChassisMotion::PrepareStep(bool groundDrive) {
  const auto& p=profile.chassis;
  const auto* body=vehicle->GetVehicleBody();
  const float velocity=body->GetLinearVelocity().Dot(body->GetRotation()*JPH::Vec3::sAxisZ());
  const bool tracked=profile.motion==MotionKind::Tracked;
  if (!groundDrive) {
    if (tracked) {
      auto* controller=static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
      controller->GetTransmission().Set(0,0);
      controller->SetDriverInput(0,1,1,0);
    } else {
      auto* controller=static_cast<JPH::WheeledVehicleController*>(vehicle->GetController());
      controller->GetTransmission().Set(0,0);
      controller->SetDriverInput(0,0,0,0);
    }
    return;
  }
  const bool pivot=tracked && speed==0 && std::abs(steering)>0.001 && PivotClear();
  const auto target=ClearSpeed(speed);
  const float sign=speed<0 ? -1.0f : 1.0f;
  const float yawRate=body->GetAngularVelocity().Dot(body->GetRotation()*JPH::Vec3::sAxisY());
  const bool pivotLimit=pivot && yawRate*(steering<0 ? -1 : 1)>=std::abs(steering)*p.pivotTurnRate;
  float throttle=pivot ? 1.0f : std::clamp((float(target)-velocity)*sign/float(p.acceleration)*4,0.0f,1.0f);
  const float excess=velocity*sign-float(std::abs(target));
  const float brake=(!pivot && target==0) || velocity*sign<-0.1f || pivotLimit ? 1.0f :
      pivot ? 0.0f : std::clamp(excess*4/float(p.brakeAcceleration),0.0f,1.0f);
  if (brake>0) throttle=0;
  if (tracked) {
    auto* controller=static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
    controller->GetTransmission().Set(speed<0 ? -1 : 1,1);
    const float divisor=1+float(std::abs(steering))*0.8f;
    float left=(1-float(steering)*0.8f)/divisor,right=(1+float(steering)*0.8f)/divisor;
    if (pivot) { left=steering>0 ? -1.0f : 1.0f; right=-left; }
    controller->SetDriverInput(throttle*sign,left,right,brake);
  } else {
    auto* controller=static_cast<JPH::WheeledVehicleController*>(vehicle->GetController());
    controller->GetTransmission().Set(speed<0 ? -1 : 1,1);
    // Public positive steering is positive world yaw (local +Z toward +X).
    controller->SetDriverInput(throttle*sign,-float(steering),brake,0);
  }
}
}
