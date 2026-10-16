// Offline check of the photo-mode stubs (src/plugin/mgsvcs_photo.h): builds each stub from the original bytes in
// the exe file (read-only) and writes them out for tests/emu/photo_stub_check.py to disassemble.
// Usage: photo_stub_emu.exe mgsvtpp.exe out.bin
#include <windows.h>
#include <stdio.h>
#include <vector>
#include <math.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")
#include "imgui.h"
static void log_core(const char* s) { printf("%s\n", s); }
static int ll_readable(const void*, size_t) { return 1; }
static char* read_whole_file(const char*) { return NULL; }
#include "../../src/plugin/mgsvcs_photo.h"
// defined in the plugin by mgsvcs_core.cpp / mgsvcs_photolua.h; not needed for the stub check
static int photo_filter_get(void) { return 0; }
static void photo_filter_set(int) {}
static int photo_intensity_get(void) { return 1; }
static void photo_intensity_set(int) {}
static void photo_film_save(void) {}
static void photo_film_restore(void) {}
static int photo_lua_alive(void) { return 0; }
static int photo_lua_paused(void) { return 0; }

int main(int argc, char** argv)
{
    FILE* f = NULL;
    if (argc < 3 || fopen_s(&f, argv[1], "rb") != 0)
    {
        return 2;
    }
    std::vector<unsigned char> exe;
    fseek(f, 0, SEEK_END);
    exe.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(exe.data(), 1, exe.size(), f);
    fclose(f);
    g_phPool = (unsigned char*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    FILE* o = NULL;
    fopen_s(&o, argv[2], "wb");
    for (int i = 0; i < kPhSiteCount; i++)
    {
        unsigned char bytes[64], mask[64];
        const int n = ph_parse(kPhSites[i].pattern, bytes, mask, 64);
        long long at = -1;
        int hits = 0;
        for (size_t p = 0; p + n <= exe.size(); p++)
        {
            if (exe[p] != bytes[0])
                continue;
            int k = 1;
            while (k < n && (!mask[k] || exe[p + k] == bytes[k]))
                k++;
            if (k == n)
            {
                hits++;
                at = (long long)p;
            }
        }
        if (hits != 1)
        {
            printf("FAIL %s: %d hits\n", kPhSites[i].name, hits);
            return 1;
        }
        const int before = g_phPoolUsed;
        unsigned char* stub = ph_build(i, exe.data() + at);
        const int len = g_phPoolUsed - before;
        // record: site index, file offset of original, original pointer (for jmp-back check), stub pointer, length
        unsigned long long hdr[5] = { (unsigned long long)i, (unsigned long long)at,
            (unsigned long long)(exe.data() + at), (unsigned long long)stub, (unsigned long long)len };
        fwrite(hdr, 8, 5, o);
        fwrite(stub, 1, (size_t)len, o);
        printf("%-12s file %#llx  stub %d bytes\n", kPhSites[i].name, at, len);
    }
    // free-camera math: angles -> quaternion -> angles must round-trip (that is how photo mode starts at Fox's camera)
    {
        int bad = 0;
        for (int k = 0; k < 200; k++)
        {
            PhCam c = {};
            c.yaw = -3.0f + 0.03f * k;
            c.pitch = -1.4f + 0.014f * k;
            PhQuat q = ph_cam_quat(&c);
            unsigned char cam[0x120] = {};
            memcpy(cam + kPhCamQuat, &q, 16);
            PhCam back = {};
            ph_cam_from_game(&back, cam);
            float dy = back.yaw - c.yaw;
            while (dy > 3.14159265f) dy -= 6.2831853f;
            while (dy < -3.14159265f) dy += 6.2831853f;
            if (fabsf(dy) > 1e-3f || fabsf(back.pitch - c.pitch) > 1e-3f)
                bad++;
        }
        printf("camera round trip: %s (%d of 200 off)\n", bad ? "FAIL" : "ok", bad);
        if (bad)
            return 1;
    }
    unsigned long long vars[3] = { (unsigned long long)&g_phStruct[0], (unsigned long long)&g_phDofOverride,
        (unsigned long long)&g_phFovOverride };
    fwrite(vars, 8, 3, o);
    fclose(o);
    return 0;
}
