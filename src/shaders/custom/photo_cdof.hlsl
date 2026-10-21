// Photo mode lens blur v2 (ADR-0055 amendment 1): a port of Otis_Inf's Cinematic Depth of Field (CinematicDOF.fx
// v1.2.10, OtisFX, https://github.com/FransBouma/OtisFX) from ReShade FX to plain D3D11 HLSL.
//
// ---------------------------------------------------------------------------------------------------------------
// Original: Cinematic Depth of Field shader, using scatter-as-gather for ReShade 3.x+
// By Frans Bouma, aka Otis / Infuse Project (Otis_Inf), https://fransbouma.com
// Copyright (c) 2018-2022 Frans Bouma. All rights reserved.
// Redistribution and use in source and binary forms, with or without modification, are permitted provided that
// the following conditions are met:
// * Redistributions of source code must retain the above copyright notice, this list of conditions and the
//   following disclaimer.
// * Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
//   following disclaimer in the documentation and/or other materials provided with the distribution.
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
// INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
// WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
// USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
// CinematicDOF credits papers [Jimenez2014] (Call of Duty: AW), [Nilsson2012], [Lee2008] and KinoBokeh (tent filter).
// ---------------------------------------------------------------------------------------------------------------
//
// GAME_BUILD: 1.0.15.4. What changed from the original (MGSV-CS):
//  - Depth: Fox's reversed-Z depth + m_projectionParam (cPSScene row 21) instead of ReShade's linearised depth.
//  - CoC: the same thin lens, but in real pixels: signed CoC radius / the largest blur radius (g_maxBlurPx, full-res
//    pixels), so FarPlaneMaxBlur = NearPlaneMaxBlur = 1 and "pixels" scale with the real lens and resolution.
//  - Focus from the panel (no auto-focus pass); the overlay is ours (photo_focus.hlsl).
//  - Highlights: CinematicDOF's de-tonemap (AccentuateWhites), plus Fox's own HDR luminance where the scene alpha has
//    it (Fox writes alpha = sqrt(L / 32) at the combine; brightpass and exposure read a^2 * 32): pixels brighter than
//    white get that extra energy, so real lamps make bright discs. The output alpha keeps Fox's value in focus and
//    becomes the blurred image's own luminance where blurred (so Fox's bloom follows the blur).
//  - Aperture shape: procedural N-blade polygon instead of texture shapes; anamorphic factors kept as in the original.
//  - Constants come from one cbuffer (b6); the vertex-shader "info" structs are computed in the pixel shaders.

cbuffer CdofParams : register(b6)
{
    float g_focusM;          // focus distance, metres
    float g_focalMM;         // focal length, mm (35 mm equivalent)
    float g_fNumber;         // f-number
    float g_maxBlurPx;       // largest CoC radius, full-res pixels
    float2 g_size;           // full-res size, pixels
    float g_rings;           // BlurQuality (number of rings)
    float g_highlightBoost;  // HighlightBoost 0..1
    float g_anaFactor;       // HighlightAnamorphicFactor (1 = spherical)
    float g_anaSpread;       // HighlightAnamorphicSpreadFactor
    float g_anaAlign;        // HighlightAnamorphicAlignmentFactor
    float g_busy;            // BokehBusyFactor
    float g_postSmooth;      // PostBlurSmoothing
    float g_mitigate;        // MitigateUndersampling (0 / 1)
    float g_blades;          // 0 = round, else polygon blades
    float g_bladeRot;        // blade rotation, radians
    float g_foxHdr;          // 0..1: how much of Fox's HDR luminance (scene alpha) feeds the highlights
    float3 g_pad;
};

cbuffer SceneCopy : register(b7)
{
    float4 g_scene[30];   // cPSScene (row 21 = m_projectionParam)
};

Texture2D<float4> inSharp : register(t0);     // sharp scene copy (rgb display-encoded, a = Fox's sqrt(L / 32))
Texture2D<float> inDepth : register(t1);      // Fox's depth (reversed Z)
Texture2D<float4> texA : register(t2);        // pass inputs (see each pass)
Texture2D<float4> texB : register(t3);
Texture2D<float4> texC : register(t4);
Texture2D<float4> texD : register(t5);
SamplerState sPointMirror : register(s6);
SamplerState sLinearMirror : register(s7);

#define SENSOR_SIZE 0.024
#define PI 3.1415926535897932
#define TILE_SIZE 1
#define GROUND_TRUTH_SCREEN_WIDTH 1920.0
#define GROUND_TRUTH_SCREEN_HEIGHT 1200.0
static const float kHighlightGamma = 2.2;      // HighlightGammaFactor (default)
static const float kNearFarComp = 1.0;         // NearFarDistanceCompensation (default)
static const float kFarMax = 1.0;              // FarPlaneMaxBlur: our CoC is already normalised to the largest blur
static const float kNearMax = 1.0;             // NearPlaneMaxBlur

float2 PixelSize() { return 1.0 / g_size; }
float2 HalfPixelSize() { return 2.0 / g_size; }

void vs_main(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// ---- functions (CinematicDOF, adapted where marked) ----

float3 ConeOverlap(float3 fragment)
{
    float k = 0.4 * 0.33;
    float2 f = float2(1 - 2 * k, k);
    float3x3 m = float3x3(f.xyy, f.yxy, f.yyx);
    return mul(fragment, m);
}

float3 ConeOverlapInverse(float3 fragment)
{
    float k = 0.4 * 0.33;
    float2 f = float2(k - 1, k) * rcp(3 * k - 1);
    float3x3 m = float3x3(f.xyy, f.yxy, f.yyx);
    return mul(fragment, m);
}

float3 AccentuateWhites(float3 fragment)
{
    fragment = pow(abs(ConeOverlap(fragment)), kHighlightGamma);
    return fragment / max((1.001 - (g_highlightBoost * fragment)), 0.001);
}

float3 CorrectForWhiteAccentuation(float3 fragment)
{
    float3 toReturn = fragment / (1.001 + (g_highlightBoost * fragment));
    return ConeOverlapInverse(pow(abs(toReturn), 1.0 / kHighlightGamma));
}

// MGSV-CS: Fox's HDR luminance (scene alpha) on top of the de-tonemapped colour: only above white, capped
float3 AccentuateWithFoxHdr(float4 sharp)
{
    float3 c = AccentuateWhites(saturate(sharp.rgb));
    const float foxL = sharp.a * sharp.a * 32.0;
    const float ldrL = dot(saturate(sharp.rgb), float3(0.2126, 0.7152, 0.0722));
    const float gain = 1.0 + g_foxHdr * saturate((foxL - 1.0) / 31.0) * 31.0 * saturate((ldrL - 0.7) / 0.3);
    return c * gain;
}

float4 CalculateAnamorphicFactor(float2 pixelVector)
{
    float normalizedFactor = lerp(1, g_anaFactor, lerp(length(pixelVector * 2), 1, g_anaSpread));
    return float4(0, 1 + (1 - normalizedFactor), normalizedFactor, 0);
}

float2x2 CalculateAnamorphicRotationMatrix(float2 texcoord)
{
    float2 pixelVector = normalize(texcoord - 0.5 + 1e-6);
    float limiter = (1 - g_anaAlign) / 2;
    pixelVector.y = clamp(pixelVector.y, -limiter, limiter);
    float2 refVector = normalize(float2(-0.5, 0));
    float2 sincosFactor = float2(0, 0);
    sincos(atan2(pixelVector.y, pixelVector.x) - atan2(refVector.y, refVector.x), sincosFactor.x, sincosFactor.y);
    return float2x2(sincosFactor.y, sincosFactor.x, -sincosFactor.x, sincosFactor.y);
}

float2 MorphPointOffsetWithAnamorphicDeltas(float2 pointOffset, float4 anamorphicFactors, float2x2 anamorphicRotationMatrix)
{
    pointOffset.x = pointOffset.x * anamorphicFactors.x + pointOffset.x * anamorphicFactors.z;
    pointOffset.y = pointOffset.y * anamorphicFactors.y + pointOffset.y * anamorphicFactors.w;
    return mul(pointOffset, anamorphicRotationMatrix);
}

// MGSV-CS: procedural polygon aperture (stands in for the shape textures). 1 = inside the blade polygon at this tap.
float ShapeWeight(float angle, float ringFraction)
{
    if (g_blades < 2.5)
    {
        return 1.0;
    }
    const float seg = 2.0 * PI / g_blades;
    const float t = fmod(angle - g_bladeRot + 20.0 * PI, seg) - seg * 0.5;
    const float edge = cos(seg * 0.5) / cos(t);   // polygon radius in this direction (1 at the corners)
    return ringFraction <= edge + 0.02 ? 1.0 : 0.0;
}

float LinearDepthM(float2 texcoord)
{
    uint w, h;
    inDepth.GetDimensions(w, h);
    const int2 p = int2(saturate(texcoord) * float2(w - 1, h - 1) + 0.5);
    const float d = inDepth.Load(int3(p, 0));
    if (d <= 1e-7)
    {
        return 1e6;   // sky
    }
    return min(g_scene[21].z / max(d - g_scene[21].w, 1e-9), 1e6);
}

// MGSV-CS: CalculateBlurDiscSize in real pixels: thin-lens CoC [Lee2008] on the 35 mm frame, radius in full-res pixels,
// divided by the largest blur. Near < 0, in focus 0, far > 0, range [-1, 1].
float CalculateBlurDiscSize(float2 texcoord)
{
    const float z = LinearDepthM(texcoord);
    const float f = g_focalMM * 0.001;
    const float s = max(g_focusM, f * 1.01);
    const float cocM = (f * f / (max(g_fNumber, 0.1) * (s - f))) * abs(z - s) / max(z, 1e-4);   // diameter on the frame
    const float radiusPx = cocM / SENSOR_SIZE * g_size.y * 0.5;
    const float toReturn = saturate(radiusPx / max(g_maxBlurPx, 1.0));
    return (z < s) ? -toReturn : toReturn;
}

float CalculateSampleWeight(float sampleRadiusInCoC, float ringDistanceInCoC)
{
    return saturate(sampleRadiusInCoC - (ringDistanceInCoC * kNearFarComp) + 0.5);
}

// ---- passes ----

// 1. CoC (full res, R16F)
float ps_coc(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return CalculateBlurDiscSize(uv);
}

// 2-3. tile min CoC, horizontal then vertical (full res). texA = CoC / tile tmp
float ps_tile_h(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float tileSize = TILE_SIZE * (g_size.x / GROUND_TRUTH_SCREEN_WIDTH);
    float minCoC = 10;
    float2 coordOffset = float2(PixelSize().x, 0);
    for (float i = 0; i <= tileSize; ++i)
    {
        minCoC = min(minCoC, texA.SampleLevel(sPointMirror, uv + coordOffset, 0).r);
        minCoC = min(minCoC, texA.SampleLevel(sPointMirror, uv - coordOffset, 0).r);
        coordOffset.x += PixelSize().x;
    }
    return minCoC;
}

float ps_tile_v(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float tileSize = TILE_SIZE * (g_size.y / GROUND_TRUTH_SCREEN_HEIGHT);
    float minCoC = 10;
    float2 coordOffset = float2(0, PixelSize().y);
    for (float i = 0; i <= tileSize; ++i)
    {
        minCoC = min(minCoC, texA.SampleLevel(sPointMirror, uv + coordOffset, 0).r);
        minCoC = min(minCoC, texA.SampleLevel(sPointMirror, uv - coordOffset, 0).r);
        coordOffset.y += PixelSize().y;
    }
    return minCoC;
}

// 4. neighbour tiles (full res). texA = tile
float ps_tile_neighbor(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float minCoC = 10;
    float tileSizeX = TILE_SIZE * (g_size.x / GROUND_TRUTH_SCREEN_WIDTH);
    float tileSizeY = TILE_SIZE * (g_size.y / GROUND_TRUTH_SCREEN_HEIGHT);
    float2 baseCoordOffset = float2(PixelSize().x * (tileSizeX * 2 + 1), PixelSize().x * (tileSizeY * 2 + 1));
    for (float i = -1; i < 2; i++)
    {
        for (float j = -1; j < 2; j++)
        {
            float2 coordOffset = float2(baseCoordOffset.x * i, baseCoordOffset.y * j);
            minCoC = min(minCoC, texA.SampleLevel(sPointMirror, uv + coordOffset, 0).r);
        }
    }
    return minCoC;
}

float GetBlurDiscRadiusFromSource(float2 texcoord, bool flattenToZero)
{
    float coc = texA.SampleLevel(sPointMirror, texcoord, 0).r;
    return (flattenToZero && coc >= 0) ? 0 : abs(coc);
}

// MGSV-CS: the near CoC spreads as far as the near blur reaches (the original's spread is tied to its pixel scale)
float NearSpreadScale()
{
    return max(g_maxBlurPx / 9.4, 1.0);
}

float PerformSingleValueGaussianBlur(float2 texcoord, float2 offsetWeight, bool flattenToZero)
{
    float offset[18] = { 0.0, 1.4953705027, 3.4891992113, 5.4830312105, 7.4768683759, 9.4707125766, 11.4645656736,
        13.4584295168, 15.4523059431, 17.4461967743, 19.4661974725, 21.4627427973, 23.4592916956, 25.455844494,
        27.4524015179, 29.4489630909, 31.445529535, 33.4421011704 };
    float weight[18] = { 0.033245, 0.0659162217, 0.0636705814, 0.0598194658, 0.0546642566, 0.0485871646, 0.0420045997,
        0.0353207015, 0.0288880982, 0.0229808311, 0.0177815511, 0.013382297, 0.0097960001, 0.0069746748, 0.0048301008,
        0.0032534598, 0.0021315311, 0.0013582974 };
    float coc = GetBlurDiscRadiusFromSource(texcoord, flattenToZero) * weight[0];
    float2 factorToUse = offsetWeight * kNearMax * 0.8f * NearSpreadScale();
    for (int i = 1; i < 18; ++i)
    {
        float2 coordOffset = factorToUse * offset[i];
        coc += GetBlurDiscRadiusFromSource(texcoord + coordOffset, flattenToZero) * weight[i];
        coc += GetBlurDiscRadiusFromSource(texcoord - coordOffset, flattenToZero) * weight[i];
    }
    return saturate(coc);
}

// 5. near CoC gaussian, horizontal (half res). texA = neighbour tiles
float ps_coc_gauss1(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return PerformSingleValueGaussianBlur(uv, float2(PixelSize().x * (g_size.x / GROUND_TRUTH_SCREEN_WIDTH), 0.0), true);
}

// 6. near CoC gaussian, vertical (half res, RG16F): r = blurred near CoC, g = tile CoC. texA = gauss1, texB = tiles
float2 ps_coc_gauss2(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return float2(PerformSingleValueGaussianBlur(uv, float2(0.0, PixelSize().y * (g_size.y / GROUND_TRUTH_SCREEN_HEIGHT)), false),
        texB.SampleLevel(sPointMirror, uv, 0).x);
}

// 7. pre-blur (half res): de-tonemapped scene; with "mitigate undersampling" a small same-plane blur [Jimenez2014].
//    texA = CoC (full res)
float4 ps_preblur(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float numberOfRingsIn = round(g_rings);
    const float radiusFactor = 1.0 / max(numberOfRingsIn, 1);
    const float pointsFirstRing = max(numberOfRingsIn - 3, 2);
    float4 fragment = float4(AccentuateWithFoxHdr(inSharp.SampleLevel(sLinearMirror, uv, 0)), 0);
    if (g_mitigate < 0.5)
    {
        return fragment;
    }
    const float maxPx = g_maxBlurPx;
    float signedFragmentRadius = texA.SampleLevel(sPointMirror, uv, 0).x * radiusFactor;
    float absoluteFragmentRadius = abs(signedFragmentRadius);
    bool isNearPlaneFragment = signedFragmentRadius < 0;
    float blurFactorToUse = isNearPlaneFragment ? kNearMax : kFarMax;
    float numberOfRings = max(numberOfRingsIn - 2, 1);
    float4 average = absoluteFragmentRadius == 0 ? fragment : float4(fragment.rgb * absoluteFragmentRadius, absoluteFragmentRadius);
    float2 pointOffset = float2(0, 0);
    float2 ringRadiusDeltaCoords = PixelSize() * (maxPx * absoluteFragmentRadius) * rcp((numberOfRings - 1) + (numberOfRings == 1));
    float pointsOnRing = pointsFirstRing;
    float2 currentRingRadiusCoords = ringRadiusDeltaCoords;
    float cocPerRing = (signedFragmentRadius * blurFactorToUse) / numberOfRings;
    for (float ringIndex = 0; ringIndex < numberOfRings; ringIndex++)
    {
        float anglePerPoint = 6.28318530717958 / pointsOnRing;
        float angle = anglePerPoint;
        float ringDistance = cocPerRing * ringIndex;
        for (float pointNumber = 0; pointNumber < pointsOnRing; pointNumber++)
        {
            sincos(angle, pointOffset.y, pointOffset.x);
            float2 tapCoords = uv + (pointOffset * currentRingRadiusCoords);
            float signedSampleRadius = texA.SampleLevel(sPointMirror, tapCoords, 0).x * radiusFactor;
            float absoluteSampleRadius = abs(signedSampleRadius);
            float isSamePlaneAsFragment = ((signedSampleRadius > 0 && !isNearPlaneFragment) || (signedSampleRadius <= 0 && isNearPlaneFragment));
            float weight = CalculateSampleWeight(absoluteSampleRadius * blurFactorToUse, ringDistance) * isSamePlaneAsFragment *
                (absoluteFragmentRadius - absoluteSampleRadius < 0.001);
            average.rgb += AccentuateWithFoxHdr(inSharp.SampleLevel(sLinearMirror, tapCoords, 0)) * weight;
            average.w += weight;
            angle += anglePerPoint;
        }
        pointsOnRing += pointsFirstRing;
        currentRingRadiusCoords += ringRadiusDeltaCoords;
    }
    fragment.rgb = average.rgb / (average.w + (average.w == 0));
    return fragment;
}

// 8. far plane disc blur (half res). texA = pre-blurred (half), texB = CoC (full)
float4 ps_far(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float numberOfRings = round(g_rings);
    const float farPlaneMaxBlurInPixels = g_maxBlurPx;
    const float pointsFirstRing = 7;
    float4 fragment = texA.SampleLevel(sLinearMirror, uv, 0);
    float fragmentRadius = texB.SampleLevel(sPointMirror, uv, 0).r;
    if (fragmentRadius < 0 || farPlaneMaxBlurInPixels <= 0)
    {
        return fragment;
    }
    float bokehBusyFactorToUse = saturate(1.0 - g_busy);
    float4 average = float4(fragment.rgb * fragmentRadius * bokehBusyFactorToUse, bokehBusyFactorToUse);
    float2 pointOffset = float2(0, 0);
    float2 ringRadiusDeltaCoords = (PixelSize() * farPlaneMaxBlurInPixels * fragmentRadius) / numberOfRings;
    float2 currentRingRadiusCoords = ringRadiusDeltaCoords;
    float cocPerRing = (fragmentRadius * kFarMax) / numberOfRings;
    float pointsOnRing = pointsFirstRing;
    float4 anamorphicFactors = CalculateAnamorphicFactor(uv - 0.5);
    float2x2 anamorphicRotationMatrix = CalculateAnamorphicRotationMatrix(uv);
    for (float ringIndex = 0; ringIndex < numberOfRings; ringIndex++)
    {
        float anglePerPoint = 6.28318530717958 / pointsOnRing;
        float angle = anglePerPoint;
        float ringWeight = lerp(ringIndex / numberOfRings, 1, bokehBusyFactorToUse);
        float ringDistance = cocPerRing * ringIndex;
        float shapeRingFraction = (ringIndex + 1) / numberOfRings;
        for (float pointNumber = 0; pointNumber < pointsOnRing; pointNumber++)
        {
            sincos(angle, pointOffset.y, pointOffset.x);
            float shape = ShapeWeight(angle, shapeRingFraction);
            float2 offset = MorphPointOffsetWithAnamorphicDeltas(pointOffset, anamorphicFactors, anamorphicRotationMatrix);
            float2 tapCoords = uv + (offset * currentRingRadiusCoords);
            float sampleRadius = texB.SampleLevel(sPointMirror, tapCoords, 0).r;
            float weight = (sampleRadius >= 0) * ringWeight * CalculateSampleWeight(sampleRadius * kFarMax, ringDistance) * shape;
            weight *= (1.0 + min(kFarMax, 3.0f) * saturate(fragmentRadius - sampleRadius));
            float4 tap = texA.SampleLevel(sLinearMirror, tapCoords, 0);
            average.rgb += tap.rgb * weight;
            average.w += weight;
            angle += anglePerPoint;
        }
        pointsOnRing += pointsFirstRing;
        currentRingRadiusCoords += ringRadiusDeltaCoords;
    }
    fragment.rgb = average.rgb / (average.w + (average.w == 0));
    return fragment;
}

// 9. near plane disc blur (half res). texA = far result (half), texB = blurred near CoC (half, rg)
float4 ps_near(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 fragment = texA.SampleLevel(sLinearMirror, uv, 0);
    float2 fragmentRadii = texB.SampleLevel(sPointMirror, uv, 0).rg;
    float fragmentRadiusToUse = fragmentRadii.r;
    if (fragmentRadii.r <= 0)
    {
        fragment.a = 0;
        return fragment;
    }
    float numberOfRings = max(round(g_rings), 1) + 1;
    float pointsFirstRing = 7;
    float bokehBusyFactorToUse = saturate(1.0 - g_busy);
    float4 average = float4(fragment.rgb * fragmentRadiusToUse * bokehBusyFactorToUse, bokehBusyFactorToUse);
    float2 pointOffset = float2(0, 0);
    float nearPlaneBlurInPixels = g_maxBlurPx * fragmentRadiusToUse;
    float2 ringRadiusDeltaCoords = PixelSize() * (nearPlaneBlurInPixels / (numberOfRings - 1));
    float pointsOnRing = pointsFirstRing;
    float2 currentRingRadiusCoords = ringRadiusDeltaCoords;
    float4 anamorphicFactors = CalculateAnamorphicFactor(uv - 0.5);
    float2x2 anamorphicRotationMatrix = CalculateAnamorphicRotationMatrix(uv);
    for (float ringIndex = 0; ringIndex < numberOfRings; ringIndex++)
    {
        float anglePerPoint = 6.28318530717958 / pointsOnRing;
        float angle = anglePerPoint;
        float weight = lerp(ringIndex / numberOfRings, 1, smoothstep(0, 1, bokehBusyFactorToUse));
        float shapeRingFraction = (ringIndex + 1) / numberOfRings;
        for (float pointNumber = 0; pointNumber < pointsOnRing; pointNumber++)
        {
            sincos(angle, pointOffset.y, pointOffset.x);
            float shape = ShapeWeight(angle, shapeRingFraction);
            float2 offset = MorphPointOffsetWithAnamorphicDeltas(pointOffset, anamorphicFactors, anamorphicRotationMatrix);
            float2 tapCoords = uv + (offset * currentRingRadiusCoords);
            float4 tap = texA.SampleLevel(sLinearMirror, tapCoords, 0);
            float sampleWeight = weight * shape;
            average.rgb += tap.rgb * sampleWeight;
            average.w += sampleWeight;
            angle += anglePerPoint;
        }
        pointsOnRing += pointsFirstRing;
        currentRingRadiusCoords += ringRadiusDeltaCoords;
    }
    average.rgb /= (average.w + (average.w == 0));
    float alpha = saturate((min(2.5, kNearMax) + 0.4) * (fragmentRadiusToUse > 0.1 ? (fragmentRadii.g <= 0 ? 2 : 1) * fragmentRadiusToUse :
        max(fragmentRadiusToUse, -fragmentRadii.g)));
    fragment.rgb = average.rgb;
    fragment.a = alpha;
    return fragment;
}

// 10. tent filter on the far result (half res) [Jimenez2014], from KinoBokeh. texA = far result (half)
float4 ps_tent(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 coord = HalfPixelSize().xyxy * float4(1, 1, -1, 0);
    float4 average;
    average = texA.SampleLevel(sLinearMirror, uv - coord.xy, 0);
    average += texA.SampleLevel(sLinearMirror, uv - coord.wy, 0) * 2;
    average += texA.SampleLevel(sLinearMirror, uv - coord.zy, 0);
    average += texA.SampleLevel(sLinearMirror, uv + coord.zw, 0) * 2;
    average += texA.SampleLevel(sLinearMirror, uv, 0) * 4;
    average += texA.SampleLevel(sLinearMirror, uv + coord.xw, 0) * 2;
    average += texA.SampleLevel(sLinearMirror, uv + coord.zy, 0);
    average += texA.SampleLevel(sLinearMirror, uv + coord.wy, 0) * 2;
    average += texA.SampleLevel(sLinearMirror, uv + coord.xy, 0);
    return average / 16;
}

// 11. combiner (full res): sharp -> far -> near, back to display values. texA = tent (far), texB = near, texC = CoC
float4 ps_combine(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 originalFragment = inSharp.Load(int3(pos.xy, 0));
    originalFragment.rgb = AccentuateWithFoxHdr(originalFragment);
    float4 farFragment = texA.SampleLevel(sLinearMirror, uv, 0);
    float4 nearFragment = texB.SampleLevel(sLinearMirror, uv, 0);
    float pixelCoC = texC.SampleLevel(sPointMirror, uv, 0).r;
    float realCoC = pixelCoC * kFarMax;
    float blendFactor = (realCoC > 0.1) ? 1 : smoothstep(0, 1, (realCoC / 0.1));
    float4 fragment = lerp(originalFragment, farFragment, blendFactor);
    fragment.rgb = lerp(fragment.rgb, nearFragment.rgb, nearFragment.a);
    fragment.rgb = CorrectForWhiteAccentuation(fragment.rgb);
    fragment.a = 1.0;
    return fragment;
}

float4 PerformFullFragmentGaussianBlur(float2 texcoord, float2 offsetWeight)
{
    float offset[6] = { 0.0, 1.4584295168, 3.40398480678, 5.3518057801, 7.302940716, 9.2581597095 };
    float weight[6] = { 0.13298, 0.23227575, 0.1353261595, 0.0511557427, 0.01253922, 0.0019913644 };
    const float3 lumaDotWeight = float3(0.3, 0.59, 0.11);
    float coc = texC.SampleLevel(sPointMirror, texcoord, 0).r;
    float4 fragment = texA.SampleLevel(sLinearMirror, texcoord, 0);
    float fragmentLuma = dot(fragment.rgb, lumaDotWeight);
    float4 originalFragment = fragment;
    float absoluteCoC = abs(coc);
    if (absoluteCoC < 0.2 || g_postSmooth < 0.01 || fragmentLuma < 0.3)
    {
        return fragment;
    }
    fragment.rgb *= weight[0];
    float2 factorToUse = offsetWeight * g_postSmooth;
    for (int i = 1; i < 6; ++i)
    {
        float2 coordOffset = factorToUse * offset[i];
        float weightSample = weight[i];
        float sampleCoC = texC.SampleLevel(sPointMirror, texcoord + coordOffset, 0).r;
        float maskFactor = abs(sampleCoC) < 0.2;
        fragment.rgb += (originalFragment.rgb * maskFactor * weightSample) +
            (texA.SampleLevel(sLinearMirror, texcoord + coordOffset, 0).rgb * (1 - maskFactor) * weightSample);
        sampleCoC = texC.SampleLevel(sPointMirror, texcoord - coordOffset, 0).r;
        maskFactor = abs(sampleCoC) < 0.2;
        fragment.rgb += (originalFragment.rgb * maskFactor * weightSample) +
            (texA.SampleLevel(sLinearMirror, texcoord - coordOffset, 0).rgb * (1 - maskFactor) * weightSample);
    }
    return saturate(fragment);
}

// 12. post smoothing, horizontal (full res). texA = combined, texC = CoC
float4 ps_post1(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return PerformFullFragmentGaussianBlur(uv, float2(PixelSize().x, 0.0));
}

// 13. post smoothing, vertical, into the scene (full res). texA = post1, texB = combined, texC = CoC.
//     MGSV-CS: dither from a hash (no noise texture); alpha = Fox's HDR luminance where sharp, the blurred image's own
//     luminance where blurred, so the bloom that Fox builds next follows the blur.
float4 ps_final(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 fragment = PerformFullFragmentGaussianBlur(uv, float2(0.0, PixelSize().y));
    float4 originalFragment = texB.SampleLevel(sLinearMirror, uv, 0);
    const float noise = frac(sin(dot(pos.xy, float2(12.9898, 78.233))) * 43758.5453);
    fragment.rgb = saturate(fragment.rgb + lerp(-0.5 / 255.0, 0.5 / 255.0, noise));
    float coc = abs(texC.SampleLevel(sPointMirror, uv, 0).r);
    const float blurA = saturate(coc < length(PixelSize()) ? 0 : 4 * coc);
    fragment.rgb = lerp(originalFragment.rgb, fragment.rgb, blurA);
    const float4 sharp = inSharp.Load(int3(pos.xy, 0));
    const float blurL = dot(fragment.rgb, float3(0.2126, 0.7152, 0.0722));
    const float a = lerp(sharp.a, sqrt(saturate(blurL / 32.0)), max(blurA, saturate(abs(texC.SampleLevel(sPointMirror, uv, 0).r) * 10.0)));
    return float4(fragment.rgb, a);
}

// ImageBlend replacement while our blur already ran before the bloom: Fox's sharp input (= our result) through, a = 1
float4 ps_copy(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return float4(inSharp.Load(int3(pos.xy, 0)).rgb, 1.0);
}
