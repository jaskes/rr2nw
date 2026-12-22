#include "ChassisMotion.h"
#include "VehicleHull.h"
#include "ChassisShape.h"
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
#include <limits>
#include <stdexcept>

namespace rr2nw::physics {
namespace {
// Jolt records all three contact vectors even before the first hit.
// An unsupported station has no contact frame yet. Give it a defined
// initial state so two identical worlds also have identical save data.
template<class Wheel>
class ContactWheel : public Wheel {
 public:
  template<class Settings>
  explicit ContactWheel(const Settings& settings):Wheel(settings) {
    this->mContactPosition=JPH::RVec3::sZero();
    this->mContactNormal=this->mContactLateral=JPH::Vec3::sZero();
  }
};
// The driver's angle is for the centre of the steering axle. All
// contact patches must roll about the same point on the fixed axle.
// Jolt normally gives both tyres the same angle, which widens the turn.
class SteeringController final : public JPH::WheeledVehicleController {
 public:
  SteeringController(const JPH::WheeledVehicleControllerSettings& settings,JPH::VehicleConstraint& car,const ChassisProfile& p)
      : WheeledVehicleController(settings,car),base_(p.SteeringWheelbase()),
        fixed_(float(p.axles[p.trailingSupportAxles].attachment.z)),angle_(p.SteeringLimit()),
        minimumUp_(float(std::cos(p.slopeRadians))),freeFall_(p.gravity*PhysicsWorld::TickSeconds) {}
  JPH::Wheel* ConstructWheel(const JPH::WheelSettings& wheel) const override {
    return new ContactWheel<JPH::WheelWV>(static_cast<const JPH::WheelSettingsWV&>(wheel));
  }
  void PreCollide(float dt,JPH::PhysicsSystem& system) override {
    WheeledVehicleController::PreCollide(dt,system);
    if (GetRightInput()) ApplySteering();
  }
  bool Holding() const { return holding_; }
  bool StaticGrip(const JPH::Wheel& wheel) const {
    const auto n=wheel.GetContactNormal();
    const float up=n.GetY();
    if (GetBrakeInput()!=1 || up<minimumUp_ || up>=1) return false;
    // Cover the tangential speed gravity can add in one unopposed tick.
    const auto v=GetConstraint().GetVehicleBody()->GetPointVelocity(wheel.GetContactPosition())-wheel.GetContactPointVelocity();
    return (v-v.Dot(n)*n).LengthSq()<freeFall_*freeFall_*(1-up*up);
  }
  void PostCollide(float dt,JPH::PhysicsSystem& system) override {
    WheeledVehicleController::PostCollide(dt,system);
    // Only after the drivetrain has paid the torque needed to stop each wheel
    // do we know whether the remaining brake impulse can hold the chassis.
    const auto& wheels=GetConstraint().GetWheels();
    holding_=GetBrakeInput()==1 && std::all_of(wheels.begin(),wheels.end(),[this](const JPH::Wheel* w) {
      return !w->HasContact() || (static_cast<const JPH::WheelWV*>(w)->mBrakeImpulse>0 && StaticGrip(*w));
    });
  }
  bool SolveLongitudinalAndLateralConstraints(float dt) override {
    if (!holding_) return WheeledVehicleController::SolveLongitudinalAndLateralConstraints(dt);
    // Near zero the slip can change sign between solver iterations. A
    // one-sided brake then drops its accumulated reaction on alternate
    // iterations. A locked tyre can resist either sign within the same budget.
    bool impulse=false;
    const auto& wheels=GetConstraint().GetWheels();
    for (unsigned i=0;i<wheels.size();++i) {
      auto& w=static_cast<JPH::WheelWV&>(*wheels[i]);
      if (!w.HasContact()) continue;
      float longitudinal,lateral;
      GetTireMaxImpulseCallback()(i,longitudinal,lateral,w.GetSuspensionLambda(),
          w.mCombinedLongitudinalFriction,w.mCombinedLateralFriction,w.mLongitudinalSlip,w.mLateralSlip,dt);
      const float limit=std::min(longitudinal,w.mBrakeImpulse);
      impulse|=w.SolveLongitudinalConstraintPart(GetConstraint(),-limit,limit);
      impulse|=w.SolveLateralConstraintPart(GetConstraint(),-lateral,lateral);
    }
    return impulse;
  }
  void ApplySteering() {
    // Ackermann geometry in the local XZ plane, valid in both gears.
    // A wheel at (x,z) travels tangent to (x - 1/k, z - fixedZ).
    const double bend=std::tan(-GetRightInput()*angle_)/base_;
    for (auto* w:GetConstraint().GetWheels()) {
      const auto p=w->GetSettings()->mPosition;
      w->SetSteerAngle(float(std::atan2((p.GetZ()-fixed_)*bend,1-p.GetX()*bend)));
    }
  }
 private:
  const double base_,fixed_,angle_;
  const float minimumUp_;
  const double freeFall_;
  bool holding_=false;
};
class WheelConstraint final : public JPH::VehicleConstraint {
 public:
  using VehicleConstraint::VehicleConstraint;
  void WarmStartVelocityConstraint(float ratio) override {
    VehicleConstraint::WarmStartVelocityConstraint(ratio);
    if (!static_cast<const SteeringController*>(GetController())->Holding()) return;
    // Jolt discards drive impulses but retains lateral impulses. On a bank
    // this can leave opposing reactions at different axle heights. Start
    // both axes from the vertical load supported by each locked tyre.
    // Normal solver iterations can still redistribute or release the load.
    for (auto* wheel:GetWheels()) {
      auto& w=static_cast<JPH::WheelWV&>(*wheel);
      if (!w.HasContact()) continue;
      const float load=w.GetSuspensionLambda();
      if (load<=0) continue;
      const float vertical=load/w.GetContactNormal().GetY();
      const float forwardLimit=std::min(w.mBrakeImpulse,w.mCombinedLongitudinalFriction*load);
      const float sideLimit=w.mCombinedLateralFriction*load;
      const float forward=std::clamp(vertical*w.GetContactLongitudinal().GetY(),-forwardLimit,forwardLimit);
      const float side=std::clamp(vertical*w.GetContactLateral().GetY(),-sideLimit,sideLimit);
      w.SolveLongitudinalConstraintPart(*this,forward,forward);
      w.SolveLateralConstraintPart(*this,side,side);
    }
  }
};
class SteeringSettings final : public JPH::WheeledVehicleControllerSettings {
 public:
  explicit SteeringSettings(const ChassisProfile& p):chassis_(p) {}
  JPH::VehicleController* ConstructController(JPH::VehicleConstraint& car) const override {
    return new SteeringController(*this,car,chassis_);
  }
 private:
  const ChassisProfile& chassis_;
};
// A rigid belt carries load at every roller. Treating each roller as
// a fixed tyre also constrains yaw at both ends of the belt. During a
// commanded skid, apply each lateral reaction at the belt midpoint in Z.
// Leave suspension, longitudinal drive and friction limits at each roller.
class TrackStation final : public ContactWheel<JPH::WheelTV> {
 public:
  using ContactWheel<JPH::WheelTV>::ContactWheel;
  void CenterLateralForce(JPH::Body& chassis) {
    if (!mContactBody || !mContactBody->IsStatic()) return;
    auto arm=GetSettings()->mSuspensionForcePoint;
    if (arm.GetZ()==0) return;
    arm.SetZ(0);
    const auto point=chassis.GetWorldTransform()*arm;
    mLateralPart.CalculateConstraintProperties(chassis,JPH::Vec3(point-chassis.GetCenterOfMassPosition()),
        *mContactBody,JPH::Vec3(point-mContactBody->GetCenterOfMassPosition()),-mContactLateral);
  }
};
class TrackController final : public JPH::TrackedVehicleController {
 public:
  using TrackedVehicleController::TrackedVehicleController;
  JPH::Wheel* ConstructWheel(const JPH::WheelSettings& wheel) const override {
    return new TrackStation(static_cast<const JPH::WheelSettingsTV&>(wheel));
  }
  void PostCollide(float dt,JPH::PhysicsSystem& system) override {
    TrackedVehicleController::PostCollide(dt,system);
    const auto& wheels=GetConstraint().GetWheels();
    // Jolt assigns a brake budget per roller after stopping each belt.
    // With both belts locked, an individual contact can reverse slip
    // between iterations, especially when it presses against a ledge.
    holding_=GetBrakeInput()==1 && std::all_of(wheels.begin(),wheels.end(),[](const JPH::Wheel* w) {
      return !w->HasContact() || static_cast<const JPH::WheelTV*>(w)->mBrakeImpulse>0;
    });
  }
  bool SolveLongitudinalAndLateralConstraints(float dt) override {
    if (!holding_) return TrackedVehicleController::SolveLongitudinalAndLateralConstraints(dt);
    bool impulse=false;
    for (auto* wheel:GetConstraint().GetWheels()) if (wheel->HasContact()) {
      auto& w=static_cast<JPH::WheelTV&>(*wheel);
      const float limit=std::min(w.mBrakeImpulse,w.GetSuspensionLambda()*w.mCombinedLongitudinalFriction);
      const float lateral=w.GetSuspensionLambda()*w.mCombinedLateralFriction;
      impulse|=w.SolveLongitudinalConstraintPart(GetConstraint(),-limit,limit);
      impulse|=w.SolveLateralConstraintPart(GetConstraint(),-lateral,lateral);
    }
    return impulse;
  }
 private:
  bool holding_=false;
};
class TrackSettings final : public JPH::TrackedVehicleControllerSettings {
 public:
  JPH::VehicleController* ConstructController(JPH::VehicleConstraint& vehicle) const override {
    return new TrackController(*this,vehicle);
  }
};
class TrackConstraint final : public JPH::VehicleConstraint {
 public:
  TrackConstraint(JPH::Body& body,const JPH::VehicleConstraintSettings& settings)
      :VehicleConstraint(body,settings) {
    // With counter-rotating belts the drive already has a long lever
    // on a wide base. Keep the full stabilising moment in that stance.
    wide_=std::all_of(GetWheels().begin(),GetWheels().end(),[](const JPH::Wheel* wheel) {
      const auto arm=wheel->GetSettings()->mSuspensionForcePoint;
      return std::abs(arm.GetX())>=std::abs(arm.GetZ());
    });
    // Jolt permits velocity reads in the step listener. Constraint setup
    // can run alongside force integration and may only read body poses.
    SetPostStepCallback([this](auto&,const auto&) {
      const auto& hull=*GetVehicleBody();
      yawRate_=hull.GetAngularVelocity().Dot(hull.GetRotation()*JPH::Vec3::sAxisY());
    });
  }
  void SetupVelocityConstraint(float seconds) override {
    VehicleConstraint::SetupVelocityConstraint(seconds);
    const auto* drive=static_cast<const TrackController*>(GetController());
    const float turn=(drive->GetRightRatio()-drive->GetLeftRatio())*drive->GetTransmission().GetCurrentRatio();
    if (turn==0 || (wide_ && drive->GetLeftRatio()*drive->GetRightRatio()<0)) return;
    auto& hull=*GetVehicleBody();
    // Keep the native resisting moment if a side slope or impact turns
    // the hull against the requested differential, including in reverse.
    if (turn*yawRate_<0) return;
    for (auto* wheel:GetWheels()) static_cast<TrackStation*>(wheel)->CenterLateralForce(hull);
  }
 private:
  float yawRate_=0;
  bool wide_;
};
struct UnitsOnly final : JPH::ObjectLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer!=0; }
};
class WheelCylinderTester final : public JPH::VehicleCollisionTesterCastCylinder {
public:
  explicit WheelCylinderTester(const BodyDefinition& body):VehicleCollisionTesterCastCylinder(1,0) {
    const auto& p=body.chassis;
    if (body.motion==MotionKind::Wheeled) tyreMinimumUp_=std::cos(p.slopeRadians);
    if (p.uprightOnFeet) {
      footMinimumUp_=float(std::cos(p.slopeRadians));
      footDrive_=float(p.PadDriveAcceleration()/p.gravity);
    }
  }
  bool Collide(JPH::PhysicsSystem& world,const JPH::VehicleConstraint& vehicle,JPH::uint wheel,
      JPH::RVec3Arg origin,JPH::Vec3Arg direction,const JPH::BodyID& owner,JPH::Body*& surface,
      JPH::SubShapeID& face,JPH::RVec3& point,JPH::Vec3& normal,float& distance) const override {
    // Test the nearest hit only. On rejection the leg stays free.
    // Recasting could place a foot below the obstruction. The rigid
    // hull still collides with the wall.
    JPH::Body* hit=nullptr;
    JPH::SubShapeID part;
    JPH::RVec3 at;
    JPH::Vec3 axis;
    float length;
    if (!VehicleCollisionTesterCastCylinder::Collide(world,vehicle,wheel,origin,direction,owner,hit,part,at,axis,length))
      return false;
    axis=ChassisContactNormal(*hit,part,at,direction,length,axis);
    // During powered rolling, keep the cast response at bumps. A locked
    // tyre needs the same inclined support plane as the parking fit.
    if (length>0 && axis.GetY()>0 && tyreMinimumUp_>0 && hit->GetObjectLayer()==0 &&
        (axis.GetY()<tyreMinimumUp_ || static_cast<const SteeringController*>(vehicle.GetController())->GetBrakeInput()==1)) {
      const auto n=hit->GetWorldSpaceSurfaceNormal(part,at);
      const auto center=origin+direction*length;
      if (at.GetY()<=center.GetY() && NeedsTyreFaceTest(axis,n,direction,tyreMinimumUp_)) {
        const auto axle=vehicle.GetWheelWorldTransform(wheel,JPH::Vec3::sAxisY(),JPH::Vec3::sAxisX()).GetAxisY();
        const auto* tyre=vehicle.GetWheel(wheel)->GetSettings();
        if (TyreFaceHeight(*hit,part,n,center,axle,tyre->mRadius,.5f*tyre->mWidth)) axis=n;
      }
    }
    if (footMinimumUp_ && axis.GetY()<*footMinimumUp_) {
      // A passive foot must have enough grip to support the upright body
      // while accelerating uphill. Check the worst horizontal direction
      // since the walker can change its stride without turning the hull.
      const auto* pad=static_cast<const JPH::WheelTV*>(vehicle.GetWheels()[wheel])->GetSettings();
      const float frictionSquared=pad->mLongitudinalFriction*hit->GetFriction();
      const float up=axis.GetY();
      const float projection=up-footDrive_*std::sqrt(std::max(0.f,1-up*up));
      if (projection<=0 || projection*projection*(1+frictionSquared)<1+footDrive_*footDrive_) return false;
    }
    surface=hit;
    face=part;
    point=at;
    normal=axis;
    distance=length;
    return true;
  }
private:
  double tyreMinimumUp_=0;
  std::optional<float> footMinimumUp_;
  float footDrive_=0;
};

// Fraction of gravity along the drive axis, after removing the road's
// normal reaction. Only count descent shared by the chassis and all loaded
// tyres. A single tyre on a bevel cannot establish a downhill lane.
float DownhillComponent(const JPH::VehicleConstraint& vehicle,JPH::Vec3Arg direction) {
  float descent=-direction.GetY();
  bool loaded=false;
  for (const auto* wheel:vehicle.GetWheels()) {
    if (!wheel->HasContact() || wheel->GetSuspensionLambda()<=0) continue;
    const auto n=wheel->GetContactNormal();
    // A flat contact can still have noisy X/Z components from the cast.
    if (n.GetY()>=1.f || n.GetY()<=0.f) return 0;
    descent=std::min(descent,direction.Dot(n)*n.GetY()-direction.GetY());
    if (descent<=0) return 0;
    loaded=true;
  }
  return loaded ? descent : 0;
}
}
JPH::Vec3 ChassisContactNormal(const JPH::Body& surface,const JPH::SubShapeID& face,JPH::RVec3Arg point,
    JPH::Vec3Arg direction,float distance,JPH::Vec3Arg normal) {
  // At a positive time of impact a first contact opposes the cast. On thin
  // road triangles GJK occasionally returns the opposite separation axis.
  // Use the struck face only when it independently confirms the entering side.
  if (distance>0 && NeedsContactFaceCheck(normal,direction)) {
    const auto geometric=surface.GetWorldSpaceSurfaceNormal(face,point);
    if (geometric.Dot(direction)<0) {
      if (normal.Dot(direction)>0 && geometric.Dot(normal)<0) return geometric;
      // The two cast precisions can straddle zero on a vertical face.
      // Correct roundoff only when the unit axes agree, never at a bevel.
      if (SideContact(geometric) && normal.IsClose(geometric,std::numeric_limits<float>::epsilon()))
        return geometric;
    }
  }
  return normal;
}
std::optional<double> TyreFaceHeight(const JPH::Body& road,const JPH::SubShapeID& face,JPH::Vec3Arg normal,
    JPH::RVec3Arg center,JPH::Vec3Arg axle,float radius,float halfWidth) {
  // A cylinder cast can return a slightly oblique separation axis on a
  // flat triangle. Its support point must prove actual contact on the face.
  JPH::Shape::SupportingFace triangle;
  road.GetTransformedShape().GetSupportingFace(face,-normal,center,triangle);
  if (triangle.size()!=3) return {};
  const auto slope=axle.Dot(normal);
  const auto radial=normal-axle*slope;
  if (radial.LengthSq()<1.e-10f) return {};
  const auto point=-radial.Normalized()*radius-axle*std::copysign(halfWidth,slope);
  if (point.GetY()>=0 || std::abs(normal.Dot(point-triangle[0]))>PhysicsWorld::ContactSkin) return {};
  for (unsigned i=0;i<3;++i) {
    const auto edge=triangle[(i+1)%3]-triangle[i];
    if (normal.Dot(edge.Cross(point-triangle[i]))<=PhysicsWorld::ContactSkin*edge.Length()) return {};
  }
  return center.GetY()+point.GetY();
}
std::optional<float> ChassisTippingAngle(const ChassisProfile& p) {
  if (p.articulatedPads || p.stanceLeanRadians) return {};
  // On level ground the vertical through the mass centre reaches the
  // nearest footprint edge at atan(edge distance / mass-centre height).
  std::vector<Point3> supports,polygon;
  supports.reserve(2*p.axles.size());
  double height=0;
  for (const auto& axle:p.axles) {
    height=std::max(height,p.suspensionMaximum+axle.radius-axle.attachment.y);
    for (unsigned i=0;i<axle.WheelCount();++i)
      supports.push_back({axle.WheelX(i==0),0,axle.attachment.z});
  }
  if (height<=0 || !SupportsProjectedCenter(supports,polygon)) return {};
  double edge=std::numeric_limits<double>::infinity();
  for (size_t i=0;i<polygon.size();++i) {
    const auto a=polygon[i],b=polygon[(i+1)%polygon.size()];
    edge=std::min(edge,(a.x*b.z-a.z*b.x)/std::hypot(b.x-a.x,b.z-a.z));
  }
  return float(std::atan2(edge,height));
}
float SupportedTiltLimit(float tippingAngle,JPH::Vec3Arg normal,JPH::Vec3Arg lean) {
  // Only the grade in the direction of lean can raise the tipping limit.
  const auto grade=std::atan2(std::max(0.f,normal.Dot(lean)),normal.GetY());
  return std::min(MaximumChassisTilt,std::max(grade,tippingAngle));
}
bool IsChassis(MotionKind kind) { return kind==MotionKind::Wheeled || kind==MotionKind::Tracked; }
bool HasPairedLegSprings(const ChassisProfile& p) {
  return (p.uprightOnFeet || p.stanceLeanRadians) && p.axles.size()==2 &&
      !p.axles.front().single && !p.axles.back().single &&
      p.axles.front().attachment.y==p.axles.back().attachment.y;
}

JPH::Vec3 ChassisForcePoint(const ChassisProfile& p,JPH::Vec3Arg attachment) {
  return attachment-JPH::Vec3(0,float(p.suspensionMaximum-p.restCompression),0);
}
JPH::AABox ChassisEnvelope(const BodyDefinition& body) {
  const auto& p=body.chassis;
  const JPH::Vec3 hull(float(body.dimensions.x),float(body.dimensions.y),float(body.dimensions.z));
  JPH::AABox bounds=body.vehicleHull ? body.vehicleHull->shape->GetLocalBounds() : JPH::AABox(-hull,hull);
  for (std::size_t i=0;i<p.axles.size();++i)
    for (unsigned j=0;j<p.axles[i].WheelCount();++j) bounds.Encapsulate(ChassisWheelEnvelope(body,i,j!=0));
  return bounds;
}
bool ValidChassis(const BodyDefinition& body) {
  const auto& p=body.chassis;
  const auto within=[](double x,double low,double high) { return std::isfinite(x) && x>=low && x<=high; };
  if (p.stanceLeanRadians && (body.motion!=MotionKind::Tracked || !within(*p.stanceLeanRadians,0,1.4))) return false;
  if (!within(p.boostFactor,1,10)) return false;
  if (p.canDriveSubmerged && body.swim.enabled) return false;
  if (p.articulatedPads && body.motion!=MotionKind::Tracked) return false;
  if (p.holdStraightHeading && body.motion!=MotionKind::Tracked) return false;
  if (p.uprightOnFeet && (!p.articulatedPads || p.stanceLeanRadians)) return false;
  if (p.strafeSpeed && (!p.articulatedPads || !within(*p.strafeSpeed,0.1,100))) return false;
  if ((body.shape!=ShapeKind::Box && body.shape!=ShapeKind::VehicleHull) || p.axles.size()<2 || p.axles.size()>6 ||
      p.trailingSupportAxles>p.axles.size()-2 || (p.trailingSupportAxles && body.motion!=MotionKind::Wheeled) ||
      !(p.SteeringWheelbase()>0) ||
      !within(p.suspensionMinimum,0.01,10) || !within(p.suspensionMaximum,p.suspensionMinimum+0.02,12) ||
      !within(p.restCompression,0.01,p.suspensionMaximum-p.suspensionMinimum-0.01) ||
      !within(p.speed,0.1,100) || !within(p.reverseSpeed,0,100) || !within(p.acceleration,0.1,200) ||
      !within(p.gravity,0.1,100) || !within(p.brakeAcceleration,0.1,200) || !within(p.steeringRadians,0.01,1.2) ||
      !within(p.trackLateralFriction,0.01,4) || !within(p.pivotTurnRate,0.1,10) ||
      !within(p.slopeRadians,0,1.4)) return false;
  double previousBack=-1e9;
  for (std::size_t i=0;i<p.axles.size();++i) {
    const auto& axle=p.axles[i];
    const auto point=axle.attachment;
    if (!within(axle.radius,0.05,10) || !within(axle.width,0.02,5) ||
        !within(point.x,axle.single ? -100 : 0.05,100) || !within(point.y,-100,100) || !within(point.z,-100,100) ||
        (axle.single && body.motion!=MotionKind::Wheeled)) return false;
    const auto extent=ChassisWheelSweptExtent(body,i);
    // Disjoint complete steering footprints guarantee no wheel overlap for
    // any suspension lengths. This is intentionally conservative geometry.
    if ((!axle.single && point.x<extent.x) || point.z-extent.z<previousBack) return false;
    previousBack=point.z+extent.z;
  }
  return true;
}
bool SameChassis(const ChassisProfile& a,const ChassisProfile& b) {
  if (a.suspensionMinimum!=b.suspensionMinimum ||
      a.suspensionMaximum!=b.suspensionMaximum || a.restCompression!=b.restCompression || a.speed!=b.speed ||
      a.reverseSpeed!=b.reverseSpeed || a.acceleration!=b.acceleration || a.brakeAcceleration!=b.brakeAcceleration ||
      a.boostFactor!=b.boostFactor ||
      a.gravity!=b.gravity || a.steeringRadians!=b.steeringRadians || a.trackLateralFriction!=b.trackLateralFriction ||
      a.pivotTurnRate!=b.pivotTurnRate || a.slopeRadians!=b.slopeRadians || a.holdStraightHeading!=b.holdStraightHeading ||
      a.canDriveSubmerged!=b.canDriveSubmerged || a.stanceLeanRadians!=b.stanceLeanRadians ||
      a.articulatedPads!=b.articulatedPads || a.uprightOnFeet!=b.uprightOnFeet ||
      a.strafeSpeed!=b.strafeSpeed || a.trailingSupportAxles!=b.trailingSupportAxles || a.axles.size()!=b.axles.size()) return false;
  for (std::size_t i=0; i<a.axles.size(); ++i) {
    const auto& aa=a.axles[i]; const auto& ba=b.axles[i];
    if (aa.single!=ba.single || aa.attachment.x!=ba.attachment.x || aa.attachment.y!=ba.attachment.y ||
        aa.attachment.z!=ba.attachment.z || aa.radius!=ba.radius || aa.width!=ba.width) return false;
  }
  return true;
}

ChassisMotion::ChassisMotion(JPH::PhysicsSystem& world,JPH::BodyID body,const BodyDefinition& definition,
    const JPH::Shape* hull)
    : hull_(hull),physics(world),profile(definition) {
  const auto& p=profile.chassis;
  const bool tracked=profile.motion==MotionKind::Tracked;
  unsigned count=0,drivenWheels=0;
  for (std::size_t i=0;i<p.axles.size();++i) {
    count+=p.axles[i].WheelCount();
    if (i>=p.trailingSupportAxles) drivenWheels+=p.axles[i].WheelCount();
  }
  const double referenceRadius=p.axles.back().radius;
  tippingAngle_=ChassisTippingAngle(p);
  const double wheelMass=.1*profile.mass/drivenWheels;
  JPH::VehicleConstraintSettings settings;
  settings.mUserData=profile.unit;
  settings.mMaxPitchRollAngle=MaximumChassisTilt;
  const bool belts=tracked && !p.articulatedPads;
  auto* tv=tracked ? new TrackSettings : nullptr;
  auto* wv=tracked ? nullptr : new SteeringSettings(p);
  settings.mController=tracked ? static_cast<JPH::VehicleControllerSettings*>(tv) : wv;
  auto& engine=tracked ? tv->mEngine : wv->mEngine;
  // Wheel gearing below converts tyre surface speed to the speed of the
  // reference wheel. In this direct drive the engine uses the same units.
  engine.mMinRPM=tracked ? 100.f : 0.f;
  constexpr double overrun=.25;
  const double ratedOmega=std::max(p.speed,p.reverseSpeed)/referenceRadius;
  engine.mMaxRPM=tracked ? 10000.f : float((1+overrun)*ratedOmega*JPH::VehicleEngine::cAngularVelocityToRPM);
  engine.mMaxTorque=float(profile.mass*p.acceleration*referenceRadius);
  ratedTorque_=engine.mMaxTorque;
  ratedRPM_=engine.mMaxRPM;
  engine.mNormalizedTorque.Clear();
  engine.mNormalizedTorque.AddPoint(0,1);
  if (!tracked) engine.mNormalizedTorque.AddPoint(float(1/(1+overrun)),1);
  engine.mNormalizedTorque.AddPoint(1,tracked ? 1.f : 0.f);
  auto& transmission=tracked ? tv->mTransmission : wv->mTransmission;
  transmission.mMode=JPH::ETransmissionMode::Manual;
  transmission.mGearRatios={1}; transmission.mReverseGearRatios={-1};
  transmission.mClutchStrength=float(profile.mass);
  if (!tracked) {
    // Jolt transmits torque = clutch strength * angular slip. Keep the
    // existing coupling where adequate, but let even large wheels transmit
    // full torque within the speed margin between rated RPM and cutoff.
    const float minimum=float(engine.mMaxTorque/(overrun*ratedOmega));
    transmission.mClutchStrength=std::max(transmission.mClutchStrength,minimum);
  }
  const float stiffness=float(profile.mass*p.gravity/(count*p.restCompression));
  const float damping=2*std::sqrt(stiffness*float(profile.mass/count));
  const bool pairedLegs=HasPairedLegSprings(p);
  for (unsigned axle=0; axle<p.axles.size(); ++axle)
    for (unsigned side=0; side<p.axles[axle].WheelCount(); ++side) {
      const auto& geometry=p.axles[axle];
      const auto position=geometry.attachment;
      JPH::WheelSettings* wheel=tracked ? static_cast<JPH::WheelSettings*>(new JPH::WheelSettingsTV) : new JPH::WheelSettingsWV;
      wheel->mPosition=JPH::Vec3(float(geometry.WheelX(side==0)),float(position.y),float(position.z));
      wheel->mEnableSuspensionForcePoint=true;
      wheel->mSuspensionForcePoint=ChassisForcePoint(p,wheel->mPosition);
      wheel->mRadius=float(geometry.radius); wheel->mWidth=float(geometry.width);
      wheel->mSuspensionMinLength=float(p.suspensionMinimum); wheel->mSuspensionMaxLength=float(p.suspensionMaximum);
      wheel->mSuspensionSpring=JPH::SpringSettings(JPH::ESpringMode::StiffnessAndDamping,stiffness,damping);
      if (pairedLegs) legSprings_.push_back(wheel);
      if (tracked) {
        // A skid-steered chassis must be able to slide sideways while turning.
        auto* trackWheel=static_cast<JPH::WheelSettingsTV*>(wheel);
        trackWheel->mLateralFriction=p.uprightOnFeet ? trackWheel->mLongitudinalFriction : float(p.trackLateralFriction);
        tv->mTracks[side].mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
      }
      else {
        auto* tire=static_cast<JPH::WheelSettingsWV*>(wheel);
        tire->mMaxSteerAngle=float(p.AxleSteerAngle(axle));
        // Share one brake budget across all contacts, including the soles.
        tire->mMaxBrakeTorque=float(profile.mass*p.brakeAcceleration*geometry.radius/count);
        if (axle<p.trailingSupportAxles) tire->mLongitudinalFriction.Clear();
        else {
          // Solid cylinders with a combined rotating mass of ten percent of the vehicle mass.
          tire->mInertia=float(.5*wheelMass*geometry.radius*geometry.radius);
        }
      }
      settings.mWheels.push_back(wheel);
    }
  if (tracked) {
    for (auto& track : tv->mTracks) {
      track.mDrivenWheel=track.mWheels.back();
      track.mDifferentialRatio=1;
      track.mMaxBrakeTorque=float(profile.mass*p.brakeAcceleration*referenceRadius*0.5);
    }
  } else {
    const auto drivenAxles=p.axles.size()-p.trailingSupportAxles;
    wv->mDifferentials.resize(drivenAxles);
    int wheel=0;
    for (unsigned axle=0; axle<p.axles.size(); ++axle) {
      if (axle<p.trailingSupportAxles) {
        wheel+=p.axles[axle].WheelCount();
        continue;
      }
      auto& differential=wv->mDifferentials[axle-p.trailingSupportAxles];
      differential.mLeftWheel=wheel++;
      differential.mRightWheel=p.axles[axle].single ? -1 : wheel++;
      differential.mDifferentialRatio=float(p.axles[axle].radius/referenceRadius);
      differential.mEngineTorqueRatio=1.0f/float(drivenAxles);
    }
  }
  {
    JPH::BodyLockWrite lock(physics.GetBodyLockInterface(),body);
    if (!lock.Succeeded()) throw std::runtime_error("chassis body unavailable");
    if (belts) vehicle=new TrackConstraint(lock.GetBody(),settings);
    else if (tracked) vehicle=new JPH::VehicleConstraint(lock.GetBody(),settings);
    else vehicle=new WheelConstraint(lock.GetBody(),settings);
  }
  if (pairedLegs) {
    vehicle->SetPostCollideCallback([this](auto&,const auto&){DistributeLegLoad();});
  }
  if (p.articulatedPads) {
    // These contact stations supply suspension. DrivePads owns their
    // tangential traction, including motion across the long body in a turn.
    const auto combine=vehicle->GetCombineFriction();
    vehicle->SetCombineFriction([this,combine](unsigned index,float& longitudinal,float& lateral,const JPH::Body& ground,const JPH::SubShapeID& face) {
      if (padTraction_) longitudinal=lateral=0;
      else combine(index,longitudinal,lateral,ground,face);
    });
  }
  if (!tracked) {
    // Undriven feet step freely until braking. A planted sole can resist
    // sliding up to the same dry friction limit as a locked road wheel.
    const auto combine=vehicle->GetCombineFriction();
    const auto* driver=static_cast<const SteeringController*>(vehicle->GetController());
    vehicle->SetCombineFriction([this,driver,combine,soles=count-drivenWheels](unsigned index,float& longitudinal,
        float& lateral,const JPH::Body& ground,const JPH::SubShapeID& face) {
      if (index<soles && driver->GetBrakeInput()>0) longitudinal=1;
      // Jolt's rolling tyre curves start at zero slip. A parked tyre
      // needs static grip even before gravity starts it sliding on a bank.
      if (driver->StaticGrip(*vehicle->GetWheel(index))) longitudinal=lateral=1;
      combine(index,longitudinal,lateral,ground,face);
    });
  }
  // One wheel volume for runtime suspension, initial fitting and occupancy.
  // A sphere probe misses the lowered tire edge when the chassis has camber.
  auto* tester=new WheelCylinderTester(profile);
  tester->SetObjectLayerFilter(&support);
  vehicle->SetVehicleCollisionTester(tester);
  physics.AddConstraint(vehicle);
  try { physics.AddStepListener(vehicle); }
  catch (...) { physics.RemoveConstraint(vehicle); throw; }
}
ChassisMotion::~ChassisMotion() { physics.RemoveStepListener(vehicle); physics.RemoveConstraint(vehicle); }

void ChassisMotion::ReadWheels(std::vector<WheelState>& output,bool beforeFirstTick,
    const std::vector<JPH::BodyID>& surfaces) const {
  output.clear();
  const auto* body=vehicle->GetVehicleBody();
  const auto transform=body->GetWorldTransform();
  for (unsigned index=0; index<vehicle->GetWheels().size(); ++index) {
    const auto* wheel=vehicle->GetWheel(index);
    const auto* settings=wheel->GetSettings();
    float length=wheel->GetSuspensionLength();
    bool contact=wheel->HasContact();
    auto supportBody=wheel->GetContactBodyID();
    auto point=contact ? wheel->GetContactPosition() : JPH::RVec3::sZero();
    auto normal=contact ? wheel->GetContactNormal() : JPH::Vec3::sZero();
    if (beforeFirstTick) {
      // The native constraint fills contacts at the first solver step. The
      // first render uses the same collision tester without advancing time.
      JPH::Body* ground=nullptr;
      JPH::SubShapeID subshape;
      JPH::RVec3 position;
      contact=vehicle->GetVehicleCollisionTester()->Collide(physics,*vehicle,index,
          transform*settings->mPosition,transform.Multiply3x3(settings->mSuspensionDirection),
          body->GetID(),ground,subshape,position,normal,length);
      supportBody=contact && ground ? ground->GetID() : JPH::BodyID();
      if (contact) point=position;
      else normal=JPH::Vec3::sZero();
    }
    const auto arm=transform.Multiply3x3(settings->mSuspensionForcePoint);
    const bool loaded=contact && HasUpwardNormal(normal) &&
        (beforeFirstTick ? length<settings->mSuspensionMaxLength : wheel->GetSuspensionLambda()>0);
    output.push_back({wheel->GetRotationAngle(),wheel->GetAngularVelocity(),wheel->GetSteerAngle(),length,
        contact,RegisteredSurface(surfaces,supportBody),loaded,{arm.GetX(),arm.GetY(),arm.GetZ()},
        {point.GetX(),point.GetY(),point.GetZ()},{normal.GetX(),normal.GetY(),normal.GetZ()}});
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
  auto shapeBounds=shape.GetWorldSpaceBounds(relativeShape,scale);

  // Reject distant mechanisms before any suspension casts or cylinder tests.
  // Every possible wheel center is on its suspension segment; a sphere about
  // that segment bounds the cylinder for every steering and spin angle.
  JPH::AABox wheelRange;
  for (const auto* wheel:vehicle->GetWheels()) {
    const auto* settings=wheel->GetSettings();
    JPH::AABox range;
    range.Encapsulate(settings->mPosition);
    range.Encapsulate(settings->mPosition+settings->mSuspensionDirection*settings->mSuspensionMaxLength);
    range.ExpandBy(JPH::Vec3::sReplicate(std::hypot(settings->mRadius,settings->mWidth*0.5f)));
    wheelRange.Encapsulate(range);
  }
  if (!shapeBounds.Overlaps(wheelRange.Transformed(bodyTransform.GetRotation()))) return false;

  std::vector<WheelState> initial;
  if (beforeFirstTick) ReadWheels(initial,true);
  for (unsigned index=0; index<vehicle->GetWheels().size(); ++index) {
    const auto* settings=vehicle->GetWheel(index)->GetSettings();
    const JPH::CylinderShape cylinder(settings->mWidth*0.5f,settings->mRadius,0);
    // Jolt's native transform includes chassis tilt, wheel steering and spin.
    // The cylinder's Y axis is the wheel axle, matching Jolt's vehicle samples.
    auto wheelTransform=vehicle->GetWheelWorldTransform(index,JPH::Vec3::sAxisY(),JPH::Vec3::sAxisX());
    if (beforeFirstTick) {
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

double ChassisMotion::WheelBrakingDeceleration(bool reverse) const {
  const auto& p=profile.chassis;
  const auto forward=vehicle->GetVehicleBody()->GetRotation()*JPH::Vec3::sAxisZ();
  const auto direction=reverse ? -forward : forward;
  if (direction.GetY()>=0) return p.brakeAcceleration;
  const double descent=DownhillComponent(*vehicle,direction);
  if (descent<=0) return p.brakeAcceleration;
  // The locked-tyre coefficient is 1. Jolt takes the geometric mean
  // with the road material. Gravity uses part of the available grip.
  const double grip=p.gravity*std::sqrt(DrySurfaceFriction*std::max(0.,1-descent*descent));
  return std::max(0.,std::min(p.brakeAcceleration,grip)-p.gravity*descent);
}

bool ChassisMotion::TravelClear(double forwardSpeed,double lateralSpeed) const {
  if (forwardSpeed==0 && lateralSpeed==0) return true;
  const auto& p=profile.chassis;
  const auto* body=vehicle->GetVehicleBody();
  // Scale before the float conversion so even tiny commands have a valid direction.
  const double largest=std::max(std::abs(forwardSpeed),std::abs(lateralSpeed));
  const auto local=lateralSpeed==0 ? JPH::Vec3(0,0,forwardSpeed<0 ? -1.f : 1.f) :
      JPH::Vec3(float(lateralSpeed/largest),0,float(forwardSpeed/largest)).Normalized();
  const auto forward=body->GetRotation()*local;
  const float velocity=(std::max)(0.0f,body->GetLinearVelocity().Dot(forward));
  const float deceleration=(std::max)(0.5f,(std::min)(float(p.brakeAcceleration),7.0f)-std::abs(float(p.gravity)*forward.GetY()));
  // Both neighbours may be approaching. Reserve two stopping distances.
  const float distance=velocity*velocity/deceleration+0.4f;
  return TrafficLaneClear(forward*distance);
}

bool ChassisMotion::TrafficLaneClear(JPH::Vec3Arg direction) const {
  const auto* body=vehicle->GetVehicleBody();
  // Cast the same compound that the solver uses against other units. The
  // native broad phase rejects neighbours outside its swept bounding box.
  const JPH::RShapeCast cast(body->GetShape(),JPH::Vec3::sOne(),body->GetCenterOfMassTransform(),direction);
  JPH::ShapeCastSettings settings;
  settings.mExtraConvexRadius=TrafficMargin;
  settings.mReturnDeepestPoint=true;
  JPH::IgnoreSingleBodyFilter self(body->GetID());
  struct Blocker final:JPH::AnyHitCollisionCollector<JPH::CastShapeCollector> {
    JPH::Vec3 direction;
    explicit Blocker(JPH::Vec3Arg travel):direction(travel) {}
    void AddHit(const JPH::ShapeCastResult& hit) override {
      if (hit.mFraction>0 || hit.mPenetrationAxis.Dot(direction)>0)
        AnyHitCollisionCollector::AddHit(hit);
    }
  } hits(direction);
  physics.GetNarrowPhaseQuery().CastShape(cast,settings,body->GetPosition(),hits,{},UnitsOnly{},self);
  return !hits.HadHit();
}

bool ChassisMotion::PivotClear(float longitudinalOffset,JPH::BodyID only) const {
  const auto* body=vehicle->GetVehicleBody();
  const auto bounds=ChassisEnvelope(profile);
  const auto radius=JPH::Vec3::sMax(bounds.mMin.Abs(),bounds.mMax.Abs());
  // Conservative full-turn envelope: a close neighbour requires moving away
  // before pivoting. Static obstacles remain physical contacts, not supports.
  JPH::CylinderShape envelope(bounds.GetExtent().GetY(),std::hypot(radius.GetX(),radius.GetZ())+0.05f,0.001f);
  auto transform=body->GetWorldTransform();
  transform.SetTranslation(transform*JPH::Vec3(0,bounds.GetCenter().GetY(),longitudinalOffset));
  JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hits;
  struct TrafficFilter : JPH::BodyFilter {
    JPH::BodyID owner,only;
    TrafficFilter(JPH::BodyID self,JPH::BodyID neighbour):owner(self),only(neighbour) {}
    bool ShouldCollide(const JPH::BodyID& id) const override { return id!=owner && (only.IsInvalid() || id==only); }
  } traffic(body->GetID(),only);
  physics.GetNarrowPhaseQuery().CollideShape(&envelope,JPH::Vec3::sReplicate(1),transform,{},body->GetPosition(),hits,{},UnitsOnly{},traffic);
  return !hits.HadHit();
}

void ChassisMotion::DistributeLegLoad() {
  const float stiffness=float(profile.mass*profile.chassis.gravity/(4*profile.chassis.restCompression));
  for (auto* spring:legSprings_) {
    spring->mSuspensionPreloadLength=0;
    spring->mSuspensionSpring.mStiffness=stiffness;
  }
  // Mounts brace on their toes and heels at rest. During a stride the
  // ordinary springs carry the load transferred by their drivetrain.
  if (!profile.chassis.uprightOnFeet && (speed!=0 || sideSpeed!=0 || steering!=0)) return;
  const auto rotation=vehicle->GetVehicleBody()->GetRotation();
  const auto bodyUp=rotation*JPH::Vec3::sAxisY();
  const auto reaction=rotation.Conjugated()*(JPH::Vec3::sAxisY()*float(profile.chassis.gravity)+stanceAcceleration_);
  if (bodyUp.GetY()<=0 || reaction.GetY()<1.e-4f) return;
  const auto& feet=vehicle->GetWheels();
  float compression[4]{},vertical[4]{},total=0;
  unsigned ids[4]{},count=0;
  const float minimumUp=float(std::cos(profile.chassis.slopeRadians));
  for (unsigned i=0;i<4;++i) {
    const auto* foot=feet[i];
    if (!foot->HasContact()) continue;
    const auto normal=foot->GetContactNormal();
    if (normal.GetY()<minimumUp) {
      // One sole can touch the side of a bank while the remaining three
      // still support an upright body. Keep that leg on its passive spring.
      if (profile.chassis.uprightOnFeet) continue;
      return;
    }
    ids[count++]=i;
    vertical[i]=normal.GetY()*std::max(.1f,normal.Dot(bodyUp));
    compression[i]=std::max(0.f,legSprings_[i]->mSuspensionMaxLength-foot->GetSuspensionLength());
    total+=compression[i]/vertical[i];
  }
  if (count<3) return;
  const auto rear=legSprings_[0]->mSuspensionForcePoint,front=legSprings_[2]->mSuspensionForcePoint;
  // Intersect the required reaction through the COM with the plane of the
  // soles. Supporting stations share the load around this pressure centre.
  const auto target=reaction*(rear.GetY()/reaction.GetY());
  const float along=std::clamp((target.GetZ()-rear.GetZ())/(front.GetZ()-rear.GetZ()),0.f,1.f);
  const float halfWidth=(1-along)*rear.GetX()+along*front.GetX();
  if (halfWidth<=0) return;
  const float right=std::clamp(.5f*(1+target.GetX()/halfWidth),0.f,1.f);
  float shares[4]={(1-along)*right,(1-along)*(1-right),along*right,along*(1-right)};
  if (count==3) {
    const auto a=legSprings_[ids[0]]->mSuspensionForcePoint;
    const auto b=legSprings_[ids[1]]->mSuspensionForcePoint-a;
    const auto c=legSprings_[ids[2]]->mSuspensionForcePoint-a;
    const auto q=target-a;
    const float area=b.Cross(c).GetY();
    if (std::abs(area)<1.e-6f) return;
    const float u=q.Cross(c).GetY()/area,v=b.Cross(q).GetY()/area;
    const float weights[3]={std::max(0.f,1-u-v),std::max(0.f,u),std::max(0.f,v)};
    const float sum=weights[0]+weights[1]+weights[2];
    for (unsigned j=0;j<3;++j) shares[ids[j]]=weights[j]/sum;
  }
  // Keep the whole stance's vertical spring response. Unload a short
  // uphill leg through stiffness and preload a longer loaded leg within
  // its measured stroke. The cast range and collision geometry stay fixed.
  for (unsigned j=0;j<count;++j) {
    const unsigned i=ids[j];
    const float desired=shares[i]*total*vertical[i];
    // A parked mount keeps its passive spring when the correction is
    // smaller than the contact cast can resolve.
    if (!profile.chassis.uprightOnFeet && std::abs(desired-compression[i])<=JPH::cDefaultCollisionTolerance) continue;
    auto* spring=legSprings_[i];
    if (desired<compression[i]) spring->mSuspensionSpring.mStiffness=stiffness*desired/compression[i];
    else spring->mSuspensionPreloadLength=desired-compression[i];
  }
}

void ChassisMotion::UpdateTiltLimit() {
  JPH::Vec3 normal=JPH::Vec3::sZero();
  const auto rotation=vehicle->GetVehicleBody()->GetRotation();
  FootStance stance;
  const float minimumUp=tippingAngle_ || profile.chassis.uprightOnFeet ? float(std::cos(profile.chassis.slopeRadians)) : 0.f;
  for (const auto* foot:vehicle->GetWheels()) {
    if (!foot->HasContact() || foot->GetContactNormal().GetY()<=0 || foot->GetContactNormal().GetY()<minimumUp) continue;
    normal+=foot->GetSuspensionLambda()*foot->GetContactNormal();
    // A damped leg can momentarily unload while its sole is still touching
    // the slope within its stroke. It remains available for the next solve.
    if (profile.chassis.uprightOnFeet && foot->GetSuspensionLength()<foot->GetSettings()->mSuspensionMaxLength) {
      const auto arm=foot->GetSettings()->mSuspensionForcePoint;
      stance.Include(arm.GetX(),arm.GetZ());
    }
  }
  float limit=tippingAngle_ ? MaximumChassisTilt : JPH::JPH_PI;
  if (profile.chassis.uprightOnFeet) {
    if (normal.GetY()>0 && stance.SpansBody()) {
      const auto up=rotation*JPH::Vec3::sAxisY();
      const auto lean=JPH::Vec3(up.GetX(),0,up.GetZ()).NormalizedOr(JPH::Vec3::sZero());
      const auto facing=rotation*JPH::Vec3::sAxisZ();
      const auto forward=JPH::Vec3(facing.GetX(),0,facing.GetZ()).NormalizedOr(JPH::Vec3::sAxisZ());
      const auto right=JPH::Vec3::sAxisY().Cross(forward);
      const float side=lean.Dot(right),ahead=lean.Dot(forward);
      float lo=0,hi=0;
      for (const auto* foot:vehicle->GetWheels()) {
        const auto site=foot->GetSettings()->mPosition;
        const float projection=side*site.GetX()+ahead*site.GetZ();
        lo=std::min(lo,projection);
        hi=std::max(hi,projection);
      }
      const float grade=std::atan2(std::max(0.f,normal.Dot(lean)),normal.GetY());
      const float travel=float(profile.chassis.restCompression);
      limit=std::max(0.f,grade-std::atan2(travel,hi-lo));
    }
  } else if (normal.GetY()>0) {
    const auto up=rotation*JPH::Vec3::sAxisY();
    const auto lean=JPH::Vec3(up.GetX(),0,up.GetZ()).NormalizedOr(JPH::Vec3::sZero());
    if (tippingAngle_) limit=SupportedTiltLimit(*tippingAngle_,normal,lean);
    else {
      const auto grade=std::atan2(std::max(0.f,normal.Dot(lean)),normal.GetY());
      limit=std::min(limit,grade+float(*profile.chassis.stanceLeanRadians));
    }
  }
  vehicle->SetMaxPitchRollAngle(limit);
}

void ChassisMotion::BrakeStanceTilt() {
  auto* body=vehicle->GetVehicleBody();
  const auto& feet=vehicle->GetWheels();
  const auto upwardImpulse=[](const JPH::Wheel* foot) {
    return foot->HasContact() ? foot->GetSuspensionLambda()*std::max(0.f,foot->GetContactNormal().GetY()) : 0.f;
  };
  float total=0;
  auto weightedArm=JPH::Vec3::sZero(),floorSpin=JPH::Vec3::sZero();
  for (const auto* foot:feet) {
    const float load=upwardImpulse(foot);
    if (load<=0) continue;
    const auto* floor=physics.GetBodyLockInterfaceNoLock().TryGetBody(foot->GetContactBodyID());
    if (!floor || floor->IsDynamic()) return;
    total+=load;
    weightedArm+=load*foot->GetSettings()->mSuspensionForcePoint;
    floorSpin+=load*floor->GetAngularVelocity();
  }
  if (total<=0) return;
  const auto up=JPH::Vec3::sAxisY();
  const auto relative=body->GetAngularVelocity()-floorSpin/total;
  const auto tilt=relative-up*relative.GetY();
  const auto axis=tilt.NormalizedOr(JPH::Vec3::sZero());
  const float inverseInertia=axis.Dot(body->GetInverseInertia().Multiply3x3(axis));
  if (inverseInertia<=0) return;

  // Shift the existing upward impulse towards the bearing foot that best
  // opposes the tilt. This bounds the couple without adding lift or yaw.
  const auto inverseRotation=body->GetRotation().Conjugated();
  const auto lever=inverseRotation*up.Cross(axis);
  const float currentMoment=weightedArm.Dot(lever);
  float edge=currentMoment/total;
  float maxFootSpeedSq=0;
  const auto localTilt=inverseRotation*tilt;
  for (const auto* foot:feet) if (upwardImpulse(foot)>0) {
    const auto arm=foot->GetSettings()->mSuspensionForcePoint;
    edge=std::min(edge,arm.Dot(lever));
    maxFootSpeedSq=std::max(maxFootSpeedSq,localTilt.Cross(arm).LengthSq());
  }
  // At the solver's rest speed the normal suspension already holds the pose.
  const float restSpeed=physics.GetPhysicsSettings().mPointVelocitySleepThreshold;
  if (maxFootSpeedSq<=restSpeed*restSpeed) return;
  const float available=std::max(0.f,currentMoment-total*edge);
  body->AddAngularImpulse(-axis*std::min(tilt.Length()/inverseInertia,available));
}

void ChassisMotion::DrivePads(float target,float yawRate,float seconds,std::optional<double> heading) {
  auto* body=vehicle->GetVehicleBody();
  const auto& feet=vehicle->GetWheels();
  float load=0;
  for (const auto* foot:feet) if (foot->HasContact() && foot->GetContactNormal().GetY()>0)
    load+=foot->GetSuspensionLambda();
  if (load<=0) return;
  const auto transform=body->GetWorldTransform();
  const auto right=heading ? JPH::Vec3(float(std::cos(*heading)),0,-float(std::sin(*heading))) : JPH::Vec3::sZero();
  const bool braking=profile.chassis.uprightOnFeet && target==0 && sideSpeed==0 && yawRate==0;
  const float maxAcceleration=float(braking ? profile.chassis.brakeAcceleration : profile.chassis.PadDriveAcceleration()*driveFactor_);
  for (const auto* foot:feet) {
    if (!foot->HasContact() || foot->GetSuspensionLambda()<=0) continue;
    const auto* ground=physics.GetBodyLockInterfaceNoLock().TryGetBody(foot->GetContactBodyID());
    if (!ground) continue;
    const auto normal=foot->GetContactNormal();
    if (normal.GetY()<=0) continue;
    const auto tangent=[normal](JPH::Vec3Arg v) { return v-normal*v.Dot(normal); };
    const auto forward=tangent(transform.Multiply3x3(JPH::Vec3::sAxisZ())).NormalizedOr(JPH::Vec3::sZero());
    if (forward.LengthSq()<.5f) continue;
    const auto site=transform*foot->GetSettings()->mSuspensionForcePoint;
    const JPH::Vec3 arm(site-body->GetCenterOfMassPosition());
    const auto sideways=normal.Cross(forward);
    // The feet can push along the ordered bearing while the torso recovers
    // its yaw. Traction limits stay in the physical sole's frame below.
    const auto travel=heading ? right.Cross(normal).NormalizedOr(forward) : forward;
    const auto desired=target*travel+float(sideSpeed)*sideways+yawRate*normal.Cross(arm);
    const auto slip=tangent(body->GetPointVelocity(site)-ground->GetPointVelocity(site));
    const float share=foot->GetSuspensionLambda()/load;
    const float mass=float(profile.mass)*share;
    const auto error=(desired-slip)/ChassisProfile::PadVelocityResponseSeconds;
    const auto correction=error/std::max(1.f,error.Length()/maxAcceleration);
    const auto force=mass*(correction-tangent(JPH::Vec3(0,-float(profile.chassis.gravity),0)));
    const auto* pad=static_cast<const JPH::WheelTV*>(foot)->GetSettings();
    const float loadForce=foot->GetSuspensionLambda()/seconds;
    const float longitudinal=loadForce*std::sqrt(pad->mLongitudinalFriction*ground->GetFriction());
    const float lateral=loadForce*std::sqrt(pad->mLateralFriction*ground->GetFriction());
    if (longitudinal>0 && lateral>0) {
      const float demand=std::hypot(force.Dot(forward)/longitudinal,force.Dot(sideways)/lateral);
      body->AddForce(force/std::max(1.f,demand),site);
      stanceAcceleration_+=share*correction/std::max(1.f,demand);
    }
  }
}

double ChassisMotion::TrackSteering(double target,std::optional<double>& straightHeading) const {
  if (!profile.chassis.holdStraightHeading) return steering;
  if (steering!=0 || speed==0) {
    straightHeading.reset();
    return steering;
  }
  const auto& wheels=vehicle->GetWheels();
  const auto forward=vehicle->GetVehicleBody()->GetRotation()*JPH::Vec3::sAxisZ();
  if (target==0 || std::hypot(forward.GetX(),forward.GetZ())<.01 ||
      std::none_of(wheels.begin(),wheels.end(),[](const JPH::Wheel* w){return w->HasContact() && w->GetSuspensionLambda()>0;}))
    return steering;
  const double heading=std::atan2(double(forward.GetX()),double(forward.GetZ()));
  // Release the heading after a body collision. A rigid sole touching the
  // surface already carrying that foot is part of the walking stance.
  const auto& hull=*vehicle->GetVehicleBody();
  struct Contact final:JPH::AnyHitCollisionCollector<JPH::CollideShapeBodyCollector> {
    const JPH::PhysicsSystem& world;
    JPH::BodyID owner;
    const JPH::VehicleConstraint* feet;
    Contact(const JPH::PhysicsSystem& p,JPH::BodyID id,const JPH::VehicleConstraint* supported):
        world(p),owner(id),feet(supported) {}
    void AddHit(const JPH::BodyID& other) override {
      if (other==owner || !world.WereBodiesInContact(owner,other)) return;
      if (feet) for (const auto* foot:feet->GetWheels())
        if (foot->GetContactBodyID()==other && foot->GetSuspensionLambda()>0) return;
      AnyHitCollisionCollector::AddHit(other);
    }
  } contact(physics,hull.GetID(),profile.vehicleHull && profile.vehicleHull->hasFootPlates ? vehicle.GetPtr() : nullptr);
  auto bounds=hull.GetWorldSpaceBounds();
  bounds.ExpandBy(JPH::Vec3::sReplicate(physics.GetPhysicsSettings().mSpeculativeContactDistance));
  physics.GetBroadPhaseQuery().CollideAABox(bounds,contact);
  if (contact.HadHit()) {
    straightHeading.reset();
    return steering;
  }
  if (!straightHeading) straightHeading=heading;
  // A pad drive commands yaw directly. A belt drive reverses its
  // steering response in reverse gear.
  const double error=std::remainder(*straightHeading-heading,2*3.14159265358979323846);
  const double correction=std::clamp(4*error/profile.chassis.pivotTurnRate,-1.,1.);
  return target<0 && !profile.chassis.articulatedPads ? -correction : correction;
}

void ChassisMotion::ApplyTrackInput(double target,double turn,float velocity,float sign,bool pivot,float seconds,float throttle,float brake) {
  const auto& p=profile.chassis;
  auto* controller=static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
  controller->GetTransmission().Set(speed<0 ? -1 : 1,1);
  const float split=float(turn)*float(ChassisProfile::TrackSpeedSplit);
  const float divisor=1+std::abs(split);
  float left=(1-split)/divisor,right=(1+split)/divisor;
  if (pivot) { left=turn>0 ? -1.0f : 1.0f; right=-left; }
  // Body speed alone cannot regulate an unloaded or slipping track. Its
  // native inertia and sprocket radius determine the largest admissible
  // torque impulse before the next contact solve. Brakes also absorb a
  // previous turn's stored track energy when the order changes.
  const auto& sprocket=p.axles.back();
  const double turnSpeed=std::abs(turn)*p.pivotTurnRate*sprocket.attachment.x;
  // Leave traction available on a grade while the body is still below
  // the ordered speed. The slip allowance vanishes as it catches up.
  const double slip=std::max(0.,std::abs(target)-std::max(0.,double(velocity*sign)));
  const double beltSpeed=std::abs(target)+turnSpeed+slip;
  for (unsigned side=0;side<2;++side) {
    const auto& track=controller->GetTracks()[side];
    const float ratio=side ? right : left;
    const double angularLimit=beltSpeed*std::abs(ratio)/sprocket.radius;
    double gripImpulse=0;
    for (const auto index:track.mWheels) {
      const auto* wheel=static_cast<const JPH::WheelTV*>(vehicle->GetWheel(index));
      if (!wheel->HasContact()) continue;
      const auto* ground=physics.GetBodyLockInterfaceNoLock().TryGetBody(wheel->GetContactBodyID());
      if (!ground) continue;
      // The native combined coefficient is transient across restore. The
      // wheel settings and contacted body's friction reproduce it exactly.
      const float friction=std::sqrt(wheel->GetSettings()->mLongitudinalFriction*ground->GetFriction());
      gripImpulse+=sprocket.radius*friction*wheel->GetSuspensionLambda();
    }
    // A loaded belt transfers angular impulse to the terrain in this same
    // solve. Reserve its measured friction capacity for traction at rest.
    const double remainingImpulse=(angularLimit-std::abs(track.mAngularVelocity))*track.mInertia+gripImpulse;
    const double motorImpulse=controller->GetEngine().mMaxTorque*std::abs(ratio)*seconds;
    throttle=std::min(throttle,float(std::clamp(remainingImpulse/motorImpulse,0.,1.)));
    brake=std::max(brake,float(std::clamp(-remainingImpulse/(track.mMaxBrakeTorque*seconds),0.,1.)));
  }
  controller->SetDriverInput(brake>0 ? 0.f : throttle*sign,left,right,brake);
}

void ChassisMotion::SetBoost(bool held) {
  const double factor=held ? profile.chassis.boostFactor : 1.;
  if (factor==driveFactor_) return;
  driveFactor_=factor;
  if (profile.chassis.articulatedPads) return;
  auto* controller=vehicle->GetController();
  auto& engine=profile.motion==MotionKind::Tracked ?
      static_cast<JPH::TrackedVehicleController*>(controller)->GetEngine() :
      static_cast<JPH::WheeledVehicleController*>(controller)->GetEngine();
  engine.mMaxTorque=float(ratedTorque_*factor);
  engine.mMaxRPM=float(ratedRPM_*factor);
  engine.ClampRPM();
}

void ChassisMotion::RestoreWheelSteering() {
  if (profile.motion!=MotionKind::Wheeled) return;
  // Jolt saves the controller input but derives wheel angles in PreCollide.
  // Navigation sweeps the tyres before the first solver step after a load.
  static_cast<SteeringController*>(vehicle->GetController())->ApplySteering();
}

void ChassisMotion::PrepareStep(bool groundDrive,float seconds,std::optional<double>& straightHeading) {
  stanceAcceleration_=JPH::Vec3::sZero();
  const auto& p=profile.chassis;
  const auto* body=vehicle->GetVehicleBody();
  if (tippingAngle_ || p.stanceLeanRadians || p.uprightOnFeet) UpdateTiltLimit();
  const auto forward=body->GetRotation()*JPH::Vec3::sAxisZ();
  const float velocity=body->GetLinearVelocity().Dot(forward);
  const bool tracked=profile.motion==MotionKind::Tracked;
  padTraction_=false;
  if (!groundDrive) {
    straightHeading.reset();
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
  const bool clear=TravelClear(speed,sideSpeed);
  const auto target=clear ? speed : 0.;
  const double turn=tracked ? TrackSteering(target,straightHeading) : steering;
  if (p.uprightOnFeet || (p.stanceLeanRadians && speed==0 && sideSpeed==0 && steering==0)) BrakeStanceTilt();
  if (p.articulatedPads) {
    const bool standing=p.uprightOnFeet && speed==0 && sideSpeed==0 && steering==0;
    padTraction_=standing || (clear && (target!=0 || sideSpeed!=0 || pivot));
    auto* controller=static_cast<JPH::TrackedVehicleController*>(vehicle->GetController());
    controller->SetDriverInput(0,1,1,padTraction_ ? 0.f : 1.f);
    if (padTraction_) DrivePads(float(target),float(turn*p.pivotTurnRate),seconds,straightHeading);
    return;
  }
  const float sign=speed<0 ? -1.0f : 1.0f;
  const float yawRate=body->GetAngularVelocity().Dot(body->GetRotation()*JPH::Vec3::sAxisY());
  const bool pivotLimit=pivot && yawRate*(steering<0 ? -1 : 1)>=std::abs(steering)*p.pivotTurnRate;
  // Keep the uphill torque available from rest.
  const float uphill=std::max(0.f,float(p.gravity)*forward.GetY()*sign);
  const float response=tracked ? ChassisProfile::PadVelocityResponseSeconds : ChassisProfile::WheelVelocityResponseSeconds;
  float acceleration=(float(target)-velocity)/response*sign+uphill;
  if (!tracked && float(target)!=0 && velocity*sign>0 && forward.GetY()*sign<0) {
    // Speed feedback alone needs overspeed to balance gravity. Fade in
    // the correction from rest so the brakes release even at a crawl.
    const float fraction=std::min(1.f,velocity/float(target));
    acceleration-=float(p.gravity)*DownhillComponent(*vehicle,sign*forward)*fraction;
  }
  float throttle=pivot ? 1.0f : std::clamp(acceleration/float(p.acceleration*driveFactor_),0.0f,1.0f);
  // A hill start can roll downhill while the brakes release and the
  // tyres take up drive. Allow two ticks of downhill acceleration before
  // treating rollback as a gear reversal. A stop still applies full brake.
  const float rollback=0.1f+(tracked ? 0.f : 2.f*uphill*seconds);
  float brake=(!pivot && (target==0 || velocity*sign < -rollback)) || pivotLimit ? 1.0f :
      pivot ? 0.0f : std::clamp(-acceleration/float(p.brakeAcceleration),0.0f,1.0f);
  if (brake>0) throttle=0;
  if (tracked) {
    ApplyTrackInput(target,turn,velocity,sign,pivot,seconds,throttle,brake);
  } else {
    auto* controller=static_cast<JPH::WheeledVehicleController*>(vehicle->GetController());
    controller->GetTransmission().Set(speed<0 ? -1 : 1,1);
    // Public positive steering is positive world yaw (local +Z toward +X).
    controller->SetDriverInput(throttle*sign,-float(steering),brake,0);
  }
}
}
