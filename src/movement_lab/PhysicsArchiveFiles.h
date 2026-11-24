#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace rr2nw::lab {
inline std::vector<std::uint8_t> ReadArchiveFile(const std::filesystem::path& path) {
  std::ifstream in(path,std::ios::binary|std::ios::ate);
  const auto size=in.tellg();
  if (size<=0 || size>64*1024*1024) throw std::runtime_error("invalid archive size: "+path.string());
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  in.seekg(0);
  if (!in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()))
    throw std::runtime_error("could not read archive: "+path.string());
  return bytes;
}
inline void WriteArchiveFile(const std::filesystem::path& path,const std::vector<std::uint8_t>& bytes) {
  std::ofstream out(path,std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
  out.close();
  if (!out) throw std::runtime_error("could not write archive: "+path.string());
}
}
