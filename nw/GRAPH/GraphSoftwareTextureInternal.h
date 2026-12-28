#ifndef RR2NW_GRAPH_SOFTWARE_TEXTURE_INTERNAL_H
#define RR2NW_GRAPH_SOFTWARE_TEXTURE_INTERNAL_H

#include "graph.h"

#include <cstddef>
#include <cstdint>

namespace rr2nw_software {

constexpr std::uint32_t kSoftwareTextureMagic = 0x52525854UL;

// The texture owner and the scalar rasterizer share this in-memory record.
// It is never serialized. Handles are native pointers on both architectures.
struct SoftwareTexture {
  unsigned long flags;
  unsigned long counter;
  int* textureCache;
  unsigned char* dataPtr;
  char filename[64];
  TTextureLoadFunc loadFunc;
  void* loadFuncUserPar;
  TTextureLoadIntFunc loadIntFunc;
  unsigned long size;
  long w;
  long h;
  std::uint32_t magic;
};

static_assert(sizeof(unsigned long) == 4, "palette fields are 32-bit");
static_assert(offsetof(SoftwareTexture, textureCache) == 8 &&
                  offsetof(SoftwareTexture, dataPtr) == 8 + sizeof(void*) &&
                  offsetof(SoftwareTexture, filename) == 8 + 2 * sizeof(void*) &&
                  offsetof(SoftwareTexture, size) == 72 + 5 * sizeof(void*) &&
                  offsetof(SoftwareTexture, w) == 76 + 5 * sizeof(void*) &&
                  offsetof(SoftwareTexture, h) == 80 + 5 * sizeof(void*),
              "software-visible texture prefix layout changed");

// The public colour slot is 32 bits. Zero means no table. Resolve a one-based
// index against the current palette, including after a level change.
inline const unsigned char* BlendTable(unsigned long color) {
  if (!_gr_pTransparency || _gr_nTranspCount <= 0 || color == 0 ||
      color > static_cast<unsigned long>(_gr_nTranspCount)) return nullptr;
  return _gr_pTransparency[color - 1].pTable;
}

inline SoftwareTexture* TextureFromHandle(void* handle) {
  SoftwareTexture* texture = static_cast<SoftwareTexture*>(handle);
  return texture != nullptr && texture->magic == kSoftwareTextureMagic
             ? texture
             : nullptr;
}

}  // namespace rr2nw_software

#endif
