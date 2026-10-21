// Motorcycle side project: BC3 decode + the vehicle icon atlas check (plain C++, no D3D): used by
// mgsvcs_bike_icon.h and tests/emu/bike_icon_emu.cpp (checked against the atlas bytes from car_icon.rdc).
#pragma once
#include <stdlib.h>
#include <string.h>
#include "mgsvcs_bike_icon_data.h"

// one BC3 block (16 bytes) -> 4 x 4 RGBA
static void bike_bc3_block(const unsigned char* b, unsigned char out[16][4])
{
    unsigned char a[8];
    a[0] = b[0];
    a[1] = b[1];
    if (a[0] > a[1])
    {
        for (int i = 1; i <= 6; ++i)
        {
            a[i + 1] = (unsigned char)(((7 - i) * a[0] + i * a[1] + 3) / 7);
        }
    }
    else
    {
        for (int i = 1; i <= 4; ++i)
        {
            a[i + 1] = (unsigned char)(((5 - i) * a[0] + i * a[1] + 2) / 5);
        }
        a[6] = 0;
        a[7] = 255;
    }
    unsigned long long ai = 0;
    for (int i = 0; i < 6; ++i)
    {
        ai |= (unsigned long long)b[2 + i] << (8 * i);
    }
    unsigned c0 = b[8] | (b[9] << 8), c1 = b[10] | (b[11] << 8);
    unsigned char c[4][3];
    unsigned cs[2] = { c0, c1 };
    for (int k = 0; k < 2; ++k)
    {
        unsigned r = (cs[k] >> 11) & 31, g = (cs[k] >> 5) & 63, bl = cs[k] & 31;
        c[k][0] = (unsigned char)((r << 3) | (r >> 2));
        c[k][1] = (unsigned char)((g << 2) | (g >> 4));
        c[k][2] = (unsigned char)((bl << 3) | (bl >> 2));
    }
    for (int ch = 0; ch < 3; ++ch)   // BC3's colour block is always the 4-colour mode
    {
        c[2][ch] = (unsigned char)((2 * c[0][ch] + c[1][ch] + 1) / 3);
        c[3][ch] = (unsigned char)((c[0][ch] + 2 * c[1][ch] + 1) / 3);
    }
    unsigned ci = b[12] | (b[13] << 8) | (b[14] << 16) | ((unsigned)b[15] << 24);
    for (int t = 0; t < 16; ++t)
    {
        int k = (ci >> (2 * t)) & 3;
        out[t][0] = c[k][0];
        out[t][1] = c[k][1];
        out[t][2] = c[k][2];
        out[t][3] = a[(ai >> (3 * t)) & 7];
    }
}


// decode a 128 x 128 BC3 mip (pitch = bytes per row of blocks) into rgba and compare its coarse alpha (16 x 16 cells of
// 8 x 8) with the game's vehicle icon atlas; returns the worst cell difference (the plugin accepts <= 6)
static int bike_icon_atlas_match(const unsigned char* src, unsigned pitch, unsigned char* rgba)
{
    for (int by = 0; by < 32; ++by)
    {
        for (int bx = 0; bx < 32; ++bx)
        {
            unsigned char blk[16][4];
            bike_bc3_block(src + by * pitch + bx * 16, blk);
            for (int t = 0; t < 16; ++t)
            {
                int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                memcpy(rgba + (y * 128 + x) * 4, blk[t], 4);
            }
        }
    }
    int worst = 0;
    for (int cy = 0; cy < 16; ++cy)
    {
        for (int cx = 0; cx < 16; ++cx)
        {
            int sum = 0;
            for (int y = 0; y < 8; ++y)
            {
                for (int x = 0; x < 8; ++x)
                {
                    sum += rgba[((cy * 8 + y) * 128 + cx * 8 + x) * 4 + 3];
                }
            }
            int diff = abs((sum + 32) / 64 - (int)kBikeAtlasSig[cy * 16 + cx]);
            worst = diff > worst ? diff : worst;
        }
    }
    return worst;
}

// the same check for a 256 x 256 BC3 mip 0 (5th test: at 2560 x 1440 no 128 x 128 sheet ever showed; the capture was at
// 1920 x 1080 and the HUD near the bike also used 256 x 256 textures): decoded, box-downsampled to 128 x 128 into rgba
static int bike_icon_atlas_match256(const unsigned char* src, unsigned pitch, unsigned char* rgba)
{
    static unsigned char big[256 * 256 * 4];
    for (int by = 0; by < 64; ++by)
    {
        for (int bx = 0; bx < 64; ++bx)
        {
            unsigned char blk[16][4];
            bike_bc3_block(src + by * pitch + bx * 16, blk);
            for (int t = 0; t < 16; ++t)
            {
                int x = bx * 4 + (t & 3), y = by * 4 + (t >> 2);
                memcpy(big + (y * 256 + x) * 4, blk[t], 4);
            }
        }
    }
    for (int y = 0; y < 128; ++y)
    {
        for (int x = 0; x < 128; ++x)
        {
            for (int ch = 0; ch < 4; ++ch)
            {
                int v = big[((2 * y) * 256 + 2 * x) * 4 + ch] + big[((2 * y) * 256 + 2 * x + 1) * 4 + ch] +
                        big[((2 * y + 1) * 256 + 2 * x) * 4 + ch] + big[((2 * y + 1) * 256 + 2 * x + 1) * 4 + ch];
                rgba[(y * 128 + x) * 4 + ch] = (unsigned char)((v + 2) / 4);
            }
        }
    }
    int worst = 0;
    for (int cy = 0; cy < 16; ++cy)
    {
        for (int cx = 0; cx < 16; ++cx)
        {
            int sum = 0;
            for (int y = 0; y < 8; ++y)
            {
                for (int x = 0; x < 8; ++x)
                {
                    sum += rgba[((cy * 8 + y) * 128 + cx * 8 + x) * 4 + 3];
                }
            }
            int diff = abs((sum + 32) / 64 - (int)kBikeAtlasSig[cy * 16 + cx]);
            worst = diff > worst ? diff : worst;
        }
    }
    return worst;
}
