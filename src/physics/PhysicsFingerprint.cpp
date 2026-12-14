#include "PhysicsFingerprint.h"
#include "VehicleHull.h"

namespace rr2nw::physics {
namespace {
struct Hash {
  std::uint64_t value=14695981039346656037ull;
  void Bytes(const void* data,std::size_t size) {
    const auto* p=static_cast<const unsigned char*>(data);
    for (std::size_t i=0;i<size;++i) { value^=p[i]; value*=1099511628211ull; }
  }
  template<class T> void Field(const T& v) { Bytes(&v,sizeof(v)); }
  template<class... T> void Fields(const T&... v) { (Field(v),...); }
  template<class T> void Array(const std::vector<T>& v) {
    Field(std::uint64_t(v.size())); Bytes(v.data(),sizeof(T)*v.size());
  }
  void Optional(std::optional<double> v) { Field(bool(v)); if (v) Field(*v); }
};
static_assert(sizeof(Point3)==3*sizeof(double) && sizeof(Quaternion)==4*sizeof(double) &&
    sizeof(Triangle)==3*sizeof(std::uint32_t) && sizeof(SupportDrum)==4*sizeof(double));
}
std::uint64_t GroundGeometryFingerprint(const WorldDefinition& world) {
  Hash h;
  const auto& t=world.terrain;
  h.Fields(world.bounds.minimum,world.bounds.maximum,t.width,t.height,t.cellSize,t.heightRatio);
  h.Array(t.samples);
  h.Optional(world.scene.waterHeight);
  h.Field(std::uint64_t(world.scene.models.size()));
  for (const auto& model:world.scene.models) { h.Array(model.mesh.vertices); h.Array(model.mesh.triangles); }
  h.Field(std::uint64_t(world.scene.placements.size()));
  for (const auto& p:world.scene.placements) h.Fields(p.model,p.transform,p.kinematic);
  return h.value;
}
std::uint64_t PhysicsGeometryFingerprint(const WorldDefinition& world) {
  Hash h{GroundGeometryFingerprint(world)};
  h.Field(std::uint64_t(world.identity.size())); h.Bytes(world.identity.data(),world.identity.size());
  for (const auto& p:world.scene.placements) if (p.kinematic) h.Field(p.maximumPointSpeed);
  h.Field(std::uint64_t(world.boxSurfaces.size()));
  for (const auto& box:world.boxSurfaces)
    h.Fields(box.pose.position,box.pose.rotation,box.halfExtents,box.maximumPointSpeed);
  return h.value;
}
std::uint64_t HullGeometryFingerprint(const std::vector<std::vector<Point3>>& parts,
    const std::optional<std::array<SupportDrum,2>>& drums,unsigned landing,std::optional<std::size_t> bearingPart,
    std::uint64_t footMask) {
  Hash h;
  h.Fields(landing,bool(bearingPart),bool(drums),std::uint64_t(parts.size()));
  if (bearingPart) h.Field(std::uint64_t(*bearingPart));
  if (drums) {
    h.Field(kDrumHullRadius);
    for (const auto& drum:*drums) h.Fields(drum,DrumRimRadius(drum));
  }
  for (const auto& part:parts) h.Array(part);
  if (footMask) h.Field(footMask);
  return h.value;
}
std::uint64_t BodyProfileFingerprint(const BodyDefinition& b) {
  Hash h;
  h.Fields(b.profile,b.shape,b.dimensions,b.mass,b.friction,b.motion);
  if (b.vehicleHull) h.Field(b.vehicleHull->geometryFingerprint);
  const auto& c=b.chassis;
  h.Fields(c.suspensionMinimum,c.suspensionMaximum,c.restCompression,c.speed,c.reverseSpeed,c.acceleration,
      c.brakeAcceleration,c.gravity,c.steeringRadians,c.trackLateralFriction,c.articulatedPads,c.pivotTurnRate,
      c.slopeRadians,c.uprightOnFeet,std::uint64_t(c.axles.size()));
  h.Optional(c.strafeSpeed); h.Optional(c.stanceLeanRadians);
  if (c.boostFactor!=1.) h.Field(c.boostFactor);
  if (c.canDriveSubmerged) h.Field(std::uint32_t{0x31444542}); // BED1
  if (c.holdStraightHeading) h.Field(c.holdStraightHeading);
  if (c.trailingSupportAxles) h.Field(c.trailingSupportAxles);
  for (const auto& axle:c.axles) h.Fields(axle.attachment,axle.radius,axle.width,axle.single);
  const auto& p=b.character;
  h.Fields(p.speed,p.acceleration,p.slopeRadians,p.stepUp,p.stepDown);
  if (p.maximumSpeedFactor!=1.) h.Field(p.maximumSpeedFactor);
  const auto& f=b.flight;
  h.Fields(f.speed,f.reverseSpeed,f.strafeSpeed,f.climbSpeed,f.acceleration,f.response,f.turnRate,
      f.angularAcceleration,f.gravity,f.minimumFlyingSpeed);
  if (f.liftingRotor) h.Field(f.liftingRotor);
  const auto& boat=b.boat;
  h.Fields(boat.draft,boat.minimumDepth,boat.speed,boat.reverseSpeed,boat.acceleration,boat.response,
      boat.turnRate,boat.angularAcceleration,boat.linearDrag,boat.angularDrag,boat.submersible);
  const auto& swim=b.swim;
  h.Fields(swim.enabled,swim.speed,swim.strafeSpeed,swim.verticalSpeed,swim.acceleration,swim.response,
      swim.turnRate,swim.angularAcceleration,swim.referenceHeight,swim.hysteresis);
  const auto& drum=b.drum;
  h.Fields(drum.speed,drum.reverseSpeed,drum.acceleration,drum.brakeAcceleration,drum.turnRate,
      drum.angularAcceleration,drum.angularBrake,drum.slopeRadians,drum.traction);
  return h.value;
}
}
