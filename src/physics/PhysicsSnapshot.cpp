#include "PhysicsSnapshot.h"
#include "PhysicsFingerprint.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace rr2nw::physics {
namespace {
constexpr std::uint32_t magic=0x31574850; // PHW1
constexpr std::size_t maxBytes=64*1024*1024;
using JPH::uint64; // JPH_VERSION_ID expands using the backend's uint64 alias.
constexpr auto backendVersion=JPH_VERSION_ID;
struct BadArchive {};
void Expect(bool value) { if (!value) throw BadArchive{}; }
std::uint64_t Checksum(const std::vector<std::uint8_t>& bytes,std::size_t count) {
  std::uint64_t h=14695981039346656037ull;
  for (std::size_t i=0;i<count;++i) { h^=bytes[i]; h*=1099511628211ull; }
  return h;
}
// Scalar fields use the pinned backend's byte order and precision. No
// padding, native pointers, strings or STL object layouts enter the archive.
struct Writer {
  std::vector<std::uint8_t> bytes;
  void Raw(const void* data,std::size_t n) {
    if (n>maxBytes-bytes.size()) throw std::length_error("physics checkpoint exceeds save limit");
    if (n) {
      const auto* p=static_cast<const std::uint8_t*>(data);
      bytes.insert(bytes.end(),p,p+n);
    }
  }
  template<class T> void One(T v) { static_assert(std::is_arithmetic_v<T>); Raw(&v,sizeof(v)); }
  void One(bool v) { One(std::uint8_t(v)); }
  void One(Point3 p) { (*this)(p.x,p.y,p.z); }
  void One(Quaternion q) { (*this)(q.x,q.y,q.z,q.w); }
  template<class... T> void operator()(const T&... v) { (One(v),...); }
  void Count(std::size_t n) {
    if (n>maxBytes) throw std::length_error("physics checkpoint field exceeds save limit");
    One(std::uint32_t(n));
  }
  void Blob(const std::string& s) { Count(s.size()); Raw(s.data(),s.size()); }
};
struct Reader {
  const std::vector<std::uint8_t>& bytes;
  std::size_t pos=0,end;
  const std::uint8_t* Take(std::size_t n) {
    Expect(n<=end-pos);
    const auto* p=bytes.data()+pos; pos+=n; return p;
  }
  template<class T> T Scalar() { T value{}; One(value); return value; }
  template<class T> void One(T& v) {
    static_assert(std::is_arithmetic_v<T>);
    std::memcpy(&v,Take(sizeof(v)),sizeof(v));
    if constexpr (std::is_floating_point_v<T>) Expect(std::isfinite(v));
  }
  void One(bool& v) { const auto b=Scalar<std::uint8_t>(); Expect(b<=1); v=b!=0; }
  void One(Point3& p) { (*this)(p.x,p.y,p.z); }
  void One(Quaternion& q) {
    (*this)(q.x,q.y,q.z,q.w);
    Expect(std::abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)<1e-6);
  }
  template<class... T> void operator()(T&... v) { (One(v),...); }
  std::uint32_t Count(std::size_t limit) {
    const auto n=Scalar<std::uint32_t>(); Expect(n<=limit); return n;
  }
  std::string Blob() {
    const auto n=Count(maxBytes); Expect(n!=0);
    return std::string(reinterpret_cast<const char*>(Take(n)),n);
  }
};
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
  out(magic,std::uint32_t(1),std::uint64_t(backendVersion),buildIdentity,PhysicsGeometryFingerprint(*definition),
      limits.bodies,limits.pairs,limits.contacts,tick);
  out.Count(sequences.size()); out.Raw(sequences.data(),sequences.size());
  out.Count(units.size());
  for (const auto& r:units) {
    out(r.definition.unit,r.definition.profile,BodyProfileFingerprint(r.definition),r.body.GetIndexAndSequenceNumber());
    ControlState(out,r);
  }
  out.Count(characters.size());
  for (const auto& c:characters) { out(c.unit,c.desired,c.measuredVelocity); out.Blob(c.state); }
  out.Count(chassis.size());
  for (const auto& c:chassis) out(c.unit,c.speed,c.steering,c.sideSpeed);
  out.Count(surfaceTargets.size());
  for (const auto& [id,pose]:surfaceTargets) {
    out(id,bool(pose)); if (pose) out(pose->position,pose->rotation);
  }
  out.Count(boxSurfaces.size());
  for (const auto& [id,b]:boxSurfaces) {
    out(id,b.halfExtents,bool(b.updatedAt)); if (b.updatedAt) out(*b.updatedAt);
  }
  out.Blob(backend);
  out(Checksum(out.bytes,out.bytes.size()));
  return std::move(out.bytes);
}

bool WorldSnapshot::Data::Decode(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
    const PhysicsWorld::BodyProfileLookup& lookup) {
  if (bytes.size()<sizeof(std::uint64_t) || bytes.size()>maxBytes) return false;
  try {
    Reader in{bytes,0,bytes.size()-sizeof(std::uint64_t)};
    std::uint64_t stored=0;
    std::memcpy(&stored,bytes.data()+in.end,sizeof(stored));
    Expect(stored==Checksum(bytes,in.end) && in.Scalar<std::uint32_t>()==magic && in.Scalar<std::uint32_t>()==1);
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
