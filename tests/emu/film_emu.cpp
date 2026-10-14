#define _CRT_SECURE_NO_WARNINGS
// Offline check of the plugin's film model (src/plugin/mgsvcs_film_model.h) against tools/film_model.py (ADR-0047).
// Writes the 65^3 LUT and the two 1D tables (Fox curve) to <out dir>; tests/emu/film_check.py compares them.
#include <stdio.h>
#include <stdlib.h>
#include <vector>

#include "../../src/plugin/mgsvcs_film_model.h"

int main(int argc, char** argv)
{
    const char* dir = argc > 1 ? argv[1] : ".";
    FilmParams p;
    film_defaults(&p);
    static FilmModel m;
    film_init(&m, &p);
    const int n = 65;
    std::vector<unsigned short> lut((size_t)n * n * n * 4);
    film_build_lut(&m, n, lut.data(), 0, n);
    std::vector<float> inv(1024), timing(1024);
    FilmGameCurve gc = { 0, 1.0, 1.0, 0.22, 0.4, 1.33, 0.0 };
    film_build_tables(&m, &gc, 1024, inv.data(), timing.data(), NULL);
    char path[512];
    sprintf(path, "%s/film_lut65.bin", dir);
    FILE* f = fopen(path, "wb");
    if (!f) return 1;
    fwrite(lut.data(), 2, lut.size(), f);
    fclose(f);
    sprintf(path, "%s/film_tables.bin", dir);
    f = fopen(path, "wb");
    if (!f) return 1;
    fwrite(inv.data(), 4, inv.size(), f);
    fwrite(timing.data(), 4, timing.size(), f);
    fclose(f);
    printf("lights %.4f %.4f %.4f gain %.5f\n", m.lights[0], m.lights[1], m.lights[2], m.gain);
    return 0;
}
