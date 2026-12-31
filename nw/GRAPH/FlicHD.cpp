#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <share.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include "FlicHD.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace rr2nw_flic {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr unsigned kPixels=width*height, kBytes=kPixels*3/2;
constexpr int kColumns=640, kRows=480;
constexpr DWORD kVideo=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct Clip {
  const char* stem;
  int frames;
  const char* original;
  const char* movie;
};
constexpr Clip clips[]={
#include "FlicSet.inc"
};

const Clip* Lookup(const char* name,int frames) {
  if (!name) return nullptr;
  const char* leaf=name;
  for (auto p=name;*p;++p) if (*p=='/' || *p=='\\') leaf=p+1;
  for (const auto& c:clips) {
    const auto n=std::strlen(c.stem);
    if (frames==c.frames && *c.movie && !_strnicmp(c.stem,leaf,n) &&
        !_stricmp(leaf+n,".flc")) return &c;
  }
  return nullptr;
}

// Validate the actual resolved source. In particular a differently authored
// file in a mod can reuse the retail filename and frame count.
bool Matches(std::FILE* file,const char* expected) {
  if (!file || std::strlen(expected)!=64) return false;
  const long original=std::ftell(file);
  if (original<0 || std::fseek(file,0,SEEK_SET)) return false;
  BCRYPT_ALG_HANDLE algorithm=nullptr;
  BCRYPT_HASH_HANDLE hash=nullptr;
  bool ok=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0 &&
          BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0;
  std::array<Byte,32768> block;
  std::array<Byte,32> result{};
  unsigned total=0;
  while (ok) {
    const auto size=static_cast<ULONG>(std::fread(block.data(),1,block.size(),file));
    total+=size;
    ok=total<=64*1024*1024 && BCryptHashData(hash,block.data(),size,0)>=0;
    if (size<block.size()) break;
  }
  ok=ok && std::feof(file) && !std::ferror(file) &&
     BCryptFinishHash(hash,result.data(),static_cast<ULONG>(result.size()),0)>=0;
  if (hash) BCryptDestroyHash(hash);
  if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
  if (std::fseek(file,original,SEEK_SET) || !ok) return false;
  constexpr char hex[]="0123456789abcdef";
  for (unsigned i=0;i<result.size();++i)
    if (hex[result[i]>>4]!=expected[i*2] || hex[result[i]&15]!=expected[i*2+1]) return false;
  return true;
}

std::wstring PathFor(const Clip& clip) {
  wchar_t filename[32768]{};
  const auto n=GetModuleFileNameW(nullptr,filename,32768);
  if (!n || n>=32768) return {};
  std::wstring file(filename,n);
  const auto slash=file.find_last_of(L"\\/");
  if (slash==std::wstring::npos) return {};
  file.resize(slash+1);
  file+=L"flic-hd\\";
  for (auto p=clip.stem;*p;++p) file+=wchar_t(*p);
  return file+L".mp4";
}

// Do not import Media Foundation at loader time. Windows N without its
// optional codecs must be able to run the original FLC player.
struct Library {
  HMODULE handle;
  explicit Library(const wchar_t* name):handle(LoadLibraryExW(name,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
  ~Library() { if (handle) FreeLibrary(handle); }
  template<class T> T get(const char* name) const {
    T fn=nullptr;
    const auto proc=handle ? GetProcAddress(handle,name) : nullptr;
    static_assert(sizeof(fn)==sizeof(proc),"unexpected function pointer");
    std::memcpy(&fn,&proc,sizeof(fn));
    return fn;
  }
};

bool VideoType(IMFMediaType* type,const GUID& format) {
  GUID subtype{};
  UINT32 w=0,h=0;
  return type && SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE,&subtype)) && subtype==format &&
         SUCCEEDED(MFGetAttributeSize(type,MF_MT_FRAME_SIZE,&w,&h)) && w==width && h==height;
}

struct Player {
  const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  Library platform{L"mfplat.dll"}, inputs{L"mfreadwrite.dll"};
  decltype(&MFShutdown) shutdown=nullptr;
  ComPtr<IMFSourceReader> reader;
  std::vector<Byte> image;
  LONGLONG origin=0;
  ~Player() {
    reader.Reset();
    if (shutdown) shutdown();
    if (SUCCEEDED(com)) CoUninitialize();
  }
  bool open(const std::wstring& file) {
    const auto start=platform.get<decltype(&MFStartup)>("MFStartup");
    const auto stop=platform.get<decltype(&MFShutdown)>("MFShutdown");
    const auto media=platform.get<decltype(&MFCreateMediaType)>("MFCreateMediaType");
    const auto create=inputs.get<decltype(&MFCreateSourceReaderFromURL)>("MFCreateSourceReaderFromURL");
    if ((FAILED(com) && com!=RPC_E_CHANGED_MODE) || !start || !stop || !media || !create ||
        FAILED(start(MF_VERSION,MFSTARTUP_FULL))) return false;
    shutdown=stop;
    ComPtr<IMFMediaType> source,requested,decoded;
    UINT32 rate=0,scale=0;
    if (FAILED(create(file.c_str(),nullptr,&reader)) ||
        FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE)) ||
        FAILED(reader->SetStreamSelection(kVideo,TRUE)) ||
        FAILED(reader->GetNativeMediaType(kVideo,0,&source)) ||
        !VideoType(source.Get(),MFVideoFormat_H264) ||
        FAILED(MFGetAttributeRatio(source.Get(),MF_MT_FRAME_RATE,&rate,&scale)) ||
        !scale || rate!=15ull*scale || FAILED(media(&requested)) ||
        FAILED(requested->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) ||
        FAILED(requested->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12)) ||
        FAILED(reader->SetCurrentMediaType(kVideo,nullptr,requested.Get())) ||
        FAILED(reader->GetCurrentMediaType(kVideo,&decoded)) ||
        !VideoType(decoded.Get(),MFVideoFormat_NV12)) return false;
    image.resize(kBytes);
    return true;
  }
  bool read(int index,std::FILE* trace) {
    ComPtr<IMFSample> sample;
    DWORD flags=0;
    LONGLONG timestamp=0;
    const auto hr=reader->ReadSample(kVideo,0,nullptr,&flags,&timestamp,&sample);
    if (trace && (!sample || flags || !index || FAILED(hr)))
      std::fprintf(trace,"read frame=%d status=%08lx flags=%lx pts=%lld sample=%d\n",
                   index,static_cast<unsigned long>(hr),flags,timestamp,int(bool(sample)));
    // The system MPEG-4 source can report a non-zero presentation origin
    // for reordered H.264 pictures. Only relative times define the cadence.
    if (!index) origin=timestamp;
    if (FAILED(hr)
        || !sample || (flags & (MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_STREAMTICK)) ||
        std::abs(double(timestamp)-double(origin)-index*(10000000./15))>10000.) return false;
    if (flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
      ComPtr<IMFMediaType> current;
      if (FAILED(reader->GetCurrentMediaType(kVideo,&current)) ||
          !VideoType(current.Get(),MFVideoFormat_NV12)) return false;
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
    ComPtr<IMF2DBuffer> flat;
    DWORD size=0;
    if (SUCCEEDED(buffer.As(&flat))) {
      if (FAILED(flat->GetContiguousLength(&size))) return false;
      if (trace && (!index || size!=kBytes)) std::fprintf(trace,"2D bytes=%lu\n",size);
      return size==kBytes && SUCCEEDED(flat->ContiguousCopyTo(image.data(),kBytes));
    }
    BYTE* data=nullptr;
    if (FAILED(buffer->Lock(&data,nullptr,&size))) return false;
    if (trace && (!index || size!=kBytes)) std::fprintf(trace,"1D bytes=%lu\n",size);
    if (size==kBytes) std::memcpy(image.data(),data,kBytes);
    return SUCCEEDED(buffer->Unlock()) && size==kBytes;
  }
};

inline Byte channel(int v) {
  return static_cast<Byte>((std::max)(0,(std::min)(255,(v+512)>>10)));
}

// BT.709 limited-range NV12, explicit coefficients independent of graphics
// driver colour defaults. The master has no sound, text or presentation clock.
void Convert(const Byte* nv,Byte* dst) {
  for (int y=0;y<height;++y) {
    const auto* uv=nv+kPixels+(y/2)*width;
    const auto* luma=nv+y*width;
    for (int x=0;x<width;x+=2) {
      const int cb=int(uv[x])-128, cr=int(uv[x+1])-128;
      for (int i=0;i<2;++i) {
        const int l=1192*(int(luma[x+i])-16);
        *dst++=channel(l+2163*cb);
        *dst++=channel(l-218*cb-546*cr);
        *dst++=channel(l+1836*cr);
        *dst++=255;
      }
    }
  }
}

struct Frame {
  std::vector<Byte> bgra,original;
  Byte* target=nullptr;
  bool ready=false,shown=false;
  int x=0,y=0,w=0,h=0;
  unsigned subtitles=0;
  void restore() {
    if (!target) return;
    for (int i=0;i<kRows*kColumns;++i) if (!target[i]) target[i]=original[i];
    target=nullptr;
  }
};
thread_local Frame* pending=nullptr;
} // namespace

Cadence::Cadence() noexcept
    : timer_(CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_MODIFY_STATE|SYNCHRONIZE)),
      start_(std::chrono::steady_clock::now()) {
  if (!timer_) timer_=CreateWaitableTimerW(nullptr,FALSE,nullptr);
}

Cadence::~Cadence() {
  if (timer_) CloseHandle(timer_);
}

void Cadence::Wait() noexcept {
  using namespace std::chrono;
  // The legacy timer samples GetTickCount. Restarting a 1/15 s wait on each
  // of those coarse ticks turned a 66.7 ms period into about 78 ms on Windows.
  // Keep absolute deadlines and rebase after a long suspension without
  // dropping an authored picture or playing a burst of overdue frames.
  const auto due=start_+nanoseconds(1000000000LL*(++frames_)/15);
  const auto now=steady_clock::now();
  if (now>due+milliseconds(34)) {
    start_=now;
    frames_=0;
    return;
  }
  while (true) {
    const auto ns=duration_cast<nanoseconds>(due-steady_clock::now()).count();
    if (ns<=0) return;
    LARGE_INTEGER relative{};
    relative.QuadPart=-(std::max)(1LL,ns/100);
    if (timer_ && SetWaitableTimer(timer_,&relative,0,nullptr,nullptr,FALSE) &&
        WaitForSingleObject(timer_,100)!=WAIT_FAILED) continue;
    Sleep((std::max)(1L,static_cast<LONG>(ns/1000000)));
  }
}

struct Picture::Decoder {
  const Clip* clip=nullptr;
  std::unique_ptr<Player> player;
  std::unique_ptr<std::FILE,decltype(&std::fclose)> trace{nullptr,std::fclose};
  Frame frame;
  int next=0;
  bool primed=false;
  void report(const char* event) {
    if (trace) {
      const auto now=std::chrono::steady_clock::now().time_since_epoch();
      const double ms=std::chrono::duration<double,std::milli>(now).count();
      std::fprintf(trace.get(),"%s %s index=%d pixels=%u rect=%d,%d,%d,%d ms=%.3f\n",
                   clip->stem,event,next,frame.subtitles,frame.x,frame.y,frame.w,frame.h,ms);
      std::fflush(trace.get());
    }
  }
  bool init(std::FILE* original,const Clip* source) {
    clip=source;
    wchar_t log[1024];
    const auto n=GetEnvironmentVariableW(L"RR2NW_FLIC_TRACE",log,1024);
    if (n && n<1024) trace.reset(_wfopen(log,L"ab"));
    report("request");
    const auto file=PathFor(*clip);
    std::unique_ptr<std::FILE,decltype(&std::fclose)> movie(_wfsopen(file.c_str(),L"rb",_SH_DENYWR),std::fclose);
    if (!movie) { report("absent"); return false; }
    if (!Matches(original,clip->original)) { report("source"); return false; }
    if (!Matches(movie.get(),clip->movie)) { report("integrity"); return false; }
    player.reset(new Player);
    if (!player->open(file)) { report("unavailable"); return false; }
    frame.bgra.resize(kPixels*4);
    frame.original.resize(kRows*kColumns);
    return true;
  }
};

Sequence::~Sequence() {
  for (auto* p:prepared_) delete p;
}

void Sequence::Prepare(std::FILE* original,const char* name,int count,int w,int h) noexcept {
  if (Full() || w!=320 || h!=240 || !original) return;
  const auto clip=Lookup(name,count);
  if (!clip) return;
  try {
    std::unique_ptr<Picture::Decoder> d(new Picture::Decoder);
    if (d->init(original,clip)) {
      d->primed=d->player->read(0,d->trace.get());
      d->report(d->primed ? "primed" : "unavailable");
    }
    // A rejected movie is already known to require the original player.
    // Don't pay for another attempt after starting a synchronized sound.
    if (!d->primed) d->player.reset();
    prepared_[used_++]=d.release();
  } catch (...) {}
}

Picture::Picture(std::FILE* original,const char* name,int count,int w,int h,Sequence* sequence) noexcept {
  if (w!=320 || h!=240 || !original) return;
  const auto clip=Lookup(name,count);
  if (!clip) return;
  try {
    if (sequence) {
      for (auto& p:sequence->prepared_) {
        if (!p || p->clip!=clip) continue;
        std::unique_ptr<Decoder> ready(p);
        p=nullptr;
        if (!ready->primed) return;
        if (!Matches(original,clip->original)) { ready->report("source"); return; }
        decoder_=ready.release();
        decoder_->report("open");
        return;
      }
    }
    std::unique_ptr<Decoder> d(new Decoder);
    if (d->init(original,clip)) {
      decoder_=d.release();
      decoder_->report("open");
    }
  } catch (...) {}
}
Picture::~Picture() {
  End();
  if (decoder_) decoder_->report("close");
  delete decoder_;
}

void Picture::Begin(int index,Byte* screen,int w,int h) noexcept {
  if (!decoder_ || !decoder_->player) return;
  auto& d=*decoder_;
  bool decoded=false;
  if (index==d.next && !pending && screen && w==kColumns && h==kRows) {
    try { decoded=(d.primed && index==0) || d.player->read(index,d.trace.get()); } catch (...) {}
  }
  if (!decoded) {
    d.report("fallback");
    d.player.reset();
    return;
  }
  Convert(d.player->image.data(),d.frame.bgra.data());
  std::memcpy(d.frame.original.data(),screen,d.frame.original.size());
  // GameConsole uses transparent label zero. Isolate its single draw even
  // where the glyph happens to have the same index as an underlying pixel.
  std::memset(screen,0,d.frame.original.size());
  d.frame.target=screen;
  d.frame.ready=d.frame.shown=false;
  d.frame.subtitles=0;
  pending=&d.frame;
}

const Byte* Composite(Byte* screen,int w,int h,const Byte* palette) noexcept {
  if (!pending || !screen || !palette || pending->target!=screen || w!=kColumns || h!=kRows)
    return nullptr;
  for (int y=0;y<kRows;++y) for (int x=0;x<kColumns;++x) {
    const auto label=screen[y*kColumns+x];
    if (!label) continue;
    const auto ink=palette+4*label;
    ++pending->subtitles;
    for (int i=0;i<3;++i) {
      auto dst=pending->bgra.data()+4*((3*y+i)*width+3*x);
      for (int j=0;j<3;++j,dst+=4) {
        dst[0]=ink[0]; dst[1]=ink[1]; dst[2]=ink[2]; dst[3]=255;
      }
    }
  }
  pending->restore();
  pending->ready=true;
  return pending->bgra.data();
}

void Presented(bool hd,int x,int y,int w,int h) noexcept {
  if (!pending) return;
  pending->shown=hd;
  pending->x=x; pending->y=y;
  pending->w=w; pending->h=h;
}

void Picture::End() noexcept {
  if (!decoder_ || pending!=&decoder_->frame) return;
  auto& d=*decoder_;
  pending=nullptr;
  d.frame.restore();
  d.report(d.frame.shown ? "hd" : "original");
  if (!d.frame.ready || !d.frame.shown) d.player.reset();
  ++d.next;
}

} // namespace rr2nw_flic
