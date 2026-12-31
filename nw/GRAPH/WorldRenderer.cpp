#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include "WorldRenderer.h"
#include "PresentationSchedule.h"
#include "WorldShaders.h"
#include "CockpitMaterial.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <unordered_map>
#include <vector>

namespace rr2nw_world {
namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using Byte = unsigned char;

struct Diagnostics {
  FILE* trace = nullptr;
  wchar_t capture[MAX_PATH]{};
  bool gameplay = false, baseline = false, lateWait = false;
  unsigned number = 0, capturedAt = 0;
  unsigned stills=0;
  bool series=false;
  std::uint64_t requestedTick=0, tick=0;
  double raster = 0, eye[3]{};
  Clock::time_point previous{};
  Diagnostics() {
    wchar_t path[MAX_PATH]{};
    const DWORD size=GetEnvironmentVariableW(L"RR2NW_FRAME_TRACE",path,MAX_PATH);
    if (size && size<MAX_PATH &&
        path[0] && _wfopen_s(&trace,path,L"wb")==0) {
      std::fprintf(trace,"# frame,tick,interval_ms,simulation_ms,scene_ms,raster_ms,hud_ms,present_ms,polygons,draws,eye_x,eye_y,eye_z,input_ms,wait_ms,late_ms,skipped,present_start_ms,present_end_ms,early_wait_ms,poll_ms\n");
      wchar_t mode[2]{};
      baseline=GetEnvironmentVariableW(L"RR2NW_TIMING_BASELINE",mode,2)==1 && mode[0]=='1';
      lateWait=mode[0]=='2';
      std::fprintf(trace,"# pacing %s\n",baseline?"legacy":lateWait?"deadline":"split");
      std::fprintf(trace,"# step,tick,arena_ms,controls_ms,people_ms,physics_ms,mechanisms_ms,movement_ms\n");
      if (GetEnvironmentVariableW(L"RR2NW_CAPTURE_BMP",capture,MAX_PATH) >= MAX_PATH)
        capture[0]=0;
      series=GetEnvironmentVariableW(L"RR2NW_CAPTURE_SERIES",mode,2)==1 && mode[0]=='1';
      const DWORD n=GetEnvironmentVariableW(L"RR2NW_CAPTURE_TICK",path,MAX_PATH);
      if (n && n<MAX_PATH) requestedTick=std::wcstoull(path,nullptr,10);
    }
  }
  ~Diagnostics() { if (trace) std::fclose(trace); }
  bool snapshot() const {
    return gameplay && capture[0] && tick>=requestedTick &&
        (!capturedAt || (series && stills<24 && number!=capturedAt));
  }
  void write(int w,int h,const void* data,unsigned stride) {
    FILE* file=nullptr;
    capturedAt=number;
    // A bounded sequence of unmodified frames from the same interactive session.
    // The first frame retains the single-capture filename and behaviour.
    wchar_t suffix[MAX_PATH+20]{};
    if (series) {
      if (stills) swprintf_s(suffix,L"%ls.%02u.bmp",capture,stills);
      requestedTick=tick+20;
    }
    if (_wfopen_s(&file,*suffix?suffix:capture,L"wb")!=0) { capture[0]=0; return; }
    BITMAPFILEHEADER head{};
    BITMAPINFOHEADER info{};
    head.bfType=0x4d42;
    head.bfOffBits=sizeof(head)+sizeof(info);
    head.bfSize=head.bfOffBits+w*h*4;
    info.biSize=sizeof(info); info.biWidth=w; info.biHeight=-h;
    info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
    bool ok=std::fwrite(&head,sizeof(head),1,file)==1 && std::fwrite(&info,sizeof(info),1,file)==1;
    for (int y=0; ok && y<h; ++y)
      ok=std::fwrite(static_cast<const Byte*>(data)+stride*y,4,w,file)==unsigned(w);
    ok=std::fclose(file)==0 && ok;
    if (series) {
      std::fprintf(trace,"# still,%u,%u,%llu,%d,%d,%d\n",stills,number,tick,w,h,int(ok));
      std::fflush(trace);
    }
    ++stills;
  }
};
Diagnostics& Log() { static Diagnostics stats; return stats; }

void Check(HRESULT result) {
  if (FAILED(result)) throw result;
}

using Milliseconds = std::chrono::duration<double,std::milli>;

struct Pacer {
  HANDLE timer=nullptr;
  PresentationSchedule schedule;
  Clock::time_point deadline{},submitted{},finished{};
  Clock::time_point poll{};
  double idleMs=0, earlyMs=0, lateMs=0, reserveMs=13.5;
  std::uint64_t skipped=0;
  bool armed=false;

  ~Pacer() { if (timer) CloseHandle(timer); }

  void startFrame() {
    armed=true;
    submitted=finished={};
    skipped=0;
    lateMs=0;
    const auto now=Clock::now();
    deadline=Log().baseline ? now+std::chrono::microseconds(12500) : schedule.Begin(now);
    // Leave time for a full simulation step even after a zero-step frame.
    // Heavy frames pull input earlier. Both waits share the same deadline.
    earlyMs=0;
    idleMs=0;
    if (!Log().baseline && !Log().lateWait && reserveMs<16.667) {
      const auto wake=deadline-std::chrono::duration_cast<Clock::duration>(Milliseconds(reserveMs));
      if (wake>now) earlyMs=waitUntil(wake);
    }
    poll=Clock::now();
  }

  double waitUntil(Clock::time_point target) {
    const auto start=Clock::now();
    if (!timer) {
      constexpr DWORD highResolution=0x00000002;
      timer=CreateWaitableTimerExW(nullptr,nullptr,highResolution,TIMER_MODIFY_STATE|SYNCHRONIZE);
      if (!timer) timer=CreateWaitableTimerW(nullptr,FALSE,nullptr);
    }
    const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(target-Clock::now()).count();
    if (ns>0) {
      LARGE_INTEGER due{};
      due.QuadPart=-std::max(1LL,ns/100);
      if (timer && SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE))
        WaitForSingleObject(timer,20);
      else Sleep(static_cast<DWORD>(ns/1000000));
    }
    return Milliseconds(Clock::now()-start).count();
  }

  void ready(ID3D11DeviceContext* context) {
    if (!armed) return;
    if (!Log().baseline) {
      // Allow the GPU to finish the scene during the wait. The discard
      // swap chain shares the window with GDI movies and the map.
      if (context && Clock::now()<deadline) context->Flush();
      idleMs=waitUntil(deadline);
    }
    submitted=Clock::now();
  }

  void complete() {
    if (!armed) return;
    finished=Clock::now();
    lateMs=Milliseconds(finished-deadline).count();
    if (!Log().baseline) {
      skipped=schedule.Presented(finished);
      const double workMs=Milliseconds(finished-poll).count()-idleMs;
      reserveMs=std::min(17.,std::max({13.5,reserveMs-.25,workMs+1.}));
    }
    armed=false;
  }
};

struct Vertex {
  float x,y,u,v,z,r,g,b;
  unsigned flags,offset,w,h,fill,blend,firstLight,count;
};
struct Light { float n[6],d[6],base; unsigned table; };
struct Frame {
  float w,h,hazeStart,hazeLength;
  int pitch;
  unsigned gouraud,haze,padding;
  float originX,originY,pad[2];
};
static_assert(sizeof(Vertex)==64 && sizeof(Light)==56 && sizeof(Frame)==48,"HLSL layout");
struct Buffer {
  ComPtr<ID3D11Buffer> data;
  ComPtr<ID3D11ShaderResourceView> view;
  unsigned bytes=0;
  void create(ID3D11Device* device,unsigned count,unsigned stride,DXGI_FORMAT format) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=count*stride;
    desc.Usage=D3D11_USAGE_DEFAULT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    if (format==DXGI_FORMAT_UNKNOWN) {
      desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride=stride;
    }
    Check(device->CreateBuffer(&desc,nullptr,data.ReleaseAndGetAddressOf()));
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format=format;
    srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
    srv.Buffer.NumElements=count;
    Check(device->CreateShaderResourceView(data.Get(),&srv,view.ReleaseAndGetAddressOf()));
    bytes=desc.ByteWidth;
  }
  void update(ID3D11DeviceContext* context,const void* source,unsigned size,unsigned offset=0) {
    if (!size) return;
    const D3D11_BOX box{offset,0,0,offset+size,1,1};
    context->UpdateSubresource(data.Get(),0,&box,source,0,0);
  }
};
struct Image {
  ComPtr<ID3D11Texture2D> data;
  ComPtr<ID3D11ShaderResourceView> view;
  void create(ID3D11Device* device,int w,int h,bool render=false) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width=w; d.Height=h;
    d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_R8_UINT;
    d.BindFlags=D3D11_BIND_SHADER_RESOURCE | (render ? D3D11_BIND_RENDER_TARGET : 0);
    Check(device->CreateTexture2D(&d,nullptr,&data));
    Check(device->CreateShaderResourceView(data.Get(),nullptr,&view));
  }
};

struct Timer {
  ComPtr<ID3D11Query> clock,start,stop;
  unsigned number=0;
  void create(ID3D11Device* device) {
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    Check(device->CreateQuery(&q,&clock));
    q.Query=D3D11_QUERY_TIMESTAMP;
    Check(device->CreateQuery(&q,&start));
    Check(device->CreateQuery(&q,&stop));
  }
  bool read(ID3D11DeviceContext* ctx) {
    if (!number) return true;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    UINT64 a=0,b=0;
    if (ctx->GetData(clock.Get(),&d,sizeof d,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
        ctx->GetData(start.Get(),&a,sizeof a,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
        ctx->GetData(stop.Get(),&b,sizeof b,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)
      return false;
    if (!d.Disjoint && d.Frequency && b>=a)
      std::fprintf(Log().trace,"# gpu,%u,%.5f\n",number,1000.*double(b-a)/double(d.Frequency));
    number=0;
    return true;
  }
};

struct Layer { unsigned first,end; D3D11_BOX rect; };
struct Stamp { unsigned offset,size,frame; };
class Renderer {
 public:
  Pacer pacer;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IDXGISwapChain> swap;
  ComPtr<ID3D11Texture2D> target;
  ComPtr<ID3D11RenderTargetView> output,indexTarget;
  ComPtr<ID3D11Texture2D> distanceMap,distanceRead;
  ComPtr<ID3D11RenderTargetView> distanceTarget;
  ComPtr<ID3D11VertexShader> project,cover;
  ComPtr<ID3D11PixelShader> shade,compose;
  ComPtr<ID3D11PixelShader> composeCabin;
  ComPtr<ID3D11ShaderResourceView> cabin;
  PanelHash attemptedPanel{};
  std::vector<Byte> panelKeep,previewRuns;
  bool panelDrawn=false;
  ComPtr<ID3D11RasterizerState> raster;
  ComPtr<ID3D11Buffer> constants,batch;
  Image indices,background,hud;
  Buffer pixelData,vertexData,lightData,dither;
  std::vector<Vertex> vertices;
  std::vector<Light> lights;
  std::vector<Layer> layers;
  // The legacy owner can recycle storage across levels. Compare bytes once
  // per visible allocation per frame before reusing its GPU copy.
  std::unordered_map<const Byte*,Stamp> stamps;
  std::vector<Byte> shadow;
  unsigned frame=0,draws=0,submitted=0;
  bool recording=false,pending=false,worldPresented=false;
  float originX=0,originY=0;
  DXGI_ADAPTER_DESC adapterDesc{};
  const Byte* lightTable=nullptr;
  Inspection inspection{};
  Timer samples[8];
  Timer* measuring=nullptr;
  static constexpr unsigned gouraud=768, haze=gouraud+4096, mix=haze+4096;
  static constexpr unsigned reserved=mix+8*32*256;
  static constexpr unsigned capacity=32*1024*1024;

  ComPtr<ID3DBlob> shader(const char* entry,const char* profile) {
    ComPtr<ID3DBlob> code,errors;
    HRESULT hr=D3DCompile(kWorldShaders,sizeof(kWorldShaders)-1,"WorldShaders.h",nullptr,nullptr,
        entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
    if (errors && Log().trace) std::fprintf(Log().trace,"# %s\n",static_cast<char*>(errors->GetBufferPointer()));
    Check(hr);
    return code;
  }
  explicit Renderer(HWND window) {
    DXGI_SWAP_CHAIN_DESC sc{};
    sc.BufferDesc.Width=width; sc.BufferDesc.Height=height;
    sc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    sc.SampleDesc.Count=1;
    sc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc.BufferCount=2;
    sc.OutputWindow=window; sc.Windowed=TRUE;
    sc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL required=D3D_FEATURE_LEVEL_11_0;
    if (window) {
      Check(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&required,1,
            D3D11_SDK_VERSION,&sc,&swap,&device,nullptr,&context));
    } else {
      Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&required,1,
            D3D11_SDK_VERSION,&device,nullptr,&context));
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width=width; desc.Height=height;
      desc.MipLevels=desc.ArraySize=1;
      desc.Format=sc.BufferDesc.Format;
      desc.SampleDesc=sc.SampleDesc;
      desc.BindFlags=D3D11_BIND_RENDER_TARGET;
      Check(device->CreateTexture2D(&desc,nullptr,&target));
      desc.Format=DXGI_FORMAT_R32_FLOAT;
      Check(device->CreateTexture2D(&desc,nullptr,&distanceMap));
      Check(device->CreateRenderTargetView(distanceMap.Get(),nullptr,&distanceTarget));
      desc.Usage=D3D11_USAGE_STAGING;
      desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
      Check(device->CreateTexture2D(&desc,nullptr,&distanceRead));
    }
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory> factory;
    Check(device.As(&dx));
    Check(dx->GetAdapter(&adapter));
    if (window) {
      Check(adapter->GetParent(IID_PPV_ARGS(&factory)));
      Check(factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER));
      Check(swap->GetBuffer(0,IID_PPV_ARGS(&target)));
    }
    Check(device->CreateRenderTargetView(target.Get(),nullptr,&output));
    indices.create(device.Get(),width,height,true);
    background.create(device.Get(),width,height);
    hud.create(device.Get(),640,480);
    Check(device->CreateRenderTargetView(indices.data.Get(),nullptr,&indexTarget));
    Check(adapter->GetDesc(&adapterDesc));
    if (Log().trace) {
      D3D11_TEXTURE2D_DESC world{},back{};
      indices.data->GetDesc(&world); target->GetDesc(&back);
      std::fprintf(Log().trace,"# d3d11 hardware %ls world=%ux%u swap=%ux%u\n",
                   adapterDesc.Description,world.Width,world.Height,back.Width,back.Height);
      for (auto& timer:samples) timer.create(device.Get());
    }
    const auto vs=shader("project","vs_5_0"),quad=shader("cover","vs_5_0");
    const auto ps=shader(window?"shade":"inspectWorld","ps_5_0"),post=shader("compose","ps_5_0");
    Check(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&project));
    Check(device->CreateVertexShader(quad->GetBufferPointer(),quad->GetBufferSize(),nullptr,&cover));
    Check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&shade));
    Check(device->CreatePixelShader(post->GetBufferPointer(),post->GetBufferSize(),nullptr,&compose));
    D3D11_RASTERIZER_DESC state{};
    state.FillMode=D3D11_FILL_SOLID; state.CullMode=D3D11_CULL_NONE; state.DepthClipEnable=TRUE;
    Check(device->CreateRasterizerState(&state,&raster));
    context->RSSetState(raster.Get());
    D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
    context->RSSetViewports(1,&vp);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth=sizeof(Frame); cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    Check(device->CreateBuffer(&cb,nullptr,&constants));
    cb.ByteWidth=16;
    Check(device->CreateBuffer(&cb,nullptr,&batch));
    context->VSSetConstantBuffers(1,1,batch.GetAddressOf());
    context->VSSetConstantBuffers(0,1,constants.GetAddressOf());
    context->PSSetConstantBuffers(0,1,constants.GetAddressOf());
    pixelData.create(device.Get(),capacity,1,DXGI_FORMAT_R8_UINT);
    dither.create(device.Get(),4096,4,DXGI_FORMAT_R32_SINT);
    vertexData.create(device.Get(),32768,sizeof(Vertex),DXGI_FORMAT_UNKNOWN);
    lightData.create(device.Get(),1024,sizeof(Light),DXGI_FORMAT_UNKNOWN);
    shadow.resize(reserved);
  }

  unsigned cache(const Byte* bytes,unsigned count) {
    auto& stamp=stamps[bytes];
    if (stamp.size!=count) {
      if (count>capacity-shadow.size()) throw E_OUTOFMEMORY;
      stamp={static_cast<unsigned>(shadow.size()),count,0};
      shadow.resize(shadow.size()+count);
    } else if (stamp.frame==frame) return stamp.offset;
    auto* copy=shadow.data()+stamp.offset;
    if (!stamp.frame || std::memcmp(copy,bytes,count)) {
      std::memcpy(copy,bytes,count);
      pixelData.update(context.Get(),bytes,count,stamp.offset);
    }
    stamp.frame=frame;
    return stamp.offset;
  }
  void begin(int x,int y,const Byte* light) {
    panelDrawn=false;
    if (distanceTarget) {
      const float blank[4]={};
      context->ClearRenderTargetView(distanceTarget.Get(),blank);
    }
    ++frame;
    submitted=draws=0;
    pending=false;
    recording=true;
    vertices.clear(); lights.clear(); layers.clear();
    if (shadow.size()>capacity/2) { stamps.clear(); shadow.resize(reserved); }
    lightTable=light;
    if (Log().trace && (originX!=x || originY!=y))
      std::fprintf(Log().trace,"# optical centre %d,%d at tick %llu\n",x,y,Log().tick);
    originX=float(x); originY=float(y);
  }
  void uploadFrame(const Tables& t) {
    if (!swap) {
      inspection.centreX=originX; inspection.centreY=originY;
      inspection.hazeStart=t.hazeStart; inspection.hazeLength=t.hazeLength;
      inspection.tables=14695981039346656037ull;
      const auto record=[&](const Byte* table,unsigned size) {
        if (table) for (unsigned i=0;i<size;++i)
          inspection.tables=(inspection.tables^table[i])*1099511628211ull;
      };
      record(t.haze,4096); record(t.gouraud,4096); record(lightTable,8*32*256);
    }
    auto* ctx=context.Get();
    const Frame values{float(width),float(height),t.hazeStart,t.hazeLength,t.ditherStride,
        t.gouraud ? gouraud : 0,t.haze && t.hazeStart>0 && t.hazeLength>0 ? haze : 0,0,originX,originY,{}};
    ctx->UpdateSubresource(constants.Get(),0,nullptr,&values,0,0);
    if (t.gouraud) pixelData.update(ctx,t.gouraud,4096,gouraud);
    if (t.haze) pixelData.update(ctx,t.haze,4096,haze);
    if (lightTable) pixelData.update(ctx,lightTable,8*32*256,mix);
    if (t.ditherStride) dither.update(ctx,t.dither,4096*4);
  }
  void submit(const Polygon& p) {
    ++submitted;
    Vertex v{};
    v.flags=p.type|(p.dither?16:0)|(p.haze?32:0);
    // Unhazed near faces still use the original fixed-point reciprocal Z.
    // Carry its exponent separately. Do not rescale any texture coordinates.
    if (!swap && !p.haze) v.flags|=static_cast<unsigned>(16+p.depthShift)<<8;
    v.fill=p.color|(p.opacity<<8);
    v.w=p.width; v.h=p.height;
    if (p.texture) v.offset=cache(p.texture,p.width*p.height);
    if (p.blend) v.blend=cache(p.blend,p.type==1 ? 256 : 4096);
    v.firstLight=static_cast<unsigned>(lights.size());
    for (int i=0;i<p.lightCount;++i) {
      const auto& l=p.lights[i];
      lights.push_back({{float(l.numeratorA),float(l.numeratorB0),float(l.numeratorB1),float(l.numeratorC2),float(l.numeratorC1),float(l.numeratorC0)},
        {float(l.denominatorA),float(l.denominatorB0),float(l.denominatorB1),float(l.denominatorC2),float(l.denominatorC1),float(l.denominatorC0)},
        float(l.fixedBase),mix+static_cast<unsigned>(l.mixTable-lightTable)});
    }
    v.count=p.lightCount;
    const unsigned first=static_cast<unsigned>(vertices.size());
    const bool perspective=p.type!=4 && p.type!=7;
    // Terrain and objects choose different fixed-point exponents within
    // one frame. Convert the entire projective tuple by the same factor.
    const float scale=p.haze ? std::ldexp(1.f,-16-p.depthShift) : 1.f;
    float x0=width,y0=height,x1=0,y1=0;
    auto add=[&](int i) {
      const auto& a=p.vertices[i];
      v.x=float(a.x); v.y=float(a.y); v.z=float(a.inverseZ)*scale;
      v.u=perspective ? float(a.uInverseZ)*scale : float(a.u);
      v.v=perspective ? float(a.vInverseZ)*scale : float(a.v);
      v.r=float(p.type==8?a.red:a.shade);
      v.g=float(a.green); v.b=float(a.blue);
      vertices.push_back(v);
      if (p.blend) {
        x0=std::min(x0,v.x+originX); y0=std::min(y0,v.y+originY);
        x1=std::max(x1,v.x+originX); y1=std::max(y1,v.y+originY);
      }
    };
    for (int i=2;i<p.count;++i) { add(0); add(i-1); add(i); }
    if (p.blend)
      layers.push_back({first,static_cast<unsigned>(vertices.size()),
        {unsigned(std::max(0.f,x0)),unsigned(std::max(0.f,y0)),0,
         unsigned(std::min(float(width),x1+1)),unsigned(std::min(float(height),y1+1)),1}});
  }

  template<class T> void upload(Buffer& b,const std::vector<T>& content) {
    const unsigned bytes=static_cast<unsigned>(content.size()*sizeof(T));
    if (bytes>b.bytes)
      b.create(device.Get(),static_cast<unsigned>(content.size()*2),sizeof(T),DXGI_FORMAT_UNKNOWN);
    b.update(context.Get(),content.data(),bytes);
  }
  void end(const Tables& t) {
    recording=false;
    uploadFrame(t);
    auto* ctx=context.Get();
    upload(vertexData,vertices); upload(lightData,lights);
    if (Log().trace && Log().gameplay) {
      Timer& timer=samples[frame%8];
      if (timer.read(ctx)) {
        measuring=&timer;
        timer.number=Log().number;
        ctx->Begin(timer.clock.Get()); ctx->End(timer.start.Get());
      }
    }
    ctx->VSSetShader(project.Get(),nullptr,0);
    ctx->PSSetShader(shade.Get(),nullptr,0);
    ctx->VSSetShaderResources(0,1,vertexData.view.GetAddressOf());
    ctx->PSSetShaderResources(1,1,pixelData.view.GetAddressOf());
    ctx->PSSetShaderResources(2,1,lightData.view.GetAddressOf());
    ctx->PSSetShaderResources(6,1,dither.view.GetAddressOf());
    ID3D11RenderTargetView* targets[]={indexTarget.Get(),distanceTarget.Get()};
    ctx->OMSetRenderTargets(distanceTarget?2:1,targets,nullptr);
    unsigned cursor=0;
    auto until=[&](unsigned end) {
      if (end<=cursor) return;
      // No input assembler vertex buffer: SV_VertexID is local to each draw.
      const unsigned range[4]={cursor,0,0,0};
      ctx->UpdateSubresource(batch.Get(),0,nullptr,range,0,0);
      ctx->Draw(end-cursor,0);
      ++draws;
      cursor=end;
    };
    // The retail tables map destination *indices*, not RGB alpha.
    // Break the ordered batch only when a polygon actually reads its background.
    ID3D11ShaderResourceView* empty=nullptr;
    for (const auto& layer:layers) {
      until(layer.first);
      const auto& box=layer.rect;
      ctx->OMSetRenderTargets(0,nullptr,nullptr);
      ctx->CopySubresourceRegion(background.data.Get(),0,box.left,box.top,0,indices.data.Get(),0,&box);
      ctx->PSSetShaderResources(3,1,background.view.GetAddressOf());
      ctx->OMSetRenderTargets(distanceTarget?2:1,targets,nullptr);
      until(layer.end);
      ctx->PSSetShaderResources(3,1,&empty);
    }
    until(static_cast<unsigned>(vertices.size()));
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    ctx->VSSetShaderResources(0,1,&empty);
    if (measuring) {
      ctx->End(measuring->stop.Get()); ctx->End(measuring->clock.Get());
      measuring=nullptr;
    }
    pending=true;
  }
  void readback(Byte* preview,Byte* image=nullptr) {
    auto* source=preview ? indices.data.Get() : target.Get();
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;
    desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ; desc.MiscFlags=0;
    ComPtr<ID3D11Texture2D> staging;
    Check(device->CreateTexture2D(&desc,nullptr,&staging));
    context->CopyResource(staging.Get(),source);
    D3D11_MAPPED_SUBRESOURCE data{};
    Check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&data));
    if (image) {
      for (unsigned y=0;y<height;++y)
        std::memcpy(image+4*width*y,static_cast<const Byte*>(data.pData)+y*data.RowPitch,4*width);
    } else if (preview) {
      for (unsigned y=0; y<480; ++y) {
        const auto* row=static_cast<const Byte*>(data.pData)+(3*y+1)*data.RowPitch;
        for (unsigned x=0; x<640; ++x,++preview)
          if (!*preview) *preview=row[(width-3*640)/2+3*x+1];
      }
    } else {
      Log().write(width,height,data.pData,data.RowPitch);
    }
    context->Unmap(staging.Get(),0);
  }
  PanelRetention selectPanel(const PanelHash& key) {
    if (!pending || key==PanelHash{}) return {};
    if (key!=attemptedPanel) {
      attemptedPanel=key;
      cabin.Reset();
      CockpitMaterial material;
      if (!ReadCockpit(key,material)) return {};
      const int x=int(originX), y=int(originY);
      if (x<0 || x>=width || y<0 || y>=height || material.rgba[4*(x+y*width)+3]) return {};
      if (!composeCabin) {
        auto ps=shader("composeCabin","ps_5_0");
        Check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&composeCabin));
      }
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width=width; desc.Height=height;
      desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
      desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.Usage=D3D11_USAGE_IMMUTABLE;
      desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA data{material.rgba.data(),width*4,0};
      ComPtr<ID3D11Texture2D> texture;
      Check(device->CreateTexture2D(&desc,&data,&texture));
      panelKeep=std::move(material.keep);
      previewRuns.resize(640*480);
      Check(device->CreateShaderResourceView(texture.Get(),nullptr,&cabin));
    }
    if (!cabin) return {};
    panelDrawn=true;
    std::fill(previewRuns.begin(),previewRuns.end(),0);
    return {panelKeep.data(),previewRuns.data()};
  }
  void composite(const Byte* overlay,const Byte* palette) {
    pending=false;
    auto* ctx=context.Get();
    pixelData.update(ctx,palette,768);
    ctx->UpdateSubresource(hud.data.Get(),0,nullptr,overlay,640,0);
    ctx->OMSetRenderTargets(1,output.GetAddressOf(),nullptr);
    ctx->VSSetShader(cover.Get(),nullptr,0);
    ctx->PSSetShader(panelDrawn?composeCabin.Get():compose.Get(),nullptr,0);
    if (panelDrawn) ctx->PSSetShaderResources(7,1,cabin.GetAddressOf());
    ctx->PSSetShaderResources(4,1,indices.view.GetAddressOf());
    ctx->PSSetShaderResources(5,1,hud.view.GetAddressOf());
    ctx->Draw(3,0);
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    ID3D11ShaderResourceView* empty[7]{};
    ctx->PSSetShaderResources(1,7,empty);
  }
  void present(const Byte* overlay,const Byte* palette) {
    composite(overlay,palette);
    auto* ctx=context.Get();
    if (Log().snapshot()) readback(nullptr);
    pacer.ready(ctx);
    Check(swap->Present(0,0));
    pacer.complete();
    worldPresented=true;
  }
};

std::unique_ptr<Renderer> active;
bool failed=false;
void Fail(HRESULT hr) {
  if (Log().trace) std::fprintf(Log().trace,"# d3d11 failure 0x%08lx\n",hr);
  active.reset();
  failed=true;
}
}  // namespace

void TraceCockpit(const PanelHash& key,double speed,int rounds,int capacity,bool reticle) noexcept {
  auto& log=Log();
  if (!log.series || !log.snapshot()) return;
  std::fprintf(log.trace,"# panel,%u,%llu,%.6f,%d,%d,%d,",log.number,log.tick,speed,rounds,capacity,int(reticle));
  for (auto b:key) std::fprintf(log.trace,"%02x",unsigned(b));
  std::fputc('\n',log.trace);
}
PanelRetention SelectCockpit(const PanelHash& key) noexcept {
  if (!active) return {};
  try { return active->selectPanel(key); }
  catch (...) {
    // Keep the live world and unmodified PNL when the optional layer fails.
    active->panelDrawn=false;
    active->cabin.Reset();
    return {};
  }
}
bool EnableInspection() {
  if (active || failed) return false;
  try { active.reset(new Renderer(nullptr)); }
  catch (HRESULT hr) { Fail(hr); }
  return !!active;
}
bool CaptureInspection(const Byte* overlay,const Byte* palette,Byte* bgra,unsigned bytes,Inspection& info) {
  if (!active || active->swap || !active->pending || !active->draws || !overlay || !palette ||
      !bgra || bytes!=width*height*4) return false;
  try {
    active->composite(overlay,palette);
    active->readback(nullptr,bgra);
    info=active->inspection;
    info.cabin=active->panelDrawn;
    auto* ctx=active->context.Get();
    info.depth.resize((width/8)*(height/8));
    ctx->CopyResource(active->distanceRead.Get(),active->distanceMap.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    Check(ctx->Map(active->distanceRead.Get(),0,D3D11_MAP_READ,0,&map));
    for (unsigned y=4;y<height;y+=8) {
      const auto* row=reinterpret_cast<const float*>(static_cast<const Byte*>(map.pData)+y*map.RowPitch);
      for (unsigned x=4;x<width;x+=8) info.depth[(y/8)*(width/8)+x/8]=row[x];
    }
    ctx->Unmap(active->distanceRead.Get(),0);
    info.draws=active->draws; info.polygons=active->submitted;
    for (unsigned i=0;i<768;++i) info.tables=(info.tables^palette[i])*1099511628211ull;
    return true;
  } catch (HRESULT hr) { Fail(hr); return false; }
}
bool Enable(void* window) {
  if (!window || failed) return false;
  if (!active) {
    try { active.reset(new Renderer(static_cast<HWND>(window))); }
    catch (HRESULT hr) { Fail(hr); }
    catch (const std::bad_alloc&) { Fail(E_OUTOFMEMORY); }
  }
  return active!=nullptr;
}
void Shutdown() { active.reset(); failed=false; }
bool Available() { return !!active; }
bool Recording() { return active && active->recording; }
bool Pending() { return active && active->pending; }
void BeginInteractiveFrame() { if (active) active->pacer.startFrame(); }
void EndInteractiveFrame() {
  if (!active) return;
  auto& pacing=active->pacer;
  if (pacing.armed) {
    // The map bypasses the D3D compositor. Limit it once at the loop boundary.
    pacing.ready(nullptr);
    pacing.complete();
  }
  if (Log().baseline) pacing.waitUntil(pacing.deadline);
}
void Begin(int x,int y,const Byte* light) { active->begin(x,y,light); }
void Clear(unsigned char color) {
  const float c[]={float(color),0,0,0};
  active->context->ClearRenderTargetView(active->indexTarget.Get(),c);
}
void Submit(const Polygon& p) {
  try { active->submit(p); }
  catch (HRESULT hr) { Fail(hr); }
  catch (const std::bad_alloc&) { Fail(E_OUTOFMEMORY); }
}
void End(const Tables& t) {
  if (!active) return;
  try { active->end(t); }
  catch (HRESULT hr) { Fail(hr); }
}
bool Present(const Byte* overlay,const Byte* palette) {
  if (!active || !active->swap) return false;
  try { active->present(overlay,palette); return true; }
  catch (HRESULT hr) { Fail(hr); return false; }
}
const wchar_t* Adapter() { return active ? active->adapterDesc.Description : L""; }
bool HasWorldFrame() { return active && active->worldPresented; }
void SoftwareFrame() { if (active) active->worldPresented=false; }
bool CompositePreview(Byte* overlay) {
  if (!overlay || !HasWorldFrame()) return false;
  if (active->panelDrawn)
    for (unsigned i=0;i<640*480;++i)
      if (!overlay[i]) overlay[i]=active->previewRuns[i];
  try { active->readback(overlay); return true; }
  catch (HRESULT) { return false; }
}
bool Tracing() { return Log().trace!=nullptr; }
void StartSample(bool gameplay, std::uint64_t tick) {
  auto& log=Log();
  if (!log.trace) return;
  log.gameplay=gameplay;
  log.tick=tick;
  if (gameplay) ++log.number;
  else log.previous={};
  log.raster=0;
}
void TraceRaster(double us) { Log().raster+=us; }
void TraceEye(double x,double y,double z) {
  auto& log=Log();
  log.eye[0]=x; log.eye[1]=y; log.eye[2]=z;
}
void TraceDrive(bool forward, std::uint64_t tick) {
  if (auto* file=Log().trace)
    std::fprintf(file,"# drive,%llu,%d,%.5f\n",tick,forward,Milliseconds(Clock::now().time_since_epoch()).count());
}
void TraceBody(std::uint64_t tick, double x, double y, double z) {
  if (auto* file=Log().trace)
    std::fprintf(file,"# body,%llu,%.6f,%.6f,%.6f,%.5f\n",tick,x,y,z,Milliseconds(Clock::now().time_since_epoch()).count());
}
void TraceStep(std::uint64_t tick,double arena,double controls,double people,
               double physics,double mechanisms,double total) {
  auto& log=Log();
  if (log.trace)
    std::fprintf(log.trace,"# step,%llu,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
                 tick,arena,controls,people,physics,mechanisms,total);
}
void EndSample(double inputMs,double simulationMs,double sceneMs,double hudMs,double presentMs,double tick,
               const Byte* screen,const Byte* palette) {
  auto& log=Log();
  if (!log.trace || !log.gameplay) return;
  const Pacer* p=active && active->pacer.finished!=Clock::time_point{} ? &active->pacer : nullptr;
  const auto now=p ? p->finished : Clock::now();
  const double dt=log.previous==Clock::time_point{} ? 0 :
      std::chrono::duration<double,std::milli>(now-log.previous).count();
  log.previous=now;
  std::fprintf(log.trace,"%u,%.0f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%u,%u,%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%llu,%.5f,%.5f,%.5f,%.5f\n",
      log.number,tick,dt,simulationMs,sceneMs,log.raster*.001,hudMs,
      presentMs-(p && !log.baseline ? p->idleMs : 0.),
      active ? active->submitted : 0,active ? active->draws : 0,
      log.eye[0],log.eye[1],log.eye[2],inputMs,p ? p->idleMs : 0.,p ? p->lateMs : 0.,
      p ? p->skipped : 0ULL,p ? Milliseconds(p->submitted.time_since_epoch()).count() : 0.,
      Milliseconds(now.time_since_epoch()).count(),p ? p->earlyMs : 0.,
      p ? Milliseconds(p->poll.time_since_epoch()).count() : 0.);
  if (log.snapshot() && !active) {
    std::vector<Byte> bgra(640*480*4);
    for (unsigned i=0;i<640*480;++i) {
      const auto* color=palette+3*screen[i];
      for (int k=0;k<3;++k) bgra[4*i+k]=color[2-k];
      bgra[4*i+3]=255;
    }
    log.write(640,480,bgra.data(),640*4);
  }
}
}  // namespace rr2nw_world
