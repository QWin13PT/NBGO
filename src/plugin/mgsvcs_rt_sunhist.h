// Steady far sun shadows (RT stage R2a, 2026-10-21): the D3D12 side of rt_sunhist_cs.hlsl (see there). Included by mgsvcs_rt.h
// after its resources; hooks there are marked "steady far shadows hook". [lighting] rt_sun_far_steady (NOW TESTING, on; safe
// defaults off) and rt_sun_far_steady_new (the share of each new pass). Runs while the sun rays are traced; when it does not run
// its history is dropped, so switching it back on starts afresh.
#pragma once

static D3D12_RESOURCE_BARRIER rt_transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b);   // mgsvcs_rt.h

static ID3D12RootSignature* g_rtShRs = NULL;
static ID3D12PipelineState* g_rtShPso = NULL;
static ID3D12Resource* g_rtShHist[2] = { NULL, NULL };   // smoothed sun visibility per half-res point, alternating
static ID3D12Resource* g_rtShPosPrev = NULL;             // the previous pass's positions + extra row (its camera)
static int g_rtShN = 0;                                  // passes run (which history is this pass's)
static int g_rtShPrevValid = 0;                          // the previous pass ran it: its buffers hold that pass
static float g_rtShPrevE[3] = { 0.0f, 0.0f, 0.0f };      // the previous pass's origin E

// rt_init, after the ray pass's own buffers and pipeline: not fatal (without it the far shadows stay per frame)
static void rt_sunhist_init(RtSerializeRsFn serializeRs)
{
    const char* why = NULL;
    do
    {
        const UINT64 pts = (UINT64)g_rtPitch * g_rtHh;
        for (int k = 0; k < 2; ++k)
        {
            g_rtShHist[k] = rt_buf12(pts * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        g_rtShPosPrev = rt_buf12(pts * 16 + (UINT64)g_rtPitch * 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_FLAG_NONE);
        if (g_rtShHist[0] == NULL || g_rtShHist[1] == NULL || g_rtShPosPrev == NULL)
        {
            why = "buffers";
            break;
        }
        // root signature: t0 positions, t1 previous positions, t2 previous history, u0 result, u1 history, b0 12 constants
        D3D12_ROOT_PARAMETER rp[6] = {};
        for (int i = 0; i < 3; ++i)
        {
            rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            rp[i].Descriptor.ShaderRegister = i;
        }
        for (int i = 0; i < 2; ++i)
        {
            rp[3 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            rp[3 + i].Descriptor.ShaderRegister = i;
        }
        rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[5].Constants.Num32BitValues = 12;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 6;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        int rsOk = SUCCEEDED(serializeRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_rtShRs)));
        gi_release((IUnknown**)&rsBlob);
        gi_release((IUnknown**)&rsErr);
        if (!rsOk)
        {
            why = "root signature";
            break;
        }
        std::vector<char> cso;
        if (!rt_read_binary("mgsvcs_shaders\\rt_sunhist_cs.cso", &cso))
        {
            why = "rt_sunhist_cs.cso is missing (tools\\build_plugin.bat builds it with dxc)";
            break;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = g_rtShRs;
        pd.CS.pShaderBytecode = cso.data();
        pd.CS.BytecodeLength = cso.size();
        if (FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_rtShPso))))
        {
            why = "pipeline";
            break;
        }
        g_rtSunHistOk = 1;
    } while (0);
    char line[192];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: steady far shadows %s%s", g_rtSunHistOk ? "ready" : "not available: ",
        g_rtSunHistOk ? " (the far sun shadows kept over a few passes)" : why);
    log_core(line);
}

// rt_kick, D3D12, after the denoiser and before the result is copied out. fin = the final result buffer (unordered access
// state); the positions buffer is a shader resource there. The caller sets nothing back: only copies follow.
static void rt_sunhist_dispatch(ID3D12Resource* fin, const float* E)
{
    if (!g_rtSunHistOk || !g_rtSunFarSteady || rt_sun_rays_const() == 0u || fin == NULL)
    {
        g_rtShPrevValid = 0;
        return;
    }
    const int cur = g_rtShN & 1;
    float alpha = g_rtSunFarSteadyNew < 0.05f ? 0.05f : (g_rtSunFarSteadyNew > 1.0f ? 1.0f : g_rtSunFarSteadyNew);
    float dE[3] = { E[0] - g_rtShPrevE[0], E[1] - g_rtShPrevE[1], E[2] - g_rtShPrevE[2] };
    const float sunCos = 0.99996f;   // the history counts while the sun moved under ~0.5 deg since the last pass
    UINT c[12] = { g_rtPitch, g_rtHw, g_rtHh, g_rtShPrevValid ? 1u : 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    memcpy(&c[4], &alpha, 4);
    memcpy(&c[5], dE, 12);
    memcpy(&c[8], &sunCos, 4);
    D3D12_RESOURCE_BARRIER u = {};
    u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    u.UAV.pResource = fin;   // the denoiser (or the ray pass) wrote it
    g_rtCl->ResourceBarrier(1, &u);
    g_rtCl->SetPipelineState(g_rtShPso);
    g_rtCl->SetComputeRootSignature(g_rtShRs);
    g_rtCl->SetComputeRootShaderResourceView(0, g_rtPosBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(1, g_rtShPosPrev->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(2, g_rtShHist[cur ^ 1]->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(3, fin->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(4, g_rtShHist[cur]->GetGPUVirtualAddress());
    g_rtCl->SetComputeRoot32BitConstants(5, 12, c, 0);
    g_rtCl->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
    // this pass's positions (and camera) become the next pass's previous ones; fin goes on to the copy (unordered access)
    D3D12_RESOURCE_BARRIER b[3] = {
        rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
        rt_transition(g_rtShPosPrev, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST),
        {} };
    b[2].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b[2].UAV.pResource = fin;
    g_rtCl->ResourceBarrier(3, b);
    g_rtCl->CopyBufferRegion(g_rtShPosPrev, 0, g_rtPosBuf, 0, ((UINT64)g_rtPitch * g_rtHh + g_rtPitch) * 16);
    b[0] = rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g_rtCl->ResourceBarrier(1, b);
    memcpy(g_rtShPrevE, E, sizeof(g_rtShPrevE));
    g_rtShPrevValid = 1;
    ++g_rtShN;
    InterlockedIncrement(&g_rtSunHistRuns);
}
