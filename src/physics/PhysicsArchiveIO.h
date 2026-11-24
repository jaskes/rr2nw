#pragma once
#include "PhysicsWorld.h"
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace rr2nw::physics::archive {
constexpr std::size_t maxBytes=64*1024*1024;
struct BadArchive {};
inline void Expect(bool value) { if (!value) throw BadArchive{}; }
inline std::uint64_t Checksum(const std::vector<std::uint8_t>& bytes,std::size_t count) {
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
  void Blob(const std::vector<std::uint8_t>& data) { Count(data.size()); Raw(data.data(),data.size()); }
  std::vector<std::uint8_t> Seal() {
    One(Checksum(bytes,bytes.size()));
    return std::move(bytes);
  }
};
struct Reader {
  const std::vector<std::uint8_t>& bytes;
  std::size_t pos=0,end;
  static Reader Open(const std::vector<std::uint8_t>& bytes) {
    Expect(bytes.size()>=sizeof(std::uint64_t) && bytes.size()<=maxBytes);
    Reader in{bytes,0,bytes.size()-sizeof(std::uint64_t)};
    std::uint64_t checksum;
    std::memcpy(&checksum,bytes.data()+in.end,sizeof(checksum));
    Expect(checksum==Checksum(bytes,in.end));
    return in;
  }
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
  std::vector<std::uint8_t> Bytes() {
    const auto n=Count(maxBytes); Expect(n!=0);
    const auto* p=Take(n);
    return {p,p+n};
  }
};
}
