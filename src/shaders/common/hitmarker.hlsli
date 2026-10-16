// Crosshair hitmarker (side project, analysis/hitmarker_recon.md).
// Four diagonal strokes around the screen centre, drawn as anti-aliased distance fields with a dark rim, so the
// marker stays sharp at any resolution and readable on sky and on night ground. Composited after the HUD on the
// final display-space image (8-bit, already tone-mapped): colours here are display values, not linear HDR.
//
// The plugin keeps up to four recent events (oldest first); only the newest live one is drawn, so a kill replaces
// a hit at once and rapid fire re-pops the marker. The plugin fills hmEvent from the Lua bridge (Damage / HeadShot /
// Dead / Unconscious messages); the offline preview fills it from a scripted timeline.
//
// Sizes are pixels at 1080 lines; hmScale = screen height / 1080 * user size.
#ifndef MGSVCS_HITMARKER_HLSLI
#define MGSVCS_HITMARKER_HLSLI

#define HM_KIND_HIT       0
#define HM_KIND_HEADSHOT  1
#define HM_KIND_KILL      2
#define HM_KIND_NONLETHAL 3
#define HM_MAX_EVENTS     4

cbuffer HitmarkerCB : register(b0)
{
    float2 hmCenter;        // marker centre, pixels (screen centre = reticle)
    float  hmScale;         // pixels per 1080p pixel (screen height / 1080 * size)
    float  hmOpacity;       // master opacity 0..1

    float  hmThickness;     // stroke width (1080p px)
    float  hmGap;           // empty radius in the middle, along the diagonal (1080p px)
    float  hmLength;        // stroke length (1080p px)
    float  hmOutline;       // dark rim width around strokes (1080p px)

    float  hmOutlineAlpha;  // dark rim opacity
    float  hmPop;           // extra outward offset at the instant of the hit (1080p px)
    float  hmPopTime;       // seconds for the pop to settle
    float  hmHold;          // seconds at full opacity (hit / headshot / non-lethal)

    float  hmFade;          // seconds of fade after the hold
    float  hmKillScale;     // kill marker size multiplier
    float  hmKillHold;      // kill: seconds at full opacity
    float  hmKillFade;      // kill: seconds of fade

    float  hmEchoSpeed;     // headshot echo ring speed (1080p px per second)
    float  hmEchoTime;      // headshot echo lifetime (s)
    float2 hmPad0;

    float4 hmColor[4];      // rgb per kind (HM_KIND_*), display space; a unused
    float4 hmEvent[HM_MAX_EVENTS]; // x = age (s), y = kind, z = 1 if live, w = 1 headshot echo. Oldest first.
};

static const float kHmDiag = 0.70710678;

// Distance (pixels) from p to the four diagonal strokes [r0, r1] along |x| = |y|, minus half the width.
float HmStrokesSdf(float2 p, float r0, float r1, float halfWidth)
{
    float2 q = abs(p);                     // the four strokes are mirror images: fold into one quadrant
    float h = clamp(dot(q, float2(kHmDiag, kHmDiag)), r0, r1);
    return length(q - h * float2(kHmDiag, kHmDiag)) - halfWidth;
}

float HmEaseOutCubic(float x)
{
    x = 1.0 - saturate(x);
    return 1.0 - x * x * x;
}

// "Over" of a premultiplied layer onto a premultiplied accumulator.
float4 HmOver(float4 dst, float4 src)
{
    return src + dst * (1.0 - src.a);
}

// One coverage layer: dark rim under a coloured fill. Returns premultiplied rgba.
float4 HmLayer(float d, float3 colour, float alpha, float rimPx)
{
    float fill = saturate(0.5 - d);                    // 1 px anti-aliased edge
    float rim = saturate(0.5 - (d - rimPx)) * hmOutlineAlpha;
    float4 o = float4(0, 0, 0, rim * alpha);           // black rim
    o = HmOver(o, float4(colour * fill * alpha, fill * alpha));
    return o;
}

// One event at age t (s). echo: the headshot ring (a headshot arrives with the kill / knock-down in game, so any
// kind can carry it; it is always the headshot colour). Premultiplied rgba.
float4 HmEvent(float2 p, float t, int kind, bool echo)
{
    bool kill = (kind == HM_KIND_KILL);
    float hold = kill ? hmKillHold : hmHold;
    float fade = kill ? hmKillFade : hmFade;
    float life = hold + fade;
    if (t < 0.0 || t >= life)
        return 0;

    float alpha = 1.0 - smoothstep(hold, life, t);
    float s = hmScale * (kill ? hmKillScale : 1.0);
    float settle = HmEaseOutCubic(t / max(hmPopTime, 1e-3));
    float pop = hmPop * (1.0 - settle) * (kill ? 1.5 : 1.0);

    float r0 = (hmGap + pop) * s;
    float r1 = r0 + hmLength * s;
    float halfW = 0.5 * hmThickness * s * (kill ? 1.15 : 1.0);
    float rim = max(hmOutline * hmScale, 0.75);

    float4 o = HmLayer(HmStrokesSdf(p, r0, r1, halfW), hmColor[kind].rgb, alpha, rim);

    if ((echo || kind == HM_KIND_HEADSHOT) && t < hmEchoTime)
    {
        // a thinner second set of strokes that flies outward and fades: reads as "extra" without a new colour
        float e = t / hmEchoTime;
        float er0 = r1 + (3.0 + hmEchoSpeed * t) * hmScale;
        float er1 = er0 + 0.6 * hmLength * hmScale;
        float ea = (1.0 - e) * (1.0 - e);
        o = HmOver(HmLayer(HmStrokesSdf(p, er0, er1, halfW * 0.7), hmColor[HM_KIND_HEADSHOT].rgb, ea, rim), o);
    }
    return o;
}

// All live events at pixel position px. Premultiplied rgba, already scaled by hmOpacity.
float4 HitmarkerShade(float2 px)
{
    float2 p = px - hmCenter;
    // cheap reject: nothing reaches beyond this radius (kill + pop + echo, generous)
    float reach = (hmGap * hmKillScale * 1.5 + hmPop * 1.5 + hmLength * 2.0 + hmEchoSpeed * hmEchoTime + 16.0) * hmScale;
    if (dot(p, p) > reach * reach)
        return 0;

    // the newest live event replaces the older ones at once (as in modern shooters): a kill's longer strokes would
    // otherwise show the inner ends of the earlier hits (two-tone arms). Slots are oldest first.
    float4 o = 0;
    [unroll]
    for (int i = HM_MAX_EVENTS - 1; i >= 0; --i)
    {
        if (hmEvent[i].z > 0.5)
        {
            o = HmEvent(p, hmEvent[i].x, (int)hmEvent[i].y, hmEvent[i].w > 0.5);
            break;
        }
    }
    return o * hmOpacity;
}

#endif
