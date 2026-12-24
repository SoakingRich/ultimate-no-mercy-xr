// The rings of light round the player's fists as he hulks up (arcade_view_openxr.cpp, draw_halos): one hoop a draw, made here from nothing but its
// middle, axis and radius (game units); its line always faces the eye, soft at both edges.
struct Halo { float3 at; float r; float3 n; float wide; float4 col; };      // (wide: half the line's width, metres)
[[vk::push_constant]] Halo o;
struct XrViewData { row_major float4x4 vp[2]; float4 eyeclip[2]; float4 lo; float4 hi; float4 edge; };      // (as in arcade_view_xr.vk.hlsl)
[[vk::binding(2, 0)]] StructuredBuffer<XrViewData> xr;
struct HO { float4 pos : SV_Position; float2 at : TEXCOORD0; };
float4 on(float a, float3 u, float3 v, uint eye) { return mul(float4(o.at + (u * cos(a) + v * sin(a)) * o.r, 1), xr[0].vp[eye]); }
HO vs_halo(uint id : SV_VertexID, uint eye : SV_ViewID) {
    static const float2 C[6] = { float2(0, -1), float2(1, -1), float2(0, 1), float2(0, 1), float2(1, -1), float2(1, 1) };
    const float2 c = C[id % 6]; const float a = (float(id / 6) + c.x) * 6.2831853 / 48; const float3 n = normalize(o.n), u = normalize(cross(n, abs(n.y) < 0.8 ? float3(0, 1, 0) : float3(1, 0, 0))), v = cross(n, u);
    float4 p = on(a, u, v, eye), q = on(a + 0.05, u, v, eye); const float2 d = q.xy * p.w - p.xy * q.w; const float l = length(d); const float2 side = l > 1e-9 ? float2(-d.y, d.x) / l : float2(0, 1);
    p.xy += side * c.y * o.wide * 2.5; HO h; h.pos = p; h.at = float2(a, c.y * 2.5); return h;      // (the glow is wider than the line)
}
float4 ps_halo(HO i) : SV_Target {
    const float d = abs(i.at.y), core = saturate(1.6 - 1.6 * d), glow = exp(-d * d * 1.1) * saturate(2.5 - d);
    return float4(lerp(o.col.rgb, float3(1, 1, 0.92), core), saturate(core + glow * 0.55) * o.col.a * (1 - xr[0].edge.w));
}
