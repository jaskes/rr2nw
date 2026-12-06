#include "PhysicsSnapshot.h"
#include "PhysicsFingerprint.h"
#include "PhysicsArchiveIO.h"
#include <algorithm>
#include <set>

namespace rr2nw::physics {
using namespace archive;
namespace {
constexpr std::uint32_t magic=0x31574850; // PHW1
using JPH::uint64; // JPH_VERSION_ID expands using the backend's uint64 alias.
constexpr auto backendVersion=JPH_VERSION_ID;
template<class IO,class Record> void ControlState(IO& io,Record& u) {
  io(u.poseResetTick,u.flight.velocity,u.flight.attitude,u.flight.powered,
      u.boat.speed,u.boat.steering,u.boat.immersion,u.boatBuoyancy,
      u.swim.velocity,u.swim.steering,u.swimming,u.drumSpeed,u.drumSteer);
  for (std::size_t i=0;i<u.drumSupports.size();++i) {
    auto& support=u.drumSupports[i];
    io(support.lowestId,support.highestId,support.normalChangePerMetre,u.drumRotation[i],u.drumAngleStep[i]);
  }
}
}

std::vector<std::uint8_t> WorldSnapshot::Data::Encode(std::uint64_t buildIdentity) const {
  Writer out;
  const bool hasStation=std::any_of(units.begin(),units.end(),[](const UnitRecord& u){ return u.rotorStation.has_value(); });
  const bool hasWingPilot=std::any_of(units.begin(),units.end(),[](const UnitRecord& u){ return u.flight.wing.has_value(); });
  const bool hasHeading=std::any_of(units.begin(),units.end(),[](const UnitRecord& u){return u.straightHeading.has_value();});
  const bool hasBoost=std::any_of(chassis.begin(),chassis.end(),[](const SavedChassis& c){return c.boost;});
  const std::uint32_t version=hasBoost ? 5 : hasHeading ? 4 : hasWingPilot ? 3 : hasStation ? 2 : 1;
  out(magic,version,std::uint64_t(backendVersion),buildIdentity,PhysicsGeometryFingerprint(*definition),
      limits.bodies,limits.pairs,limits.contacts,tick);
  out.Count(sequences.size()); out.Raw(sequences.data(),sequences.size());
  out.Count(units.size());
  for (const auto& r:units) {
    out(r.definition.unit,r.definition.profile,BodyProfileFingerprint(r.definition),r.body.GetIndexAndSequenceNumber());
    ControlState(out,r);
    if (version>=3 && r.definition.motion==MotionKind::Plane) {
      out(bool(r.flight.wing));
      if (r.flight.wing) out(r.flight.wing->loadFactor,r.flight.wing->rudder);
    }
    if (version>=2 && r.definition.flight.liftingRotor) {
      out(bool(r.rotorStation));
      if (r.rotorStation) out((*r.rotorStation)[0],(*r.rotorStation)[1]);
    }
    if (version>=4 && r.definition.chassis.holdStraightHeading) {
      out(bool(r.straightHeading));
      if (r.straightHeading) out(*r.straightHeading);
    }
  }
  out.Count(characters.size());
  for (const auto& c:characters) { out(c.unit,c.desired,c.measuredVelocity); out.Blob(c.state); }
  out.Count(chassis.size());
  for (const auto& c:chassis) {
    out(c.unit,c.speed,c.steering,c.sideSpeed);
    if (version>=5) out(c.boost);
  }
  out.Count(surfaceTargets.size());
  for (const auto& [id,pose]:surfaceTargets) {
    out(id,bool(pose)); if (pose) out(pose->position,pose->rotation);
  }
  out.Count(boxSurfaces.size());
  for (const auto& [id,b]:boxSurfaces) {
    out(id,b.halfExtents,bool(b.updatedAt)); if (b.updatedAt) out(*b.updatedAt);
  }
  out.Blob(backend);
  return out.Seal();
}

bool WorldSnapshot::Data::Decode(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
    const PhysicsWorld::BodyProfileLookup& lookup) {
  try {
    auto in=Reader::Open(bytes);
    Expect(in.Scalar<std::uint32_t>()==magic);
    const auto version=in.Scalar<std::uint32_t>();
    Expect(version>=1 && version<=5);
    Expect(in.Scalar<std::uint64_t>()==backendVersion && in.Scalar<std::uint64_t>()==buildIdentity &&
        in.Scalar<std::uint64_t>()==PhysicsGeometryFingerprint(*definition));
    Expect(in.Scalar<std::uint32_t>()==limits.bodies && in.Scalar<std::uint32_t>()==limits.pairs &&
        in.Scalar<std::uint32_t>()==limits.contacts);
    in(tick);
    Expect(in.Count(sequences.size())==sequences.size());
    const auto* sequenceData=in.Take(sequences.size());
    std::copy_n(sequenceData,sequences.size(),sequences.begin());
    const auto staticCount=limits.bodies-sequences.size();
    const auto count=in.Count(sequences.size());
    std::set<unsigned> occupied;
    std::set<UnitId> charactersNeeded,chassisNeeded;
    UnitId previous=0;
    for (unsigned i=0;i<count;++i) {
      UnitId id; std::uint32_t profile,raw; std::uint64_t fingerprint;
      in(id,profile,fingerprint,raw);
      Expect(id>previous && !(raw&JPH::BodyID::cBroadPhaseBit));
      previous=id;
      UnitRecord r{};
      r.body=JPH::BodyID(raw);
      const auto index=r.body.GetIndex();
      Expect(index>=staticCount && index<limits.bodies && sequences[index-staticCount]==r.body.GetSequenceNumber() &&
          occupied.insert(index).second);
      auto body=lookup(profile,fingerprint);
      Expect(body && body->profile==profile && fingerprint==BodyProfileFingerprint(*body));
      r.definition=std::move(*body); r.definition.unit=id;
      ControlState(in,r);
      if (version>=3 && r.definition.motion==MotionKind::Plane && in.Scalar<bool>()) {
        auto& wing=r.flight.wing.emplace();
        in(wing.loadFactor,wing.rudder);
        Expect(wing.loadFactor>=-1 && wing.loadFactor<=3 && wing.rudder>=-1 && wing.rudder<=1);
      }
      if (version>=2 && r.definition.flight.liftingRotor && in.Scalar<bool>()) {
        auto& station=r.rotorStation.emplace();
        in(station[0],station[1]);
        Expect(std::abs(station[0])<=1e7 && std::abs(station[1])<=1e7);
      }
      if (version>=4 && r.definition.chassis.holdStraightHeading && in.Scalar<bool>()) {
        r.straightHeading=in.Scalar<double>();
        Expect(std::abs(*r.straightHeading)<=3.14159265358979323846);
      }
      Expect(r.poseResetTick<=tick && r.boatBuoyancy>=0);
      for (const auto& s:r.drumSupports) Expect(s.lowestId<=s.highestId && s.highestId<=staticCount);
      if (r.definition.motion==MotionKind::Character) charactersNeeded.insert(id);
      if (IsChassis(r.definition.motion)) chassisNeeded.insert(id);
      units.push_back(std::move(r));
    }
    const auto nCharacters=in.Count(count); Expect(nCharacters==charactersNeeded.size());
    for (unsigned i=0;i<nCharacters;++i) {
      SavedCharacter c; in(c.unit,c.desired,c.measuredVelocity);
      Expect(charactersNeeded.erase(c.unit)==1);
      c.state=in.Blob(); characters.push_back(std::move(c));
    }
    const auto nChassis=in.Count(count); Expect(nChassis==chassisNeeded.size());
    for (unsigned i=0;i<nChassis;++i) {
      SavedChassis c; in(c.unit,c.speed,c.steering,c.sideSpeed);
      if (version>=5) in(c.boost);
      Expect(chassisNeeded.erase(c.unit)==1);
      chassis.push_back(c);
    }
    Expect(in.Count(surfaceTargets.size())==surfaceTargets.size());
    for (auto& [id,pose]:surfaceTargets) {
      Expect(in.Scalar<SurfaceId>()==id);
      if (in.Scalar<bool>()) { pose.emplace(); in(pose->position,pose->rotation); }
      else pose.reset();
    }
    Expect(in.Count(boxSurfaces.size())==boxSurfaces.size());
    for (auto& [id,b]:boxSurfaces) {
      Expect(in.Scalar<SurfaceId>()==id); in(b.halfExtents);
      const auto h=b.halfExtents;
      Expect(std::min({h.x,h.y,h.z})>=0 && std::max({h.x,h.y,h.z})<=1e5);
      if (in.Scalar<bool>()) { b.updatedAt=in.Scalar<std::uint64_t>(); Expect(*b.updatedAt<=tick); }
      else b.updatedAt.reset();
    }
    backend=in.Blob(); Expect(in.pos==in.end);
    return true;
  } catch (const BadArchive&) { return false; }
}
}
