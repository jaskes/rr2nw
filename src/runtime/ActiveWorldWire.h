#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace active_world_wire {
// Shared little-endian scalar encoding for the container and its owner sections.
class Writer {
 public:
  explicit Writer(std::vector<std::uint8_t>* bytes) : bytes_(bytes) {}

  void PutU32(std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8)
      bytes_->push_back(static_cast<std::uint8_t>(value >> shift));
  }

  void PutU64(std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8)
      bytes_->push_back(static_cast<std::uint8_t>(value >> shift));
  }

  void PutDouble(double value) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "double must be 64-bit");
    std::memcpy(&bits, &value, sizeof(bits));
    PutU64(bits);
  }

  void PutString(const std::string& value) {
    PutU32(static_cast<std::uint32_t>(value.size()));
    PutData(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
  }

  void PutData(const std::uint8_t* data, std::size_t size) {
    if (size != 0) bytes_->insert(bytes_->end(), data, data + size);
  }

 private:
  std::vector<std::uint8_t>* bytes_;
};

class Reader {
 public:
  Reader(const std::vector<std::uint8_t>& bytes, std::size_t limit)
      : bytes_(bytes), limit_(std::min(limit, bytes.size())), offset_(0) {}

  std::size_t offset() const { return offset_; }

  bool GetU32(std::uint32_t* value) {
    if (value == nullptr || Remaining() < 4) return false;
    *value = 0;
    for (int shift = 0; shift < 32; shift += 8)
      *value |= static_cast<std::uint32_t>(bytes_[offset_++]) << shift;
    return true;
  }

  bool GetU64(std::uint64_t* value) {
    if (value == nullptr || Remaining() < 8) return false;
    *value = 0;
    for (int shift = 0; shift < 64; shift += 8)
      *value |= static_cast<std::uint64_t>(bytes_[offset_++]) << shift;
    return true;
  }

  bool GetDouble(double* value) {
    std::uint64_t bits = 0;
    if (value == nullptr || !GetU64(&bits)) return false;
    std::memcpy(value, &bits, sizeof(bits));
    return true;
  }

  bool GetString(std::string* value, bool allowEmpty, std::size_t maxBytes) {
    std::uint32_t size = 0;
    if (value == nullptr || !GetU32(&size) || size > maxBytes ||
        Remaining() < size)
      return false;
    if (size == 0)
      value->clear();
    else
      value->assign(reinterpret_cast<const char*>(&bytes_[offset_]), size);
    offset_ += size;
    return (allowEmpty || !value->empty()) && value->find('\0') == std::string::npos;
  }

  bool AtEnd() const { return offset_ == limit_; }

 protected:
  std::size_t Remaining() const {
    return offset_ <= limit_ ? limit_ - offset_ : 0;
  }

  const std::vector<std::uint8_t>& bytes_;
  std::size_t limit_;
  std::size_t offset_;
};

} // namespace active_world_wire
