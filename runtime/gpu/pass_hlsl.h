#pragma once

// HLSL of the renderers' own full screen passes: blits, depth copies, clears, SDR into an HDR10 swap chain
namespace gpu {

inline constexpr const char* kBlitHlsl = R"(
cbuffer B : register(b1) { float4 uvrect; float4 opts; };
Texture2D img : register(t0);
Texture2D lut : register(t1);
SamplerState ls : register(s0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uvrect.xy + t * uvrect.zw;
    return o;
}
float4 psmain(O i) : SV_Target {
    float4 c = 0;
    int n = max((int)opts.z, 1);
    float2 px = fwidth(i.uv);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) c += img.SampleLevel(ls, i.uv + px * ((float2(x, y) + 0.5) / n - 0.5), 0);
    c /= n * n;
    c.rgb *= opts.w;
    if (opts.x > 0) c.rgb = float3(lut.Sample(ps, float2(c.r, 0.5)).r, lut.Sample(ps, float2(c.g, 0.5)).g, lut.Sample(ps, float2(c.b, 0.5)).b);
    return float4(c.rgb, opts.y > 0 ? c.a : 1);
}
)";

inline constexpr const char* kDepthHlsl = R"(
Texture2D<float> img : register(t0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float psmain(O i) : SV_Depth { return img.SampleLevel(ps, i.uv, 0); }
)";

inline constexpr const char* kClearHlsl = R"(
cbuffer B : register(b1) { float4 colour; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 psmain() : SV_Target { return colour; }
)";

// the frame with the panel over it into an HDR10 swap chain as Windows shows SDR: sRGB decoded, at its SDR white
inline constexpr const char* kSdrHdr10Hlsl = R"(
cbuffer P : register(b1) { float4 p0; };
Texture2D frame : register(t0);
Texture2D ui : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
static const float3x3 k709To2020 = {0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956};
float3 to_linear(float3 c) { return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c)); }
float3 pq(float3 nits) {
    float3 y = pow(saturate(nits / 10000), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
// p0.x: SDR white nits
float4 psmain(float4 pos : SV_Position) : SV_Target {
    int3 px = int3(pos.xy, 0);
    float3 f = to_linear(frame.Load(px).rgb);
    float4 u = ui.Load(px);
    float3 panel = to_linear(u.a > 0 ? u.rgb / u.a : 0);
    return float4(pq(mul(k709To2020, lerp(f, panel, u.a)) * p0.x), 1);
}
)";

// SMAA's settings and the sampling its reference shader asks for. The shader (smaa_shader.h) comes between this
// and the passes. Same setup as the other XBE recomp ports.
inline constexpr const char* kSmaaConfig = R"(
cbuffer P : register(b1) { float4 metrics; };
#define SMAA_RT_METRICS metrics
#define SMAA_CUSTOM_SL
#define SMAA_THRESHOLD 0.05
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
SamplerState LinearSampler : register(s0);
SamplerState PointSampler : register(s1);
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)
#define SMAAGather(tex, coord) tex.Gather(LinearSampler, coord, 0)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
)";

// edges from the frame's luma, blend weights from the edges plus the area and search lookups, then the blend
inline constexpr const char* kSmaaPasses = R"(
Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
struct SmaaEdgeV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o[3] : TEXCOORD1; };
struct SmaaWeightV { float4 p : SV_Position; float2 uv : TEXCOORD0; float2 pix : TEXCOORD1; float4 o[3] : TEXCOORD2; };
struct SmaaBlendV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o : TEXCOORD1; };
float4 corner(uint id, out float2 uv) {
    uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
SmaaEdgeV vs_edges(uint id : SV_VertexID) {
    SmaaEdgeV o;
    o.p = corner(id, o.uv);
    SMAAEdgeDetectionVS(o.uv, o.o);
    return o;
}
SmaaWeightV vs_weights(uint id : SV_VertexID) {
    SmaaWeightV o;
    o.p = corner(id, o.uv);
    SMAABlendingWeightCalculationVS(o.uv, o.pix, o.o);
    return o;
}
SmaaBlendV vs_blend(uint id : SV_VertexID) {
    SmaaBlendV o;
    o.p = corner(id, o.uv);
    SMAANeighborhoodBlendingVS(o.uv, o.o);
    return o;
}
float4 smaa_edges(SmaaEdgeV i) : SV_Target { return float4(SMAALumaEdgeDetectionPS(i.uv, i.o, tex0), 0, 0); }
float4 smaa_weights(SmaaWeightV i) : SV_Target {
    return SMAABlendingWeightCalculationPS(i.uv, i.pix, i.o, tex0, tex1, tex2, 0);
}
float4 smaa_blend(SmaaBlendV i) : SV_Target { return SMAANeighborhoodBlendingPS(i.uv, i.o, tex0, tex1); }
)";

// one full-screen pass: a short FXAA, luma contrast then a blend along the edge
inline constexpr const char* kFxaaHlsl = R"(
cbuffer P : register(b1) { float4 metrics; };
Texture2D tex0 : register(t0);
SamplerState LinearSampler : register(s0);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = t;
    return o;
}
float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float4 fxaa(O i) : SV_Target {
    float2 rcp = metrics.xy;
    float3 m = tex0.SampleLevel(LinearSampler, i.uv, 0).rgb;
    float l = luma(m);
    float lN = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(0, -rcp.y), 0).rgb);
    float lS = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(0, rcp.y), 0).rgb);
    float lW = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(-rcp.x, 0), 0).rgb);
    float lE = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(rcp.x, 0), 0).rgb);
    float lNW = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(-rcp.x, -rcp.y), 0).rgb);
    float lNE = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(rcp.x, -rcp.y), 0).rgb);
    float lSW = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(-rcp.x, rcp.y), 0).rgb);
    float lSE = luma(tex0.SampleLevel(LinearSampler, i.uv + float2(rcp.x, rcp.y), 0).rgb);
    float lMin = min(l, min(min(lN, lS), min(lW, lE)));
    float lMax = max(l, max(max(lN, lS), max(lW, lE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125)) return float4(m, 1);
    float2 dir = float2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float reach = max(abs(dir.x), abs(dir.y));
    dir = reach < 1e-5 ? 0 : dir / reach * rcp;
    float3 a = 0.5 * (tex0.SampleLevel(LinearSampler, i.uv + dir * (1.0 / 3.0 - 0.5), 0).rgb +
                      tex0.SampleLevel(LinearSampler, i.uv + dir * (2.0 / 3.0 - 0.5), 0).rgb);
    float3 b = a * 0.5 + 0.25 * (tex0.SampleLevel(LinearSampler, i.uv + dir * -0.5, 0).rgb +
                                 tex0.SampleLevel(LinearSampler, i.uv + dir * 0.5, 0).rgb);
    float lb = luma(b);
    return float4(lb < lMin || lb > lMax ? a : b, 1);
}
)";

// Screen-space occlusion from reversed depth. Normals are rebuilt from the depth. fog.w is the strength.
// proj: 1/scale xy, centre xy. zp: view z = x / (1 - d - y) for a z buffer.
inline constexpr const char* kAoHlsl = R"(
cbuffer A : register(b1) { float4 proj; float4 zp; float4 vp; float4 opt; float4 fog; };
Texture2D<float> depth : register(t0);
Texture2D<float2> ao : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}
float Raw(int2 p) { return depth.Load(int3(p, 0)); }
// fog.xy is full-res pixels per occlusion pixel. The gather runs in the small target, so its pixels scale up.
float3 ViewD(float2 dpx) {
    int2 lo = int2(vp.xy * fog.xy);
    int2 hi = int2((vp.xy + vp.zw) * fog.xy) - 1;
    int2 p = clamp(int2(dpx), lo, hi);
    float z = zp.z != 0 ? zp.w / (Raw(p) + zp.z) : zp.x / (1 - Raw(p) - zp.y);
    float2 ndc = (dpx + 0.5 - vp.xy * fog.xy) / (vp.zw * fog.xy) * float2(2, -2) + float2(-1, 1);
    return float3((ndc - proj.zw) * proj.xy * z, z);
}
float3 View(float2 px) { return ViewD(px * fog.xy); }
static const float kDither[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
// Reversed depth stores the far clear as 0. The sky is left there, or drawn on that plane.
static const float kFarDepth = 0.001;
float3 Normal(float2 px, float3 c) {
    float2 dpx = px * fog.xy;
    float3 l = ViewD(dpx - float2(1, 0)), r = ViewD(dpx + float2(1, 0));
    float3 u = ViewD(dpx - float2(0, 1)), d = ViewD(dpx + float2(0, 1));
    float3 dx = abs(r.z - c.z) < abs(c.z - l.z) ? r - c : c - l;
    float3 dy = abs(d.z - c.z) < abs(c.z - u.z) ? d - c : c - u;
    return normalize(cross(dx, dy));
}
float2 occlusion(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    if (Raw(int2(pos.xy * fog.xy)) < kFarDepth) return float2(1, c.z);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float k = min(1, opt.y / span), R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float turn = kDither[cell.y * 4 + cell.x] * (6.2831853 / 8), a = 0;
    for (int i = 0; i < 8; i++) {
        float f = (i + 0.5) / 8, t = i * 2.3999632 + turn;
        float3 v = (View(pos.xy + float2(cos(t), sin(t)) * rad * (k * f)) - c) / R;
        float vv = dot(v, v), w = max(1 - vv, 0);
        a += w * w * w * max((dot(v, n) - 0.05) / (vv + 0.01), 0);
    }
    return float2(max(1 - a * 0.25, 0), c.z);
}
static const float kHalfPi = 1.5707963;
float2 gtao(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    if (Raw(int2(pos.xy * fog.xy)) < kFarDepth) return float2(1, c.z);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float3 v = normalize(-c);
    float k = min(1, opt.y / span), R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float slice_noise = kDither[cell.y * 4 + cell.x] / 16;
    float step_noise = kDither[cell.x * 4 + cell.y] / 16;
    float vis = 0;
    for (int s = 0; s < 3; s++) {
        float phi = (s + slice_noise) * (kHalfPi * 2 / 3);
        float3 dir = float3(cos(phi), sin(phi), 0);
        float2 omega = float2(dir.x, -dir.y) * rad * k;
        float3 ortho = dir - dot(dir, v) * v;
        float3 axis = normalize(cross(ortho, v));
        float3 pn = n - axis * dot(n, axis);
        float pn_len = max(length(pn), 1e-4);
        float cos_n = saturate(dot(pn, v) / pn_len);
        float an = sign(dot(ortho, pn)) * acos(cos_n);
        float2 low = float2(cos(an + kHalfPi), cos(an - kHalfPi));
        float2 hc = low;
        for (int j = 0; j < 3; j++) {
            float f = (j + step_noise) / 3;
            float2 off = omega * (f * f + 1.3 / max(length(omega), 1e-4));
            float3 d0 = View(pos.xy + off) - c;
            float3 d1 = View(pos.xy - off) - c;
            float2 len = max(float2(length(d0), length(d1)), 1e-4);
            float2 w = saturate((R - len) / (R * 0.615));
            float2 sc = float2(dot(d0, v), dot(d1, v)) / len;
            hc = max(hc, lerp(low, sc, w));
        }
        float h0 = an + clamp(-acos(hc.y) - an, -kHalfPi, kHalfPi);
        float h1 = an + clamp(acos(hc.x) - an, -kHalfPi, kHalfPi);
        float sin_n = sin(an);
        vis += pn_len * ((cos_n + 2 * h0 * sin_n - cos(2 * h0 - an)) / 4 +
                         (cos_n + 2 * h1 * sin_n - cos(2 * h1 - an)) / 4);
    }
    return float2(pow(saturate(vis / 3), 2.2), c.z);
}
float Smooth(float2 pos, out float z) {
    int2 p = int2(pos), lo = int2(vp.xy), hi = int2(vp.xy + vp.zw) - 1;
    z = ao.Load(int3(p, 0)).y;
    float sum = 0, n = 0;
    for (int i = -2; i <= 2; i++) {
        float2 s = ao.Load(int3(clamp(p + i * int2(opt.zw), lo, hi), 0));
        float w = (abs(i) == 2 ? 0.5 : 1) * saturate(2 - abs(s.y - z) / (z * 0.02));
        sum += s.x * w;
        n += w;
    }
    return sum / max(n, 1e-4);
}
float2 occlusion_blur(float4 pos : SV_Position) : SV_Target {
    float z, a = Smooth(pos.xy, z);
    return float2(a, z);
}
float4 occlusion_apply(float4 pos : SV_Position) : SV_Target {
    if (Raw(int2(pos.xy)) < kFarDepth) return float4(1, 1, 1, 1);
    float3 c = ViewD(pos.xy);
    float2 ap = pos.xy / fog.xy - 0.5;
    int2 base = int2(floor(ap));
    float2 f = frac(ap);
    float acc = 0, wsum = 0;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            float2 s = ao.Load(int3(base + int2(x, y), 0));
            float wx = x == 0 ? 1 - f.x : f.x;
            float wy = y == 0 ? 1 - f.y : f.y;
            float wd = saturate(1 - abs(s.y - c.z) / max(c.z * 0.05, 1e-3));
            float w = wx * wy * max(wd, 0.001);
            acc += s.x * w;
            wsum += w;
        }
    }
    float occl = lerp(1, acc / wsum, fog.w);
    return float4(saturate(occl).xxx, 1);
}
)";

}  // namespace gpu
