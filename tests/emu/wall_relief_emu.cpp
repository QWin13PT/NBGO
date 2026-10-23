// Wall relief W1 test (ADR-0062): the plugin's recognition (src/plugin/mgsvcs_wall_relief.h) on real texture data.
// tests/emu/run_wall_relief_emu.bat writes, for a few picked textures and one that is not picked, the mips of the
// unpacked .ftex (scratch, game data) as raw blocks: <name>.mipN (N = mip index, top first) + <name>.desc (width height
// mips bc). Each is "created" through wall_relief_on_create with rows padded by 16 bytes (Fox's pitch is not assumed
// tight), then looked up: picked -> its list index, other -> -1. A second creation at the same address with other
// data must forget the first. RESULT PASS / FAIL.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>

static void log_core(const char* line)
{
    printf("  log: %s\n", line);
}

#include "../../src/plugin/mgsvcs_wall_relief.h"

static std::vector<unsigned char> slurp(const std::string& p)
{
    std::vector<unsigned char> v;
    FILE* f = NULL;
    if (fopen_s(&f, p.c_str(), "rb") == 0 && f != NULL)
    {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        v.resize((size_t)n);
        if (n > 0) fread(v.data(), 1, (size_t)n, f);
        fclose(f);
    }
    return v;
}

// Creates "texture" key from the files of one name; returns the lookup afterwards.
static int create(const std::string& dir, const std::string& name, void* key)
{
    std::vector<unsigned char> desc = slurp(dir + "\\" + name + ".desc");
    unsigned w = 0, h = 0, mips = 0, bc = 0;
    if (desc.empty() || sscanf_s((const char*)std::string(desc.begin(), desc.end()).c_str(), "%u %u %u %u", &w, &h, &mips, &bc) != 4)
    {
        printf("  %s: no desc\n", name.c_str());
        return -2;
    }
    std::vector<std::vector<unsigned char>> padded(mips);
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
    for (unsigned m = 0; m < mips; ++m)
    {
        std::vector<unsigned char> raw = slurp(dir + "\\" + name + ".mip" + std::to_string(m));
        unsigned mw = (w >> m) ? (w >> m) : 1, mh = (h >> m) ? (h >> m) : 1;
        unsigned row = ((mw + 3) / 4) * (bc == 1 ? 8 : 16), rows = (mh + 3) / 4, pitch = row + 16;
        padded[m].assign((size_t)pitch * rows, 0xCD);
        for (unsigned y = 0; y < rows && (size_t)(y + 1) * row <= raw.size(); ++y)
        {
            memcpy(padded[m].data() + (size_t)y * pitch, raw.data() + (size_t)y * row, row);
        }
        init[m].pSysMem = raw.empty() ? NULL : padded[m].data();
        init[m].SysMemPitch = pitch;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = mips;
    d.ArraySize = 1;
    d.Format = bc == 1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    wall_relief_on_create(&d, init.data(), (ID3D11Texture2D*)key);
    return wall_relief_lookup(key);
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: wall_relief_emu.exe <mip folder> <picked name> [...] -- <other name>\n");
        return 1;
    }
    std::string dir = argv[1];
    int ok = 1, k = 0, other = 0;
    for (int i = 2; i < argc; ++i)
    {
        if (strcmp(argv[i], "--") == 0)
        {
            other = 1;
            continue;
        }
        void* key = (void*)(uintptr_t)(0x10000 + 0x1000 * (++k));
        int idx = create(dir, argv[i], key);
        int good = other ? idx == -1 : (idx >= 0 && strcmp(g_wrList[idx].name, argv[i]) == 0);
        printf("%-28s -> %s %s\n", argv[i], idx >= 0 ? g_wrList[idx].name : "(not listed)", good ? "ok" : "FAIL");
        ok &= good;
    }
    // the same address created again with the not-picked data: the picked entry must be forgotten
    if (argc > 3)
    {
        void* key = (void*)(uintptr_t)(0x10000 + 0x1000);
        int idx = create(dir, argv[argc - 1], key);
        int good = idx == -1;
        printf("address reused by another texture -> %s %s\n", idx >= 0 ? g_wrList[idx].name : "(not listed)", good ? "ok" : "FAIL");
        ok &= good;
    }
    printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
