// Terrain blending, offline (ADR-0072 B1). Inputs (gitignored, game data): captures\emu\<capture>_tblend (B0: Fox's
// finished G-buffer, depth-stencil and terrain-only depth, the camera-velocity draw's cPSScene, the terrain VS constants;
// tools/rdc_terrain_blend_b0.py) and captures\emu\<capture>_tblend_tex (terrain colour draws: Fox's terrain textures,
// samplers and cPSMaterial; tools/rdc_export_draws.py). src/shaders/custom/terrain_blend_ps.hlsl is drawn full screen
// into copies of Fox's three targets with Fox's terrain bindings, as the plugin would:
//   GROUND  (debug 2) the ground's material (terrain_material.hlsli, mips from the pixel's size on the ground) on Fox's
//           own terrain pixels nearer than 100 m against what Fox's terrain shader wrote there: albedo, normal, class
//   KEEP    the blend: every pixel it must leave (sky, terrain, moving, grass) bit for bit Fox's on all three targets
//   BLEND   pixels changed; images Fox | blended (albedo and a simple lit view) of the frame, the weight, two close-ups
//   LINK    ps_terrain_mask (the plugin's terrain mask replay) reads only what Fox's terrain vertex shader writes, at the
//           same registers
// RESULT PASS when LINK holds, KEEP is exact and GROUND within tolerance (median albedo error <= 6 / 255, median normal
// angle <= 8 degrees); the images are for the eye.
// Settings (environment): MGSVCS_TB_BAND (m, 0.5), MGSVCS_TB_STRENGTH (1), MGSVCS_TB_NOISE (m, 0.15), MGSVCS_TB_UP
// (band scale on up-facing surfaces, 1.6), MGSVCS_TB_FADE (m, 100: fades out to +40 m), MGSVCS_TB_PROBE ("stands up"
// probes at 1x and 2x this, m, 0.6), MGSVCS_TB_FLAT (weight kept on flat things, 0), MGSVCS_TB_TOL (probe depth
// tolerance, m, 1).
// Usage: terrain_blend_emu.exe <capture> <image folder>   (repo root)
#define BLINN_NO_MAIN
#include "blinn_ps_emu.cpp"
#include <algorithm>
#include <chrono>
#include <d3d11shader.h>
#pragma comment(lib, "dxguid.lib")

// LINK: every input of ps_terrain_mask is an output of Fox's terrain colour vertex shader at the same register and
// semantic, with its components written (the mask replay draws with Fox's vertex shader bound).
static int LinkCheck(ID3DBlob* ps, const std::string& foxVsFile)
{
    std::vector<char> vsb = ReadFile(foxVsFile);
    ID3D11ShaderReflection* rv = nullptr;
    ID3D11ShaderReflection* rp = nullptr;
    if (vsb.empty() || FAILED(D3DReflect(vsb.data(), vsb.size(), IID_ID3D11ShaderReflection, (void**)&rv)) ||
        FAILED(D3DReflect(ps->GetBufferPointer(), ps->GetBufferSize(), IID_ID3D11ShaderReflection, (void**)&rp)))
    {
        printf("LINK: no reflection (%s)\n", foxVsFile.c_str());
        return 0;
    }
    D3D11_SHADER_DESC dv = {}, dp = {};
    rv->GetDesc(&dv);
    rp->GetDesc(&dp);
    int ok = 1;
    for (UINT i = 0; i < dp.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC in = {};
        rp->GetInputParameterDesc(i, &in);
        int found = 0;
        for (UINT k = 0; k < dv.OutputParameters && !found; ++k)
        {
            D3D11_SIGNATURE_PARAMETER_DESC out = {};
            rv->GetOutputParameterDesc(k, &out);
            found = _stricmp(in.SemanticName, out.SemanticName) == 0 && in.SemanticIndex == out.SemanticIndex &&
                in.Register == out.Register && (in.Mask & ~out.Mask) == 0;
        }
        printf("   %s%u r%u mask %x: %s\n", in.SemanticName, in.SemanticIndex, in.Register, in.Mask, found ? "matched" : "NOT IN THE VS");
        ok &= found;
    }
    rv->Release();
    rp->Release();
    return ok;
}

static ID3D11Texture2D* MakeTex(int w, int h, DXGI_FORMAT fmt, const void* data, UINT pitch)
{
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { data, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    g_dev->CreateTexture2D(&d, &init, &t);
    return t;
}

static ID3D11ShaderResourceView* MakeSrv(ID3D11Resource* r, DXGI_FORMAT fmt)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = fmt;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView* s = nullptr;
    g_dev->CreateShaderResourceView(r, &sd, &s);
    return s;
}

static ID3DBlob* CompileFile(const wchar_t* path, const char* entry, const char* target)
{
    ID3DBlob* b = nullptr;
    ID3DBlob* e = nullptr;
    if (FAILED(D3DCompileFromFile(path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0, &b, &e)))
    {
        printf("%s: compile failed: %s\n", entry, e ? (const char*)e->GetBufferPointer() : "?");
        if (e) e->Release();
        return nullptr;
    }
    if (e) e->Release();
    return b;
}

// view-space normal from Fox's G-buffer target 1 (bytes B, G, R: z = (B / 255)^2 x 2 - 1, y, x)
static void DecodeN(const unsigned char* p, float n[3])
{
    const float ez = p[0] / 255.0f;
    n[0] = p[2] / 255.0f * 2.0f - 1.0f;
    n[1] = p[1] / 255.0f * 2.0f - 1.0f;
    n[2] = ez * ez * 2.0f - 1.0f;
    const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l > 0.0f) { n[0] /= l; n[1] /= l; n[2] /= l; }
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: terrain_blend_emu.exe <capture> <image folder>\n");
        return 1;
    }
    const std::string cap = argv[1], out = argv[2];
    int ok_link = 0;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
    {
        printf("no D3D11 device\n");
        return 1;
    }
    // Fox's terrain colour draws: textures, samplers, cPSMaterial (every one of them in <capture>_tblend_over, for the
    // terrain-over style; else the first few in <capture>_tblend_tex)
    g_dir = "captures\\emu\\" + cap + "_tblend_over";
    if (ReadText((g_dir + "\\scene.txt").c_str()).empty()) g_dir = "captures\\emu\\" + cap + "_tblend_tex";
    const std::string terDir = g_dir;
    Parse();
    if (g_draws.empty())
    {
        printf("no terrain draw in %s\n", g_dir.c_str());
        return 1;
    }
    for (auto& kv : g_tex) CreateTex(kv.first, kv.second);
    const Draw& ter = g_draws[0];
    int heightId = -1;
    for (auto& v : ter.srvs)
    {
        if (v.stage == "VS" && v.slot == 1) heightId = v.id;
    }
    if (heightId < 0 || g_tex[heightId].tex == nullptr)
    {
        printf("no height atlas (VS t1) at the terrain draw\n");
        return 1;
    }
    ID3D11ShaderResourceView* heightSrv = MakeSrv(g_tex[heightId].tex, DXGI_FORMAT_R16_UNORM);
    // B0: the finished G-buffer, depth-stencil, terrain-only depth, cPSScene, terrain VS constants
    const std::string b0 = "captures\\emu\\" + cap + "_tblend";
    std::string info = ReadText((b0 + "\\info.txt").c_str());
    int camvel = 0, tdepth = 0, w = 0, h = 0, id = 0;
    {
        const char* e = strstr(info.c_str(), "terrain_depth_first ");
        const char* c = strstr(info.c_str(), "camvel ");
        const char* t = strstr(info.c_str(), "TARGET gb0 ");
        if (!e || !c || !t || sscanf_s(e, "terrain_depth_first %d", &tdepth) != 1 || sscanf_s(c, "camvel %d", &camvel) != 1 ||
            sscanf_s(t, "TARGET gb0 %d %d %d", &id, &w, &h) != 3)
        {
            printf("%s\\info.txt unreadable\n", b0.c_str());
            return 1;
        }
    }
    g_dir = b0;
    std::array<std::vector<char>, 3> gb;
    for (int k = 0; k < 3; ++k) gb[k] = ReadFile("gb" + std::to_string(k) + ".bin");
    std::vector<char> dsF = ReadFile("ds_final.bin"), dsT = ReadFile("ds_terrain.bin");
    std::vector<char> scene = ReadFile("cb_" + std::to_string(camvel) + "_PS_2.bin");
    std::vector<char> tObj = ReadFile("cb_" + std::to_string(tdepth) + "_VS_5.bin");
    std::vector<char> tMat = ReadFile("cb_" + std::to_string(tdepth) + "_VS_4.bin");
    const size_t px = (size_t)w * h;
    if (gb[2].size() != px * 4 || dsF.size() != px * 8 || dsT.size() != px * 8 || scene.size() < 22 * 16 || tObj.size() < 208 ||
        tMat.size() < 128)
    {
        printf("B0 export incomplete in %s\n", b0.c_str());
        return 1;
    }
    ID3D11Texture2D* gbTex[3];
    ID3D11ShaderResourceView* gbSrv[3];
    for (int k = 0; k < 3; ++k)
    {
        gbTex[k] = MakeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, gb[k].data(), w * 4);
        gbSrv[k] = MakeSrv(gbTex[k], DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    ID3D11Texture2D* dsTex = MakeTex(w, h, DXGI_FORMAT_R32G8X24_TYPELESS, dsF.data(), w * 8);
    ID3D11ShaderResourceView* depthSrv = MakeSrv(dsTex, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS);
    ID3D11ShaderResourceView* stencilSrv = MakeSrv(dsTex, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT);
    // the terrain mask the plugin draws (its replay of Fox's terrain colour draws, depth EQUAL): here from B0's terrain-only
    // depth, the pixels whose final depth is the terrain's
    std::vector<unsigned char> maskData(px);
    for (size_t p = 0; p < px; ++p)
    {
        float a, b;
        memcpy(&a, &dsF[p * 8], 4);
        memcpy(&b, &dsT[p * 8], 4);
        maskData[p] = a > 0.0f && a <= b ? 255 : 0;
    }
    ID3D11Texture2D* maskTex = MakeTex(w, h, DXGI_FORMAT_A8_UNORM, maskData.data(), w);
    ID3D11ShaderResourceView* maskSrv = MakeSrv(maskTex, DXGI_FORMAT_A8_UNORM);
    if (!depthSrv || !stencilSrv || !maskSrv)
    {
        printf("depth views failed\n");
        return 1;
    }
    // Fox's cPSScene of the camera-velocity draw goes to b2 as it is (the shader reads the camera there)
    const float* S = (const float*)scene.data();
    ID3D11Buffer* sceneCb = MakeBuffer(scene.data(), 480, D3D11_BIND_CONSTANT_BUFFER);
    float style = WrEnv("MGSVCS_TB_STYLE", 0.0f);   // 0 foot dust (amendment 6), 1 texture (amendments 2-4), 2 terrain over
    const float maxGap = WrEnv("MGSVCS_TB_GAP", 3.0f);   // terrain over: the farthest the ground may lie behind the rock (m)
    const float contact = WrEnv("MGSVCS_TB_CONTACT", 0.08f), dustBlur = WrEnv("MGSVCS_TB_DUSTBLUR", 16.0f);
    const bool texStyle = style > 0.5f && style < 1.5f;
    const float band = WrEnv("MGSVCS_TB_BAND", texStyle ? 0.5f : 0.35f), strength = WrEnv("MGSVCS_TB_STRENGTH", 1.0f);
    const float noise = WrEnv("MGSVCS_TB_NOISE", texStyle ? 0.15f : (style > 1.5f ? 0.0f : 0.1f)), up = WrEnv("MGSVCS_TB_UP", 1.6f),
        fade = WrEnv("MGSVCS_TB_FADE", 100.0f);
    const float probe = WrEnv("MGSVCS_TB_PROBE", 0.6f), flat = WrEnv("MGSVCS_TB_FLAT", 0.0f), tol = WrEnv("MGSVCS_TB_TOL", 1.0f);
    const float grass = 43.0f, rock = WrEnv("MGSVCS_TB_ROCK", 19.0f), fillet = WrEnv("MGSVCS_TB_FILLET", 2.0f);
    float topOnly = 0.0f;   // 1: textures from above only (B2's projection), for the STRETCH comparison
    auto cbFor = [&](float debug) {
        const float c[28] = {
            (float)w, (float)h, 1.0f / w, 1.0f / h,
            band, strength, noise, up,
            fade, fade + 40.0f, grass, debug,
            probe, flat, tol, 0.0f,
            rock, -1.0f, fillet, topOnly,
            style, contact, dustBlur, 0.0f,
            maxGap, 0.0f, 0.0f, 0.0f };
        return MakeBuffer(c, sizeof(c), D3D11_BIND_CONSTANT_BUFFER);
    };
    ID3D11Buffer* cbObj = MakeBuffer(tObj.data(), 208, D3D11_BIND_CONSTANT_BUFFER);
    ID3D11Buffer* cbMat = MakeBuffer(tMat.data(), 128, D3D11_BIND_CONSTANT_BUFFER);
    const auto t0 = std::chrono::steady_clock::now();
    ID3DBlob* vsb = CompileFile(L"src\\shaders\\custom\\terrain_blend_ps.hlsl", "vs_fullscreen", "vs_5_0");
    ID3DBlob* psb = CompileFile(L"src\\shaders\\custom\\terrain_blend_ps.hlsl", "ps_blend", "ps_5_0");
    ID3DBlob* mpb = CompileFile(L"src\\shaders\\custom\\terrain_blend_ps.hlsl", "ps_terrain_mask", "ps_5_0");
    printf("compile (the three entries, O3): %.0f ms\n",
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (!vsb || !psb || !mpb) return 1;
    {
        g_dir = terDir;
        printf("LINK: ps_terrain_mask inputs against Fox's terrain colour VS %s\n", ter.vs.c_str());
        int link = LinkCheck(mpb, "sh_" + ter.vs + ".dxbc");
        printf("LINK: ps_terrain_over inputs against the same VS\n");
        ID3DBlob* ob = CompileFile(L"src\\shaders\\custom\\terrain_blend_ps.hlsl", "ps_terrain_over", "ps_5_0");
        link = link && ob != nullptr && LinkCheck(ob, "sh_" + ter.vs + ".dxbc");
        if (ob) ob->Release();
        printf("LINK %s\n", link ? "PASS" : "FAIL");
        ok_link = link;
        g_dir = b0;
    }
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    Frame f = MakeFrame(w, h);
    // TERRAIN OVER (style 2, amendment 7): every exported terrain colour draw again, Fox's VS, our ps_terrain_over, Fox's
    // final depth read-only (test LESS: the terrain only where it lies behind something), target 2's copy for the class,
    // blended as Fox's ground decals (source alpha; colour rgb, normal rgb, roughness / specular rg)
    ID3D11Texture2D* zTex = nullptr;
    ID3D11DepthStencilView* zRo = nullptr;
    ID3D11ShaderResourceView* zSrv = nullptr;
    ID3D11PixelShader* overPs = nullptr;
    ID3D11BlendState* overBs = nullptr;
    ID3D11DepthStencilState* overDss = nullptr;
    ID3D11RasterizerState* overRs = nullptr;
    {
        D3D11_TEXTURE2D_DESC zd = {};
        zd.Width = w;
        zd.Height = h;
        zd.MipLevels = 1;
        zd.ArraySize = 1;
        zd.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
        zd.SampleDesc.Count = 1;
        zd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA zi = { dsF.data(), (UINT)w * 8, 0 };
        if (FAILED(g_dev->CreateTexture2D(&zd, &zi, &zTex)))
        {
            printf("depth texture with Fox's depth failed\n");
            return 1;
        }
        D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dv.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
        g_dev->CreateDepthStencilView(zTex, &dv, &zRo);
        zSrv = MakeSrv(zTex, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS);
        ID3DBlob* ob = CompileFile(L"src\\shaders\\custom\\terrain_blend_ps.hlsl", "ps_terrain_over", "ps_5_0");
        if (!ob || !zRo || !zSrv) return 1;
        g_dev->CreatePixelShader(ob->GetBufferPointer(), ob->GetBufferSize(), nullptr, &overPs);
        ob->Release();
        D3D11_BLEND_DESC bd = {};
        bd.IndependentBlendEnable = TRUE;
        for (int k = 0; k < 3; ++k)
        {
            D3D11_RENDER_TARGET_BLEND_DESC& r = bd.RenderTarget[k];
            r.BlendEnable = TRUE;
            r.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            r.BlendOp = D3D11_BLEND_OP_ADD;
            r.SrcBlendAlpha = D3D11_BLEND_ZERO;
            r.DestBlendAlpha = D3D11_BLEND_ONE;
            r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            r.RenderTargetWriteMask = k < 2 ? (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN |
                D3D11_COLOR_WRITE_ENABLE_BLUE) : (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN);
        }
        g_dev->CreateBlendState(&bd, &overBs);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_LESS;   // reversed depth: behind what is there
        g_dev->CreateDepthStencilState(&dd, &overDss);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_BACK;
        rd.DepthClipEnable = TRUE;
        g_dev->CreateRasterizerState(&rd, &overRs);
    }
    auto runOver = [&](float debug, std::array<std::vector<unsigned char>, 3>& o) {
        for (int k = 0; k < 3; ++k) g_ctx->UpdateSubresource(f.rt[k], 0, nullptr, gb[k].data(), w * 4, 0);
        ID3D11Buffer* cbT = cbFor(debug);
        g_dir = terDir;
        for (const Draw& dr : g_draws)
        {
            g_ctx->ClearState();
            BindStage(dr, "VS");
            BindStage(dr, "PS");
            std::vector<char> sc = ReadFile("cb_" + std::to_string(dr.eid) + "_VS_2.bin");   // cVSScene -> PS b3
            ID3D11Buffer* scb = MakeBuffer(sc.data(), sc.size(), D3D11_BIND_CONSTANT_BUFFER);
            g_ctx->PSSetConstantBuffers(3, 1, &scb);
            g_ctx->PSSetConstantBuffers(12, 1, &cbT);
            // the heightmap as the plugin binds it (amendment 8): the draw's VS t1 / b5 / b4 -> PS t5 / b6 / b7
            std::vector<char> ob = ReadFile("cb_" + std::to_string(dr.eid) + "_VS_5.bin");
            std::vector<char> mb = ReadFile("cb_" + std::to_string(dr.eid) + "_VS_4.bin");
            ID3D11Buffer* dObj = ob.size() >= 208 ? MakeBuffer(ob.data(), 208, D3D11_BIND_CONSTANT_BUFFER) : nullptr;
            ID3D11Buffer* dMat = mb.size() >= 128 ? MakeBuffer(mb.data(), 128, D3D11_BIND_CONSTANT_BUFFER) : nullptr;
            ID3D11Buffer* hcb[2] = { dObj ? dObj : cbObj, dMat ? dMat : cbMat };
            g_ctx->PSSetConstantBuffers(6, 2, hcb);
            g_ctx->PSSetShaderResources(5, 1, &heightSrv);
            g_ctx->PSSetShaderResources(12, 1, &gbSrv[2]);
            g_ctx->PSSetShaderResources(14, 1, &zSrv);
            ID3DBlob* vb = LoadBlob("sh_" + dr.vs + ".dxbc");
            ID3D11VertexShader* fv = nullptr;
            g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &fv);
            D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R16G16_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
            ID3D11InputLayout* il = nullptr;
            g_dev->CreateInputLayout(&ie, 1, vb->GetBufferPointer(), vb->GetBufferSize(), &il);
            std::vector<char> ib = ReadFile("buf_" + std::to_string(dr.ib) + ".bin");
            std::vector<char> vbd = ReadFile("buf_" + std::to_string(dr.vbId) + ".bin");
            ID3D11Buffer* ibb = MakeBuffer(ib.data(), ib.size(), D3D11_BIND_INDEX_BUFFER);
            ID3D11Buffer* vbb = MakeBuffer(vbd.data(), vbd.size(), D3D11_BIND_VERTEX_BUFFER);
            UINT stride = dr.vbStride, off = dr.vbOff;
            g_ctx->IASetVertexBuffers(0, 1, &vbb, &stride, &off);
            g_ctx->IASetIndexBuffer(ibb, dr.ibFmt == 42 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, dr.ibOff);
            g_ctx->IASetInputLayout(il);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->VSSetShader(fv, nullptr, 0);
            g_ctx->PSSetShader(overPs, nullptr, 0);
            g_ctx->RSSetState(overRs);
            D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->OMSetRenderTargets(3, f.rtv, zRo);
            g_ctx->OMSetBlendState(overBs, nullptr, 0xffffffff);
            g_ctx->OMSetDepthStencilState(overDss, 0);
            g_ctx->DrawIndexed(dr.count, dr.start, dr.base);
            g_ctx->ClearState();
            scb->Release();
            if (dObj) dObj->Release();
            if (dMat) dMat->Release();
            ibb->Release();
            vbb->Release();
            il->Release();
            fv->Release();
            vb->Release();
        }
        g_dir = b0;
        cbT->Release();
        for (int k = 0; k < 3; ++k) o[k] = ReadRt(f.rt[k], w, h);
    };
    auto run = [&](float debug, std::array<std::vector<unsigned char>, 3>& o) {
        if (style > 1.5f && debug < 1.5f)
        {
            runOver(debug, o);
            return;
        }
        for (int k = 0; k < 3; ++k) g_ctx->UpdateSubresource(f.rt[k], 0, nullptr, gb[k].data(), w * 4, 0);
        g_ctx->ClearState();
        BindStage(ter, "PS");   // Fox's terrain bindings: b4 (b5), t0-t2, t4, t6-t9, s8, s10, s11, s13
        ID3D11Buffer* cbT = cbFor(debug);
        ID3D11Buffer* cbs[2] = { cbObj, cbMat };
        g_ctx->PSSetConstantBuffers(2, 1, &sceneCb);
        g_ctx->PSSetConstantBuffers(6, 2, cbs);
        g_ctx->PSSetConstantBuffers(12, 1, &cbT);
        g_ctx->PSSetShaderResources(5, 1, &heightSrv);
        g_ctx->PSSetShaderResources(10, 3, gbSrv);
        ID3D11ShaderResourceView* d3[3] = { depthSrv, stencilSrv, maskSrv };
        g_ctx->PSSetShaderResources(14, 3, d3);
        g_ctx->VSSetShader(vs, nullptr, 0);
        g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        ID3D11RasterizerState* rs = nullptr;
        g_dev->CreateRasterizerState(&rd, &rs);
        g_ctx->RSSetState(rs);
        D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->OMSetRenderTargets(3, f.rtv, nullptr);
        g_ctx->Draw(3, 0);
        g_ctx->ClearState();
        rs->Release();
        cbT->Release();
        for (int k = 0; k < 3; ++k) o[k] = ReadRt(f.rt[k], w, h);
    };
    // per pixel: depth, terrain-only depth, stencil, view z
    std::vector<float> d(px), dt(px), vz(px);
    std::vector<unsigned char> st(px);
    for (size_t p = 0; p < px; ++p)
    {
        memcpy(&d[p], &dsF[p * 8], 4);
        memcpy(&dt[p], &dsT[p * 8], 4);
        st[p] = (unsigned char)dsF[p * 8 + 4];
        vz[p] = d[p] > 0.0f ? S[86] / (d[p] - S[87]) : 0.0f;
    }
    const unsigned char* fox[3] = { (const unsigned char*)gb[0].data(), (const unsigned char*)gb[1].data(),
                                    (const unsigned char*)gb[2].data() };
    int ok = ok_link;
    printf("%s: %dx%d, band %.2f m (x%.2f facing up), strength %.2f, edge noise %.2f m, fade %.0f-%.0f m, stands-up probes"
        " %.1f / %.1f m (flat keeps %.2f)\n", cap.c_str(), w, h, band, up, strength, noise, fade, fade + 40.0f, probe, 2 * probe,
        flat);
    // GROUND
    {
        std::array<std::vector<unsigned char>, 3> g;
        run(2.0f, g);
        std::vector<float> ea, en;
        size_t same = 0;
        for (size_t p = 0; p < px; ++p)
        {
            if (!(d[p] > 0.0f && d[p] <= dt[p] && vz[p] > 0.5f && vz[p] < 100.0f)) continue;
            float e = 0.0f;
            for (int c = 0; c < 3; ++c) e += fabsf((float)g[0][p * 4 + c] - (float)fox[0][p * 4 + c]);
            ea.push_back(e / 3.0f);
            float a[3], b[3];
            DecodeN(&g[1][p * 4], a);
            DecodeN(&fox[1][p * 4], b);
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            en.push_back(acosf(dot > 1.0f ? 1.0f : (dot < -1.0f ? -1.0f : dot)) * 57.29578f);
            same += g[2][p * 4] == fox[2][p * 4];
        }
        std::sort(ea.begin(), ea.end());
        std::sort(en.begin(), en.end());
        auto q = [](const std::vector<float>& v, double f) { return v.empty() ? 0.0f : v[(size_t)(f * (v.size() - 1))]; };
        printf("GROUND on %zu terrain px (< 100 m): albedo error (/255) median %.1f p90 %.1f; normal angle median %.1f p90 %.1f deg;"
            " class equal %.1f %%\n", ea.size(), q(ea, 0.5), q(ea, 0.9), q(en, 0.5), q(en, 0.9),
            ea.empty() ? 0.0 : 100.0 * same / ea.size());
        ok &= !ea.empty() && q(ea, 0.5) <= 6.0f && q(en, 0.5) <= 8.0f;
    }
    // KEEP + BLEND
    std::array<std::vector<unsigned char>, 3> b;
    run(0.0f, b);
    size_t keepN = 0, keepBad = 0, changed = 0, model = 0;
    std::vector<unsigned char> mask(px, 0);
    for (size_t p = 0; p < px; ++p)
    {
        // (terrain over runs in Fox's G-buffer pass, before the velocity pass marks moving pixels: rock pixels round Snake
        // carry that mark later but are rock when it runs)
        const bool keep = !(d[p] > 0.0f) || d[p] <= dt[p] || ((st[p] & 1) && style < 1.5f) ||
            fox[2][p * 4] == (unsigned char)grass || fox[2][p * 4] != (unsigned char)rock;
        bool diff = false;
        for (int k = 0; k < 3 && !diff; ++k) diff = memcmp(&b[k][p * 4], &fox[k][p * 4], 4) != 0;
        if (keep)
        {
            ++keepN;
            keepBad += diff;
        }
        else
        {
            ++model;
            changed += diff;
            mask[p] = diff;
        }
    }
    printf("KEEP: %zu of %zu pixels differ (sky, terrain, moving, grass, everything but rocks and cliffs)\n", keepBad, keepN);
    printf("BLEND: %zu of %zu rock and cliff pixels changed (%.1f %%)\n", changed, model, model ? 100.0 * changed / model : 0.0);
    ok &= keepBad == 0;
    // STRETCH: the blended albedo's detail up / down against across on the changed pixels (a texture read from above
    // and smeared up a face keeps the across detail and loses the up / down); the same with B2's projection
    auto stretch = [&](const std::vector<unsigned char>& alb) {
        double gx = 0.0, gy = 0.0;
        for (int y = 1; y < h - 1; ++y)
        {
            for (int x = 1; x < w - 1; ++x)
            {
                const size_t p = (size_t)y * w + x;
                if (!mask[p] || !mask[p + 1] || !mask[p + w]) continue;
                auto lum = [&](size_t q) { return 0.3f * alb[q * 4 + 2] + 0.59f * alb[q * 4 + 1] + 0.11f * alb[q * 4]; };
                gx += fabsf(lum(p + 1) - lum(p));
                gy += fabsf(lum(p + w) - lum(p));
            }
        }
        return gx > 0.0 ? gy / gx : 0.0;
    };
    std::array<std::vector<unsigned char>, 3> tex;   // the texture style, for the STRETCH numbers and its close-ups
    {
        std::array<std::vector<unsigned char>, 3> old;
        const float keepStyle = style;
        style = 1.0f;
        run(0.0f, tex);
        topOnly = 1.0f;
        run(0.0f, old);
        topOnly = 0.0f;
        style = keepStyle;
        printf("STRETCH, texture style (detail up-down / across on the changed pixels; Fox's rock there %.2f): projected %.2f,"
            " from above only (B2) %.2f; this run's style %.2f\n", stretch(std::vector<unsigned char>(fox[0], fox[0] + px * 4)),
            stretch(tex[0]), stretch(old[0]), stretch(b[0]));
    }
    {
        size_t n = 0;
        for (size_t p = 0; p < px; ++p) n += mask[p];
        printf("style %s: %zu rock pixels changed\n", style < 0.5f ? "FOOT DUST" : (style < 1.5f ? "TEXTURE" : "TERRAIN OVER"), n);
    }
    if (style > 1.5f)
    {
        // HEIGHTS (amendment 8): the heightmap under the ground fragments the pass draws (must be ~0: the lookup and the
        // camera agree) and the rocks' heights above it there
        std::array<std::vector<unsigned char>, 3> hd;
        runOver(4.0f, hd);
        std::vector<float> eT;
        size_t lowRock = 0;
        for (size_t p = 0; p < px; ++p)
        {
            if (hd[1][p * 4] != 255 || hd[1][p * 4 + 1] != 0 || hd[1][p * 4 + 2] != 255) continue;
            eT.push_back(fabsf((hd[0][p * 4 + 2] / 255.0f - 0.5f) / 5.0f));
            lowRock += (hd[0][p * 4 + 1] / 255.0f - 0.5f) / 0.25f < band;
        }
        std::sort(eT.begin(), eT.end());
        auto q = [&](double f) { return eT.empty() ? 0.0f : eT[(size_t)(f * (eT.size() - 1))]; };
        printf("HEIGHTS: %zu rock px with ground behind (< %.1f m); the ground fragment off the heightmap median %.3f m p90 %.3f m;"
            " rock px within the band of the heightmap %zu\n", eT.size(), maxGap, q(0.5), q(0.9), lowRock);
        ok &= !eT.empty() && q(0.5) <= 0.10f;
        // FOOT: of the pixels this style changed, how many stand higher above the heightmap than the band (off the rocks'
        // feet: the first in-game test's patches up slanted faces and on cliff tops; the height read back at 1.6 cm steps)
        size_t n = 0, off = 0;
        std::vector<unsigned char> offImg(fox[0], fox[0] + px * 4);
        for (size_t p = 0; p < px; ++p)
        {
            if (!mask[p]) continue;
            ++n;
            if ((hd[0][p * 4 + 1] / 255.0f - 0.5f) / 0.25f > band + 0.02f)
            {
                ++off;
                offImg[p * 4] = 0;
                offImg[p * 4 + 1] = 0;
                offImg[p * 4 + 2] = 255;
            }
        }
        printf("FOOT: %zu of %zu changed px higher than the band above the ground under them (%.1f %%)\n", off, n,
            n ? 100.0 * off / n : 0.0);
        const int full4[4] = { 0, 0, w, h };
        WritePpm(out + "\\tb_" + cap + "_foot_a_fox.ppm", std::vector<unsigned char>(fox[0], fox[0] + px * 4), w, full4);
        WritePpm(out + "\\tb_" + cap + "_foot_b_pom.ppm", offImg, w, full4);
        ok &= off * 100 <= n;
    }
    // images: Fox | blended, the albedo and a lit view, the weight; close-ups of the two busiest 480x270 windows
    std::array<std::vector<unsigned char>, 3> wt;
    run(1.0f, wt);
    const int full[4] = { 0, 0, w, h };
    const std::string tag = out + "\\tb_" + cap;
    WritePpm(tag + "_albedo_a_fox.ppm", std::vector<unsigned char>(fox[0], fox[0] + px * 4), w, full);
    WritePpm(tag + "_albedo_b_pom.ppm", b[0], w, full);
    std::vector<unsigned char> foxLit = Lit(std::vector<unsigned char>(fox[0], fox[0] + px * 4),
        std::vector<unsigned char>(fox[1], fox[1] + px * 4), px);
    std::vector<unsigned char> bLit = Lit(b[0], b[1], px);
    WritePpm(tag + "_lit_a_fox.ppm", foxLit, w, full);
    WritePpm(tag + "_lit_b_pom.ppm", bLit, w, full);
    WritePpm(tag + "_weight_a_fox.ppm", std::vector<unsigned char>(fox[0], fox[0] + px * 4), w, full);
    WritePpm(tag + "_weight_b_pom.ppm", wt[0], w, full);
    const int cw = 480, ch = 270;
    std::vector<std::pair<size_t, int>> win;
    for (int ty = 0; ty + ch <= h; ty += ch)
    {
        for (int tx = 0; tx + cw <= w; tx += cw)
        {
            size_t n = 0;
            for (int y = ty; y < ty + ch; ++y)
            {
                for (int x = tx; x < tx + cw; ++x) n += mask[(size_t)y * w + x];
            }
            win.push_back({ n, ty * 10000 + tx });
        }
    }
    std::sort(win.rbegin(), win.rend());
    for (int k = 0; k < 2 && k < (int)win.size(); ++k)
    {
        const int ty = win[k].second / 10000, tx = win[k].second % 10000;
        const int box[4] = { tx, ty, tx + cw, ty + ch };
        WritePpm(tag + "_close" + std::to_string(k) + "_lit_a_fox.ppm", foxLit, w, box);
        WritePpm(tag + "_close" + std::to_string(k) + "_lit_b_pom.ppm", bLit, w, box);
        // the other style at the same place (texture vs this run's)
        WritePpm(tag + "_close" + std::to_string(k) + "_tex_a_fox.ppm", bLit, w, box);
        WritePpm(tag + "_close" + std::to_string(k) + "_tex_b_pom.ppm", Lit(tex[0], tex[1], px), w, box);
        printf("close-up %d: x %d y %d (%zu changed px)\n", k, tx, ty, win[k].first);
    }
    printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
