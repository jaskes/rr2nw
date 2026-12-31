// Offline decoder check. No game session, audio, window or scenario clock.
#include "FlicHD.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cstring>
#include <memory>
#include <vector>

int wmain(int argc,wchar_t** argv) {
  using namespace rr2nw_flic;
  if (argc!=4) return 1;
  std::unique_ptr<std::FILE,decltype(&std::fclose)> original(_wfopen(argv[1],L"rb"),std::fclose);
  std::array<unsigned short,64> header{};
  if (!original || std::fread(header.data(),1,128,original.get())!=128 ||
      header[2]!=0xaf12 || !header[3] || header[4]!=320 || header[5]!=240) return 2;
  char stem[64]{};
  if (std::wcstombs(stem,argv[2],sizeof(stem))>=sizeof(stem)) return 3;
  int requested=std::wcstol(argv[3],nullptr,10);
  if (requested<0 || requested>header[3]) return 4;
  std::vector<unsigned char> screen(640*480,21);
  std::array<unsigned char,1024> palette{};
  palette[84]=3; palette[85]=41; palette[86]=239;
  Sequence sequence;
  sequence.Prepare(original.get(),stem,header[3],320,240);
  Picture movie(original.get(),stem,header[3],320,240,&sequence);
  if (std::ftell(original.get())!=128) return 5;
  // Deliberately skip a single source index for a mid-movie failure check.
  for (int i=0;i<header[3];++i) {
    const bool expected=i<requested;
    movie.Begin(requested && !expected ? i+1 : i,screen.data(),640,480);
    if (expected!=(screen[0]==0)) return 6;
    screen.back()=21;  // same label as the original, must still be opaque
    const auto* pixels=Composite(screen.data(),640,480,palette.data());
    if (bool(pixels)!=expected || !std::all_of(screen.begin(),screen.end(),
        [](unsigned char value){return value==21;})) return 7;
    if (pixels) {
      if (Composite(screen.data(),640,480,palette.data())) return 8;
      for (int y=height-3;y<height;++y) for (int x=width-3;x<width;++x)
        if (std::memcmp(pixels+4*(y*width+x),palette.data()+84,3)) return 9;
      // Sparse colour observations for comparison to an independent decoder.
      if (i==0 || i==header[3]/2 || i+1==header[3]) {
        std::printf("rgb %d ",i);
        for (int y=9;y<height;y+=61) for (int x=13;x<width;x+=79) {
          const auto* p=pixels+4*(y*width+x);
          std::printf("%02x%02x%02x",p[2],p[1],p[0]);
        }
        std::printf("\n");
      }
      Presented(true,0,0,width,height);
    }
    movie.End();
  }
  std::printf("checked %s hd=%d total=%d\n",stem,requested,int(header[3]));
  return std::fflush(stdout)==0 && !std::ferror(stdout) ? 0 : 10;
}
