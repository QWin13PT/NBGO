// Rock / cliff tessellation (ADR-0062 amendment 8, offline test first). Not compiled on its own: appended to Fox's own
// rock / cliff vertex shader source (fox3ddf_blin_lym_subnm_nu / _ly_sbl_2snm_nu, taken from the shader's bytecode).
// Their meshes are coarse (65-440 triangles for rocks 15-53 m across, edges 1.4-6 m): the cracks and slabs exist only in
// the textures. vs_tess runs Fox's vs_main unchanged and adds the view-space position; hs_main splits each triangle by
// its edges' length on screen; ds_main interpolates Fox's outputs (linear in the triangle, as the rasterizer would) and
// moves the surface along its normal by the heights of the model's main normal map (the relief build's texture mode,
// ground_relief_cs.hlsl: grid texels along u, converted to metres with the vertices' metres per uv), centred on their
// mean (the slice's last mip: the build puts 0 at the top, ~2 sd above the mean, and Fox's mesh is the sculpt's average
// surface, so the relief goes in and out of it), then projects with Fox's matrix. Off (rt0.x = 0) the domain points lie
// on Fox's triangles.

cbuffer cRockTess : register(b12)
{
    float4 rt0;   // x live (0: no displacement), y strength, z soft limit (m, either way), w target edge on screen (px)
    float4 rt1;   // x heights slice (the main normal map's), y grid n, zw viewport size (px)
    float4 rt2;   // x lod bias of the heights, y 1: hold the open edges too, zw unused
};
Texture2DArray<float> t_rtHeight : register(t13);
SamplerState s_rtWrap : register(s13);
// Per mesh vertex (by SV_VertexID): x metres per zw unit in the model's own units (the mean of its triangles' |dP/du|),
// y how much it is held in place: 1 on a uv seam (a position shared by vertices with different zw), 0..1 where the map is
// stretched against the rest of the mesh (a triangle at that position 2x to 3x off the mesh's median ratio of its texel's
// two sides: the heights are smears there),
// z 1 on an open edge (an edge of one triangle: where the model meets the ground or the next model). Everything the
// displacement depends on comes from the vertices, so two triangles agree along their shared edge (no cracks).
StructuredBuffer<float3> t_rtVert : register(t14);

struct RtVert   // Fox's vertex outputs, in their order (the pixel shader's inputs), and ours after them
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
    float4 uv : TEXCOORD0;    // xy albedo, zw the main normal map's set
    float2 sub : TEXCOORD1;
    float3 t2v0 : TEXCOORD5;  // Fox's tangent frame, view space
    float3 t2v1 : TEXCOORD6;
    float3 t2v2 : TEXCOORD7;
    float3 vpos : TEXCOORD8;  // view space (camera relative)
    float2 mps : TEXCOORD9;   // x metres per zw unit (view scale), y held (seam, or open edge with rt2.y)
};

RtVert vs_tess(in float4 inPosition : POSITION, in float4 inNormal : NORMAL, in float4 inTangent : TANGENT,
    in uint4 inBlendIndices : BLENDINDICES, in float4 inBlendWeights : BLENDWEIGHT, in float2 inTexcoord0 : TEXCOORD0,
    in float2 inTexcoord1 : TEXCOORD1, in float2 inTexcoord2 : TEXCOORD2, in float2 inTexcoord3 : TEXCOORD3,
    in uint vid : SV_VertexID)
{
    RtVert o;
    TANGENT2VIEW t2v;
    vs_main(inPosition, inNormal, inTangent, inBlendIndices, inBlendWeights, inTexcoord0, inTexcoord1, inTexcoord2, inTexcoord3,
        o.pos, o.col, o.uv, o.sub, t2v);
    o.t2v0 = t2v[0];
    o.t2v1 = t2v[1];
    o.t2v2 = t2v[2];
    o.vpos = ApplyMatrixT(g_vsObject.m_viewWorld, inPosition).xyz;   // TransformPosition's camera-relative position (no skinning)
    const float scale = length(ApplyMatrixT(g_vsObject.m_viewWorld, float3(1.0, 0.0, 0.0)));   // the object's (uniform) scale
    const float3 v = t_rtVert[vid];
    o.mps = float2(v.x * scale, max(v.y, v.z * rt2.y));
    return o;
}

struct RtConst
{
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

// An edge's length on screen over the target, 1 .. 64 (1 when it reaches behind the camera).
float RtEdge(float4 a, float4 b)
{
    if (a.w < 0.05 || b.w < 0.05)
    {
        return 1.0;
    }
    float2 pa = a.xy / a.w * 0.5 * rt1.zw, pb = b.xy / b.w * 0.5 * rt1.zw;
    return clamp(length(pa - pb) / max(rt0.w, 1.0), 1.0, 64.0);
}

RtConst hs_const(InputPatch<RtVert, 3> p)
{
    RtConst c;
    c.edge[0] = RtEdge(p[1].pos, p[2].pos);   // the edge opposite corner 0
    c.edge[1] = RtEdge(p[2].pos, p[0].pos);
    c.edge[2] = RtEdge(p[0].pos, p[1].pos);
    c.inside = max(c.edge[0], max(c.edge[1], c.edge[2]));
    return c;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("hs_const")]
RtVert hs_main(InputPatch<RtVert, 3> p, uint i : SV_OutputControlPointID)
{
    return p[i];
}

[domain("tri")]
RtVert ds_main(RtConst c, float3 bc : SV_DomainLocation, const OutputPatch<RtVert, 3> p)
{
    RtVert o;
#define RT_LERP(f) (p[0].f * bc.x + p[1].f * bc.y + p[2].f * bc.z)
    o.col = RT_LERP(col);
    o.uv = RT_LERP(uv);
    o.sub = RT_LERP(sub);
    o.t2v0 = RT_LERP(t2v0);
    o.t2v1 = RT_LERP(t2v1);
    o.t2v2 = RT_LERP(t2v2);
    o.mps = RT_LERP(mps);
    float3 v = RT_LERP(vpos);
#undef RT_LERP
    if (rt0.x >= 0.5)
    {
        // all from the vertices and this point (the same on both sides of an edge): metres per zw unit, the seam fade,
        // and the heights' mip from the point's own distance (a grid texel against the spacing of the domain points
        // there, ~rt0.w pixels: finer heights would alias into combs between them; the normal maps carry that detail)
        const float n = rt1.y;
        const float mpu = o.mps.x;
        const float keep = saturate(1.0 - o.mps.y);
        const float spacingM = max(v.z, 0.01) * 2.0 * max(rt0.w, 1.0) / max(abs(g_vsScene.m_projection[1][1]) * rt1.w, 1e-6);
        const float lod = max(0.0, log2(max(n * spacingM / max(mpu, 1e-6), 1e-6)) + rt2.x);
        const float h = t_rtHeight.SampleLevel(s_rtWrap, float3(o.uv.zw, rt1.x), lod);
        const float mean = t_rtHeight.SampleLevel(s_rtWrap, float3(0.5, 0.5, rt1.x), log2(n));
        const float x = (h - mean) * mpu / n * rt0.y;                   // metres, + out of the rock
        const float d = x * rsqrt(1.0 + x * x / max(rt0.z * rt0.z, 1e-6)) * keep;   // softly limited to +-rt0.z
        v += normalize(o.t2v2) * d;
    }
    o.vpos = v;
    o.pos = ApplyMatrixT(g_vsScene.m_projection, float4(v, 1.0));
    return o;
}
