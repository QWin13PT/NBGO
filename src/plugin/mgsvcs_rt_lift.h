// Ray origins above Fox's flat ground under 3D ground relief (2026-10-20, ADR-0042 RT stage x ADR-0054): the D3D12 side of
// rt_lift_cs.hlsl (see there). Included by mgsvcs_rt.h after its resources; hooks there are marked "relief lift hook".
// [lighting] rt_relief_lift (NOW TESTING, on; safe defaults off). Runs only while the relief is live as geometry
// (g_gReliefLive == 1, mgsvcs_ground.h): with the relief off or as parallax nothing changes.
#pragma once

static D3D12_RESOURCE_BARRIER rt_transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b);   // mgsvcs_rt.h

static ID3D12RootSignature* g_rtLiftRs = NULL;
static ID3D12PipelineState* g_rtLiftPso = NULL;
static volatile LONG g_rtLiftRuns = 0;   // passes it ran in (menu)

// rt_init, after the ray pass's own pipeline: not fatal (without it the rays start where they always did)
static void rt_lift_init(RtSerializeRsFn serializeRs)
{
    const char* why = NULL;
    do
    {
        // root signature: t0 TLAS, t1 triangles, t2 world triangles, u0 positions, u1 normals, b0 8 constants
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
        rp[5].Constants.Num32BitValues = 8;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 6;
        rsd.pParameters = rp;
        ID3DBlob* rsBlob = NULL;
        ID3DBlob* rsErr = NULL;
        int rsOk = SUCCEEDED(serializeRs(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr)) &&
            SUCCEEDED(g_rt12->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&g_rtLiftRs)));
        gi_release((IUnknown**)&rsBlob);
        gi_release((IUnknown**)&rsErr);
        if (!rsOk)
        {
            why = "root signature";
            break;
        }
        std::vector<char> cso;
        if (!rt_read_binary("mgsvcs_shaders\\rt_lift_cs.cso", &cso))
        {
            why = "rt_lift_cs.cso is missing (tools\\build_plugin.bat builds it with dxc)";
            break;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = g_rtLiftRs;
        pd.CS.pShaderBytecode = cso.data();
        pd.CS.BytecodeLength = cso.size();
        if (FAILED(g_rt12->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_rtLiftPso))))
        {
            why = "pipeline";
            break;
        }
        g_rtLiftOk = 1;
    } while (0);
    char line[192];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: relief lift %s%s", g_rtLiftOk ? "ready" : "not available: ",
        g_rtLiftOk ? " (ray origins above Fox's flat ground under 3D ground relief)" : why);
    log_core(line);
}

// rt_kick, D3D12, after the TLAS and before the first ray pass (the positions and normals buffers are shader resources there
// and are again after). The caller sets the ray pass's pipeline back.
static int rt_lift_dispatch(void)
{
    if (!g_rtLiftOk || !g_rtReliefLift || g_gReliefLive != 1 || g_rtTabV == NULL)
    {
        return 0;
    }
    // deepest point below Fox's ground: relief_max x strength (the relief clamps there whatever its balance; strength is the
    // user's intensity, read live), plus a margin
    float len = g_gReliefMax * g_gReliefStrength + 0.03f;
    len = len < 0.03f ? 0.03f : (len > 0.5f ? 0.5f : len);
    float farM = g_gReliefFar + 1.0f;
    UINT c[8] = { g_rtPitch, g_rtHw, g_rtHh, 0u, 0u, 0u, 0u, 0u };
    memcpy(&c[3], &len, 4);
    memcpy(&c[4], &farM, 4);
    D3D12_RESOURCE_BARRIER b[2] = {
        rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        rt_transition(g_rtNrmBuf, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) };
    g_rtCl->ResourceBarrier(2, b);
    g_rtCl->SetPipelineState(g_rtLiftPso);
    g_rtCl->SetComputeRootSignature(g_rtLiftRs);
    g_rtCl->SetComputeRootShaderResourceView(0, g_rtTlas->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(1, g_rtVb->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootShaderResourceView(2, g_rtTabV->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(3, g_rtPosBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRootUnorderedAccessView(4, g_rtNrmBuf->GetGPUVirtualAddress());
    g_rtCl->SetComputeRoot32BitConstants(5, 8, c, 0);
    g_rtCl->Dispatch((g_rtHw + 7) / 8, (g_rtHh + 7) / 8, 1);
    b[0] = rt_transition(g_rtPosBuf, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    b[1] = rt_transition(g_rtNrmBuf, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g_rtCl->ResourceBarrier(2, b);
    InterlockedIncrement(&g_rtLiftRuns);
    return 1;
}
