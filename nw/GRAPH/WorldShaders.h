#pragma once

// Kept in the executable so portable playtests need no shader search path.
static constexpr const char kWorldShaders[] = R"hlsl(
struct Vertex {
    float2 pos;
    float3 stq;
    float3 color;
    uint4 image;  // material flags, byte offset, width, height
    uint4 extra;  // fill, alpha table, first light, light count
};
struct Light {
    float4 a, b, c;
    float base;
    uint table;
};
StructuredBuffer<Vertex> vertices : register(t0);
Buffer<uint> pixels : register(t1);
StructuredBuffer<Light> lights : register(t2);
Texture2D<uint> backdrop : register(t3);
Texture2D<uint> world : register(t4);
Texture2D<uint> hud : register(t5);
Buffer<int> ditherTable : register(t6);
Texture2D<float4> cockpit : register(t7);
cbuffer Frame : register(b0) {
    float2 size;
    float hazeStart, hazeLength;
    int pitch;
    uint gouraudBase, hazeBase, padding;
    float2 origin;
};

struct Varying {
    float4 pos : SV_Position;
    noperspective float3 stq : TEXCOORD0;
    noperspective float3 color : TEXCOORD1;
    nointerpolation uint4 image : TEXCOORD2;
    nointerpolation uint4 extra : TEXCOORD3;
};
cbuffer Batch : register(b1) { uint firstVertex; }
Varying project(uint index : SV_VertexID) {
    Vertex v = vertices[firstVertex + index];
    Varying o;
    o.pos = float4((v.pos + origin - size*.5) * float2(2,-2) / size, 0, 1);
    o.stq = v.stq;
    o.color = v.color;
    o.image = v.image;
    o.extra = v.extra;
    return o;
}
float3 palette(uint i) {
    return float3(pixels[3*i], pixels[3*i+1], pixels[3*i+2]);
}
uint shade(Varying v) : SV_Target {
    uint flags = v.image.x;
    uint type = flags & 15;
    uint ink = v.extra.x & 255;
    if (type == 12) {
        float radius = float(v.extra.x >> 8);
        if (dot(v.stq.xy,v.stq.xy) > radius*radius) discard;
    }
    if (v.image.z != 0) {
        float2 uv = v.stq.xy;
        if (type != 4 && type != 7) uv /= v.stq.z;
        uint2 cell = uint2(clamp(uv, 0, float2(v.image.zw)-1));
        uint address = cell.y * v.image.z + cell.x;
        if (flags & 16) {
            uint2 phase = uint2(frac(uv) * 64);
            int delta = ditherTable[phase.x * 64 + phase.y];
            int row = delta / pitch;
            int shifted = int(address) + row * (int(v.image.z) - pitch) + delta;
            if (uint(shifted) < v.image.z*v.image.w) address = uint(shifted);
        }
        ink = pixels[v.image.y + address];
        if ((type == 5 || type == 7 || type == 10) && ink == 0) discard;
    }
    if ((type == 2 || type == 11) && gouraudBase != 0)
        ink = pixels[gouraudBase + 16*ink + uint(clamp(v.color.x+.5,0,15))];
    if (type == 8) {
        float dist = 1e10;
        [loop] for (uint i=0;i<256;i++) {
            float3 d = v.color - palette(i);
            if (dot(d,d)<dist) { ink=i; dist=dot(d,d); }
        }
    }
    if (type == 1 || type == 6) {
        uint alpha = type == 6 ? min(ink,15u) : 0;
        uint opacity = v.extra.x >> 8;
        if (type == 6 && opacity < 15) alpha = (opacity*(alpha+1)) >> 4;
        ink = pixels[v.extra.y + alpha*256 + backdrop.Load(int3(v.pos.xy,0))];
    }
    float2 xy = floor(v.pos.xy) - origin;
    float4 p = float4(xy.x*xy.x, xy.x*xy.y, xy.x, xy.y*xy.y);
    for (uint k=0; k<v.extra.w; ++k) {
        Light l = lights[v.extra.z+k];
        float n = dot(l.a,p) + dot(l.b.xy,float2(xy.y,1));
        float d = dot(float4(l.b.zw,l.c.xy),p) + dot(l.c.zw,float2(xy.y,1));
        if (abs(d) > 1e-9) {
            uint amount = uint(clamp((n/d-l.base)/65536+.5,0,31));
            if (amount != 0) ink = pixels[l.table + 256*amount + ink];
        }
    }
    if ((flags & 32) && hazeBase != 0 && v.stq.z > 0) {
        float distance = 1 / v.stq.z;
        if (distance > hazeStart) {
            uint layer = uint(clamp((hazeStart+hazeLength-distance)*16/hazeLength,0,15));
            ink = pixels[hazeBase + layer*256 + ink];
        }
    }
    return ink;
}

// Only the offscreen measurement uses this entry point. Preserve painter's
// order and texture discards. Zero means the pixel has no metric depth.
struct Measurement { uint ink : SV_Target0; float distance : SV_Target1; };
Measurement inspectWorld(Varying v) {
    Measurement m;
    m.ink = shade(v);
    float scale = asfloat(((v.image.x >> 8) + 127u) << 23);
    m.distance = v.stq.z > 0 && (v.image.x & 15) != 12 ? scale/v.stq.z : 0;
    return m;
}
float4 cover(uint index : SV_VertexID) : SV_Position {
    return float4(index==1 ? 3 : -1, index==2 ? -3 : 1, 0, 1);
}
float4 overlayHud(float4 pos, float3 scene) {
    // Original instruments and menus stay centred and preserve their aspect.
    float2 ui = (pos.xy-size*.5) * (480/size.y) + float2(320,240);
    if (ui.x >= 0 && ui.x < 640) {
        uint label = hud.Load(int3(ui,0));
        if (label != 0) scene = palette(label)/255;
    }
    return float4(scene,1);
}
float4 compose(float4 pos : SV_Position) : SV_Target {
    return overlayHud(pos,palette(world.Load(int3(pos.xy,0)))/255);
}
float4 composeCabin(float4 pos : SV_Position) : SV_Target {
    float3 scene = palette(world.Load(int3(pos.xy,0)))/255;
    float4 panel = cockpit.Load(int3(pos.xy,0));
    return overlayHud(pos,lerp(scene,panel.rgb,panel.a));
}
)hlsl";
