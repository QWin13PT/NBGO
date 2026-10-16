// Offline check of the motorcycle icon swap's recognition (src/plugin/mgsvcs_bike_icon_match.h, the plugin's code):
// the game's vehicle icon atlas (raw BC3 mip 0 from car_icon.rdc, texture 7175) must match, other data must not.
// Usage: bike_icon_emu.exe atlas_mip0.bc3     (tests\emu\run_bike_icon_emu.bat); exit 0 = pass

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/plugin/mgsvcs_bike_icon_match.h"

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: bike_icon_emu atlas_mip0.bc3\n");
        return 2;
    }
    static unsigned char bc3[16384], rgba[128 * 128 * 4];
    FILE* f = NULL;
    if (fopen_s(&f, argv[1], "rb") != 0 || f == NULL || fread(bc3, 1, sizeof(bc3), f) != sizeof(bc3))
    {
        fprintf(stderr, "cannot read %s (16384 bytes of BC3)\n", argv[1]);
        return 2;
    }
    fclose(f);
    int worst = bike_icon_atlas_match(bc3, 32 * 16, rgba);
    printf("game atlas: worst cell difference %d (pass <= 6)\n", worst);
    int fails = worst > 6;
    // the 4WD cell decodes as the capture shows it: alpha bbox y 14-51 within x 64-127 / y 64-127
    int ymin = 999, ymax = -1;
    for (int y = 64; y < 128; ++y)
    {
        for (int x = 64; x < 128; ++x)
        {
            if (rgba[(y * 128 + x) * 4 + 3] > 128)
            {
                ymin = y < ymin ? y : ymin;
                ymax = y > ymax ? y : ymax;
            }
        }
    }
    printf("4WD cell solid rows %d-%d (capture: about 78-114)\n", ymin, ymax);
    fails += ymin < 74 || ymax > 118;
    // other data must not match: a shuffled copy, all transparent, all opaque
    static unsigned char other[16384];
    for (int i = 0; i < 16384; ++i)
    {
        other[i] = bc3[(i * 7919) % 16384];
    }
    int w1 = bike_icon_atlas_match(other, 32 * 16, rgba);
    memset(other, 0, sizeof(other));
    int w2 = bike_icon_atlas_match(other, 32 * 16, rgba);
    memset(other, 255, sizeof(other));
    int w3 = bike_icon_atlas_match(other, 32 * 16, rgba);
    printf("shuffled %d, transparent %d, opaque %d (all must be > 6)\n", w1, w2, w3);
    fails += w1 <= 6 || w2 <= 6 || w3 <= 6;
    printf(fails ? "FAIL\n" : "PASS\n");
    return fails ? 1 : 0;
}
