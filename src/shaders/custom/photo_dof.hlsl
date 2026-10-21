// Photo mode depth of field (ADR-0055, analysis/dof_recon.md section 10). Replaces Fox's DOF_0_ImageBlend
// (223322ed5a0638a2) while photo mode's "Lens blur: PHOTO" is on; Fox's other DOF draws still run, unused.
// GAME_BUILD: 1.0.15.4
//
// Input: Fox's sharp scene (ImageBlend t0: 8-bit, after the tonemap, display-encoded), Fox's depth (combine t11,
// reversed Z, 0 = sky) and a GPU copy of cPSScene taken at the combine (row 21 = m_projectionParam:
// view distance = z / (depth - w)). Output: the scene with our blur, alpha 1 (as Fox's blend writes).
//
// Lens: thin lens on a 35 mm frame (24 mm tall), the view's own 35 mm-equivalent focal length, the panel's focus
// distance and f-number. Circle of confusion (diameter on the frame) = f^2 / (N (S - f)) * (z - S) / z, signed
// (negative = nearer than focus), monotonic in z, so "behind" compares as "larger signed CoC".
// Passes:
//   ps_prefilter (half res): 2x2 colour, display -> linear, highlights expanded (inverse Reinhard on luminance, the
//                            "bokeh brightness"), a = signed CoC radius in half-res pixels of the nearest of the 4.
//   ps_gather    (half res): scatter-as-gather on a golden-angle spiral (after D. Gustafsson, "Bokeh depth of field in
//                            a single pass", 2018): a sample counts where its own blur reaches this pixel; samples
//                            behind the centre are limited to twice the centre's blur (no background over a sharp
//                            subject); optional N-blade aperture. a = how much of this pixel is blur.
//   ps_composite (full res): sharp where in focus, blur elsewhere; expanded highlights folded back; display-encoded.

cbuffer DofParams : register(b6)
{
    float g_focus;        // S, metres
    float g_focal;        // f, metres (35 mm equivalent)
    float g_fnum;         // N
    float g_frameH;       // render target height, pixels (full res)
    float2 g_halfSize;    // half-res texture size, pixels
    float g_maxR;         // largest blur radius, half-res pixels
    float g_radStep;      // spiral step (smaller = more samples, smoother)
    float g_boost;        // bokeh brightness 0..0.95 (0 = none)
    float g_blades;       // 0 = round, else number of aperture blades
    float g_bladeRot;     // blade rotation, radians
    float g_pad0;
};

cbuffer SceneCopy : register(b7)
{
    float4 g_scene[30];   // cPSScene (480 bytes)
};

Texture2D<float4> inSharp : register(t0);   // prefilter / composite: Fox's sharp scene
Texture2D<float> inDepth : register(t1);    // prefilter / composite: Fox's depth
Texture2D<float4> inHalf : register(t2);    // gather: prefiltered; composite: gathered
SamplerState sPoint : register(s6);
SamplerState sLinear : register(s7);

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
static const float kFrame = 0.024;          // 35 mm frame height, metres
static const float kGoldenAngle = 2.39996323;
static const float kSkyDepth = 1e-7;
static const float kFarZ = 1e6;

void vs_main(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float view_z(float d)
{
    if (d <= kSkyDepth)
    {
        return kFarZ;   // sky: as far as it gets
    }
    return min(g_scene[21].z / max(d - g_scene[21].w, 1e-9), kFarZ);
}

// signed CoC diameter in full-res pixels (negative = nearer than focus)
float coc_px(float z)
{
    const float f = g_focal;
    const float s = max(g_focus, f * 1.01);
    const float k = f * f / (max(g_fnum, 0.1) * (s - f));   // CoC on the frame at infinity, metres
    return k * (z - s) / max(z, 1e-4) / kFrame * g_frameH;
}

float3 to_linear(float3 c) { return pow(saturate(c), 2.2); }
float3 to_display(float3 c) { return pow(max(c, 0.0), 1.0 / 2.2); }

float4 ps_prefilter(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    uint w, h;
    inSharp.GetDimensions(w, h);
    const int2 p = int2(pos.xy) * 2;
    float3 acc = 0.0;
    float nearZ = kFarZ * 2.0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        const int2 q = min(p + int2(i & 1, i >> 1), int2(w - 1, h - 1));
        float3 lin = to_linear(inSharp.Load(int3(q, 0)).rgb);
        const float l = dot(lin, kLuma);
        lin *= 1.0 / max(1.0 - g_boost * saturate(l), 0.05);   // highlights expanded (bokeh brightness)
        acc += lin;
        nearZ = min(nearZ, view_z(inDepth.Load(int3(q, 0))));
    }
    // radius in half-res pixels = diameter / 2 (radius) / 2 (half res), clamped to the largest blur
    const float r = clamp(coc_px(nearZ) * 0.25, -g_maxR, g_maxR);
    return float4(acc * 0.25, r);
}

// distance from the centre of an N-blade aperture to its edge in direction a (1 at the corners)
float blade_scale(float a)
{
    if (g_blades < 2.5)
    {
        return 1.0;
    }
    const float seg = 6.2831853 / g_blades;
    const float t = fmod(a - g_bladeRot + 62.831853, seg) - seg * 0.5;
    return cos(seg * 0.5) / cos(t);
}

float4 ps_gather(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float2 texel = 1.0 / g_halfSize;
    const float4 c = inHalf.SampleLevel(sPoint, uv, 0);
    const float cr = abs(c.a);
    float3 acc = c.rgb;
    float tot = 1.0;
    float nearW = 0.0;
    float radius = g_radStep;
    float ang = 0.0;
    [loop] for (int i = 0; i < 4096 && radius < g_maxR; i++)
    {
        const float2 dir = float2(cos(ang), sin(ang));
        const float2 tc = uv + dir * (radius * blade_scale(ang)) * texel;
        const float4 s = inHalf.SampleLevel(sLinear, tc, 0);
        float sr = abs(s.a);
        if (s.a > c.a)
        {
            sr = min(sr, cr * 2.0);   // behind the centre: its blur may not cover a sharper, nearer pixel
        }
        const float m = smoothstep(radius - 0.5, radius + 0.5, sr);
        acc += lerp(acc / tot, s.rgb, m);
        tot += 1.0;
        nearW += (s.a < c.a) ? m : 0.0;   // nearer, out-of-focus things spreading over this pixel
        radius += g_radStep / radius;
        ang += kGoldenAngle;
    }
    const float blurA = max(saturate(cr - 0.5), saturate(3.0 * nearW / tot));
    return float4(acc / tot, blurA);
}

float4 ps_composite(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const int2 p = int2(pos.xy);
    const float3 sharp = inSharp.Load(int3(p, 0)).rgb;
    const float4 b = inHalf.SampleLevel(sLinear, uv, 0);
    // this pixel's own blur at full resolution (keeps in-focus edges crisp), or the gathered coverage
    const float r = abs(coc_px(view_z(inDepth.Load(int3(p, 0))))) * 0.5;   // radius, full-res pixels
    const float a = max(saturate(r - 1.0), b.a);
    float3 lin = b.rgb;
    lin *= 1.0 / (1.0 + g_boost * dot(lin, kLuma));   // fold the expanded highlights back
    const float3 blurred = to_display(lin);
    return float4(lerp(sharp, blurred, saturate(a)), 1.0);
}
