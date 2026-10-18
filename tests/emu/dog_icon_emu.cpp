// Offline test of the Ridgeback icon matcher (src/plugin/mgsvcs_dog_icon_match.h) on the real sheets from the game files:
// the dog sheet (hud_acticon_icon_13_alp) must match at 256 x 256 and at 128 x 128 (its mip 1, what lower resolutions
// load), the 13 other ActionIcon sheets must not, and our copy must change only the top-right cell.
// Run: tests\emu\run_dog_icon_emu.bat   (exports the sheets' raw BC3 mips with tools/ftex_tool.py first)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "../../src/plugin/mgsvcs_bike_icon_match.h"   // bike_bc3_block
#include "../../src/plugin/mgsvcs_dog_icon_match.h"

static int g_fail = 0;
static void check(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_fail += ok ? 0 : 1;
}

static std::vector<unsigned char> load(const char* path)
{
    std::vector<unsigned char> v;
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
    {
        return v;
    }
    fseek(f, 0, SEEK_END);
    v.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(v.data(), 1, v.size(), f);
    fclose(f);
    return v;
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        printf("usage: dog_icon_emu <folder with icon_NN_W.bc3>\n");
        return 2;
    }
    static unsigned char rgba[256 * 256 * 4], orig[256 * 256 * 4];
    char path[512];
    for (int w = 256; w >= 128; w /= 2)
    {
        for (int k = 1; k <= 14; ++k)
        {
            sprintf_s(path, sizeof(path), "%s\\icon_%02d_%d.bc3", argv[1], k, w);
            std::vector<unsigned char> d = load(path);
            if (d.size() != (size_t)(w / 4) * (w / 4) * 16)
            {
                printf("FAIL missing %s\n", path);
                ++g_fail;
                continue;
            }
            dog_icon_decode(d.data(), (unsigned)(w / 4 * 16), w, rgba);
            int worst = dog_icon_sheet_diff(rgba, w);
            char what[160];
            sprintf_s(what, sizeof(what), "sheet %02d at %d x %d: worst %d -> %s", k, w, w, worst,
                k == 13 ? "must match" : "must not match");
            check(k == 13 ? worst <= 6 : worst > 6, what);
            if (k == 13)
            {
                memcpy(orig, rgba, (size_t)w * w * 4);
                dog_icon_paste(rgba, w);
                int outside = 0, inside = 0;
                for (int y = 0; y < w; ++y)
                {
                    for (int x = 0; x < w; ++x)
                    {
                        bool cell = x >= w / 2 && y < w / 2;
                        bool diff = memcmp(rgba + (y * w + x) * 4, orig + (y * w + x) * 4, 4) != 0;
                        outside += !cell && diff;
                        inside += cell && diff;
                    }
                }
                sprintf_s(what, sizeof(what), "our copy at %d: %d texels changed in the dog cell, %d outside", w, inside, outside);
                check(outside == 0 && inside > w * w / 32, what);
            }
        }
    }
    printf("%s (%d failed)\n", g_fail ? "FAILED" : "ALL PASS", g_fail);
    return g_fail ? 1 : 0;
}
