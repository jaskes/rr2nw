#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "CockpitMaterial.h"
#include "WorldRenderer.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

namespace rr2nw_world {
namespace {
constexpr unsigned kMaskPixels=640*480;
constexpr unsigned kMaskBytes=kMaskPixels/8;
constexpr unsigned kHeader=4+32+32;
constexpr unsigned kPosts=1+8*8;
constexpr unsigned kMaxPng=20*1024*1024;

// Brackets belong to the instrument layer. Construct them once on panel
// selection, behind the live PNL runs. Never copy cropped pieces of nearby
// decorative dials into the space between the instrument and the dashboard.
bool DrawPosts(const unsigned char* records,std::vector<unsigned char>& surface) {
  const int count=*records++;
  if (count>8) return false;
  for (int i=0;i<count;++i,records+=8) {
    unsigned short data[4];
    std::memcpy(data,records,sizeof(data));
    const int cx=data[0], top=data[1], base=data[2], half=data[3];
    if (cx<320 || cx>=2240 || top>=base || base>=height || half<15 || half>38)
      return false;
    const int end=(std::min)(height,base+19);
    for (int y=top;y<end;++y) {
      const bool flange=y>=base-6;
      const int widthAtY=half+(flange?16:(std::max)(0,18-(base-y))/2);
      for (int u=-widthAtY;u<=widthAtY;++u) {
        const int x=cx+u;
        if (x<320 || x>=2240) continue;
        const int edge=widthAtY-std::abs(u);
        int value=40+(widthAtY-u)*31/(2*widthAtY);
        if (edge<3 || y>=end-2) value=14;
        else if (edge<6) value=u<0?103:29;
        else if (flange) {
          if (y<base-3) value=114;
          const int dx=std::abs(u)-half+1, dy=y-base-6;
          const int d=dx*dx+dy*dy;
          if (d<=36) value=d>=23 || dy==0 ? 18 : 126-12*dy;
        } else if (edge>9 && edge<15) value=edge==14?90:23;
        else if (y<top+30) value=value*2/3;
        const int grain=((x*19+y*31+x*y*7)%9)-4;
        auto* pixel=surface.data()+4*(x+width*y);
        pixel[0]=static_cast<unsigned char>(value+grain);
        pixel[1]=static_cast<unsigned char>(value+grain-2);
        pixel[2]=static_cast<unsigned char>(value+grain-4);
        pixel[3]=255;
      }
    }
  }
  return true;
}

bool Hash(unsigned char* bytes,unsigned size,PanelHash& digest) {
  BCRYPT_ALG_HANDLE alg=nullptr;
  if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
  const auto status=BCryptHash(alg,nullptr,0,bytes,size,digest.data(),32);
  BCryptCloseAlgorithmProvider(alg,0);
  return status>=0;
}

bool Decode(unsigned char* bytes,unsigned size,std::vector<unsigned char>& rgba) {
  using Microsoft::WRL::ComPtr;
  const auto init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  if (FAILED(init) && init!=RPC_E_CHANGED_MODE) return false;
  struct Scope {
    bool close;
    ~Scope() { if (close) CoUninitialize(); }
  } scope{SUCCEEDED(init)};
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> converter;
  UINT count=0,w=0,h=0;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(factory.GetAddressOf()))) ||
      FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(bytes,size)) ||
      FAILED(factory->CreateDecoder(GUID_ContainerFormatPng,nullptr,&decoder)) ||
      FAILED(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand)) ||
      FAILED(decoder->GetFrameCount(&count)) || count!=1 ||
      FAILED(decoder->GetFrame(0,&frame)) ||
      FAILED(frame->GetSize(&w,&h)) || w!=width || h!=height ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                                   nullptr,0,WICBitmapPaletteTypeCustom))) return false;
  rgba.resize(width*height*4);
  return SUCCEEDED(converter->CopyPixels(nullptr,4*width,width*height*4,rgba.data()));
}
}  // namespace

PanelHash IdentifyPanel(std::FILE* source) noexcept {
  // Called only after the complete original file was read and validated.
  PanelHash key{};
  if (!source || std::fseek(source,0,SEEK_END)) return {};
  const auto bytes=std::ftell(source);
  if (bytes<1 || bytes>4*1024*1024 || std::fseek(source,0,SEEK_SET)) return {};
  try {
    std::vector<unsigned char> data(bytes);
    if (std::fread(data.data(),1,bytes,source)!=data.size() ||
        !Hash(data.data(),static_cast<unsigned>(bytes),key)) return {};
  } catch (...) { return {}; }
  return key;
}

bool ReadCockpit(const PanelHash& key,CockpitMaterial& result) {
  if (key==PanelHash{}) return false;
  wchar_t location[32768];
  const DWORD n=GetModuleFileNameW(nullptr,location,32768);
  if (!n || n>=32768) return false;
  std::wstring path(location,n);
  auto sep=path.find_last_of(L"\\/");
  if (sep==std::wstring::npos) return false;
  path.resize(sep+1);
  path+=L"cockpits-qhd\\";
  for (auto b:key) {
    path+=L"0123456789abcdef"[b>>4];
    path+=L"0123456789abcdef"[b&15];
  }
  path+=L".cabq";
  std::unique_ptr<std::FILE,decltype(&std::fclose)> file(_wfopen(path.c_str(),L"rb"),std::fclose);
  if (!file || std::fseek(file.get(),0,SEEK_END)) return false;
  const long bytes=std::ftell(file.get());
  if (bytes<static_cast<long>(kHeader+kMaskBytes+33) ||
      bytes>static_cast<long>(kHeader+kMaskBytes+kPosts+kMaxPng) ||
      std::fseek(file.get(),0,SEEK_SET)) return false;
  std::vector<unsigned char> data(bytes);
  PanelHash digest{};
  if (std::fread(data.data(),1,bytes,file.get())!=data.size() ||
      std::memcmp(data.data(),"CQH",3) || (data[3]!='1' && data[3]!='2') ||
      std::memcmp(data.data()+4,key.data(),32) ||
      !Hash(data.data()+kHeader,static_cast<unsigned>(bytes)-kHeader,digest) ||
      std::memcmp(data.data()+36,digest.data(),32)) return false;
  const unsigned extra=data[3]=='2'?kPosts:0;
  const unsigned offset=kHeader+kMaskBytes+extra;
  if (data.size()<offset+33 || data.size()>offset+kMaxPng) return false;
  auto* png=data.data()+offset;
  if (std::memcmp(png,"\x89PNG\r\n\x1a\n",8) || png[24]!=8 || png[25]!=6) return false;
  CockpitMaterial material;
  if (!Decode(png,static_cast<unsigned>(bytes)-offset,material.rgba)) return false;
  if (extra && !DrawPosts(png-extra,material.rgba)) return false;
  material.keep.resize(kMaskPixels);
  for (unsigned i=0;i<kMaskPixels;++i)
    material.keep[i]=(data[kHeader+(i>>3)]>>(i&7))&1;
  result=std::move(material);
  return true;
}
}  // namespace rr2nw_world
