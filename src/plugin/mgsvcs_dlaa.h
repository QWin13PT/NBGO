// DLAA runtime (ADR-0024 step f-lite): NVIDIA DLSS at native resolution, no jitter yet.
// Runs on the immediate context inside the command-list bridge (mgsvcs_bridge.h), right after
// Fox's FXAA pass. Inputs: FXAA output (colour), main depth (D32S8), velocity-pass rt0 motion.
// Structure follows Nexus 2615 playtest_runtime.hpp (0BSD); NGX calls per the NVIDIA DLSS SDK.
#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <string>
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_d3d.h"

namespace mgsvcs_dlaa {

typedef void (*LogFn)(const char*);

// Step (e): float camera motion. reproj = prevViewProj * inverse(curViewProj) (row-major, CPU, double),
// built from cPSScene rows 0-3 (VERIFIED layout). Static world uses it; pixels Fox marks as moving
// objects (object-velocity r > 0, 8-bit) keep Fox's per-object motion.
// Packs inputs into DLSS-friendly textures. Motion decode: -(ba - 0.5) * 128 px
// (Fox BGRA8 velocity, Nexus 2615 fused path; LIKELY). Depth: reversed-Z (VERIFIED).
static const char kPackCs[] =
    "Texture2D<float4> inColor : register(t0);\n"
    "Texture2D<float> inDepth : register(t1);\n"
    "Texture2D<float4> inMotion : register(t2);\n"
    "Texture2D<float4> inObject : register(t3);\n"
    "cbuffer Params : register(b0) { float4 reproj[4]; float4 params; float4 jitter; };\n"
    "RWTexture2D<float4> outColor : register(u0);\n"
    "RWTexture2D<float> outDepth : register(u1);\n"
    "RWTexture2D<float2> outMotion : register(u2);\n"
    "RWTexture2D<float> outBias : register(u3);\n"
    "[numthreads(8, 8, 1)]\n"
    "void main(uint3 id : SV_DispatchThreadID)\n"
    "{\n"
    "    uint w, h;\n"
    "    outColor.GetDimensions(w, h);\n"
    "    if (id.x >= w || id.y >= h) return;\n"
    "    int3 p = int3(id.xy, 0);\n"
    "    outColor[id.xy] = float4(inColor.Load(p).rgb, 1.0);\n"
    "    float depth = inDepth.Load(p);\n"
    "    outDepth[id.xy] = depth;\n"
    "    float2 fix = jitter.xy * jitter.z;\n"
    "    float2 motion = DecodeMotion(inMotion.Load(p).ba, params.z) + fix;\n"
    "    outBias[id.xy] = 0.0;\n"
    "    if (params.x > 0.5)\n"
    "    {\n"
    "        float2 ndc = float2((id.x + 0.5) / w * 2.0 - 1.0, 1.0 - (id.y + 0.5) / h * 2.0);\n"
    "        ndc -= float2(2.0 * jitter.x / w, -2.0 * jitter.y / h);\n"
    "        float4 c = float4(ndc, depth, 1.0);\n"
    "        float4 q = float4(dot(reproj[0], c), dot(reproj[1], c), dot(reproj[2], c), dot(reproj[3], c));\n"
    "        float2 cam = 0.0;\n"
    "        if (abs(q.w) > 1e-20)\n"
    "        {\n"
    "            float2 prev = q.xy / q.w;\n"
    "            cam = float2((prev.x - ndc.x) * 0.5 * w, (ndc.y - prev.y) * 0.5 * h);\n"
    "        }\n"
    "        float4 ov = inObject.Load(p);\n"
    "        outBias[id.xy] = params.y * saturate(ov.r);\n"
    "        motion = lerp(cam, DecodeMotion(ov.ba, params.w) + fix, saturate(ov.r));\n"
    "        motion = all(isfinite(motion)) ? motion : 0.0;\n"
    "    }\n"
    "    outMotion[id.xy] = motion;\n"
    "}\n";

// 0.5 is not representable in UNORM8: a still pixel stores 127 or 128 and the plain decode
// gives a constant +-0.25 px drift (human 2026-10-03: crawling trails when standing still).
// Bytes 127/128 decode to exactly 0; others centre on 127.5. One step = 128/255 px.
static const char kDecodeMotion[] =
    "#ifndef MOTION_DEADZONE\n"
    "#define MOTION_DEADZONE 1\n"
    "#endif\n"
    "float2 DecodeMotion(float2 ba, float exact)\n"
    "{\n"
    "#if MOTION_DEADZONE\n"
    "    if (exact < 0.5)\n"
    "    {\n"
    "        float2 d = round(ba * 255.0) - 127.5;\n"
    "        d = (abs(d) <= 0.5) ? 0.0 : d;\n"
    "        return -d * (128.0 / 255.0);\n"
    "    }\n"
    "#endif\n"
    "    return -(ba - 0.5) * 128.0;\n"
    "}\n";

static const char kBlitSrc[] =
    "Texture2D<float4> inImage : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position\n"
    "{\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps(float4 position : SV_Position) : SV_Target\n"
    "{\n"
    "    return float4(inImage.Load(int3(position.xy, 0)).rgb, 1.0);\n"
    "}\n";

template <class T> static void SafeRelease(T*& p)
{
    if (p)
    {
        p->Release();
        p = nullptr;
    }
}

// A view on someone else's texture, rebuilt only when the texture or wanted format changes.
struct CachedSrv
{
    ID3D11Resource* resource = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    ID3D11ShaderResourceView* srv = nullptr;
    void Reset()
    {
        SafeRelease(srv);
        SafeRelease(resource);
        format = DXGI_FORMAT_UNKNOWN;
    }
    ID3D11ShaderResourceView* Get(ID3D11Device* dev, ID3D11Resource* res, DXGI_FORMAT fmt)
    {
        if (res == resource && fmt == format && srv)
        {
            return srv;
        }
        Reset();
        D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
        d.Format = fmt;
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(res, &d, &srv)))
        {
            srv = nullptr;
            return nullptr;
        }
        resource = res;
        resource->AddRef();
        format = fmt;
        return srv;
    }
};

class Runtime
{
public:
    explicit Runtime(LogFn log) : log_(log) {}

    // Set before the first Evaluate (read from the INI).
    void SetMotionDeadzone(bool on) { motion_deadzone_ = on; }
    // 0..1: how strongly DLAA trusts the current frame on Fox's moving-object pixels
    // (object velocity r > 0). Hides smear from 8-bit object motion; costs some smoothing there.
    void SetObjectBias(float v) { object_bias_ = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    // DLSS model for DLAA: 0 = NVIDIA's default (K), 11 = K, 12 = L, 13 = M (DLSS 4.5, FP8: RTX 40+).
    // pt-pc (P.T. port, MIT, docs/upscaling.md) measured M trailing a moving light far less than K in DLAA.
    void SetPreset(unsigned v) { preset_ = v; }

    bool Failed() const { return failed_; }
    unsigned long long Evaluations() const { return evaluations_; }

    // Diagnostic (jitter probe): mean/spread of the decoded object motion over pixels Fox marks as
    // moving objects (r > 0.5), read back from the object-velocity texture. With the camera and
    // Snake standing still, the mean is minus the jitter the object-velocity draws used.
    struct ObjectMotionStats
    {
        unsigned n = 0;
        double mx = 0.0, my = 0.0, sx = 0.0, sy = 0.0;
    };

    bool ProbeObjectMotion(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* srv, ObjectMotionStats& out)
    {
        ID3D11Resource* res = nullptr;
        D3D11_TEXTURE2D_DESC d = {};
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (!srv || !device_)
        {
            return false;
        }
        srv->GetResource(&res);
        if (!Describe(res, d))
        {
            SafeRelease(res);
            return false;
        }
        const bool is_half = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
        const bool is_byte = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
        if (!is_half && !is_byte)
        {
            SafeRelease(res);
            return false;
        }
        if (!probe_stage_ || probe_w_ != d.Width || probe_h_ != d.Height || probe_fmt_ != d.Format)
        {
            SafeRelease(probe_stage_);
            D3D11_TEXTURE2D_DESC sd = d;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.MiscFlags = 0;
            if (FAILED(device_->CreateTexture2D(&sd, nullptr, &probe_stage_)))
            {
                probe_stage_ = nullptr;
                SafeRelease(res);
                return false;
            }
            probe_w_ = d.Width;
            probe_h_ = d.Height;
            probe_fmt_ = d.Format;
        }
        ctx->CopyResource(probe_stage_, res);
        SafeRelease(res);
        if (FAILED(ctx->Map(probe_stage_, 0, D3D11_MAP_READ, 0, &m)))
        {
            return false;
        }
        double sx = 0.0, sy = 0.0, qx = 0.0, qy = 0.0;
        unsigned n = 0;
        for (UINT y = 0; y < d.Height; ++y)
        {
            const unsigned char* row = static_cast<const unsigned char*>(m.pData) + (size_t)y * m.RowPitch;
            for (UINT x = 0; x < d.Width; ++x)
            {
                float vx, vy;
                if (is_half)
                {
                    const unsigned short* px = reinterpret_cast<const unsigned short*>(row) + (size_t)x * 4;
                    if (!(px[0] > 0x3800 && px[0] < 0x4000))  // r in (0.5, 2)
                    {
                        continue;
                    }
                    vx = -(HalfToFloat(px[2]) - 0.5f) * 128.0f;
                    vy = -(HalfToFloat(px[3]) - 0.5f) * 128.0f;
                }
                else
                {
                    const unsigned char* px = row + (size_t)x * 4;  // B G R A
                    if (px[2] < 128)
                    {
                        continue;
                    }
                    vx = -(px[0] / 255.0f - 0.5f) * 128.0f;
                    vy = -(px[3] / 255.0f - 0.5f) * 128.0f;
                }
                sx += vx;
                sy += vy;
                qx += (double)vx * vx;
                qy += (double)vy * vy;
                ++n;
            }
        }
        ctx->Unmap(probe_stage_, 0);
        out.n = n;
        if (n)
        {
            out.mx = sx / n;
            out.my = sy / n;
            out.sx = sqrt(fmax(0.0, qx / n - out.mx * out.mx));
            out.sy = sqrt(fmax(0.0, qy / n - out.my * out.my));
        }
        return true;
    }

    // colorRtv: the game's FXAA render-target view; DLAA's result is written through it.
    // colorSrv: optional colour input view (the game's own, e.g. FXAA's input t0). When null,
    // the FXAA output itself is read back through a view in the RTV's format.
    // reproj (16 floats, row-major) + objectVel enable float camera motion; null = Fox's 8-bit rt0.
    bool Evaluate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* colorSrv, ID3D11RenderTargetView* colorRtv,
        ID3D11Resource* depth, ID3D11Resource* motion, const float* reproj, ID3D11ShaderResourceView* objectVel,
        float jitterX, float jitterY, bool jitterObjectFix, bool reset, float frameMs)
    {
        if (failed_)
        {
            return false;
        }
        ID3D11Resource* color = nullptr;
        colorRtv->GetResource(&color);
        D3D11_TEXTURE2D_DESC cd = {};
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        D3D11_TEXTURE2D_DESC dd = {};
        if (!Describe(color, cd) || !Describe(depth, dd) || dd.Width != cd.Width || dd.Height != cd.Height)
        {
            SafeRelease(color);
            return Fail("input sizes do not match");
        }
        colorRtv->GetDesc(&rd);
        if (!device_ && !Init(ctx))
        {
            SafeRelease(color);
            return false;
        }
        if (cd.Width != w_ || cd.Height != h_)
        {
            if (!Resize(cd.Width, cd.Height))
            {
                SafeRelease(color);
                return false;
            }
            reset = true;
        }
        ID3D11ShaderResourceView* srvs[3] = {
            colorSrv ? colorSrv : color_in_.Get(device_, color, rd.Format),
            depth_in_.Get(device_, depth, DepthSrvFormat(dd.Format)),
            motion_in_.Get(device_, motion, IsFloat(motion) ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM),
        };
        SafeRelease(color);
        if (!srvs[0] || !srvs[1] || !srvs[2])
        {
            return Fail("input view creation failed");
        }
        ID3D11UnorderedAccessView* uavs[4] = { color_uav_, depth_uav_, motion_uav_, bias_uav_ };
        const bool precise = reproj != nullptr && objectVel != nullptr;
        // Float velocity build: Fox's textures are RGBA16F, so no 8-bit dead zone / bias needed.
        const bool motion_exact = IsFloat(motion);
        const bool object_exact = precise && IsFloatView(objectVel);
        float cb[24] = {};
        const bool jittered = jitterX != 0.0f || jitterY != 0.0f;
        cb[20] = jitterX;
        cb[21] = jitterY;
        cb[22] = jitterObjectFix ? 1.0f : 0.0f;
        if (jittered != last_jittered_)
        {
            // No reset: a frame at jitter (0,0) is one more valid sample. Resetting here wiped the history on
            // every hitch (2026-10-11: 21 flips in 60 s).
            last_jittered_ = jittered;
            ++flips_;
            if (flips_ <= 20)
            {
                Log(jittered ? "mgsvcs_core: dlaa jitter on" : "mgsvcs_core: dlaa jitter off");
            }
        }
        if (precise)
        {
            memcpy(cb, reproj, sizeof(float) * 16);
            cb[16] = 1.0f;
            cb[17] = object_exact ? 0.0f : object_bias_;
        }
        cb[18] = motion_exact ? 1.0f : 0.0f;
        cb[19] = object_exact ? 1.0f : 0.0f;
        const int exact_state = (motion_exact ? 1 : 0) | (object_exact ? 2 : 0);
        if (exact_state != last_exact_)
        {
            last_exact_ = exact_state;
            Log(object_exact ? "mgsvcs_core: dlaa object velocity is float (exact decode, no bias)"
                             : "mgsvcs_core: dlaa object velocity is 8-bit (dead zone + bias)");
            Log(motion_exact ? "mgsvcs_core: dlaa full-motion rt0 is float"
                             : "mgsvcs_core: dlaa full-motion rt0 is 8-bit (fallback only)");
        }
        if (precise != last_precise_)
        {
            reset = true;  // switching motion source invalidates DLAA's history
            last_precise_ = precise;
            Log(precise ? "mgsvcs_core: dlaa motion = float camera + Fox objects"
                        : "mgsvcs_core: dlaa motion = Fox 8-bit rt0");
        }
        ctx->UpdateSubresource(params_cb_, 0, nullptr, cb, 0, 0);
        ID3D11ShaderResourceView* object = precise ? objectVel : nullptr;
        ctx->CSSetShader(pack_, nullptr, 0);
        ctx->CSSetConstantBuffers(0, 1, &params_cb_);
        ctx->CSSetShaderResources(3, 1, &object);
        ctx->CSSetShaderResources(0, 3, srvs);
        ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
        ctx->Dispatch((w_ + 7) / 8, (h_ + 7) / 8, 1);
        ctx->ClearState();

        if (!feature_)
        {
            NVSDK_NGX_Parameter_SetUI(params_, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, preset_);
            NVSDK_NGX_DLSS_Create_Params cp = {};
            cp.Feature.InWidth = w_;
            cp.Feature.InHeight = h_;
            cp.Feature.InTargetWidth = w_;
            cp.Feature.InTargetHeight = h_;
            cp.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_DLAA;
            cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
            NVSDK_NGX_Result r = NGX_D3D11_CREATE_DLSS_EXT(ctx, &feature_, params_, &cp);
            if (NVSDK_NGX_FAILED(r) || !feature_)
            {
                return NgxFail("create DLAA feature", r);
            }
            char pl[96];
            sprintf_s(pl, sizeof(pl), "mgsvcs_core: dlaa feature created (preset %s)",
                preset_ == 11 ? "K" : preset_ == 12 ? "L" : preset_ == 13 ? "M" : "default");
            Log(pl);
            reset = true;
        }
        NVSDK_NGX_D3D11_DLSS_Eval_Params ep = {};
        ep.Feature.pInColor = color_;
        ep.Feature.pInOutput = output_;
        ep.pInDepth = depth_;
        ep.pInMotionVectors = motion_;
        ep.pInBiasCurrentColorMask = precise && !object_exact && object_bias_ > 0.0f ? bias_ : nullptr;
        ep.InRenderSubrectDimensions.Width = w_;
        ep.InRenderSubrectDimensions.Height = h_;
        ep.InReset = reset ? 1 : 0;
        ep.InJitterOffsetX = jitterX;  // pixels, same convention as the clip offset (x right, y down)
        ep.InJitterOffsetY = jitterY;
        ep.InMVScaleX = 1.0f;
        ep.InMVScaleY = 1.0f;
        ep.InPreExposure = 1.0f;
        ep.InExposureScale = 1.0f;
        ep.InFrameTimeDeltaInMsec = frameMs;
        NVSDK_NGX_Result r = NGX_D3D11_EVALUATE_DLSS_EXT(ctx, feature_, params_, &ep);
        if (NVSDK_NGX_FAILED(r))
        {
            return NgxFail("evaluate", r);
        }
        ctx->ClearState();

        // Write DLAA's result back over the FXAA output through the game's own view.
        D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)w_, (float)h_, 0.0f, 1.0f };
        ctx->OMSetRenderTargets(1, &colorRtv, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(blit_vs_, nullptr, 0);
        ctx->PSSetShader(blit_ps_, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &output_srv_);
        ctx->Draw(3, 0);
        ctx->ClearState();
        ++evaluations_;
        return true;
    }

private:
    static float HalfToFloat(unsigned short h)
    {
        const unsigned s = (h >> 15) & 1u;
        const unsigned e = (h >> 10) & 0x1Fu;
        const unsigned f = h & 0x3FFu;
        float v;
        if (e == 0)
        {
            v = ldexpf((float)f, -24);
        }
        else if (e == 31)
        {
            v = f ? 0.0f : 65504.0f;
        }
        else
        {
            v = ldexpf((float)(f | 0x400u), (int)e - 25);
        }
        return s ? -v : v;
    }

    static bool Describe(ID3D11Resource* res, D3D11_TEXTURE2D_DESC& d)
    {
        ID3D11Texture2D* t = nullptr;
        if (!res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t)
        {
            return false;
        }
        t->GetDesc(&d);
        t->Release();
        return d.SampleDesc.Count == 1 && d.ArraySize == 1;
    }

    static bool IsFloat(ID3D11Resource* res)
    {
        D3D11_TEXTURE2D_DESC d = {};
        return Describe(res, d) && (d.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS ||
            d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
    }

    static bool IsFloatView(ID3D11ShaderResourceView* srv)
    {
        ID3D11Resource* res = nullptr;
        if (!srv)
        {
            return false;
        }
        srv->GetResource(&res);
        bool f = IsFloat(res);
        SafeRelease(res);
        return f;
    }

    static DXGI_FORMAT DepthSrvFormat(DXGI_FORMAT f)
    {
        switch (f)
        {
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        default:
            return DXGI_FORMAT_R32_FLOAT;
        }
    }

    bool Init(ID3D11DeviceContext* ctx)
    {
        ctx->GetDevice(&device_);
        if (!device_)
        {
            return Fail("no device");
        }
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir(exe);
        dir = dir.substr(0, dir.find_last_of(L"\\/"));
        feature_dir_ = dir + L"\\mgsvcs_dlss";
        const wchar_t* paths[] = { feature_dir_.c_str() };
        NVSDK_NGX_FeatureCommonInfo info = {};
        info.PathListInfo.Path = paths;
        info.PathListInfo.Length = 1;
        NVSDK_NGX_Result r = NVSDK_NGX_D3D11_Init_with_ProjectID("8f3c2a61-4d7e-4b9a-a1c5-6e2f0b7d9c34",
            NVSDK_NGX_ENGINE_TYPE_CUSTOM, "MGSV-CS 0.1", feature_dir_.c_str(), device_, &info);
        if (NVSDK_NGX_FAILED(r))
        {
            return NgxFail("NGX init (is mgsvcs_dlss\\nvngx_dlss.dll present? NVIDIA RTX + current driver?)", r);
        }
        if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D11_GetCapabilityParameters(&params_)) || !params_)
        {
            return Fail("NGX capability parameters unavailable");
        }
        int available = 0;
        NVSDK_NGX_Parameter_GetI(params_, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
        if (!available)
        {
            return Fail("DLSS not available on this GPU/driver");
        }
        if (!CompileShaders())
        {
            return false;
        }
        Log("mgsvcs_core: dlaa NGX initialised");
        return true;
    }

    bool Compile(const char* src, const char* entry, const char* target, ID3DBlob** out,
        const D3D_SHADER_MACRO* macros = nullptr)
    {
        ID3DBlob* err = nullptr;
        HRESULT hr = D3DCompile(src, strlen(src), "mgsvcs_dlaa", macros, nullptr, entry, target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
        if (err)
        {
            if (FAILED(hr))
            {
                Log(static_cast<const char*>(err->GetBufferPointer()));
            }
            err->Release();
        }
        return SUCCEEDED(hr);
    }

    bool CompileShaders()
    {
        ID3DBlob* cs = nullptr;
        ID3DBlob* vs = nullptr;
        ID3DBlob* ps = nullptr;
        std::string pack = std::string(kDecodeMotion) + kPackCs;
        D3D_SHADER_MACRO macros[] = { { "MOTION_DEADZONE", motion_deadzone_ ? "1" : "0" }, { nullptr, nullptr } };
        bool ok = Compile(pack.c_str(), "main", "cs_5_0", &cs, macros) && Compile(kBlitSrc, "vs", "vs_5_0", &vs) &&
            Compile(kBlitSrc, "ps", "ps_5_0", &ps) &&
            SUCCEEDED(device_->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &pack_)) &&
            SUCCEEDED(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &blit_vs_)) &&
            SUCCEEDED(device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &blit_ps_));
        SafeRelease(cs);
        SafeRelease(vs);
        SafeRelease(ps);
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = 96;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = ok && SUCCEEDED(device_->CreateBuffer(&bd, nullptr, &params_cb_));
        return ok ? true : Fail("shader compile/create failed");
    }

    bool MakeTexture(UINT w, UINT h, DXGI_FORMAT f, ID3D11Texture2D** tex, ID3D11UnorderedAccessView** uav)
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w;
        d.Height = h;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = f;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(device_->CreateTexture2D(&d, nullptr, tex)) &&
            SUCCEEDED(device_->CreateUnorderedAccessView(*tex, nullptr, uav));
    }

    void ReleaseSized()
    {
        if (feature_)
        {
            NVSDK_NGX_D3D11_ReleaseFeature(feature_);
            feature_ = nullptr;
        }
        SafeRelease(color_uav_);
        SafeRelease(depth_uav_);
        SafeRelease(motion_uav_);
        SafeRelease(output_uav_);
        SafeRelease(output_srv_);
        SafeRelease(bias_uav_);
        SafeRelease(bias_);
        SafeRelease(color_);
        SafeRelease(depth_);
        SafeRelease(motion_);
        SafeRelease(output_);
        color_in_.Reset();
        depth_in_.Reset();
        motion_in_.Reset();
        w_ = h_ = 0;
    }

    bool Resize(UINT w, UINT h)
    {
        ReleaseSized();
        if (!MakeTexture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &color_, &color_uav_) ||
            !MakeTexture(w, h, DXGI_FORMAT_R32_FLOAT, &depth_, &depth_uav_) ||
            !MakeTexture(w, h, DXGI_FORMAT_R16G16_FLOAT, &motion_, &motion_uav_) ||
            !MakeTexture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &output_, &output_uav_) ||
            !MakeTexture(w, h, DXGI_FORMAT_R8_UNORM, &bias_, &bias_uav_) ||
            FAILED(device_->CreateShaderResourceView(output_, nullptr, &output_srv_)))
        {
            ReleaseSized();
            return Fail("texture creation failed");
        }
        w_ = w;
        h_ = h;
        char line[96];
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa textures %ux%u", w, h);
        Log(line);
        return true;
    }

    void Log(const char* s)
    {
        if (log_)
        {
            log_(s);
        }
    }

    bool Fail(const char* what)
    {
        char line[256];
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa FAILED (%s); DLAA off until restart", what);
        Log(line);
        failed_ = true;
        return false;
    }

    bool NgxFail(const char* what, NVSDK_NGX_Result r)
    {
        char line[256];
        sprintf_s(line, sizeof(line), "%s: NGX result 0x%08x", what, (unsigned)r);
        return Fail(line);
    }

    LogFn log_;
    unsigned preset_ = 0;
    bool motion_deadzone_ = true;
    bool failed_ = false;
    unsigned long long evaluations_ = 0;
    std::wstring feature_dir_;
    ID3D11Device* device_ = nullptr;
    NVSDK_NGX_Parameter* params_ = nullptr;
    NVSDK_NGX_Handle* feature_ = nullptr;
    ID3D11ComputeShader* pack_ = nullptr;
    ID3D11Buffer* params_cb_ = nullptr;
    bool last_precise_ = false;
    int last_exact_ = -1;
    bool last_jittered_ = false;
    unsigned flips_ = 0;
    ID3D11VertexShader* blit_vs_ = nullptr;
    ID3D11PixelShader* blit_ps_ = nullptr;
    UINT w_ = 0, h_ = 0;
    ID3D11Texture2D* color_ = nullptr;
    ID3D11Texture2D* depth_ = nullptr;
    ID3D11Texture2D* motion_ = nullptr;
    ID3D11Texture2D* output_ = nullptr;
    ID3D11Texture2D* bias_ = nullptr;
    ID3D11UnorderedAccessView* bias_uav_ = nullptr;
    float object_bias_ = 0.5f;
    ID3D11UnorderedAccessView* color_uav_ = nullptr;
    ID3D11UnorderedAccessView* depth_uav_ = nullptr;
    ID3D11UnorderedAccessView* motion_uav_ = nullptr;
    ID3D11UnorderedAccessView* output_uav_ = nullptr;
    ID3D11ShaderResourceView* output_srv_ = nullptr;
    CachedSrv color_in_, depth_in_, motion_in_;
    ID3D11Texture2D* probe_stage_ = nullptr;
    UINT probe_w_ = 0, probe_h_ = 0;
    DXGI_FORMAT probe_fmt_ = DXGI_FORMAT_UNKNOWN;
};

}  // namespace mgsvcs_dlaa
