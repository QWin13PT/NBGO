// Leg waves (ADR-0077) driver for the offline tools: runs src/shaders/custom/leg_waves_cs.hlsl the way the plugin will
// (window around the camera, fixed 60 Hz wave steps, foam once a frame). Used by tests/leg_waves_gpu_test.cpp (the C0
// gates) and tests/ocean_lab.cpp (ocean model "v2 with the game's shaders"). Header-only; the caller owns the device.
#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstring>
#include <vector>

struct LegWavesSim
{
    static const int N = 256;
    typedef ID3DBlob* (*CompileFn)(const char* path, const char* target, const char* entry);

    // settings (Crest's defaults where Crest has one)
    float cell = 0.25f;          // m per cell (64 m window)
    float simHz = 60.0f;         // Crest SimSettingsWave._simulationFrequency
    float damping = 0.05f;       // _damping (1/s)
    float courant = 0.7f;        // _courantNumber
    float gravityMul = 1.0f;     // _gravityMultiplier
    float push = 3.0f;           // how hard the water running past a leg pushes ripples out (ours; Crest's weight): 3 = ~15 cm
                                 // ripples at the legs in a 0.7 m, 30 m wave (C0 gate test, 2026-10-30)
    float foamFade = 0.8f;       // SimSettingsFoam._foamFadeRate (1/s)
    float pinchFoam = 1.0f;      // _waveFoamStrength
    float coverage = 0.55f;      // _waveFoamCoverage
    float impactFoam = 4.0f;     // ours: foam per (m/s of water running into a leg) per s (1 = a hairline in the C0 test)
    float impactBand = 2.0f;     // m from the leg's face
    float horizDisp = 3.0f;      // _horizDisplace
    float dispClamp = 0.3f;      // _displaceClamp (cells)
    int maxSteps = 8;            // wave steps per frame at most (a long frame drops time rather than stalling)

    // synthetic waves instead of ocean v2's maps (tests): direction, wavelength (m), amplitude (m)
    bool synthetic = false;
    float synDir[2] = { 1.0f, 0.0f };
    float synWavelength = 30.0f, synAmp = 0.7f;

    // leg boxes (world xz: min x, min z, max x, max z)
    std::vector<float> boxes;

    // stats of the last frame
    int stepsLast = 0;
    float originX = 0.0f, originZ = 0.0f;
    double time = 0.0;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11ComputeShader *csBoxes = nullptr, *csWater = nullptr, *csStep = nullptr, *csFoam = nullptr;
    struct T { ID3D11Texture2D* tex = nullptr; ID3D11ShaderResourceView* srv = nullptr; ID3D11UnorderedAccessView* uav = nullptr; };
    T mask, shape, out, water[2], state[2], foam[2];
    int cw = 0, cs = 0, cf = 0;   // current water / state / foam
    ID3D11Buffer* cb = nullptr;
    int centreX = 0, centreZ = 0;
    bool valid = false;
    double accum = 0.0;

    bool MakeT(T& t, DXGI_FORMAT fmt)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = N; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &t.tex)) && SUCCEEDED(dev->CreateShaderResourceView(t.tex, nullptr, &t.srv)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(t.tex, nullptr, &t.uav));
    }

    bool Init(ID3D11Device* d, ID3D11DeviceContext* c, CompileFn compile)
    {
        dev = d;
        ctx = c;
        const char* path = "src\\shaders\\custom\\leg_waves_cs.hlsl";
        const char* entries[4] = { "boxes_main", "water_main", "step_main", "foam_main" };
        ID3D11ComputeShader** dst[4] = { &csBoxes, &csWater, &csStep, &csFoam };
        for (int i = 0; i < 4; ++i)
        {
            ID3DBlob* b = compile(path, "cs_5_0", entries[i]);
            if (!b || FAILED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, dst[i])))
            {
                return false;
            }
            b->Release();
        }
        bool ok = MakeT(mask, DXGI_FORMAT_R32_FLOAT) && MakeT(shape, DXGI_FORMAT_R16G16B16A16_FLOAT) &&
            MakeT(out, DXGI_FORMAT_R16G16B16A16_FLOAT);
        for (int i = 0; i < 2; ++i)
        {
            ok = ok && MakeT(water[i], DXGI_FORMAT_R32G32B32A32_FLOAT) && MakeT(state[i], DXGI_FORMAT_R32G32_FLOAT) &&
                MakeT(foam[i], DXGI_FORMAT_R32_FLOAT);
        }
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 15 * 16;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb));
        Reset();
        return ok;
    }

    void Clear(T& t)
    {
        float z[4] = {};
        ctx->ClearUnorderedAccessViewFloat(t.uav, z);
    }

    void Reset()
    {
        for (int i = 0; i < 2; ++i) { Clear(water[i]); Clear(state[i]); Clear(foam[i]); }
        Clear(out);
        valid = false;
        accum = 0.0;
    }

    // wave speed (m/s): Crest's deep-water speed of the shortest wave the grid holds (2 cells), Courant-clamped
    float WaveSpeed() const
    {
        float c = sqrtf(2.0f * cell * 9.81f * gravityMul / 6.2831853f);
        return fminf(c, courant * cell * simHz);
    }

    void Cb(float dt, int shiftX, int shiftZ)
    {
        float k[15][4] = {};
        k[0][0] = originX; k[0][1] = originZ; k[0][2] = cell; k[0][3] = dt;
        k[1][0] = WaveSpeed(); k[1][1] = damping; k[1][2] = push;
        k[2][0] = (float)shiftX; k[2][1] = (float)shiftZ; k[2][2] = (float)time; k[2][3] = synthetic ? 1.0f : 0.0f;
        k[3][0] = foamFade; k[3][1] = pinchFoam; k[3][2] = coverage; k[3][3] = impactFoam;
        k[4][0] = horizDisp; k[4][1] = dispClamp; k[4][2] = impactBand; k[4][3] = valid ? 1.0f : 0.0f;
        float dl = sqrtf(synDir[0] * synDir[0] + synDir[1] * synDir[1]);
        k[5][0] = synDir[0] / dl; k[5][1] = synDir[1] / dl; k[5][2] = synWavelength; k[5][3] = synAmp;
        int nb = (int)(boxes.size() / 4) > 8 ? 8 : (int)(boxes.size() / 4);
        k[6][0] = (float)nb;
        for (int i = 0; i < nb; ++i) memcpy(k[7 + i], &boxes[i * 4], 16);
        ctx->UpdateSubresource(cb, 0, nullptr, k, 0, 0);
    }

    void Run(ID3D11ComputeShader* sh, ID3D11ShaderResourceView* const* srv, int nSrv, ID3D11UnorderedAccessView* const* uav, int nUav)
    {
        ctx->CSSetShader(sh, nullptr, 0);
        ctx->CSSetConstantBuffers(0, 1, &cb);
        ctx->CSSetShaderResources(0, nSrv, srv);
        ctx->CSSetUnorderedAccessViews(0, nUav, uav, nullptr);
        ctx->Dispatch(N / 8, N / 8, 1);
        ID3D11ShaderResourceView* ns[4] = {};
        ID3D11UnorderedAccessView* nu[2] = {};
        ctx->CSSetShaderResources(0, 4, ns);
        ctx->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
    }

    // one frame: dt (s), camera xz; v2Disp / b11 / sampler = ocean v2's maps and settings (null with synthetic waves)
    void Frame(float dt, float eyeX, float eyeZ, ID3D11ShaderResourceView* v2Disp, ID3D11Buffer* b11, ID3D11SamplerState* smp)
    {
        int cx = (int)floorf(eyeX / cell), cz = (int)floorf(eyeZ / cell);
        int sx = valid ? cx - centreX : 0, sz = valid ? cz - centreZ : 0;
        if (sx <= -N || sx >= N || sz <= -N || sz >= N)
        {
            Reset();   // a jump: nothing of the old window is in the new one
            sx = sz = 0;
        }
        centreX = cx;
        centreZ = cz;
        originX = (cx - N / 2) * cell;
        originZ = (cz - N / 2) * cell;
        time += dt;
        if (b11) ctx->CSSetConstantBuffers(11, 1, &b11);
        if (smp) ctx->CSSetSamplers(0, 1, &smp);

        // the legs, then the water's motion and the legs' shape
        Cb(dt, sx, sz);
        Run(csBoxes, nullptr, 0, &mask.uav, 1);
        {
            ID3D11ShaderResourceView* s[3] = { water[cw].srv, mask.srv, v2Disp };
            ID3D11UnorderedAccessView* u[2] = { water[cw ^ 1].uav, shape.uav };
            Run(csWater, s, 3, u, 2);
            cw ^= 1;
        }
        valid = true;

        // the waves at a fixed rate (the same ripples at any frame rate)
        accum += dt;
        int n = (int)floor(accum * simHz);
        accum -= n / (double)simHz;
        if (n > maxSteps) { n = maxSteps; accum = 0.0; }
        if (n == 0 && (sx != 0 || sz != 0)) n = -1;   // the window moved: carry the state over (a zero-length step)
        stepsLast = n < 0 ? 0 : n;
        for (int i = 0; i < (n < 0 ? 1 : n); ++i)
        {
            Cb(n < 0 ? 0.0f : 1.0f / simHz, i == 0 ? sx : 0, i == 0 ? sz : 0);
            ID3D11ShaderResourceView* s[3] = { state[cs].srv, shape.srv, water[cw].srv };
            Run(csStep, s, 3, &state[cs ^ 1].uav, 1);
            cs ^= 1;
        }

        // foam + the surface's texture, once a frame
        Cb(dt, sx, sz);
        {
            ID3D11ShaderResourceView* s[4] = { state[cs].srv, shape.srv, water[cw].srv, foam[cf].srv };
            ID3D11UnorderedAccessView* u[2] = { foam[cf ^ 1].uav, out.uav };
            Run(csFoam, s, 4, u, 2);
            cf ^= 1;
        }
    }

    // rows 14 + 15 of ocean v2's b11 (ocean2_game.hlsli g_o2I / g_o2J): window origin, cell, on; ripple normal, foam and
    // height strengths
    void DrawCb(float o[2][4], float on, float normalStr, float foamStr, float heightStr) const
    {
        o[0][0] = originX; o[0][1] = originZ; o[0][2] = cell; o[0][3] = on;
        o[1][0] = normalStr; o[1][1] = foamStr; o[1][2] = heightStr; o[1][3] = 0.0f;
    }

    // ---- tests: read / write the state (h, v per cell)
    std::vector<float> Read(T& t, int comps)
    {
        D3D11_TEXTURE2D_DESC td;
        t.tex->GetDesc(&td);
        td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        dev->CreateTexture2D(&td, nullptr, &st);
        ctx->CopyResource(st, t.tex);
        D3D11_MAPPED_SUBRESOURCE m;
        std::vector<float> v((size_t)N * N * comps);
        if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
        {
            for (int y = 0; y < N; ++y) memcpy(&v[(size_t)y * N * comps], (char*)m.pData + (size_t)y * m.RowPitch, (size_t)N * comps * 4);
            ctx->Unmap(st, 0);
        }
        st->Release();
        return v;
    }
    std::vector<float> ReadState() { return Read(state[cs], 2); }
    std::vector<float> ReadFoam() { return Read(foam[cf], 1); }
    void WriteState(const std::vector<float>& hv) { ctx->UpdateSubresource(state[cs].tex, 0, nullptr, hv.data(), N * 8, 0); }
};
