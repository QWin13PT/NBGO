// Ridgeback side project: recognise the game's dog-icon sheet and build our copy (plain C++, no D3D): used by
// mgsvcs_dog_icon.h and tests/emu/dog_icon_emu.cpp (checked against the real sheets read from the game files).
//
// The sheet: /Assets/tpp/ui/texture/ActionIcon/hud_acticon_icon_13_alp, BC3, 2 x 2 cells; top-right = D-Dog's wolf +
// a heart (the "pet the dog" prompt). The game makes it 256 x 256 at 2560 x 1440 (the bike's sheet did the same) or
// 128 x 128 at lower resolutions. Recognised by its coarse alpha (16 x 16 cells of 8 x 8 texels at 128 x 128, mean
// alpha, from the game file: kDogSheetSig), like the bike's vehicle sheet.
#pragma once
#include <stdlib.h>
#include <string.h>
#include "mgsvcs_dog_icon_data.h"

// BC3 mip 0 (w x w, rows of blocks `pitch` bytes apart) -> RGBA w x w; uses bike_bc3_block (mgsvcs_bike_icon_match.h)
static void dog_icon_decode(const unsigned char* src, unsigned pitch, int w, unsigned char* rgba)
{
    for (int by = 0; by < w / 4; ++by)
    {
        for (int bx = 0; bx < w / 4; ++bx)
        {
            unsigned char blk[16][4];
            bike_bc3_block(src + by * pitch + bx * 16, blk);
            for (int t = 0; t < 16; ++t)
            {
                int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                memcpy(rgba + (y * w + x) * 4, blk[t], 4);
            }
        }
    }
}

// worst difference (0..255) between the decoded sheet's coarse alpha and the game file's; <= 6 = the dog sheet
static int dog_icon_sheet_diff(const unsigned char* rgba, int w)
{
    const int c = w / 16;   // texels per signature cell (8 at 128, 16 at 256)
    int worst = 0;
    for (int cy = 0; cy < 16; ++cy)
    {
        for (int cx = 0; cx < 16; ++cx)
        {
            int sum = 0;
            for (int y = 0; y < c; ++y)
            {
                for (int x = 0; x < c; ++x)
                {
                    sum += rgba[((cy * c + y) * w + cx * c + x) * 4 + 3];
                }
            }
            int diff = abs((sum + c * c / 2) / (c * c) - (int)kDogSheetSig[cy * 16 + cx]);
            worst = diff > worst ? diff : worst;
        }
    }
    return worst;
}

// put our dog cell over the top-right cell of the decoded sheet (w = 128 or 256)
static void dog_icon_paste(unsigned char* rgba, int w)
{
    const int half = w / 2;
    const unsigned char* cell = w == 256 ? kDogIcon128 : kDogIcon64;
    for (int y = 0; y < half; ++y)
    {
        memcpy(rgba + (y * w + half) * 4, cell + y * half * 4, (size_t)half * 4);
    }
}

// the most a level of the real sheet may differ from the signature: its 256 / 128 / 64 px levels read 0 / 3 / 9. An upper
// level the game has not loaded yet reads about 255, so this tells which levels are really there
static int dog_icon_level_limit(int w)
{
    return w >= 256 ? 6 : (w >= 128 ? 8 : 24);
}

// a level w x w of the sheet -> 256 x 256, bilinear (w = 256: a copy)
static void dog_icon_upscale(const unsigned char* src, int w, unsigned char* dst)
{
    if (w == 256)
    {
        memcpy(dst, src, 256 * 256 * 4);
        return;
    }
    for (int y = 0; y < 256; ++y)
    {
        const float fy = (y + 0.5f) * w / 256.0f - 0.5f;
        const int y0 = fy < 0.0f ? 0 : (int)fy, y1 = y0 + 1 < w ? y0 + 1 : w - 1;
        const float ty = fy < 0.0f ? 0.0f : fy - (float)y0;
        for (int x = 0; x < 256; ++x)
        {
            const float fx = (x + 0.5f) * w / 256.0f - 0.5f;
            const int x0 = fx < 0.0f ? 0 : (int)fx, x1 = x0 + 1 < w ? x0 + 1 : w - 1;
            const float tx = fx < 0.0f ? 0.0f : fx - (float)x0;
            for (int ch = 0; ch < 4; ++ch)
            {
                const float a = src[(y0 * w + x0) * 4 + ch] * (1.0f - tx) + src[(y0 * w + x1) * 4 + ch] * tx;
                const float b = src[(y1 * w + x0) * 4 + ch] * (1.0f - tx) + src[(y1 * w + x1) * 4 + ch] * tx;
                dst[(y * 256 + x) * 4 + ch] = (unsigned char)(a * (1.0f - ty) + b * ty + 0.5f);
            }
        }
    }
}
