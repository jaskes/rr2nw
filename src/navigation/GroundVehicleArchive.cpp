#include "NavigationArchive.h"
#include "PhysicsFingerprint.h"
#include <limits>

namespace rr2nw::navigation {
using namespace physics;
// Old ground-follower records have a zero high bit in the status byte.
constexpr std::uint8_t reverseForClearanceFlag=0x80;
void GroundVehicleFollower::WriteState(archive::Writer& out) const {
  BodyDefinition body;
  if (cursor_.status==VehicleFollowStatus::Invalid || !world_.ReadDefinition(vehicle_,body))
    throw std::logic_error("cannot save an invalid ground follower");
  out(vehicle_.unit,world_.TickNumber(),BodyProfileFingerprint(body),start_,cruise_);
  WritePath(out,*path_);
  out.Count(traversal_.firstTarget); WriteIndex(out,traversal_.repeatFrom);
  const auto& c=cursor_;
  out.Count(c.next); WriteIndex(out,c.previous);
  out(c.progressTick,bool(c.updated)); if (c.updated) out(*c.updated);
  out(std::isfinite(c.bestDistance)); if (std::isfinite(c.bestDistance)) out(c.bestDistance);
  // The signed steering slot was always zero for tracked bodies. Their
  // marker bias and a wheeled shunt never apply to the same chassis.
  out(body.motion==MotionKind::Tracked ? c.markerBias : c.shuntSteer,c.bestPivotError,c.bestShuntError,
      c.shuntPosition,c.shuntTick,c.alternateShunt,c.checkDeparture,
      c.reverse,c.chooseGear,c.shunting,c.repeating,c.obstacle.unit,c.obstacle.surface,c.obstacle.behind,
      std::uint8_t(std::uint8_t(c.status) | (c.reverseForClearance ? reverseForClearanceFlag : 0)));
}

std::unique_ptr<GroundVehicleFollower> GroundVehicleFollower::ReadState(archive::Reader& in,
    PhysicsWorld& owner,const PhysicsWorld& candidate,UnitId expected) {
  using archive::Expect;
  const auto handle=candidate.Find(expected);
  BodyDefinition body;
  const auto tick=candidate.TickNumber();
  Expect(candidate.ReadDefinition(handle,body) && in.Scalar<UnitId>()==expected &&
      in.Scalar<std::uint64_t>()==tick && in.Scalar<std::uint64_t>()==BodyProfileFingerprint(body));
  const auto start=in.Scalar<Point3>();
  const auto cruise=in.Scalar<double>();
  auto path=ReadPath(in);
  const auto n=path.size();
  const VehiclePathTraversal traversal{in.Count(n),ReadIndex(in,n)};
  Cursor c;
  c.next=in.Count(n); c.previous=ReadIndex(in,n);
  in(c.progressTick); if (in.Scalar<bool>()) c.updated=in.Scalar<std::uint64_t>();
  c.bestDistance=in.Scalar<bool>() ? in.Scalar<double>() : std::numeric_limits<double>::infinity();
  in(body.motion==MotionKind::Tracked ? c.markerBias : c.shuntSteer,c.bestPivotError,c.bestShuntError,
      c.shuntPosition,c.shuntTick,c.alternateShunt,c.checkDeparture,
      c.reverse,c.chooseGear,c.shunting,c.repeating,c.obstacle.unit,c.obstacle.surface,c.obstacle.behind);
  const auto flags=in.Scalar<std::uint8_t>();
  c.reverseForClearance=(flags & reverseForClearanceFlag)!=0;
  const auto status=std::uint8_t(flags & ~reverseForClearanceFlag);
  Expect(!c.reverseForClearance || (body.motion==MotionKind::Tracked && !body.chassis.articulatedPads && body.chassis.reverseSpeed>0));
  Expect(status<=std::uint8_t(VehicleFollowStatus::Stalled) &&
      (c.next==n)==(status==std::uint8_t(VehicleFollowStatus::Arrived)) &&
      (!c.repeating || traversal.repeatFrom) && c.progressTick<=tick && c.shuntTick<=tick &&
      (!c.updated || *c.updated<=tick) && c.bestDistance>=0 && std::abs(c.shuntSteer)<=1);
  Expect(!c.markerBias || (std::abs(c.markerBias)<1 && !body.chassis.articulatedPads && c.next<n &&
      path[c.next].marker && path[c.next].requiredSurface && path[c.next].use==VehiclePathUse::Destination));
  c.status=VehicleFollowStatus(status);
  // Recompute immutable corner speeds from the original departure, even when
  // restoring halfway around a loop. No control command is issued here.
  auto result=std::unique_ptr<GroundVehicleFollower>(
      new GroundVehicleFollower(owner,handle,std::move(path),cruise,traversal,start,&owner,nullptr));
  Expect(result->Configure(body));
  result->cursor_=c;
  return result;
}
}
