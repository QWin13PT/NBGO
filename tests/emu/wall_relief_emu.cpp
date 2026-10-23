// Wall relief recognition test (ADR-0062 W1 + W1b): the plugin's code (src/plugin/mgsvcs_wall_relief.h) on real texture
// data. tests/emu/run_wall_relief_emu.bat writes the mips of a few picked textures and one that is not picked (temp
// folder, game data) as raw blocks: <name>.mipN + <name>.desc ("width height mips bc").
//   W1   creation with the data (rows padded by 16 bytes): picked -> its list index, other -> unlisted; a creation at the
//        same address forgets the old texture.
//   W1b  as Fox does it: the texture created empty and filled with UpdateSubresource, its view bound at PS t1 on a
//        DEFERRED context during a Blinn-family draw; the command list executed on the immediate context; 200 ms later
//        the read-back: picked -> listed, other -> unlisted; a creation at the address makes it unknown again.
// RESULT PASS / FAIL.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

static void log_core(const char* line)
{
    printf("  log: %s\n", line);
}

static uint64_t fnv1a64(const void* data, size_t n)
{
    const unsigned char* p = (const unsigned char*)data;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

// what the plugin's draw hooks keep per thread (mgsvcs_core.cpp)
static __declspec(thread) ID3D11PixelShader* t_lastPs = NULL;
static __declspec(thread) ID3D11DeviceContext* t_lastPsCtx = NULL;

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

struct Tex
{
    D3D11_TEXTURE2D_DESC d = {};
    std::vector<std::vector<unsigned char>> mips;
};

static bool load(const std::string& dir, const std::string& name, Tex& t)
{
    std::vector<unsigned char> desc = slurp(dir + "\\" + name + ".desc");
    unsigned w = 0, h = 0, mips = 0, bc = 0;
    if (desc.empty() || sscanf_s(std::string(desc.begin(), desc.end()).c_str(), "%u %u %u %u", &w, &h, &mips, &bc) != 4)
    {
        return false;
    }
    t.d.Width = w;
    t.d.Height = h;
    t.d.MipLevels = mips;
    t.d.ArraySize = 1;
    t.d.Format = bc == 1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
    t.d.SampleDesc.Count = 1;
    t.d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    t.mips.resize(mips);
    for (unsigned m = 0; m < mips; ++m) t.mips[m] = slurp(dir + "\\" + name + ".mip" + std::to_string(m));
    return true;
}

static UINT row_bytes(const Tex& t, unsigned m)
{
    unsigned mw = (t.d.Width >> m) ? (t.d.Width >> m) : 1;
    return ((mw + 3) / 4) * (t.d.Format == DXGI_FORMAT_BC1_UNORM ? 8 : 16);
}

// W1: creation with the data at a fake address
static int create_with_data(const Tex& t, void* key)
{
    std::vector<std::vector<unsigned char>> padded(t.mips.size());
    std::vector<D3D11_SUBRESOURCE_DATA> init(t.mips.size());
    for (size_t m = 0; m < t.mips.size(); ++m)
    {
        unsigned mh = (t.d.Height >> m) ? (t.d.Height >> m) : 1;
        UINT row = row_bytes(t, (unsigned)m), rows = (mh + 3) / 4, pitch = row + 16;
        padded[m].assign((size_t)pitch * rows, 0xCD);
        for (UINT y = 0; y < rows && (size_t)(y + 1) * row <= t.mips[m].size(); ++y)
        {
            memcpy(padded[m].data() + (size_t)y * pitch, t.mips[m].data() + (size_t)y * row, row);
        }
        init[m].pSysMem = padded[m].data();
        init[m].SysMemPitch = pitch;
    }
    wall_relief_on_create(&t.d, init.data(), (ID3D11Texture2D*)key);
    return wall_relief_lookup(key);
}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        printf("usage: wall_relief_emu.exe <mip folder> <picked name> [...] -- <other name>\n");
        return 1;
    }
    std::string dir = argv[1];
    std::vector<std::string> picked, other;
    bool o = false;
    for (int i = 2; i < argc; ++i)
    {
        if (strcmp(argv[i], "--") == 0) { o = true; continue; }
        (o ? other : picked).push_back(argv[i]);
    }
    int ok = 1;
    // ---- W1: creation with the data
    printf("W1 (creation with the data)\n");
    std::vector<std::string> all = picked;
    all.insert(all.end(), other.begin(), other.end());
    for (size_t i = 0; i < all.size(); ++i)
    {
        Tex t;
        if (!load(dir, all[i], t)) { printf("  %s: no data\n", all[i].c_str()); ok = 0; continue; }
        int idx = create_with_data(t, (void*)(uintptr_t)(0x10000 + 0x1000 * (i + 1)));
        int good = i < picked.size() ? (idx >= 0 && strcmp(g_wrList[idx].name, all[i].c_str()) == 0) : idx == -1;
        printf("  %-26s -> %s %s\n", all[i].c_str(), idx >= 0 ? g_wrList[idx].name : "(not listed)", good ? "ok" : "FAIL");
        ok &= good;
    }
    {
        Tex t;
        load(dir, other[0], t);
        int idx = create_with_data(t, (void*)(uintptr_t)(0x10000 + 0x1000));   // the first picked one's address
        printf("  address reused by another texture -> %s %s\n", idx >= 0 ? g_wrList[idx].name : "(not listed)", idx == -1 ? "ok" : "FAIL");
        ok &= idx == -1;
    }
    // ---- W1b: Fox's way
    printf("W1b (created empty, filled later, read back at a draw)\n");
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* imm = NULL;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &dev, NULL, &imm)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    ID3D11DeviceContext* def = NULL;
    dev->CreateDeferredContext(0, &def);
    static const char kPs[] = "Texture2D t1 : register(t1); float4 main() : SV_Target { return t1.Load(int3(0,0,0)); }";
    ID3DBlob* pb = NULL;
    D3DCompile(kPs, sizeof(kPs) - 1, "ps", NULL, NULL, "main", "ps_5_0", 0, 0, &pb, NULL);
    ID3D11PixelShader* ps = NULL;
    dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), NULL, &ps);
    g_wrPs[0] = ps;   // stands for fox3ddf_blin (the real hash cannot be faked)
    g_wrPsKind[0] = 0;
    g_wrPsCount = 1;
    std::vector<ID3D11Texture2D*> texs;
    for (auto& name : all)
    {
        Tex t;
        load(dir, name, t);
        ID3D11Texture2D* tex = NULL;
        dev->CreateTexture2D(&t.d, NULL, &tex);
        wall_relief_on_create(&t.d, NULL, tex);   // what the hook sees: no data
        for (unsigned m = 0; m < t.d.MipLevels; ++m)
        {
            imm->UpdateSubresource(tex, D3D11CalcSubresource(m, 0, t.d.MipLevels), NULL, t.mips[m].data(), row_bytes(t, m), 0);
        }
        ID3D11ShaderResourceView* srv = NULL;
        dev->CreateShaderResourceView(tex, NULL, &srv);
        // a Blinn-family draw recorded on the deferred context
        def->PSSetShader(ps, NULL, 0);
        def->PSSetShaderResources(1, 1, &srv);
        t_lastPs = ps;
        t_lastPsCtx = def;
        wall_relief_note_draw(def);
        srv->Release();
        texs.push_back(tex);
    }
    ID3D11CommandList* cl = NULL;
    def->FinishCommandList(FALSE, &cl);
    imm->ExecuteCommandList(cl, FALSE);
    cl->Release();
    // the game calls this after every ExecuteCommandList: a map that finds the GPU still busy is tried again
    for (int tries = 0; tries < 30; ++tries)
    {
        Sleep(100);
        wall_relief_after_execute(imm);
        int busy = 0;
        for (int i = 0; i < WR_RB; ++i) busy |= g_wrRb[i].state != 0;
        if (!busy) break;
    }
    for (size_t i = 0; i < all.size(); ++i)
    {
        int idx = wall_relief_lookup(texs[i]);
        int good = i < picked.size() ? (idx >= 0 && strcmp(g_wrList[idx].name, all[i].c_str()) == 0) : idx == -1;
        printf("  %-26s -> %s %s\n", all[i].c_str(), idx >= 0 ? g_wrList[idx].name : "(not listed)", good ? "ok" : "FAIL");
        ok &= good;
    }
    {
        D3D11_TEXTURE2D_DESC d = {};
        texs[0]->GetDesc(&d);
        wall_relief_on_create(&d, NULL, texs[0]);   // a new texture at that address
        AcquireSRWLockShared(&g_wrLock);
        int unknown = wall_relief_slot(texs[0]) == NULL;
        ReleaseSRWLockShared(&g_wrLock);
        printf("  re-created at the same address -> %s %s\n", unknown ? "unknown again" : "still filed", unknown ? "ok" : "FAIL");
        ok &= unknown;
    }
    printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
