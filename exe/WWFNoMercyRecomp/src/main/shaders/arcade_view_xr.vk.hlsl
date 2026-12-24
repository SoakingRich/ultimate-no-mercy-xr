// The scene's vertex shader for the OpenXR backend (arcade_view_openxr.cpp). The N64 combiner is the desktop's own (included).
// xfm holds each object's WORLD matrix here (not world x camera), so the same points are seen from each eye.
#include "arcade_view_scene.vk.hlsl"
struct XrViewData { row_major float4x4 vp[2]; float4 eyeclip[2]; float4 lo; float4 hi; float4 edge; };   // (lo.w: metres per game unit; edge: how far from the middle the arena ends, over how much it fades, round or square)
[[vk::binding(2, 0)]] StructuredBuffer<XrViewData> xr;
struct VX { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 col : COLOR0; float2 at : TEXCOORD1; float red : TEXCOORD2; float4 ca : SV_ClipDistance0; float2 cb : SV_ClipDistance1; };
VX vs_xr(VI v, uint eye : SV_ViewID) {
    VX o;
    float4 w = mul(float4(lerp(v.pp, v.p, blend), 1), xfm[v.xf].m);
    const float mark = xfm[v.xf].m[0][3]; o.red = mark >= 7 && mark <= 8 ? mark - 7 : mark >= 9 && mark <= 10 ? 9 - mark : mark >= 11 && mark <= 14 ? mark - 9 : 0; if (mark >= 7 && mark <= 14) w.w = 1;      // (the player's hands: 7, and how red they are)
    // only what stands in the box round the ring is drawn
    o.ca = float4(w.xyz - xr[0].lo.xyz, xr[0].hi.x - w.x);
    o.cb = xr[0].hi.yz - w.yz;
    float4 q = mul(w, xr[0].vp[eye]);
    // a see-through layer pulled zx.y game units toward the eye (the desktop's vs does it for its one camera)
    if (zx.y > 0 && q.w > 0) { float s = min(zx.y * xr[0].lo.w / q.w, 0.25); q = q * (1 - s) + xr[0].eyeclip[eye] * s; }
    o.pos = q; o.uv = v.st * uvx.xy + uvx.zw; o.col = v.c; o.at = w.xz - (xr[0].lo.xz + xr[0].hi.xz) * 0.5; return o;
}
struct PX { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 col : COLOR0; float2 at : TEXCOORD1; float red : TEXCOORD2; };
float3 tinted(float3 c, float k) { float l = 0.35 + 0.65 * dot(c, float3(0.3, 0.5, 0.2)); if (k >= 3.5) return lerp(c, float3(1.35, 1.0, 0.16) * l, saturate(k - 4) * 0.9); if (k >= 2) return lerp(c, float3(1, 1, 0.85), (k - 2) * 0.6); return k >= 0 ? lerp(c, float3(l, c.gb * 0.12), k * 0.85) : lerp(c, float3(c.r * 0.25, 0.55 * l, l), -k * 0.7); }      // (red: a punch does nothing; blue: his guard is up; a flash: the man just picked out; gold: his grapple is on)
float4 ps_xr(PX i) : SV_Target {
    float4 e = xr[0].edge; float d = e.x - (e.z > 0 ? length(i.at) : max(abs(i.at.x), abs(i.at.y))); if (d <= 0) discard;
    VO v; v.pos = i.pos; v.uv = i.uv; v.col = i.col; float4 c = ps(v);
    if (e.y > 0) c.a *= saturate(d / e.y);
    c.rgb = tinted(c.rgb, i.red);
    c.a *= 1 - e.w;      // (first person: the short fade between two places)
    return c;
}
// The same, for one way of mixing colours: the combiner's 16 choices are fixed when the pipeline is made, so the compiler keeps only what's
// used (the general one above asks for them, and chooses, for every pixel: most of a headset picture's time). It stands in till this is ready.
[[vk::constant_id(0)]] const int K0 = 0; [[vk::constant_id(1)]] const int K1 = 0; [[vk::constant_id(2)]] const int K2 = 0; [[vk::constant_id(3)]] const int K3 = 0;
[[vk::constant_id(4)]] const int K4 = 0; [[vk::constant_id(5)]] const int K5 = 0; [[vk::constant_id(6)]] const int K6 = 0; [[vk::constant_id(7)]] const int K7 = 0;
[[vk::constant_id(8)]] const int K8 = 0; [[vk::constant_id(9)]] const int K9 = 0; [[vk::constant_id(10)]] const int K10 = 0; [[vk::constant_id(11)]] const int K11 = 0;
[[vk::constant_id(12)]] const int K12 = 0; [[vk::constant_id(13)]] const int K13 = 0; [[vk::constant_id(14)]] const int K14 = 0; [[vk::constant_id(15)]] const int K15 = 0;
float4 ps_fix(PX i) : SV_Target {
    float4 e = xr[0].edge; float d = e.x - (e.z > 0 ? length(i.at) : max(abs(i.at.x), abs(i.at.y)));
    float4 t = tex.Sample(smp, i.uv), s = i.col; float3 z = float3(0, 0, 0);
    float3 c = (ca(K0, z, t, s) - ca(K1 == 6 ? 8 : K1, z, t, s)) * cc_(K2, z, 0, t, s) + cd(K3, z, t, s);
    float a = (aa(K4, 0, t, s) - aa(K5, 0, t, s)) * ac(K6, t, s) + aa(K7, 0, t, s);
    float3 c2 = (ca(K8, c, t, s) - ca(K9 == 6 ? 8 : K9, c, t, s)) * cc_(K10, c, a, t, s) + cd(K11, c, t, s);
    float a2 = (aa(K12, a, t, s) - aa(K13, a, t, s)) * ac(K14, t, s) + aa(K15, a, t, s);
    if (d <= 0 || a2 < 0.02 || a2 < zx.x) discard;
    float4 o = float4(saturate(c2), saturate(a2));
    if (e.y > 0) o.a *= saturate(d / e.y);
    o.rgb = tinted(o.rgb, i.red);
    o.a *= 1 - e.w; return o;
}
