// GAME_BUILD: 1.0.15.4
// Strand hair, phase 1 (analysis/hair_strands_plan.md): Snake's groom attached to his hair cards, drawn as debug lines.
// Entries (one file, the plugin compiles each; src/plugin/mgsvcs_hairgroom.h):
//   gs_so    gs  stream-out of Fox's hair cards at his hair draws (fox3ddf_hair_vs 428cf96d78d52022 output signature):
//                per vertex view position (from Fox's own clip position and m_projection, jitter included), texture
//                position, card normal and binormal, and m_projection rows 0-2 for the strands' clip positions
//   cs_place cs  every strand point from its root triangle in this frame's cards (the bake's frame: mgsvcs_hairgroom_bake.h
//                hg_frame / hg_place), written as a clip position
//   vs_line / ps_line  the strands as coloured lines (scalp yellow, beard cyan, sideburn green), every Nth strand

cbuffer cVSScene : register(b2)
{
    float4 g_vsScene[30];   // [4..7] = m_projection rows (clip = rows . (view, 1)); Fox's, jittered under DLAA
};

struct HairVsOut
{
    float4 pos : SV_Position;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float3 t3 : TEXCOORD3;
    float3 toEye : TEXCOORD4;
    float3 tangent : TEXCOORD5;
    float3 binormal : TEXCOORD6;
    float3 normal : TEXCOORD7;
};

struct SoVertex   // 23 floats: keep in step with kHgSoFloats in mgsvcs_hairgroom.h
{
    float3 vpos : VPOS;
    float2 uv : UV;
    float3 nrm : NRM;
    float3 bin : BIN;
    float4 pr0 : PR0;
    float4 pr1 : PR1;
    float4 pr2 : PR2;
};

[maxvertexcount(3)]
void gs_so(triangle HairVsOut tri[3], inout TriangleStream<SoVertex> stream)
{
    float4 r0 = g_vsScene[4], r1 = g_vsScene[5], r2 = g_vsScene[6], r3 = g_vsScene[7];
    [unroll]
    for (int k = 0; k < 3; ++k)
    {
        float4 c = tri[k].pos;   // Fox's clip position
        // m_projection has no skew: w = r3.z z + r3.w, x = (c.x - r0.z z - r0.w) / r0.x, y likewise
        float z = (c.w - r3.w) / r3.z;
        float x = (c.x - r0.z * z - r0.w) / r0.x;
        float y = (c.y - r1.z * z - r1.w) / r1.y;
        SoVertex o;
        o.vpos = float3(x, y, z);
        o.uv = tri[k].uv;
        o.nrm = tri[k].normal;
        o.bin = tri[k].binormal;
        o.pr0 = r0;
        o.pr1 = r1;
        o.pr2 = r2;
        stream.Append(o);
    }
    stream.RestartStrip();
}

// ---- per frame: strand points from the cards
Buffer<float> g_so : register(t0);                   // this frame's cards, 23 floats per vertex, 3 vertices per triangle
StructuredBuffer<uint4> g_strand : register(t1);     // x root triangle, y b1, z b2 (asuint), w type
StructuredBuffer<float4> g_point : register(t2);     // xyz offset in the root triangle's frame, w strand | parameter << 17 (asuint)
RWStructuredBuffer<float4> g_clip : register(u0);    // out: clip position per point

cbuffer cHairGroom : register(b13)
{
    uint4 g_hg;   // x points, y triangles in this frame's cards, z the character's first triangle in g_so, w -
};

float3 SoPos(uint t, uint k)
{
    uint b = ((g_hg.z + t) * 3 + k) * 23;
    return float3(g_so[b], g_so[b + 1], g_so[b + 2]);
}

float3 SoNrm(uint t, uint k)
{
    uint b = ((g_hg.z + t) * 3 + k) * 23 + 5;
    return float3(g_so[b], g_so[b + 1], g_so[b + 2]);
}

float4 SoRow(uint r)
{
    uint b = g_hg.z * 3 * 23 + 11 + r * 4;
    return float4(g_so[b], g_so[b + 1], g_so[b + 2], g_so[b + 3]);
}

[numthreads(64, 1, 1)]
void cs_place(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_hg.x)
    {
        return;
    }
    float4 pt = g_point[id.x];
    uint4 st = g_strand[asuint(pt.w) & 0x1ffffu];   // point word: strand (17 bits) | parameter (hair_strands.hlsl)
    uint t = min(st.x, g_hg.y - 1);
    float3 p0 = SoPos(t, 0), p1 = SoPos(t, 1), p2 = SoPos(t, 2);
    // the bake's frame (mgsvcs_hairgroom_bake.h hg_frame): t along edge 0 -> 1, n = face normal turned to the cards' normals
    float3 n = normalize(cross(p1 - p0, p2 - p0));
    if (dot(n, SoNrm(t, 0) + SoNrm(t, 1) + SoNrm(t, 2)) < 0.0)
    {
        n = -n;
    }
    float3 T = normalize(p1 - p0);
    float3 B = cross(n, T);
    float3 r = p0 + (p1 - p0) * asfloat(st.y) + (p2 - p0) * asfloat(st.z);
    float3 v = r + T * pt.x + B * pt.y + n * pt.z;
    float4 v4 = float4(v, 1.0);
    g_clip[id.x] = float4(dot(SoRow(0), v4), dot(SoRow(1), v4), dot(SoRow(2), v4), v.z);
}

// ---- debug lines
StructuredBuffer<float4> g_clipIn : register(t0);
StructuredBuffer<uint> g_seg : register(t1);         // first point of each drawn segment, type in the top 2 bits

struct LineV
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
};

LineV vs_line(uint vid : SV_VertexID)
{
    uint s = g_seg[vid >> 1];
    uint p = (s & 0x3fffffff) + (vid & 1);
    uint type = s >> 30;
    LineV o;
    o.pos = g_clipIn[p];
    o.col = type == 1 ? float4(0.2, 0.95, 1.0, 0.8) : (type == 2 ? float4(0.3, 1.0, 0.3, 0.8) : float4(1.0, 0.85, 0.2, 0.8));
    return o;
}

float4 ps_line(LineV i) : SV_Target
{
    return i.col;
}
