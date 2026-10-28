// Frame snapshots for the offline reference renderer (ADR-0040 U2b). RenderDoc cannot capture our build (draw-time hooks stay
// silent under it, 2026-10-10/11), so the plugin records what tools/ref_prepare.py needs itself, in the same folder format as
// tools/rdc_export_scene.py (scene.txt + tex_*.bin + cb_*.bin + rt_*.bin + geom.bin):
//   SKY_ENCODE  Fox's sky light pass: sky irradiance map (t3), SH mask (t1), probe accumulation (t4), cPSObject
//   UPSAMPLE    the light buffer right after Fox's ambient upsample (Fox's ambient)
//   AMB_OURS    the light buffer after our ambient passes (voxel band ...), when they ran
//   SUN         normals (t0), specular (t1), cPSScene / cPSLight / cPSObject; the variant with the sky reflection (ES) also
//               its Fresnel LUT (t9), material table (t10) and sky reflection map (t15) (ADR-0057 tools/env_ra_predict.py)
//   LAMP        every lamp draw's cPSLight / cPSMaterial (family from the plugin's lamp classification)
//   COMBINE     albedo (t8), final diffuse (t9), final specular (t10), depth (t11), AO (t13), our GI / sun split / contact-shadow mask (t14..t16),
//               cPSScene, our cMgsvcsParams (b12)
//   GEOM        clip positions of every depth-writing draw whose VS reads cVSScene (G-buffer, sun cascades, lamp shadow
//               maps), by stream output (snap_so_gs.hlsl), + that draw's cVSScene rows
// One request runs Fox (all effects off), Legacy and Unified for snapshot_frames each and records the last frame of each into
// <game>/mgsvcs_snapshots/<time>_<mode>/. GPU copies go to staging resources during the frame; they are read back at that
// frame's combine (a short stall) and written to disk by a background thread.
#pragma once

static void rt_s1_snap_line(char* line, size_t size);   // mgsvcs_rt_s1.h (included after this file)
static ID3D11Texture2D* rt_s1_snap_prepare(ID3D11DeviceContext* ctx, int* slot);   // ... level 0's map as the sun pass reads it

static int snap_parse_key(const char* section, const char* line, const char* eq)
{
    if (_stricmp(section, "lighting") == 0 && strstr(line, "snapshot_hotkey"))
    {
        g_snapHotkey = parse_hotkey(eq + 1);
        return 1;
    }
    return 0;
}

#include <string>
#include <vector>

// settings / request / status live in mgsvcs_lightmodel.h (the menu needs them before this file)

struct SnapTex
{
    UINT id;
    ID3D11Texture2D* staging;
    D3D11_TEXTURE2D_DESC desc;
};

struct SnapBuf
{
    std::string file;
    ID3D11Buffer* staging;
    UINT bytes;
};

struct SnapRaw
{
    std::string file;
    ID3D11Resource* staging;
    int kind;        // 0 buffer, 1 3D texture
    UINT w, h, d, bpp, bytes;
};

struct SnapGeom
{
    UINT eid;
    UINT dsv;
    UINT offset;   // bytes into the stream-output buffer
    UINT verts;
    std::string cbFile;
    unsigned long long vs;
    unsigned long long ps;
};

struct SnapFrame
{
    std::string mode;
    std::string text;                          // scene.txt
    std::vector<SnapTex> texs;
    std::vector<SnapBuf> bufs;
    std::vector<SnapGeom> geoms;
    std::vector<SnapRaw> raws;                 // voxel world (ADR-0040 U2c)
    std::vector<std::pair<std::string, std::vector<float>>> cpuBlobs;   // small CPU-side arrays (near-field params, scene)
    std::vector<std::pair<std::string, std::vector<float>>> cpuCbs;   // cVSScene CPU copies of the geometry draws
    std::unordered_map<void*, UINT> ids;       // source resource -> id (SRVs share copies within the frame)
    UINT nextId;
    UINT nextEid;
    int combineDone;
    int stage;   // 0 geometry only (first frame), 1 everything (second frame)
};

static SRWLOCK g_snapLock = SRWLOCK_INIT;
static SnapFrame* g_snapFrame = NULL;          // being recorded this frame (armed)
static ID3D11Buffer* g_snapSo = NULL;          // stream-output target (positions)
static ID3D11Buffer* g_snapSoStaging = NULL;
static volatile LONG g_snapSoUsed = 0;
static const UINT kSnapSoBytes = 256u * 1024u * 1024u;
static std::unordered_map<void*, ID3D11GeometryShader*>* g_snapGsMap = NULL;
static SRWLOCK g_snapGsLock = SRWLOCK_INIT;   // the game records draws on several threads
static SnapFrame* g_snapPending = NULL;        // recorded, waiting for its readback (snap_after_execute)
static int g_snapPendingWait = 0;
static volatile LONG g_snapReady = 0;          // the pending frame may be read back (set at a later combine)
static int g_snapPhase = -1;                   // 0 Fox, 1 Legacy, 2 Unified; -1 idle
static int g_snapWait = 0;
static int g_snapHold = 0;                      // extra frames the ours frame waited for the ground relief (ADR-0054)
static int g_snapArmNext = 0;
static int g_snapSavedModel = 1;
static int g_snapSavedAllOff = 0;
static std::string g_snapStamp;
static volatile LONG g_snapFinalWant = 0;   // the next final blit copies the screen for the snapshot (snap_after_blit)
static std::string g_snapFinalDir;

static const char* snap_fmt_name(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "R16G16B16A16_TYPELESS";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return "R32G32B32A32_TYPELESS";
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return "R32G32B32A32_FLOAT";
    case DXGI_FORMAT_R32G32B32A32_UINT: return "R32G32B32A32_UINT";   // the ray pass's packed result (RTSUN)
    case DXGI_FORMAT_R32G32_FLOAT: return "R32G32_FLOAT";   // ADR-0056 T1 tops (SUNVISTEX)
    case DXGI_FORMAT_R16G16_TYPELESS: return "R16G16_TYPELESS";
    case DXGI_FORMAT_R16G16_FLOAT: return "R16G16_FLOAT";
    case DXGI_FORMAT_R16_FLOAT: return "R16_FLOAT";
    case DXGI_FORMAT_R32_TYPELESS: return "R32_TYPELESS";
    case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
    case DXGI_FORMAT_R32G8X24_TYPELESS: return "R32G8X24_TYPELESS";
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return "R32_FLOAT_X8X24_TYPELESS";
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "D32_FLOAT_S8X24_UINT";
    case DXGI_FORMAT_R24G8_TYPELESS: return "R24G8_TYPELESS";
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return "R24_UNORM_X8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_SRGB";
    case DXGI_FORMAT_B8G8R8X8_UNORM: return "B8G8R8X8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_SRGB";
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return "R10G10B10A2_TYPELESS";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10_FLOAT";
    case DXGI_FORMAT_R8G8_UNORM: return "R8G8_UNORM";
    case DXGI_FORMAT_R8_TYPELESS: return "R8_TYPELESS";
    case DXGI_FORMAT_R8_UNORM: return "R8_UNORM";
    default: return NULL;
    }
}

static UINT snap_fmt_bytes(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return 8;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R16_FLOAT: return 2;
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_R8_UNORM: return 1;
    default: return snap_fmt_name(f) != NULL ? 4 : 0;
    }
}

// Id of a resource within the snapshot frame (no copy); used for depth-target ids of the geometry draws.
static UINT snap_id_of(SnapFrame* fr, void* res)
{
    std::unordered_map<void*, UINT>::iterator it = fr->ids.find(res);
    if (it != fr->ids.end())
    {
        return it->second;
    }
    UINT id = ++fr->nextId;
    fr->ids[res] = id;
    return id;
}

// Staging copy of a 2D texture (mip 0 / slice 0 as a whole resource); returns its id, 0 when the format is not supported.
static UINT snap_copy_tex(ID3D11DeviceContext* ctx, SnapFrame* fr, ID3D11Resource* res, int forceNew)
{
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (res == NULL)
    {
        return 0;
    }
    res->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        return 0;
    }
    if (!forceNew)
    {
        std::unordered_map<void*, UINT>::iterator it = fr->ids.find(res);
        if (it != fr->ids.end())
        {
            for (size_t i = 0; i < fr->texs.size(); ++i)
            {
                if (fr->texs[i].id == it->second)
                {
                    return it->second;
                }
            }
        }
    }
    D3D11_TEXTURE2D_DESC d = {};
    static_cast<ID3D11Texture2D*>(res)->GetDesc(&d);
    if (snap_fmt_name(d.Format) == NULL || d.SampleDesc.Count != 1)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC s = d;
    s.MipLevels = 1;
    s.ArraySize = 1;
    s.Usage = D3D11_USAGE_STAGING;
    s.BindFlags = 0;
    s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    s.MiscFlags = 0;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Texture2D* st = NULL;
    if (dev == NULL || FAILED(dev->CreateTexture2D(&s, NULL, &st)) || st == NULL)
    {
        if (dev != NULL)
        {
            dev->Release();
        }
        return 0;
    }
    dev->Release();
    ctx->CopySubresourceRegion(st, 0, 0, 0, 0, res, 0, NULL);
    UINT id = forceNew ? ++fr->nextId : snap_id_of(fr, res);
    SnapTex t;
    t.id = id;
    t.staging = st;
    t.desc = s;
    fr->texs.push_back(t);
    char line[160];
    sprintf_s(line, sizeof(line), "TEX %u %s %u %u 1 1 0\n", id, snap_fmt_name(d.Format), d.Width, d.Height);
    fr->text += line;
    return id;
}

static void snap_copy_cb(ID3D11DeviceContext* ctx, SnapFrame* fr, UINT eid, UINT slot, const char* name)
{
    ID3D11Buffer* cb = NULL;
    ctx->PSGetConstantBuffers(slot, 1, &cb);
    if (cb == NULL)
    {
        return;
    }
    D3D11_BUFFER_DESC bd = {};
    cb->GetDesc(&bd);
    D3D11_BUFFER_DESC s = {};
    s.ByteWidth = bd.ByteWidth;
    s.Usage = D3D11_USAGE_STAGING;
    s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11Buffer* st = NULL;
    if (dev != NULL && SUCCEEDED(dev->CreateBuffer(&s, NULL, &st)) && st != NULL)
    {
        ctx->CopyResource(st, cb);
        char file[64];
        sprintf_s(file, sizeof(file), "cb_%u_PS_%u.bin", eid, slot);
        SnapBuf b;
        b.file = file;
        b.staging = st;
        b.bytes = bd.ByteWidth;
        fr->bufs.push_back(b);
        char line[160];
        sprintf_s(line, sizeof(line), "CB %u %s %u %u %s\n", eid, name, slot, bd.ByteWidth, file);
        fr->text += line;
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    cb->Release();
}

static void snap_copy_srv(ID3D11DeviceContext* ctx, SnapFrame* fr, UINT eid, UINT slot, const char* name)
{
    ID3D11ShaderResourceView* v = NULL;
    ctx->PSGetShaderResources(slot, 1, &v);
    if (v == NULL)
    {
        return;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    v->GetDesc(&vd);
    ID3D11Resource* res = NULL;
    v->GetResource(&res);
    UINT id = snap_copy_tex(ctx, fr, res, 0);
    if (id != 0)
    {
        const char* vf = snap_fmt_name(vd.Format);
        char line[160];
        sprintf_s(line, sizeof(line), "SRV %u %u %s %u %s 1\n", eid, slot, name, id, vf != NULL ? vf : "UNKNOWN");
        fr->text += line;
    }
    if (res != NULL)
    {
        res->Release();
    }
    v->Release();
}

// Render target 0 right now (after the draw that just ran), always a fresh copy.
static void snap_copy_rt(ID3D11DeviceContext* ctx, SnapFrame* fr, UINT eid)
{
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    UINT id = snap_copy_tex(ctx, fr, res, 1);
    if (id != 0)
    {
        D3D11_TEXTURE2D_DESC d = {};
        static_cast<ID3D11Texture2D*>(res)->GetDesc(&d);
        char line[160];
        sprintf_s(line, sizeof(line), "RT %u %u %s %u %u tex_%u.bin\n", eid, id, snap_fmt_name(d.Format), d.Width, d.Height, id);
        fr->text += line;
    }
    if (res != NULL)
    {
        res->Release();
    }
    rtv->Release();
}

static UINT snap_event(SnapFrame* fr, const char* tag, const char* src)
{
    UINT eid = ++fr->nextEid;
    char line[160];
    sprintf_s(line, sizeof(line), "EVENT %s %u 0000000000000000 %s\n", tag, eid, src);
    fr->text += line;
    return eid;
}

// ---- capture points (called from the draw hooks) ----

// Before a draw is issued: Fox's sky light pass, sun pass, lamps.
static void snap_on_draw(ID3D11DeviceContext* ctx)
{
    if (g_snapFrame == NULL || g_snapFrame->stage == 0 || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_snapLock);
    SnapFrame* fr = g_snapFrame;
    if (fr != NULL)
    {
        if (t_lastPs == g_skyFoxPs)
        {
            UINT e = snap_event(fr, "SKY_ENCODE", "SSLighting2_SH_SkyLight_Encode_ps.hlsl");
            snap_copy_cb(ctx, fr, e, 5, "cPSObject");
            snap_copy_srv(ctx, fr, e, 0, "g_NormalTexture");
            snap_copy_srv(ctx, fr, e, 1, "g_shMaskTex");
            snap_copy_srv(ctx, fr, e, 3, "g_sphericalMaps");
            snap_copy_srv(ctx, fr, e, 4, "inDiffuseAccBuf");
        }
        else if (t_lastPs == g_giSunPs[0] || t_lastPs == g_giSunPs[1])
        {
            UINT e = snap_event(fr, "SUN", "SunLight_DL_CS_ps.hlsl");
            snap_copy_cb(ctx, fr, e, 2, "cPSScene");
            snap_copy_cb(ctx, fr, e, 3, "cPSLight");
            snap_copy_cb(ctx, fr, e, 5, "cPSObject");
            snap_copy_srv(ctx, fr, e, 0, "g_NormalTexture");
            snap_copy_srv(ctx, fr, e, 1, "g_SpecularTexture");
            if (t_lastPs == g_giSunPs[0])
            {
                // ADR-0057 (2026-10-23): what Fox's sky reflection term reads, so tools/env_ra_predict.py can rebuild it
                snap_copy_srv(ctx, fr, e, 9, "g_lut1");
                snap_copy_srv(ctx, fr, e, 10, "g_MaterialTexture");
                snap_copy_srv(ctx, fr, e, 15, "g_SkyReflectTexture");
            }
        }
        else
        {
            int type = lamp_type(t_lastPs);
            if (type >= 0)
            {
                // lamp_classify lists: 0 SSLighting2 point, 1 SSLighting2 spot, 2 Lighting spot NA, 3 Lighting point NA
                static const char* kSrc[4] = { "SSLighting2_Point_ps.hlsl", "SSLighting2_Spot_ps.hlsl", "Lighting_Spot_NA_ps.hlsl",
                    "Lighting_Point_NA_ps.hlsl" };
                UINT e = snap_event(fr, "LAMP", kSrc[type & 3]);
                snap_copy_cb(ctx, fr, e, 3, "cPSLight");
                snap_copy_cb(ctx, fr, e, 4, "cPSMaterial");
            }
        }
    }
    ReleaseSRWLockExclusive(&g_snapLock);
}

// After Fox's ambient upsample draw (tag UPSAMPLE) and after our ambient passes (AMB_OURS): the light buffer.
static void snap_light_buffer(ID3D11DeviceContext* ctx, const char* tag)
{
    if (g_snapFrame == NULL || g_snapFrame->stage == 0)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_snapLock);
    if (g_snapFrame != NULL)
    {
        UINT e = snap_event(g_snapFrame, tag, tag[0] == 'U' ? "BilateralUpscale2x2_ps.hlsl" : "mgsvcs");
        snap_copy_rt(ctx, g_snapFrame, e);
    }
    ReleaseSRWLockExclusive(&g_snapLock);
}

static ID3D11GeometryShader* snap_so_gs_locked(ID3D11Device* dev, void* vs);

static ID3D11GeometryShader* snap_so_gs(ID3D11Device* dev, void* vs)
{
    AcquireSRWLockExclusive(&g_snapGsLock);   // compiles happen only in the first snapshot frame: a short serialisation
    ID3D11GeometryShader* gs = snap_so_gs_locked(dev, vs);
    ReleaseSRWLockExclusive(&g_snapGsLock);
    return gs;
}

static ID3D11GeometryShader* snap_so_gs_locked(ID3D11Device* dev, void* vs)
{
    if (g_snapGsMap == NULL)
    {
        g_snapGsMap = new std::unordered_map<void*, ID3D11GeometryShader*>();
    }
    std::unordered_map<void*, ID3D11GeometryShader*>::iterator it = g_snapGsMap->find(vs);
    if (it != g_snapGsMap->end())
    {
        return it->second;
    }
    std::string fields;
    std::string pos;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        std::unordered_map<void*, VxVsInfo>::const_iterator v = g_vxVsMap->find(vs);
        if (v != g_vxVsMap->end())
        {
            fields = v->second.fields;
            pos = v->second.pos;
        }
    }
    ReleaseSRWLockShared(&g_vxLock);
    ID3D11GeometryShader* gs = NULL;
    if (!fields.empty())
    {
        D3D_SHADER_MACRO m[3] = { { "VSOUT_FIELDS", fields.c_str() }, { "VSOUT_POS", pos.c_str() }, { NULL, NULL } };
        ID3DBlob* blob = NULL;
        D3D11_SO_DECLARATION_ENTRY decl = { 0, "POSITION", 0, 0, 4, 0 };
        UINT stride = 16;
        if (cs_compile(dev, "snap_so_gs.hlsl", "gs_5_0", m, &blob))
        {
            dev->CreateGeometryShaderWithStreamOutput(blob->GetBufferPointer(), blob->GetBufferSize(), &decl, 1, &stride, 1,
                D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gs);
        }
        if (blob != NULL)
        {
            blob->Release();
        }
    }
    (*g_snapGsMap)[vs] = gs;
    return gs;
}

// After a mesh draw: re-issue it once with a stream-output GS when it writes depth and its VS reads cVSScene.
// kind 0 Draw, 1 DrawIndexed, 2 DrawIndexedInstanced.
static void snap_geom(ID3D11DeviceContext* ctx, int kind, UINT count, UINT instances, UINT start, INT base, UINT startInst, void* fn)
{
    if (g_snapFrame == NULL || fn == NULL || g_snapSo == NULL || t_lastVsCtx != ctx || t_lastVs == NULL || count < 3)
    {
        return;
    }
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->IAGetPrimitiveTopology(&topo);
    UINT tris = topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST ? count / 3 :
        (topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP ? count - 2 : 0);
    if (tris == 0)
    {
        return;
    }
    ID3D11HullShader* hs = NULL;
    ctx->HSGetShader(&hs, NULL, NULL);
    if (hs != NULL)
    {
        hs->Release();
        return;   // tessellated draws: not in the RenderDoc export either (patch lists)
    }
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(0, NULL, &dsv);
    ID3D11DepthStencilState* dss = NULL;
    UINT sref = 0;
    ctx->OMGetDepthStencilState(&dss, &sref);
    int writes = 1;
    if (dss != NULL)
    {
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dss->GetDesc(&dd);
        writes = dd.DepthEnable && dd.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
        dss->Release();
    }
    ID3D11Resource* dsvRes = NULL;
    if (dsv != NULL)
    {
        dsv->GetResource(&dsvRes);
        dsv->Release();
    }
    ID3D11Buffer* cb2 = NULL;
    ctx->VSGetConstantBuffers(2, 1, &cb2);
    float rows[120];
    int cbOk = cb2 != NULL && is_scene_cb(cb2) && (load_scene_upload(ctx, cb2, rows) || load_scene_upload_any(cb2, rows));
    if (cb2 != NULL)
    {
        cb2->Release();
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    ID3D11GeometryShader* gs = (dsvRes != NULL && writes && cbOk && dev != NULL) ? snap_so_gs(dev, t_lastVs) : NULL;
    UINT inst = instances < 1 ? 1 : instances;
    UINT bytes = tris * 3 * inst * 16;
    LONG off = gs != NULL ? InterlockedExchangeAdd(&g_snapSoUsed, (LONG)bytes) : -1;
    if (gs != NULL && off >= 0 && (UINT)off + bytes <= kSnapSoBytes)
    {
        ID3D11GeometryShader* oldGs = NULL;
        ID3D11ClassInstance* oldGsInst[256];
        UINT oldGsN = 256;
        ctx->GSGetShader(&oldGs, oldGsInst, &oldGsN);
        ID3D11Buffer* oldSo = NULL;
        ctx->SOGetTargets(1, &oldSo);
        UINT soOff = (UINT)off;
        ctx->GSSetShader(gs, NULL, 0);
        ctx->SOSetTargets(1, &g_snapSo, &soOff);
        if (kind == 0)
        {
            reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT)>(fn)(ctx, count, start);
        }
        else if (kind == 1)
        {
            reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT)>(fn)(ctx, count, start, base);
        }
        else
        {
            reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT)>(fn)(ctx, count, inst,
                start, base, startInst);
        }
        UINT zero = 0;
        ctx->SOSetTargets(1, &oldSo, &zero);
        ctx->GSSetShader(oldGs, oldGsN > 0 ? oldGsInst : NULL, oldGsN);
        if (oldGs != NULL)
        {
            oldGs->Release();
        }
        for (UINT i = 0; i < oldGsN; ++i)
        {
            if (oldGsInst[i] != NULL)
            {
                oldGsInst[i]->Release();
            }
        }
        if (oldSo != NULL)
        {
            oldSo->Release();
        }
        AcquireSRWLockExclusive(&g_snapLock);
        SnapFrame* fr = g_snapFrame;
        if (fr != NULL)
        {
            SnapGeom g;
            g.eid = ++fr->nextEid;
            g.dsv = snap_id_of(fr, dsvRes);
            g.offset = (UINT)off;
            g.verts = tris * 3 * inst;
            char file[48];
            sprintf_s(file, sizeof(file), "cb_%u_VS_2.bin", g.eid);
            g.cbFile = file;
            g.vs = (unsigned long long)(uintptr_t)t_lastVs;
            g.ps = (t_lastPsCtx == ctx) ? (unsigned long long)(uintptr_t)t_lastPs : 0ull;
            fr->geoms.push_back(g);
            fr->cpuCbs.push_back(std::make_pair(g.cbFile, std::vector<float>(rows, rows + 120)));
        }
        ReleaseSRWLockExclusive(&g_snapLock);
    }
    if (dsvRes != NULL)
    {
        dsvRes->Release();
    }
    if (dev != NULL)
    {
        dev->Release();
    }
}

// Voxel world as the near-field pass saw it (ADR-0040 U2c: tests/emu replays voxel_nf_cs.hlsl offline against the reference):
// density volume (t5), last frame's lit grid (t6), the pass's parameters (b12), its scene constants (b2) and both its outputs.
static void snap_voxel_nf(ID3D11DeviceContext* ctx, ID3D11Buffer* scene, const float* np)
{
    if (g_snapFrame == NULL || g_snapFrame->stage == 0)
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_snapLock);
    SnapFrame* fr = g_snapFrame;
    if (fr != NULL)
    {
        UINT e = snap_event(fr, "VOXEL_NF", "voxel_nf_cs.hlsl");
        if (g_densTex != NULL)
        {
            D3D11_TEXTURE3D_DESC d = {};
            g_densTex->GetDesc(&d);
            D3D11_TEXTURE3D_DESC sdsc = d;
            sdsc.Usage = D3D11_USAGE_STAGING;
            sdsc.BindFlags = 0;
            sdsc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sdsc.MiscFlags = 0;
            ID3D11Texture3D* st = NULL;
            if (SUCCEEDED(dev->CreateTexture3D(&sdsc, NULL, &st)) && st != NULL)
            {
                ctx->CopyResource(st, g_densTex);
                SnapRaw r = { "vx_dens.bin", st, 1, d.Width, d.Height, d.Depth, 1, d.Width * d.Height * d.Depth };
                fr->raws.push_back(r);
                char line[160];
                sprintf_s(line, sizeof(line), "VXTEX dens %u %u %u R8_UNORM vx_dens.bin\n", d.Width, d.Height, d.Depth);
                fr->text += line;
            }
        }
        if (g_vl2Buf != NULL)
        {
            D3D11_BUFFER_DESC bd = {};
            g_vl2Buf->GetDesc(&bd);
            D3D11_BUFFER_DESC sb = {};
            sb.ByteWidth = bd.ByteWidth;
            sb.Usage = D3D11_USAGE_STAGING;
            sb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Buffer* st = NULL;
            if (SUCCEEDED(dev->CreateBuffer(&sb, NULL, &st)) && st != NULL)
            {
                ctx->CopyResource(st, g_vl2Buf);
                SnapRaw r = { "vx_lit.bin", st, 0, bd.ByteWidth, 1, 1, 1, bd.ByteWidth };
                fr->raws.push_back(r);
                char line[160];
                sprintf_s(line, sizeof(line), "VXBUF lit %u vx_lit.bin\n", bd.ByteWidth);
                fr->text += line;
            }
        }
        float rows[120];
        if (scene != NULL && (load_scene_upload(ctx, scene, rows) || load_scene_upload_any(scene, rows)))
        {
            fr->cpuBlobs.push_back(std::make_pair(std::string("vx_scene.bin"), std::vector<float>(rows, rows + 120)));
            fr->text += "VXCB scene vx_scene.bin\n";
        }
        if (np != NULL)
        {
            fr->cpuBlobs.push_back(std::make_pair(std::string("vx_nf_params.bin"), std::vector<float>(np, np + 8)));
            char line[256];
            sprintf_s(line, sizeof(line), "VXPARAM nf %g %g %g %g %g %g %g %g\n", np[0], np[1], np[2], np[3], np[4], np[5], np[6], np[7]);
            fr->text += line;
        }
        for (int i = 0; i < 4; ++i)
        {
            UINT id = g_nfTex[i] != NULL ? snap_copy_tex(ctx, fr, g_nfTex[i], 1) : 0;
            if (id != 0)
            {
                char line[96];
                sprintf_s(line, sizeof(line), "VXOUT %d %u\n", i, id);   // 0 raw (H, T), 1 raw (R, fade), 2 / 3 blurred
                fr->text += line;
            }
        }
        (void)e;
    }
    ReleaseSRWLockExclusive(&g_snapLock);
    dev->Release();
}

// ADR-0064 P4-1: the voxel world's static occupancy (6 levels, 1 bit per cell, toroidal slots) and, with the probe GI on, the
// bricks of levels 0-1 (64 bits per cell, the same slots), with each level's window origin in whole cells and the eye, so
// tools/probe_brick_check.py can compare them with the snapshot's own triangles voxelized offline.
static void snap_probe_voxels(ID3D11DeviceContext* ctx, ID3D11Buffer* scene)
{
    if (g_snapFrame == NULL || g_snapFrame->stage == 0 || g_vxBuf == NULL || scene == NULL)
    {
        return;
    }
    float rows[120];
    if (!load_scene_upload(ctx, scene, rows) && !load_scene_upload_any(scene, rows))
    {
        return;
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_snapLock);
    SnapFrame* fr = g_snapFrame;
    if (fr != NULL)
    {
        UINT e = snap_event(fr, "PROBE_VOXELS", "voxel_occ_ps.hlsl");
        ID3D11Buffer* srcs[2] = { g_vxBuf, g_pgBrickBuf };
        const char* names[2] = { "pg_occ.bin", "pg_brick.bin" };
        const char* kinds[2] = { "occ", "brick" };
        for (int k = 0; k < 2; ++k)
        {
            if (srcs[k] == NULL)
            {
                continue;
            }
            D3D11_BUFFER_DESC bd = {};
            srcs[k]->GetDesc(&bd);
            D3D11_BUFFER_DESC sb = {};
            sb.ByteWidth = bd.ByteWidth;
            sb.Usage = D3D11_USAGE_STAGING;
            sb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Buffer* st = NULL;
            if (SUCCEEDED(dev->CreateBuffer(&sb, NULL, &st)) && st != NULL)
            {
                ctx->CopyResource(st, srcs[k]);
                SnapRaw r = { names[k], st, 0, bd.ByteWidth, 1, 1, 1, bd.ByteWidth };
                fr->raws.push_back(r);
                char line[160];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "PGVOX %s %u %s\n", kinds[k], bd.ByteWidth, names[k]);
                fr->text += line;
            }
        }
        static const float cells[6] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };
        static const int dims[3] = { 128, 64, 128 };
        char line[200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "PGVOX eye %.6f %.6f %.6f bricks %d\n", (double)rows[80], (double)rows[81],
            (double)rows[82], pg_bricks_on() && g_pgBrickBuf != NULL ? 1 : 0);
        fr->text += line;
        for (int l = 0; l < 6; ++l)
        {
            int org[3];
            for (int k = 0; k < 3; ++k)
            {
                org[k] = (int)floorf(rows[80 + k] / cells[l]) - dims[k] / 2;   // VgOriginCell
            }
            _snprintf_s(line, sizeof(line), _TRUNCATE, "PGVOX org %d %d %d %d %.4f\n", l, org[0], org[1], org[2], (double)cells[l]);
            fr->text += line;
        }
        (void)e;
    }
    ReleaseSRWLockExclusive(&g_snapLock);
    dev->Release();
}

// ---- frame end (the lighting combine) ----

struct SnapWriteJob
{
    std::string dir;
    std::vector<std::pair<std::string, std::vector<char>>> files;
};

static DWORD WINAPI snap_write_thread(LPVOID p)
{
    SnapWriteJob* job = static_cast<SnapWriteJob*>(p);
    CreateDirectoryA("mgsvcs_snapshots", NULL);
    CreateDirectoryA(job->dir.c_str(), NULL);
    size_t total = 0;
    unsigned shortFiles = 0;   // not opened, or fewer bytes on disk than written (disk full: 2026-10-20, three snapshots)
    for (size_t i = 0; i < job->files.size(); ++i)
    {
        std::string path = job->dir + "\\" + job->files[i].first;
        FILE* f = NULL;
        if (fopen_s(&f, path.c_str(), "wb") == 0 && f != NULL)
        {
            const size_t n = job->files[i].second.size();
            const size_t put = fwrite(job->files[i].second.data(), 1, n, f);
            const int closed = fclose(f);
            total += put;
            shortFiles += (put != n || closed != 0) ? 1u : 0u;
        }
        else
        {
            ++shortFiles;
        }
    }
    char line[320];
    if (shortFiles == 0)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: snapshot written %s (%u files, %.0f MB)", job->dir.c_str(),
            (unsigned)job->files.size(), total / 1048576.0);
    }
    else
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: snapshot INCOMPLETE %s: %u of %u files short or not written "
            "(%.0f MB on disk; the drive is probably full)", job->dir.c_str(), shortFiles, (unsigned)job->files.size(),
            total / 1048576.0);
    }
    log_core(line);
    delete job;
    return 0;
}

// Read every staging copy back (stalls until the GPU finished this frame) and hand the bytes to the writer thread.
static void snap_finish(ID3D11DeviceContext* ctx, SnapFrame* fr)
{
    SnapWriteJob* job = new SnapWriteJob();
    job->dir = std::string("mgsvcs_snapshots\\") + g_snapStamp + "_" + fr->mode;
    for (size_t i = 0; i < fr->texs.size(); ++i)
    {
        SnapTex& t = fr->texs[i];
        D3D11_MAPPED_SUBRESOURCE m = {};
        UINT bpp = snap_fmt_bytes(t.desc.Format);
        if (SUCCEEDED(ctx->Map(t.staging, 0, D3D11_MAP_READ, 0, &m)))
        {
            std::vector<char> data((size_t)t.desc.Width * t.desc.Height * bpp);
            for (UINT y = 0; y < t.desc.Height; ++y)
            {
                memcpy(&data[(size_t)y * t.desc.Width * bpp], static_cast<const char*>(m.pData) + (size_t)y * m.RowPitch,
                    (size_t)t.desc.Width * bpp);
            }
            ctx->Unmap(t.staging, 0);
            char name[48];
            sprintf_s(name, sizeof(name), "tex_%u.bin", t.id);
            job->files.push_back(std::make_pair(std::string(name), data));
        }
        t.staging->Release();
    }
    for (size_t i = 0; i < fr->bufs.size(); ++i)
    {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(fr->bufs[i].staging, 0, D3D11_MAP_READ, 0, &m)))
        {
            std::vector<char> data(static_cast<const char*>(m.pData), static_cast<const char*>(m.pData) + fr->bufs[i].bytes);
            ctx->Unmap(fr->bufs[i].staging, 0);
            job->files.push_back(std::make_pair(fr->bufs[i].file, data));
        }
        fr->bufs[i].staging->Release();
    }
    for (size_t i = 0; i < fr->raws.size(); ++i)
    {
        SnapRaw& r = fr->raws[i];
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(r.staging, 0, D3D11_MAP_READ, 0, &m)))
        {
            std::vector<char> data(r.bytes);
            if (r.kind == 0)
            {
                memcpy(data.data(), m.pData, r.bytes);
            }
            else
            {
                for (UINT z = 0; z < r.d; ++z)
                {
                    for (UINT y = 0; y < r.h; ++y)
                    {
                        memcpy(&data[((size_t)z * r.h + y) * r.w * r.bpp],
                            static_cast<const char*>(m.pData) + (size_t)z * m.DepthPitch + (size_t)y * m.RowPitch, (size_t)r.w * r.bpp);
                    }
                }
            }
            ctx->Unmap(r.staging, 0);
            job->files.push_back(std::make_pair(r.file, data));
        }
        r.staging->Release();
    }
    for (size_t i = 0; i < fr->cpuBlobs.size(); ++i)
    {
        const std::vector<float>& b = fr->cpuBlobs[i].second;
        job->files.push_back(std::make_pair(fr->cpuBlobs[i].first, std::vector<char>(reinterpret_cast<const char*>(b.data()),
            reinterpret_cast<const char*>(b.data()) + b.size() * sizeof(float))));
    }
    for (size_t i = 0; i < fr->cpuCbs.size(); ++i)
    {
        const std::vector<float>& r = fr->cpuCbs[i].second;
        job->files.push_back(std::make_pair(fr->cpuCbs[i].first, std::vector<char>(reinterpret_cast<const char*>(r.data()),
            reinterpret_cast<const char*>(r.data()) + r.size() * sizeof(float))));
    }
    // geometry: positions from the stream-output buffer, packed per draw
    UINT used = (UINT)g_snapSoUsed;
    used = used > kSnapSoBytes ? kSnapSoBytes : used;
    std::vector<char> geom;
    if (used > 0 && g_snapSoStaging != NULL)
    {
        D3D11_BOX box = { 0, 0, 0, used, 1, 1 };
        ctx->CopySubresourceRegion(g_snapSoStaging, 0, 0, 0, 0, g_snapSo, 0, &box);
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(ctx->Map(g_snapSoStaging, 0, D3D11_MAP_READ, 0, &m)))
        {
            geom.assign(static_cast<const char*>(m.pData), static_cast<const char*>(m.pData) + used);
            ctx->Unmap(g_snapSoStaging, 0);
        }
    }
    std::string text = std::string("CAPTURE plugin snapshot (ADR-0040 U2b)\nSNAPSHOT 1\nMODE ") + fr->mode + "\nMOD_ACTIVE " +
        (fr->mode == "fox" ? "0" : "1") + "\n" + fr->text;
    for (size_t i = 0; i < fr->geoms.size(); ++i)
    {
        const SnapGeom& g = fr->geoms[i];
        if ((size_t)g.offset + (size_t)g.verts * 16 > geom.size())
        {
            continue;
        }
        char line[256];
        sprintf_s(line, sizeof(line), "GEOM %u O 0 %u %u 16 -1 %u 0 0 %u TriangleList %s %016llx %016llx\n", g.eid,
            g.offset, g.verts * 16, g.verts, g.dsv, g.cbFile.c_str(), g.vs, g.ps);
        text += line;
    }
    text += "END\n";
    job->files.push_back(std::make_pair(std::string("geom.bin"), geom));
    job->files.push_back(std::make_pair(std::string("scene.txt"), std::vector<char>(text.begin(), text.end())));
    sprintf_s(g_snapStatus, sizeof(g_snapStatus), "%s: %u textures, %u draws of geometry", job->dir.c_str(),
        (unsigned)fr->texs.size(), (unsigned)fr->geoms.size());
    HANDLE th = CreateThread(NULL, 0, snap_write_thread, job, 0, NULL);
    if (th != NULL)
    {
        CloseHandle(th);
    }
    else
    {
        delete job;
    }
    delete fr;
}

static void snap_set_mode(int phase)
{
    if (phase == 0)
    {
        menu_set_all_off(1);
    }
    else
    {
        menu_set_all_off(0);
        g_lightModel = phase == 1 ? 0 : 1;
    }
}

static int snap_ensure(ID3D11Device* dev)
{
    if (g_snapSo != NULL && g_snapSoStaging != NULL)
    {
        return 1;
    }
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = kSnapSoBytes;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    if (g_snapSo == NULL && FAILED(dev->CreateBuffer(&d, NULL, &g_snapSo)))
    {
        g_snapSo = NULL;
        return 0;
    }
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (g_snapSoStaging == NULL && FAILED(dev->CreateBuffer(&d, NULL, &g_snapSoStaging)))
    {
        g_snapSoStaging = NULL;
        return 0;
    }
    return 1;
}

// The lighting combine, right before it is drawn (every mode): records the combine inputs of an armed frame, finishes it,
// and drives the Fox -> Legacy -> Unified sequence.
static void snap_combine(ID3D11DeviceContext* ctx)
{
    if (g_snapFrame != NULL && g_snapFrame->stage == 0)
    {
        // end of the geometry-only frame: the next frame is recorded in full (its geometry adds to this one's; the
        // triangle builder drops the exact duplicates)
        g_snapFrame->stage = 1;
        return;
    }
    if (g_snapFrame != NULL && !g_snapFrame->combineDone)
    {
        AcquireSRWLockExclusive(&g_snapLock);
        SnapFrame* fr = g_snapFrame;
        fr->combineDone = 1;
        UINT e = snap_event(fr, "COMBINE", "DR_VolFog_TppTonemap_ps.hlsl");
        snap_copy_cb(ctx, fr, e, 2, "cPSScene");
        snap_copy_cb(ctx, fr, e, 12, "cMgsvcsParams");
        snap_copy_srv(ctx, fr, e, 8, "inAlbedo");
        snap_copy_srv(ctx, fr, e, 9, "inLightDiffuse");
        snap_copy_srv(ctx, fr, e, 10, "inLightSpecular");
        snap_copy_srv(ctx, fr, e, 11, "inDepth");
        snap_copy_srv(ctx, fr, e, 13, "inOcclusion");
        snap_copy_srv(ctx, fr, e, 14, "g_gi");
        snap_copy_srv(ctx, fr, e, 15, "g_sunDiffuse");
        snap_copy_srv(ctx, fr, e, 16, "g_csDarkness");
        // the ray pass's terrain heightfield as the rays see it (mgsvcs_rt_terrain.h, 2026-10-21): 128 x 521 float4, rows 0..511
        // heights, 512..519 block maxima, 520 the header (tests/rt/rt_terrain_grid.py writes the same layout), to check the bake
        if (g_rtTerrSnapTex != NULL && g_rtTerrBaked)
        {
            const UINT tid = snap_copy_tex(ctx, fr, g_rtTerrSnapTex, 1);
            if (tid != 0)
            {
                char tl[96];
                _snprintf_s(tl, sizeof(tl), _TRUNCATE, "RTTERRAIN %u tex_%u.bin 128 521\n", tid, tid);
                fr->text += tl;
            }
        }
        // far sun shadow check (2026-10-21): what the sun pass reads for the rays' sun shadow, t13 the shown ray result (uint4 per
        // half-res pixel, sun visibility = f16 in y's high half, -1 = not traced) and t14 its positions (world - E, w distance;
        // one extra row), pitch x rows as stored, and b13 / the bind counts as rt_sun_bind last saw them
        if (g_rtSunSnapTex[0] != NULL && g_rtSunSnapTex[1] != NULL)
        {
            const UINT ta = snap_copy_tex(ctx, fr, g_rtSunSnapTex[0], 1);
            const UINT tb = snap_copy_tex(ctx, fr, g_rtSunSnapTex[1], 1);
            D3D11_TEXTURE2D_DESC da = {};
            D3D11_TEXTURE2D_DESC db = {};
            g_rtSunSnapTex[0]->GetDesc(&da);
            g_rtSunSnapTex[1]->GetDesc(&db);
            char tl[400];
            _snprintf_s(tl, sizeof(tl), _TRUNCATE,
                "RTSUN tex_%u.bin %u %u tex_%u.bin %u %u | given %ld not %ld why %ld | E %.4f %.4f %.4f %.0f P %.0f %.0f %.0f %.0f\n",
                ta, da.Width, da.Height, tb, db.Width, db.Height, (long)g_rtSunBindOn, (long)g_rtSunBindOff, (long)g_rtSunWhyOff,
                (double)g_rtSunLastV[0], (double)g_rtSunLastV[1], (double)g_rtSunLastV[2], (double)g_rtSunLastV[3],
                (double)g_rtSunLastV[4], (double)g_rtSunLastV[5], (double)g_rtSunLastV[6], (double)g_rtSunLastV[7]);
            fr->text += tl;
            // ... and what the rays traced: the triangles of the last pass (rows of 4096 float4 vertices, world - E, w = flag:
            // 1 one-sided, 2 cards, 3 skinned, 1.25 terrain) and the half-res normals (octahedral shading xy, geometric zw)
            if (g_rtSunSnapTex[2] != NULL && g_rtSunSnapTex[3] != NULL)
            {
                const UINT tg = snap_copy_tex(ctx, fr, g_rtSunSnapTex[2], 1);
                const UINT tn = snap_copy_tex(ctx, fr, g_rtSunSnapTex[3], 1);
                D3D11_TEXTURE2D_DESC dg = {};
                D3D11_TEXTURE2D_DESC dn = {};
                g_rtSunSnapTex[2]->GetDesc(&dg);
                g_rtSunSnapTex[3]->GetDesc(&dn);
                _snprintf_s(tl, sizeof(tl), _TRUNCATE,
                    "RTGEOM tex_%u.bin %u %u tris %ld E %.4f %.4f %.4f %.0f | normals tex_%u.bin %u %u\n", tg, dg.Width, dg.Height,
                    (long)g_rtSnapTris, (double)g_rtSnapE[0], (double)g_rtSnapE[1], (double)g_rtSnapE[2], (double)g_rtSnapE[3], tn,
                    dn.Width, dn.Height);
                fr->text += tl;
            }
        }
        // ADR-0056 T1: the terrain sun visibility tops in use (mgsvcs_sunvis.h): levels stacked, 512 x 1536 (top, width)
        {
            char sl[600];
            ID3D11Texture2D* svt = sunvis_snap_prepare(ctx, sl, sizeof(sl));
            if (svt != NULL)
            {
                const UINT sid = snap_copy_tex(ctx, fr, svt, 1);
                if (sid != 0)
                {
                    char tl[64];
                    _snprintf_s(tl, sizeof(tl), _TRUNCATE, "SUNVISTEX tex_%u.bin 512 1536 R32G32_FLOAT\n", sid);
                    fr->text += tl;
                    fr->text += sl;
                    fr->text += "\n";
                }
            }
        }
        // ADR-0056 S1: the cached far sun map's state as the sun pass uses it (mgsvcs_rt_s1.h), one line
        {
            char s1l[700];
            rt_s1_snap_line(s1l, sizeof(s1l));
            fr->text += s1l;
            fr->text += "\n";
            int s1slot = -1;
            ID3D11Texture2D* s1t = rt_s1_snap_prepare(ctx, &s1slot);
            if (s1t != NULL)
            {
                const UINT sid = snap_copy_tex(ctx, fr, s1t, 1);
                if (sid != 0)
                {
                    char tl[96];
                    _snprintf_s(tl, sizeof(tl), _TRUNCATE, "S1TEX tex_%u.bin 512 2048 R32G32B32A32_UINT level 0 slot %d\n", sid, s1slot);
                    fr->text += tl;
                }
            }
        }
        g_snapFrame = NULL;
        ReleaseSRWLockExclusive(&g_snapLock);
        g_snapPending = fr;   // read back after a later ExecuteCommandList on the immediate context
        g_snapFinalDir = std::string("mgsvcs_snapshots\\") + g_snapStamp + "_" + fr->mode;
        InterlockedExchange(&g_snapFinalWant, 1);   // and this frame's final screen image (snap_after_blit)
        g_snapPendingWait = 2;   // ready two combines later (Fox may record the next frame before submitting this one)
        log_core("mgsvcs_core: snapshot frame recorded");
    }
    else if (g_snapPending != NULL && g_snapPendingWait > 0)
    {
        // Fox records the combine on a deferred context (log 2026-10-11): one frame later the recorded frame's command lists
        // have certainly been submitted, so the readback is allowed at the next ExecuteCommandList on the immediate context
        // (snap_after_execute)
        if (--g_snapPendingWait == 0)
        {
            InterlockedExchange(&g_snapReady, 1);
        }
    }
    if (g_snapPhase < 0)
    {
        if (InterlockedExchange(&g_snapRequest, 0) == 0)
        {
            return;
        }
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        int ok = dev != NULL && snap_ensure(dev);
        if (dev != NULL)
        {
            dev->Release();
        }
        if (!ok)
        {
            log_core("mgsvcs_core: snapshot failed (stream-output buffer)");
            return;
        }
        SYSTEMTIME t;
        GetLocalTime(&t);
        char stamp[32];
        sprintf_s(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        g_snapStamp = stamp;
        g_snapSavedModel = g_lightModel;
        g_snapSavedAllOff = g_menuAllOff;
        g_snapPhase = 0;
        g_snapWait = g_snapFrames;
        InterlockedExchange(&g_snapBusy, 1);
        snap_set_mode(0);
        log_core("mgsvcs_core: snapshot started (Fox, ours)");
        return;
    }
    if (g_snapArmNext)
    {
        // this frame was armed at the previous combine and is now recorded: next mode, or done
        g_snapArmNext = 0;
        // ADR-0044 B3: Fox, then ours (the Legacy pass is gone with the Unified / Legacy switch)
        g_snapPhase = g_snapPhase == 0 ? 2 : 3;
        if (g_snapPhase > 2)
        {
            g_snapPhase = -1;   // the last frame is still read back by the pending path above
            menu_set_all_off(g_snapSavedAllOff);
            g_lightModel = g_snapSavedModel;
            InterlockedExchange(&g_snapBusy, 0);
            log_core("mgsvcs_core: snapshot sequence done");
            return;
        }
        g_snapWait = g_snapFrames;
        g_snapHold = 0;
        snap_set_mode(g_snapPhase);
        return;
    }
    if (--g_snapWait > 0 || g_snapPending != NULL)
    {
        return;
    }
    // ADR-0054: the ours frame waits for the ground relief rebuilt after the Fox frame (at most 300 frames)
    if (g_snapPhase == 2 && ground_relief_settling() && ++g_snapHold < 300)
    {
        return;
    }
    if (g_snapPhase == 2 && g_snapHold > 0)
    {
        char line[120];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: snapshot ours frame waited %d frames for the ground relief%s",
            g_snapHold, g_snapHold >= 300 ? " (gave up: relief not live)" : "");
        log_core(line);
        g_snapHold = 0;
    }
    // arm the next frame: everything from its sky pass to its combine is recorded
    SnapFrame* fr = new SnapFrame();
    fr->mode = g_snapPhase == 0 ? "fox" : (g_snapPhase == 1 ? "legacy" : "ours");
    fr->nextId = 0;
    fr->nextEid = 0;
    fr->combineDone = 0;
    fr->stage = 0;
    InterlockedExchange(&g_snapSoUsed, 0);
    AcquireSRWLockExclusive(&g_snapLock);
    g_snapFrame = fr;
    ReleaseSRWLockExclusive(&g_snapLock);
    g_snapArmNext = 1;
}

// After Fox's ExecuteCommandList on the immediate context: read the pending frame back (Map waits for the GPU).
// The final screen image of each recorded frame (human 2026-10-14: a snapshot should show what was on screen; the sky, clouds and
// water are drawn after the combine, so the light buffers alone miss them). At that frame's final blit (Fox's copy to the screen,
// before our overlays and the menu) the image is copied to a staging texture; on the immediate context, a moment later, it is read
// back and written as final.bmp into the snapshot's folder.
static std::string g_snapFinalPendingDir;
static ID3D11Texture2D* g_snapFinalStaging = NULL;
static D3D11_TEXTURE2D_DESC g_snapFinalDesc = {};
static DWORD g_snapFinalTick = 0;
static volatile LONG g_snapFinalPending = 0;

struct SnapBmpJob
{
    std::string path;
    UINT w;
    UINT h;
    std::vector<unsigned char> bgr;   // bottom-up rows, 4-byte aligned
};

static DWORD WINAPI snap_bmp_thread(LPVOID p)
{
    SnapBmpJob* job = static_cast<SnapBmpJob*>(p);
    const UINT row = (job->w * 3 + 3) & ~3u;
    unsigned char hdr[54] = { 'B', 'M' };
    const UINT size = 54 + row * job->h;
    memcpy(hdr + 2, &size, 4);
    const UINT off = 54, dib = 40, planes = 1, bpp = 24;
    memcpy(hdr + 10, &off, 4);
    memcpy(hdr + 14, &dib, 4);
    memcpy(hdr + 18, &job->w, 4);
    memcpy(hdr + 22, &job->h, 4);
    memcpy(hdr + 26, &planes, 2);
    memcpy(hdr + 28, &bpp, 2);
    const size_t slash = job->path.find_last_of('\\');
    if (slash != std::string::npos)
    {
        CreateDirectoryA(job->path.substr(0, slash).c_str(), NULL);
    }
    FILE* f = NULL;
    if (fopen_s(&f, job->path.c_str(), "wb") == 0 && f != NULL)
    {
        const size_t a = fwrite(hdr, 1, sizeof(hdr), f);
        const size_t b = fwrite(job->bgr.data(), 1, job->bgr.size(), f);
        const int closed = fclose(f);
        const int whole = a == sizeof(hdr) && b == job->bgr.size() && closed == 0;
        char line[300];
        _snprintf_s(line, sizeof(line), _TRUNCATE, whole ? "mgsvcs_core: snapshot screen image written %s" :
            "mgsvcs_core: snapshot screen image INCOMPLETE %s (the drive is probably full)", job->path.c_str());
        log_core(line);
    }
    delete job;
    return 0;
}

// At Fox's final blit (Draw hook): copy the screen for a snapshot frame that asked for it.
static void snap_after_blit(ID3D11DeviceContext* ctx)
{
    if (g_snapFinalWant == 0 || g_snapFinalPending)
    {
        return;
    }
    ID3D11RenderTargetView* rtv = NULL;
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return;
    }
    ID3D11Resource* res = NULL;
    rtv->GetResource(&res);
    rtv->Release();
    ID3D11Texture2D* tex = NULL;
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        D3D11_TEXTURE2D_DESC d = {};
        tex->GetDesc(&d);
        if (d.SampleDesc.Count == 1 && (g_snapFinalStaging == NULL || d.Width != g_snapFinalDesc.Width ||
            d.Height != g_snapFinalDesc.Height || d.Format != g_snapFinalDesc.Format))
        {
            gi_release((IUnknown**)&g_snapFinalStaging);
            D3D11_TEXTURE2D_DESC sd = d;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.MiscFlags = 0;
            sd.MipLevels = 1;
            sd.ArraySize = 1;
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev == NULL || FAILED(dev->CreateTexture2D(&sd, NULL, &g_snapFinalStaging)))
            {
                g_snapFinalStaging = NULL;
            }
            gi_release((IUnknown**)&dev);
            g_snapFinalDesc = d;
        }
        if (g_snapFinalStaging != NULL)
        {
            ctx->CopySubresourceRegion(g_snapFinalStaging, 0, 0, 0, 0, tex, 0, NULL);
            g_snapFinalPendingDir = g_snapFinalDir;
            g_snapFinalTick = GetTickCount();
            InterlockedExchange(&g_snapFinalPending, 1);
            InterlockedExchange(&g_snapFinalWant, 0);
        }
        tex->Release();
    }
    gi_release((IUnknown**)&res);
}

// Immediate context, after an ExecuteCommandList: read the copied screen back (a moment later, without waiting) and write it.
static void snap_final_readback(ID3D11DeviceContext* ctx)
{
    if (!g_snapFinalPending || g_snapFinalStaging == NULL || GetTickCount() - g_snapFinalTick < 150)
    {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    HRESULT hr = ctx->Map(g_snapFinalStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        return;
    }
    InterlockedExchange(&g_snapFinalPending, 0);
    if (FAILED(hr))
    {
        return;
    }
    const UINT w = g_snapFinalDesc.Width, h = g_snapFinalDesc.Height;
    const DXGI_FORMAT f = g_snapFinalDesc.Format;
    const int bgra = f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM ||
        f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_TYPELESS;
    const int rgba = f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS;
    const int r10 = f == DXGI_FORMAT_R10G10B10A2_UNORM || f == DXGI_FORMAT_R10G10B10A2_TYPELESS;
    if (!(bgra || rgba || r10))
    {
        ctx->Unmap(g_snapFinalStaging, 0);
        log_core("mgsvcs_core: snapshot screen image skipped (screen format not 8-bit / 10-bit RGBA)");
        return;
    }
    SnapBmpJob* job = new SnapBmpJob();
    job->path = g_snapFinalPendingDir + "\\final.bmp";
    job->w = w;
    job->h = h;
    const UINT row = (w * 3 + 3) & ~3u;
    job->bgr.assign((size_t)row * h, 0);
    for (UINT y = 0; y < h; ++y)
    {
        const unsigned char* src = static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * y;
        unsigned char* dst = job->bgr.data() + (size_t)row * (h - 1 - y);
        for (UINT x = 0; x < w; ++x)
        {
            unsigned char r, g, b;
            if (r10)
            {
                UINT v;
                memcpy(&v, src + x * 4, 4);
                r = (unsigned char)((v & 1023u) >> 2);
                g = (unsigned char)(((v >> 10) & 1023u) >> 2);
                b = (unsigned char)(((v >> 20) & 1023u) >> 2);
            }
            else if (bgra)
            {
                b = src[x * 4];
                g = src[x * 4 + 1];
                r = src[x * 4 + 2];
            }
            else
            {
                r = src[x * 4];
                g = src[x * 4 + 1];
                b = src[x * 4 + 2];
            }
            dst[x * 3] = b;
            dst[x * 3 + 1] = g;
            dst[x * 3 + 2] = r;
        }
    }
    ctx->Unmap(g_snapFinalStaging, 0);
    HANDLE th = CreateThread(NULL, 0, snap_bmp_thread, job, 0, NULL);
    if (th != NULL)
    {
        CloseHandle(th);
    }
    else
    {
        delete job;
    }
}

static void snap_after_execute(ID3D11DeviceContext* ctx)
{
    if (ctx != NULL && ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        snap_final_readback(ctx);
    }
    if (!g_snapReady || ctx == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (InterlockedExchange(&g_snapReady, 0) == 0)
    {
        return;
    }
    SnapFrame* done = g_snapPending;
    g_snapPending = NULL;
    if (done != NULL)
    {
        snap_finish(ctx, done);
    }
}

// Room for one snapshot pair (ours + the game's: ~0.5 GB, up to ~0.6 GB) on the game folder's drive, with a margin. 2026-10-20:
// three snapshots were cut short by a full drive while the log said "written". Logs the reason when there is not.
static int snap_disk_ok(const char* why)
{
    ULARGE_INTEGER freeBytes = {};
    if (!GetDiskFreeSpaceExA(NULL, &freeBytes, NULL, NULL))
    {
        return 1;   // unknown: try (the writer logs short files)
    }
    const double gb = (double)freeBytes.QuadPart / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.5)
    {
        return 1;
    }
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: snapshot NOT taken (%s): only %.2f GB free on the game drive (needs "
        "1.5 GB; old snapshots in mgsvcs_snapshots take ~0.5 GB a pair)", why, gb);
    log_core(line);
    return 0;
}

// Feature thread: hotkey and the automatic timer.
static void snap_tick(void)
{
    static int prev = 0;
    static DWORD lastAuto = 0;
    if (g_snapHotkey != 0)
    {
        int down = (GetAsyncKeyState(g_snapHotkey) & 0x8000) != 0;
        if (down && !prev && !g_snapBusy)
        {
            if (snap_disk_ok("hotkey"))
            {
                InterlockedExchange(&g_snapRequest, 1);
                MessageBeep(MB_ICONASTERISK);
                log_core("mgsvcs_core: snapshot requested (hotkey)");
            }
            else
            {
                MessageBeep(MB_ICONHAND);   // a different sound: nothing was taken
            }
        }
        prev = down;
    }
    if (g_snapAutoMin > 0 && !g_snapBusy)
    {
        DWORD now = GetTickCount();
        if (lastAuto == 0)
        {
            lastAuto = now;
        }
        else if (now - lastAuto >= (DWORD)g_snapAutoMin * 60000u)
        {
            lastAuto = now;
            if (snap_disk_ok("auto"))
            {
                InterlockedExchange(&g_snapRequest, 1);
                log_core("mgsvcs_core: snapshot requested (auto)");
            }
        }
    }
}
