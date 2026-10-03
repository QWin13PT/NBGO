// ORIGINAL_HASH: 4ec0a8a72d2b4f2c
// GAME_BUILD: 1.0.15.4
// Status HUD on the swapchain blit (EID 15989). Copies inImage, then draws
// AO / BLOOM / GRADE ON|OFF in the top-left. Not a Present overlay.

#ifndef MGSVCS_IMAGE_SLOT
#define MGSVCS_IMAGE_SLOT 0
#endif
#ifndef MGSVCS_AO_ON
#define MGSVCS_AO_ON 0
#endif
#ifndef MGSVCS_BLOOM_ON
#define MGSVCS_BLOOM_ON 0
#endif
#ifndef MGSVCS_GRADE_ON
#define MGSVCS_GRADE_ON 0
#endif

#define MGSVCS_TREG_I(n) t##n
#define MGSVCS_TREG(n) MGSVCS_TREG_I(n)

Texture2D inImage : register(MGSVCS_TREG(MGSVCS_IMAGE_SLOT));

// 5x7 rows (bit0 = left). 0 space, 1 A, 2 B, 3 E, 4 F, 5 L, 6 M, 7 N, 8 O, 9 G, 10 R, 11 D
static const uint kGlyph[12][7] = {
    { 0, 0, 0, 0, 0, 0, 0 },
    { 14, 17, 17, 31, 17, 17, 17 },
    { 30, 17, 17, 30, 17, 17, 30 },
    { 31, 16, 16, 30, 16, 16, 31 },
    { 31, 16, 16, 30, 16, 16, 16 },
    { 16, 16, 16, 16, 16, 16, 31 },
    { 17, 27, 21, 21, 17, 17, 17 },
    { 17, 25, 21, 21, 19, 17, 17 },
    { 14, 17, 17, 17, 17, 17, 14 },
    { 14, 17, 17, 29, 17, 17, 14 },
    { 15, 17, 17, 15, 5, 9, 17 },
    { 15, 17, 17, 17, 17, 17, 15 }
};

#if MGSVCS_AO_ON
static const uint kLine0[8] = { 1, 8, 0, 8, 7, 0, 0, 0 };
#else
static const uint kLine0[8] = { 1, 8, 0, 8, 4, 4, 0, 0 };
#endif
#if MGSVCS_BLOOM_ON
static const uint kLine1[9] = { 2, 5, 8, 8, 6, 0, 8, 7, 0 };
#else
static const uint kLine1[9] = { 2, 5, 8, 8, 6, 0, 8, 4, 4 };
#endif
#if MGSVCS_GRADE_ON
static const uint kLine2[9] = { 9, 10, 1, 11, 3, 0, 8, 7, 0 };
#else
static const uint kLine2[9] = { 9, 10, 1, 11, 3, 0, 8, 4, 4 };
#endif

float hud_glyph(uint gi, uint lx, uint ly)
{
    if (gi > 11u || lx > 4u || ly > 6u)
    {
        return 0.0;
    }
    uint row = kGlyph[gi][ly];
    return ((row >> lx) & 1u) ? 1.0 : 0.0;
}

float4 main(float4 position : SV_Position) : SV_Target
{
    uint image_w = 1;
    uint image_h = 1;
    inImage.GetDimensions(image_w, image_h);
    uint2 px = uint2(position.xy);
    px = min(px, uint2(image_w, image_h) - 1u);
    float4 col = inImage.Load(int3(int2(px), 0));

    const uint scale = 2u;
    const uint origin_x = 18u;
    const uint origin_y = 16u;
    const uint cell_w = 6u * scale;
    const uint cell_h = 7u * scale;
    const uint line_gap = 4u;
    const uint pad = 8u;
    uint box_w = 9u * cell_w + pad * 2u;
    uint box_h = cell_h * 3u + line_gap * 2u + pad * 2u;
    if (px.x >= origin_x && px.y >= origin_y &&
        (px.x - origin_x) < box_w && (px.y - origin_y) < box_h)
    {
        uint2 p = uint2(px.x - origin_x, px.y - origin_y);
        col.rgb = col.rgb * 0.22 + float3(0.02, 0.03, 0.04);
        float ink = 0.0;
        if (p.x >= pad && p.y >= pad)
        {
            uint inner_x = p.x - pad;
            uint inner_y = p.y - pad;
            uint line_h = cell_h + line_gap;
            uint cx = inner_x / cell_w;
            uint lx = (inner_x % cell_w) / scale;
            if (inner_y < cell_h)
            {
                uint ly = inner_y / scale;
                if (cx < 8u)
                {
                    ink = hud_glyph(kLine0[cx], lx, ly);
                }
            }
            else if (inner_y >= line_h && inner_y < line_h + cell_h)
            {
                uint ly = (inner_y - line_h) / scale;
                if (cx < 9u)
                {
                    ink = hud_glyph(kLine1[cx], lx, ly);
                }
            }
            else if (inner_y >= line_h * 2u && inner_y < line_h * 2u + cell_h)
            {
                uint ly = (inner_y - line_h * 2u) / scale;
                if (cx < 9u)
                {
                    ink = hud_glyph(kLine2[cx], lx, ly);
                }
            }
        }
        if (ink > 0.5)
        {
#if MGSVCS_AO_ON || MGSVCS_BLOOM_ON || MGSVCS_GRADE_ON
            col.rgb = float3(0.85, 0.95, 0.70);
#else
            col.rgb = float3(0.92, 0.92, 0.88);
#endif
        }
    }
    return col;
}
