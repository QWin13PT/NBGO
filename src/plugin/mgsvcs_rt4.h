// Ray-traced lighting v4 (ADR-0069, amendment 1): the adapter between our D3D11 hooks and the vendored Phantom FX
// ray-tracing core (src/plugin/pfx, through src/plugin/pfx_shim/pfx_bridge.hpp; built into build/pfx/pfx_core.lib).
//
// Their core reads Fox's own scene from memory (every loaded model, the object brush, the terrain, the characters, the
// textures), traces it on a D3D12 device beside the game's, and gives back the sun's ray-traced shadow at the render size.
// Our hooks feed it what their ReShade add-on fed it: shader creation, vertex shader binds, constant buffer Map / Unmap,
// draws (with Fox's pixel shader, even where we bind a replacement), FinishCommandList, ExecuteCommandList, and one
// present() a frame (after the list that holds the final blit has run).
//
// Step L1b + L2a (this file): the scene + the sun's rays + their shadow DEBUG VIEW over the image (blockers coloured:
// lavender models / characters, yellow cut-outs, brown terrain, clear where the sun reaches). Nothing in the game's lighting
// reads it yet. [rt_world] rt4 = 1 (restart). Off = none of this runs and no hook is added. Offline play only (rule 3b).
#pragma once
#include "pfx_shim/pfx_bridge.hpp"

static void at_tick(ID3D11DeviceContext* ctx, int in3d);   // mgsvcs_autotest.h (included after this file)
static void at_after_blit(ID3D11DeviceContext* ctx);

static volatile LONG g_rt4Attached = 0;
static volatile int g_rt4Feed = 1;   // diagnosis (am. 9): 0 = our hooks stop feeding the core (autotest variants nofeed / bare)
static volatile LONG g_rt4Failed = 0;
static ID3D11VertexShader* g_rt4OverlayVs = NULL;
static ID3D11PixelShader* g_rt4OverlayPs = NULL;
static ID3D11BlendState* g_rt4OverlayBlend = NULL;
static ID3D11RasterizerState* g_rt4OverlayRs = NULL;
static ID3D11DepthStencilState* g_rt4OverlayDss = NULL;
static int g_rt4OverlayTried = 0;
// The deferred contexts that recorded the final blit since their last FinishCommandList, and the lists that hold it.
static SRWLOCK g_rt4EndLock = SRWLOCK_INIT;
static ID3D11DeviceContext* g_rt4BlitCtx[16];
static ID3D11CommandList* g_rt4EndList[16];
static volatile DWORD g_rt4LogTick = 0;
static volatile LONG g_rt4Frames = 0;
static volatile LONG g_rt4Overlays = 0;
static volatile LONG g_rt4GiApplied = 0;    // combines given the traced light since the last status line
static volatile LONG g_rt4GiSkipped = 0;
static volatile LONG g_rt4LampDraws = 0;    // am. 15: lamp draws their ray-traced lights took since the last status line    // combines that wanted it but had none (not traced yet, sizes differ)
static void rt4_gi_exclusive(void);   // L4, below
static void rt4_pfx_look(void);       // am. 14, below
static int at_busy(void);             // mgsvcs_autotest.h: a test run is setting the switches

// L2b: the sun pass's input (sun_light_ps.hlsl b7 / t20), bound round our sun draws by sun_bind
static ID3D11Buffer* g_rt4SunCb[3] = { NULL, NULL, NULL };   // modes 0 (off), 1 (the rays), 2 (the darker of maps and rays)
static __declspec(thread) ID3D11Buffer* t_rt4OldB7 = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rt4OldT20 = NULL;
static __declspec(thread) int t_rt4SunBound = 0;
static volatile LONG g_rt4SunWith = 0;      // sun draws given the ray shadow since the last status line
static volatile LONG g_rt4SunWithout = 0;   // sun draws that wanted it but had none yet (the game's shadows then)

// The developer tools' status line: why it is not running, or "running".
static void rt4_menu_status(char* out, size_t size)
{
    if (!g_rt4On)
    {
        strcpy_s(out, size, "off ([rt_world] rt4 = 0; turn on below, then restart)");
        return;
    }
    char why[200];
    pfxb::problem(why, sizeof(why));
    _snprintf_s(out, size, _TRUNCATE, "%s%s", why[0] != 0 ? "" : "running", why);
}

static void rt4_log_sink(const char* line)
{
    log_core(line);
}

// am. 16: Phantom FX's frame rate and draw distance hooks (MinHook; exe 1.0.15.4, bytes checked), independent of the ray
// tracing. At start-up, only when one of them is on, so the game is untouched otherwise.
static void pfx_up_options(void)
{
    pfxb::UpOptions o = {};
    o.mode = g_menuAllOff ? 0 : g_upMode;   // am. 19: End = the game as it is: their upscaler / DLAA off too
    o.fsr = g_upFsr;
    o.preset = g_upPreset;
    o.sharpness = g_upSharpness;
    o.customScale = g_upScale;
    o.mipBiasOffset = g_upMipBias;
    pfxb::up_options(o);
}

// The context's own PSSetShader, past our hook (the bridge binds Fox's pixel shader for their code to know a pass by).
static void STDMETHODCALLTYPE pfx_raw_ps_set(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader, ID3D11ClassInstance* const* instances,
    UINT count)
{
    if (g_origPSSet != NULL)
    {
        g_origPSSet(ctx, shader, instances, count);
    }
    else
    {
        ctx->PSSetShader(shader, instances, count);
    }
}

// am. 16 step 3: the bridge gets their atmosphere's switches (live; armed at start-up only)
static void pfx_atmo_options(void)
{
    if (g_pfxFogArmed)
    {
        pfxb::atmo_options(g_pfxFog && !g_menuAllOff, g_pfxFogLook, g_pfxFogHaze);   // am. 19: End turns their fog and sky off
    }
}

static void pfx_atmo_problem(char* out, size_t size)
{
    pfxb::atmo_problem(out, size);
}

static int pfx_atmo_creating(UINT* width, UINT* height, DXGI_FORMAT format, int renderTarget)
{
    return pfxb::atmo_creating(width, height, format, renderTarget);
}

static void pfx_atmo_created(ID3D11Texture2D* texture)
{
    pfxb::atmo_created(texture);
}

// Once a frame: our own fog steps aside while theirs is on (one fog at a time), and comes back after.
static void pfx_atmo_frame(void)
{
    static int s_on = 0, s_fog = 0, s_allOff = 0;
    static float s_haze = -1.0f;
    if (s_haze != g_pfxFogHaze)
    {
        s_haze = g_pfxFogHaze;   // am. 19: Atmosphere > Advanced > Haze moves it live
        pfx_atmo_options();
    }
    if (s_allOff != g_menuAllOff)
    {
        // am. 19 (human: "the 'end' key is not working properly"): End only reached our switches; their fog, physical sky and
        // upscaler hear of it here, once a frame
        s_allOff = g_menuAllOff;
        pfx_atmo_options();
        if (g_upOn)
        {
            pfx_up_options();
        }
    }
    const int on = g_pfxFogArmed && g_pfxFog && !g_menuAllOff;
    if (on && !s_on)
    {
        s_fog = g_atmoFogOn;
        if (g_atmoFogOn)
        {
            log_core("mgsvcs_core: pfx: their volumetric fog on: our fog steps aside (setting kept)");
        }
    }
    if (on)
    {
        g_atmoFogOn = 0;
    }
    else if (s_on)
    {
        g_atmoFogOn = s_fog;
    }
    s_on = on;
}

static void pfx_extras_start(void)
{
    pfxb::set_raw_ps_set(pfx_raw_ps_set);
    if (g_pfxFog)
    {
        // before our device hooks go in: the game's fog texture is made larger when the game creates it
        pfxb::set_log(rt4_log_sink);
        log_core(pfxb::atmo_start(g_pfxFog, g_pfxFogLook, g_pfxFogHaze));
        g_pfxFogArmed = 1;
    }
    if (g_upMode != 0)
    {
        // am. 16 step 2: their upscaler. Its data folder <game>\mgsvcs_pfx holds nvngx_dlss.dll, AMD's FSR DLLs and their
        // PhantomFX.ini (written by their code; our INI is what applies). Our DLAA stays off this session: both take the FXAA
        // slot and start NVIDIA's NGX on the device.
        wchar_t exe[MAX_PATH] = L"";
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t* slash = wcsrchr(exe, L'\\');
        if (slash != NULL)
        {
            slash[1] = 0;
        }
        std::wstring dir = std::wstring(exe) + L"mgsvcs_pfx";
        pfxb::set_log(rt4_log_sink);
        if (g_dlaaEnable)
        {
            g_dlaaEnable = 0;
            log_core("mgsvcs_core: pfx: our DLAA is off this session: Phantom FX's upscaler takes the FXAA slot ([phantom_fx] upscale_mode)");
        }
        pfxb::UpOptions o = {};
        o.mode = g_upMode;
        o.fsr = g_upFsr;
        o.preset = g_upPreset;
        o.sharpness = g_upSharpness;
        o.customScale = g_upScale;
        o.mipBiasOffset = g_upMipBias;
        log_core(pfxb::up_start(dir.c_str(), o));
        g_upOn = 1;
    }
    if (!g_pfxFps && !g_pfxDrawDist)
    {
        return;
    }
    pfxb::set_log(rt4_log_sink);
    log_core(pfxb::hook_frame_rate());
    log_core(pfxb::hook_draw_distance());
    g_pfxHooked = 1;
    pfxb::set_fps_unlocked(g_pfxFps);
    pfxb::set_draw_distance(g_pfxDrawDist);
}

static void pfx_set_fps(int on)
{
    pfxb::set_fps_unlocked(on);
}

static void pfx_set_draw_distance(int mode)
{
    pfxb::set_draw_distance(mode);
}

static void pfx_draw_distance_problem(char* out, size_t size)
{
    pfxb::draw_distance_problem(out, size);
}

static void pfx_up_status(char* out, size_t size)
{
    pfxb::up_status(out, size);
}

static void rt4_configure(void)
{
    if (!g_rt4On)
    {
        return;   // the autotest also runs with the ray tracing off (rt4 = 0)
    }
    pfxb::Options o = {};
    o.shadows = g_rt4Shadows && !g_menuAllOff;   // am. 19: End stops their ray-traced sun shadows too
    o.light = g_rt4Gi;   // L4: their light (NRD-denoised); applied at the combine by rt4_gi_resolve
    o.withShadowMap = 1;
    o.sunSize = g_rt4SunSize;
    o.lightPixelRays = g_rt4GiRays;
    o.debugShadows = g_rt4Debug;
    o.shadowStarts = 0;
    o.localLights = g_rt4Lights;   // am. 15 (L3): their ray-traced lamps and flashlights
    o.flashlightBrightness = 1.0f;
    pfxb::configure(o);
}

// At plugin start (before the game loads a level): MinHook and the engine scene's hooks.
static void rt4_start(void)
{
    if (!g_rt4On)
    {
        return;
    }
    pfxb::set_log(rt4_log_sink);
    log_core(pfxb::hook_scene());
    if (g_rt4SmoothSun)
    {
        log_core(pfxb::smooth_sun());   // am. 15: their patch, once (restart to undo)
    }
    rt4_configure();
    log_core("mgsvcs_core: rt4: ray-traced lighting v4 on (ADR-0069 L1b + L2a: scene + sun rays + shadow debug view, nothing lit yet)");
}

// am. 16 step 2: the bridge is fed while the ray tracing runs (rt4 = 1, feed on) or their upscaler runs (g_upOn)
static int pfx_fed(void)
{
    return (g_rt4On && g_rt4Feed) || g_upOn;
}

static void rt4_vs_created(const void* code, SIZE_T length, ID3D11VertexShader* vs)
{
    if ((g_rt4On || g_upOn) && vs != NULL)
    {
        pfxb::vertex_shader_created(code, (size_t)length, vs);
    }
}

static void rt4_ps_created(const void* code, SIZE_T length, ID3D11PixelShader* ps)
{
    if ((g_rt4On || g_upOn || g_pfxFogArmed) && ps != NULL)
    {
        pfxb::pixel_shader_created(code, (size_t)length, ps);
    }
}

static void rt4_vs_bound(ID3D11DeviceContext* ctx, ID3D11VertexShader* vs)
{
    if (pfx_fed())
    {
        pfxb::vertex_shader_bound(ctx, vs);
    }
}

static void rt4_map(ID3D11Resource* res, D3D11_MAP type, void* data)
{
    if (pfx_fed() && data != NULL && type != D3D11_MAP_READ)
    {
        pfxb::buffer_mapped(res, data);
    }
}

static void rt4_unmap(ID3D11Resource* res)
{
    if (pfx_fed())
    {
        pfxb::buffer_unmapped(res);
    }
}

static void rt4_gi_upscale(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT first, UINT firstInstance, int instanced);
static void rt4_gi_resolve(ID3D11DeviceContext* ctx);

// Returns 1 when their ray-traced lamps drew this lamp draw themselves (am. 15): the hook must not draw it.
static int rt4_draw(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT first, UINT firstInstance, INT vertexOffset, int indexed)
{
    if (!(g_rt4On && !g_rt4Failed && g_rt4Feed) && !g_upOn && !g_pfxFogArmed)
    {
        return 0;
    }
    IUnknown* foxPs = t_lastPsCtx == ctx ? (IUnknown*)t_lastPs : NULL;
    const int role = pfxb::draw(ctx, foxPs, count, instances, first, firstInstance, vertexOffset, indexed);
    if (role == pfxb::kTaken)
    {
        InterlockedIncrement(&g_rt4LampDraws);
        return 1;
    }
    if (role == pfxb::kTakenOther)
    {
        return 1;   // their upscaler or atmosphere made it
    }
    // L4 GI (non-indexed fullscreen passes): Draw is (count, first); DrawInstanced passes instances != 1 or a first instance
    if (g_rt4Gi && role == pfxb::kRoleUpscale)
    {
        rt4_gi_upscale(ctx, count, instances, first, firstInstance, instances != 1 || firstInstance != 0 ? 1 : 0);
    }
    else if (g_rt4Gi && role == pfxb::kRoleResolve)
    {
        rt4_gi_resolve(ctx);
    }
    return 0;
}

static void rt4_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if ((!g_rt4On && !g_atEnable && !g_upOn && !g_pfxFogArmed) || list == NULL)
    {
        return;
    }
    if (pfx_fed())
    {
        pfxb::recorded(list, ctx);
    }
    AcquireSRWLockExclusive(&g_rt4EndLock);
    for (int i = 0; i < 16; ++i)
    {
        if (g_rt4BlitCtx[i] == ctx)
        {
            g_rt4BlitCtx[i] = NULL;
            for (int k = 0; k < 16; ++k)
            {
                if (g_rt4EndList[k] == NULL)
                {
                    g_rt4EndList[k] = list;   // identity only
                    break;
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&g_rt4EndLock);
}

static void rt4_frame_end(ID3D11DeviceContext* ctx)
{
    pfx_atmo_frame();   // am. 16 step 3
    if (!g_rt4On)
    {
        at_tick(ctx, 1);   // the autotest without the ray tracing: 3D play = the mission script ticks (at_tick checks)
        if (g_upOn || g_pfxFogArmed)
        {
            pfxb::present();   // their upscaler's status / their atmosphere's settings, without the ray tracing
        }
        return;
    }
    {
        // End (and the autotest) change the switches without telling the core: tell it when they changed
        static int s_gi = -1, s_dbg = -1, s_rays = -1, s_giRays = -1, s_lights = -1, s_off = -1;
        if (s_gi != g_rt4Gi || s_dbg != g_rt4Debug || s_rays != g_rt4Shadows || s_giRays != g_rt4GiRays || s_lights != g_rt4Lights ||
            s_off != g_menuAllOff)
        {
            s_off = g_menuAllOff;
            s_lights = g_rt4Lights;
            s_giRays = g_rt4GiRays;
            s_gi = g_rt4Gi;
            s_dbg = g_rt4Debug;
            s_rays = g_rt4Shadows;
            rt4_configure();
        }
    }
    pfxb::present();
    rt4_pfx_look();
    rt4_gi_exclusive();
    {
        // am. 15: their ray-traced lamps redraw the game's lights with its own lamp shaders, which our lamp shadows (ADR-0061
        // Bend lamps, g_llsLive) would swap for ours: ours step aside while theirs are on, and come back after
        static int s_on = 0, s_lls = 0;
        const int on = g_rt4Lights && !g_menuAllOff;
        if (on && !s_on)
        {
            s_lls = g_llsLive;
        }
        if (on)
        {
            g_llsLive = 0;
        }
        else if (s_on && !g_menuAllOff)
        {
            g_llsLive = s_lls;
        }
        s_on = on;
    }
    {
        char why[160];
        pfxb::problem(why, sizeof(why));
        at_tick(ctx, why[0] == 0);   // ADR-0069 am. 4: the automatic test run ("" = the ray tracing traced a 3D view)
    }
    const LONG frames = InterlockedIncrement(&g_rt4Frames);
    const DWORD now = GetTickCount();
    if (now - g_rt4LogTick < 5000u)
    {
        return;
    }
    g_rt4LogTick = now;
    unsigned notes[6];
    char status[1200];
    char problem[300];
    char line[1700];
    pfxb::take_note_counts(notes);
    pfxb::status(status, sizeof(status));
    pfxb::problem(problem, sizeof(problem));
    for (char* c = status; *c != 0; ++c)
    {
        if (*c == '\n')
        {
            *c = ' ';   // one log line
        }
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "mgsvcs_core: rt4: %ld frames, %ld overlays; GI %d: %ld combines lit by the traced light, %ld without; sun pass (mode %d):"
        " %ld draws lit by the rays, %ld without (none traced yet);"
        " Fox passes noted: sky light %u, upscale %u, sun %u, sun in map range %u, sky specular %u, resolve %u; %s%s%s",
        (long)InterlockedExchange(&g_rt4Frames, 0), (long)InterlockedExchange(&g_rt4Overlays, 0), g_rt4Gi,
        (long)InterlockedExchange(&g_rt4GiApplied, 0), (long)InterlockedExchange(&g_rt4GiSkipped, 0), g_rt4SunApply,
        (long)InterlockedExchange(&g_rt4SunWith, 0), (long)InterlockedExchange(&g_rt4SunWithout, 0), notes[0], notes[1], notes[2],
        notes[3], notes[4], notes[5], status, problem[0] != 0 ? "; problem: " : "", problem);
    log_core(line);
    if (g_rt4Lights)
    {
        // am. 15: their ray-traced lamps (their own counts are in their diagnostic log, off in our build)
        char lp[300];
        pfxb::lights_problem(lp, sizeof(lp));
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: rt4: ray-traced lamps: %ld lamp draws taken in 5 s%s%s",
            (long)InterlockedExchange(&g_rt4LampDraws, 0), lp[0] != 0 ? "; waiting: " : "", lp);
        log_core(line);
    }
    (void)frames;
    if (g_rt4Debug)
    {
        char probe[900];
        pfxb::probe(probe, sizeof(probe));
        if (probe[0] != 0)
        {
            for (char* c = probe; *c != 0; ++c)
            {
                if (*c == '\n')
                {
                    *c = ' ';
                }
            }
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: rt4: shadow probe (screen centre): %s", probe);
            log_core(line);
        }
    }
}

static void rt4_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if (!g_rt4On && !g_upOn && !g_atEnable && !g_pfxFogArmed)
    {
        return;
    }
    if (ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        // am. 17: the game runs lists inside other lists; what one recorded belongs to the context it runs in
        if (list != NULL && pfx_fed())
        {
            pfxb::nested(ctx, list);
        }
        AcquireSRWLockExclusive(&g_rt4EndLock);
        for (int k = 0; k < 16 && list != NULL; ++k)
        {
            if (g_rt4EndList[k] == list)
            {
                g_rt4EndList[k] = NULL;   // the final blit's list runs in this context: its next list ends the frame
                int known = 0;
                for (int i = 0; i < 16; ++i)
                {
                    known |= g_rt4BlitCtx[i] == ctx;
                }
                for (int i = 0; i < 16 && !known; ++i)
                {
                    if (g_rt4BlitCtx[i] == NULL)
                    {
                        g_rt4BlitCtx[i] = ctx;
                        break;
                    }
                }
            }
        }
        ReleaseSRWLockExclusive(&g_rt4EndLock);
        return;
    }
    if (!g_rt4On && !g_upOn && !g_pfxFogArmed)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_rt4Attached, 1, 0) == 0)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            if (g_upOn)
            {
                pfxb::up_attach(dev, ctx);   // am. 16 step 2: their upscaler first, as their glue attaches it
                log_core("mgsvcs_core: pfx: upscaler attached to the game's device");
            }
            if (g_pfxFogArmed)
            {
                pfxb::atmo_attach(dev, ctx);   // am. 16 step 3: their glue attaches the atmosphere after the GI and lamps; it
                                               // only takes the device
                log_core("mgsvcs_core: pfx: volumetric fog attached to the game's device");
            }
            if (g_rt4On)
            {
                pfxb::attach(dev, ctx);
                log_core("mgsvcs_core: rt4: attached to the game's device");
            }
            dev->Release();
        }
    }
    if (pfx_fed())
    {
        pfxb::executing(ctx, list);
    }
}

static void rt4_after_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list)
{
    if ((!g_rt4On && !g_atEnable && !g_upOn && !g_pfxFogArmed) || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        return;
    }
    if (g_upOn)
    {
        pfxb::after_executing(ctx, list);   // am. 16 step 2: the list holding GammaControl ends the upscaler's frame
    }
    int end = 0;
    AcquireSRWLockExclusive(&g_rt4EndLock);
    for (int k = 0; k < 16; ++k)
    {
        if (g_rt4EndList[k] == list && list != NULL)
        {
            g_rt4EndList[k] = NULL;
            end = 1;
        }
    }
    ReleaseSRWLockExclusive(&g_rt4EndLock);
    if (end)
    {
        rt4_frame_end(ctx);
    }
}

static int rt4_overlay_ready(ID3D11DeviceContext* ctx)
{
    if (g_rt4OverlayTried)
    {
        return g_rt4OverlayPs != NULL;
    }
    g_rt4OverlayTried = 1;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    g_rt4OverlayVs = (ID3D11VertexShader*)rt_compile11(dev, "rt4_overlay.hlsl", "vs_5_0", "RT4_VS");
    g_rt4OverlayPs = (ID3D11PixelShader*)rt_compile11(dev, "rt4_overlay.hlsl", "ps_5_0", NULL);
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dev->CreateBlendState(&bd, &g_rt4OverlayBlend);
    dev->CreateRasterizerState(&rd, &g_rt4OverlayRs);
    dev->CreateDepthStencilState(&dd, &g_rt4OverlayDss);
    dev->Release();
    const int ok = g_rt4OverlayVs != NULL && g_rt4OverlayPs != NULL && g_rt4OverlayBlend != NULL && g_rt4OverlayRs != NULL &&
        g_rt4OverlayDss != NULL;
    log_core(ok ? "mgsvcs_core: rt4: shadow debug overlay ready" : "mgsvcs_core: rt4: shadow debug overlay FAILED to compile (rt4_overlay.hlsl)");
    if (!ok)
    {
        gi_release((IUnknown**)&g_rt4OverlayPs);
    }
    return ok;
}

// Their shadow debug view (render size, RGBA8, blended by its alpha) over the image, right after Fox's final blit.
static void rt4_draw_overlay(ID3D11DeviceContext* ctx)
{
    UINT w = 0;
    UINT h = 0;
    if (!menu_target_size(ctx, &w, &h) || !rt4_overlay_ready(ctx))
    {
        return;
    }
    ID3D11ShaderResourceView* view = pfxb::shadow_debug(w, h);
    if (view == NULL)
    {
        return;
    }
    ID3D11VertexShader* oldVs = NULL;
    ID3D11PixelShader* oldPs = NULL;
    ID3D11InputLayout* oldIl = NULL;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11RasterizerState* oldRs = NULL;
    ID3D11BlendState* oldBs = NULL;
    FLOAT oldBf[4];
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDss = NULL;
    UINT oldRef = 0;
    D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11ShaderResourceView* oldSrv = NULL;
    ctx->VSGetShader(&oldVs, NULL, NULL);
    ctx->PSGetShader(&oldPs, NULL, NULL);
    ctx->IAGetInputLayout(&oldIl);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->RSGetState(&oldRs);
    ctx->OMGetBlendState(&oldBs, oldBf, &oldMask);
    ctx->OMGetDepthStencilState(&oldDss, &oldRef);
    ctx->RSGetViewports(&nvp, oldVp);
    ctx->PSGetShaderResources(0, 1, &oldSrv);
    D3D11_VIEWPORT v = {};
    v.Width = (float)w;
    v.Height = (float)h;
    v.MaxDepth = 1.0f;
    ctx->VSSetShader(g_rt4OverlayVs, NULL, 0);
    g_origPSSet(ctx, g_rt4OverlayPs, NULL, 0);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_rt4OverlayRs);
    ctx->OMSetBlendState(g_rt4OverlayBlend, NULL, 0xffffffff);
    ctx->OMSetDepthStencilState(g_rt4OverlayDss, 0);
    ctx->RSSetViewports(1, &v);
    ctx->PSSetShaderResources(0, 1, &view);
    DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
    if (rawDraw != NULL)
    {
        rawDraw(ctx, 3, 0);
        InterlockedIncrement(&g_rt4Overlays);
    }
    ctx->VSSetShader(oldVs, NULL, 0);
    g_origPSSet(ctx, oldPs, NULL, 0);
    ctx->IASetInputLayout(oldIl);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->RSSetState(oldRs);
    ctx->OMSetBlendState(oldBs, oldBf, oldMask);
    ctx->OMSetDepthStencilState(oldDss, oldRef);
    ctx->RSSetViewports(nvp, oldVp);
    ctx->PSSetShaderResources(0, 1, &oldSrv);
    gi_release((IUnknown**)&oldVs);
    gi_release((IUnknown**)&oldPs);
    gi_release((IUnknown**)&oldIl);
    gi_release((IUnknown**)&oldRs);
    gi_release((IUnknown**)&oldBs);
    gi_release((IUnknown**)&oldDss);
    gi_release((IUnknown**)&oldSrv);
}

// Right after Fox's final blit (the frame's last 3D-free pass before the HUD): the debug view, and the frame's end.
static void rt4_after_blit(ID3D11DeviceContext* ctx)
{
    if (!g_rt4On && !g_atEnable && !g_upOn && !g_pfxFogArmed)
    {
        return;
    }
    if (g_rt4On && g_rt4Debug)
    {
        rt4_draw_overlay(ctx);
    }
    at_after_blit(ctx);   // ADR-0069 am. 4: the automatic test's frame copy (after the debug view, before the HUD)
    if (ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        rt4_frame_end(ctx);
        return;
    }
    AcquireSRWLockExclusive(&g_rt4EndLock);
    int known = 0;
    for (int i = 0; i < 16; ++i)
    {
        known |= g_rt4BlitCtx[i] == ctx;
    }
    for (int i = 0; i < 16 && !known; ++i)
    {
        if (g_rt4BlitCtx[i] == NULL)
        {
            g_rt4BlitCtx[i] = ctx;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_rt4EndLock);
}

// L2b: before our sun draw (sun_bind, after its own inputs): the ray-traced shadow at the sun pass's render size into b7 / t20.
// Mode 0 or no shadow traced yet at this size: b7 = zeros, the sun pass keeps the game's shadows (and ours) as today.
static void rt4_sun_bind(ID3D11DeviceContext* ctx)
{
    if (!g_rt4On)
    {
        return;
    }
    if (g_rt4SunCb[0] == NULL)
    {
        ID3D11Device* dev = NULL;
        ctx->GetDevice(&dev);
        for (int m = 0; m < 3 && dev != NULL; ++m)
        {
            // x = the mode, y = 1: the rays hold the terrain (their four terrain rings, to 16 km), so T1 steps aside
            const float v[4] = { (float)m, 1.0f, 0.0f, 0.0f };
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = sizeof(v);
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA init = { v, 0, 0 };
            ID3D11Buffer* nb = NULL;
            if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)) &&
                InterlockedCompareExchangePointer((PVOID*)&g_rt4SunCb[m], nb, NULL) != NULL)
            {
                nb->Release();   // another thread made it first
            }
        }
        if (dev != NULL)
        {
            dev->Release();
        }
    }
    ID3D11ShaderResourceView* view = NULL;
    int mode = g_rt4Shadows && g_rt4SunApply > 0 ? (g_rt4SunApply > 1 ? 2 : 1) : 0;
    if (mode != 0)
    {
        UINT w = 0;
        UINT h = 0;
        view = menu_target_size(ctx, &w, &h) ? pfxb::sun_shadow(w, h) : NULL;
        if (view == NULL)
        {
            mode = 0;
            InterlockedIncrement(&g_rt4SunWithout);
        }
        else
        {
            InterlockedIncrement(&g_rt4SunWith);
        }
    }
    if (g_rt4SunCb[mode] == NULL)
    {
        return;
    }
    ctx->PSGetConstantBuffers(7, 1, &t_rt4OldB7);
    ctx->PSGetShaderResources(20, 1, &t_rt4OldT20);
    ctx->PSSetConstantBuffers(7, 1, &g_rt4SunCb[mode]);
    ctx->PSSetShaderResources(20, 1, &view);
    t_rt4SunBound = 1;
}

static void rt4_sun_unbind(ID3D11DeviceContext* ctx)
{
    if (!t_rt4SunBound)
    {
        return;
    }
    t_rt4SunBound = 0;
    ctx->PSSetConstantBuffers(7, 1, &t_rt4OldB7);
    ctx->PSSetShaderResources(20, 1, &t_rt4OldT20);
    gi_release((IUnknown**)&t_rt4OldB7);
    gi_release((IUnknown**)&t_rt4OldT20);
}

// ---- L4: ray-traced GI (Phantom FX's light, NRD-denoised), applied in our pipeline -----------------------------------------
// At Fox's probe upscale: the game's probe light drawn a second time, aside, into g_rt4GiProbe. At the lighting combine:
// rt4_gi_add_cs.hlsl makes diffuse - probe + traced into g_rt4GiOut, which the combine reads at t9 in place of the game's
// diffuse light, with white at t13 in place of the game's occlusion (the rays already hold it). The combine is drawn as
// before (ours or Fox's); the game's bindings come back right after the draw (Rt4DrawScope, rt4_after_draw). While on, our
// own GI and AO step aside (rt4_gi_exclusive). Phantom FX's indirect_light.cpp does the same (drawUpscaleForGlobal,
// drawResolveForGlobal); ours keeps the combine draw in our pipeline.
struct Rt4GiTarget
{
    ID3D11Texture2D* tex;
    ID3D11RenderTargetView* rtv;
    ID3D11UnorderedAccessView* uav;
    ID3D11ShaderResourceView* srv;
    UINT w;
    UINT h;
};
static SRWLOCK g_rt4GiLock = SRWLOCK_INIT;
static Rt4GiTarget g_rt4GiProbe = {};
static Rt4GiTarget g_rt4GiOut = {};
static ID3D11ComputeShader* g_rt4GiCs = NULL;
static ID3D11Buffer* g_rt4GiCb = NULL;
static ID3D11ShaderResourceView* g_rt4GiWhite = NULL;
static int g_rt4GiTried = 0;
static __declspec(thread) int t_rt4GiPending = 0;
static __declspec(thread) ID3D11ShaderResourceView* t_rt4GiOldT9 = NULL;
static __declspec(thread) ID3D11ShaderResourceView* t_rt4GiOldT13 = NULL;
static __declspec(thread) ID3D11DeviceContext* t_rt4GiCtx = NULL;

static void rt4_gi_release_target(Rt4GiTarget* t)
{
    gi_release((IUnknown**)&t->rtv);
    gi_release((IUnknown**)&t->uav);
    gi_release((IUnknown**)&t->srv);
    gi_release((IUnknown**)&t->tex);
    t->w = t->h = 0;
}

// Call with g_rt4GiLock held. R16G16B16A16_FLOAT; `bind` = D3D11_BIND_RENDER_TARGET or D3D11_BIND_UNORDERED_ACCESS (+ SRV).
static int rt4_gi_ensure_target(ID3D11Device* dev, Rt4GiTarget* t, UINT w, UINT h, UINT bind)
{
    if (t->tex != NULL && t->w == w && t->h == h)
    {
        return 1;
    }
    rt4_gi_release_target(t);
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.BindFlags = bind | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, NULL, &t->tex)) || FAILED(dev->CreateShaderResourceView(t->tex, NULL, &t->srv)) ||
        ((bind & D3D11_BIND_RENDER_TARGET) && FAILED(dev->CreateRenderTargetView(t->tex, NULL, &t->rtv))) ||
        ((bind & D3D11_BIND_UNORDERED_ACCESS) && FAILED(dev->CreateUnorderedAccessView(t->tex, NULL, &t->uav))))
    {
        rt4_gi_release_target(t);
        return 0;
    }
    t->w = w;
    t->h = h;
    return 1;
}

// Call with g_rt4GiLock held: the add shader, its constants, the 1 x 1 white occlusion.
static int rt4_gi_ready(ID3D11Device* dev)
{
    if (g_rt4GiTried)
    {
        return g_rt4GiCs != NULL && g_rt4GiCb != NULL && g_rt4GiWhite != NULL;
    }
    g_rt4GiTried = 1;
    g_rt4GiCs = (ID3D11ComputeShader*)rt_compile11(dev, "rt4_gi_add_cs.hlsl", "cs_5_0", NULL);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&bd, NULL, &g_rt4GiCb);
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = 1;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { white, 16, 0 };
    ID3D11Texture2D* tex = NULL;
    if (SUCCEEDED(dev->CreateTexture2D(&d, &init, &tex)))
    {
        dev->CreateShaderResourceView(tex, NULL, &g_rt4GiWhite);
        tex->Release();
    }
    const int ok = g_rt4GiCs != NULL && g_rt4GiCb != NULL && g_rt4GiWhite != NULL;
    log_core(ok ? "mgsvcs_core: rt4: GI apply ready (rt4_gi_add_cs.hlsl)" : "mgsvcs_core: rt4: GI apply FAILED (rt4_gi_add_cs.hlsl)");
    return ok;
}

static int rt4_view_size(ID3D11View* view, UINT* w, UINT* h)
{
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC d = {};
    if (view == NULL)
    {
        return 0;
    }
    view->GetResource(&res);
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        tex->GetDesc(&d);
        tex->Release();
    }
    gi_release((IUnknown**)&res);
    *w = d.Width;
    *h = d.Height;
    return d.Width > 0 && d.Height > 0;
}

// Fox's probe upscale (before the game's draw): the same draw once more, into our probe target, with its depth-stencil.
static void rt4_gi_upscale(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT first, UINT firstInstance, int instanced)
{
    if (!pfxb::gi_running())
    {
        return;
    }
    ID3D11RenderTargetView* rtv[2] = { NULL, NULL };
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(2, rtv, &dsv);
    UINT w = 0;
    UINT h = 0;
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    AcquireSRWLockExclusive(&g_rt4GiLock);
    const int ok = dev != NULL && rtv[0] != NULL && rt4_view_size(rtv[0], &w, &h) && rt4_gi_ready(dev) &&
        rt4_gi_ensure_target(dev, &g_rt4GiProbe, w, h, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView* probe = ok ? g_rt4GiProbe.rtv : NULL;
    ReleaseSRWLockExclusive(&g_rt4GiLock);
    if (probe != NULL)
    {
        ctx->OMSetRenderTargets(1, &probe, dsv);
        if (instanced)
        {
            DrawInstancedFn raw = reinterpret_cast<DrawInstancedFn>(find_vtable_orig(g_diOrig, ctx));
            if (raw != NULL) raw(ctx, count, instances, first, firstInstance);
        }
        else
        {
            DrawFn raw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
            if (raw != NULL) raw(ctx, count, first);
        }
        ctx->OMSetRenderTargets(2, rtv, dsv);
    }
    gi_release((IUnknown**)&rtv[0]);
    gi_release((IUnknown**)&rtv[1]);
    gi_release((IUnknown**)&dsv);
    gi_release((IUnknown**)&dev);
}

// Fox's lighting combine (before the draw, ours or the game's): the traced light in the diffuse light, white occlusion.
static void rt4_gi_resolve(ID3D11DeviceContext* ctx)
{
    if (!pfxb::gi_running() || t_rt4GiPending)
    {
        return;
    }
    ID3D11ShaderResourceView* depth = NULL;
    ID3D11ShaderResourceView* diffuse = NULL;
    ctx->PSGetShaderResources(11, 1, &depth);
    ctx->PSGetShaderResources(9, 1, &diffuse);
    UINT w = 0, h = 0, dw = 0, dh = 0;
    ID3D11ShaderResourceView* light = NULL;
    if (depth != NULL && diffuse != NULL && rt4_view_size(depth, &w, &h) && rt4_view_size(diffuse, &dw, &dh) && dw == w && dh == h)
    {
        light = pfxb::gi_light(w, h);
    }
    ID3D11Device* dev = NULL;
    ctx->GetDevice(&dev);
    AcquireSRWLockExclusive(&g_rt4GiLock);
    const int ok = light != NULL && dev != NULL && rt4_gi_ready(dev) &&
        rt4_gi_ensure_target(dev, &g_rt4GiOut, w, h, D3D11_BIND_UNORDERED_ACCESS) && g_rt4GiProbe.w == w && g_rt4GiProbe.h == h;
    ID3D11UnorderedAccessView* outUav = ok ? g_rt4GiOut.uav : NULL;
    ID3D11ShaderResourceView* outSrv = ok ? g_rt4GiOut.srv : NULL;
    ID3D11ShaderResourceView* probe = ok ? g_rt4GiProbe.srv : NULL;
    ReleaseSRWLockExclusive(&g_rt4GiLock);
    if (!ok)
    {
        InterlockedIncrement(&g_rt4GiSkipped);
        gi_release((IUnknown**)&depth);
        gi_release((IUnknown**)&diffuse);
        gi_release((IUnknown**)&dev);
        return;
    }
    // compute state round our dispatch
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11Buffer* oldCb = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = {};
    ID3D11UnorderedAccessView* oldUav = NULL;
    ctx->CSGetShader(&oldCs, NULL, NULL);
    ctx->CSGetConstantBuffers(0, 1, &oldCb);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    float cbf[4] = { 0.0f, 0.0f, g_rt4GiStrength, 1.0f };
    const UINT size[2] = { w, h };
    memcpy(cbf, size, sizeof(size));   // uint2 g_size
    ctx->UpdateSubresource(g_rt4GiCb, 0, NULL, cbf, 0, 0);
    ID3D11ShaderResourceView* in[3] = { diffuse, light, probe };
    ctx->CSSetShader(g_rt4GiCs, NULL, 0);
    ctx->CSSetConstantBuffers(0, 1, &g_rt4GiCb);
    ctx->CSSetShaderResources(0, 3, in);
    ctx->CSSetUnorderedAccessViews(0, 1, &outUav, NULL);
    ctx->Dispatch((w + 7u) / 8u, (h + 7u) / 8u, 1);
    ID3D11UnorderedAccessView* noUav = NULL;
    ctx->CSSetUnorderedAccessViews(0, 1, &noUav, NULL);
    ctx->CSSetShader(oldCs, NULL, 0);
    ctx->CSSetConstantBuffers(0, 1, &oldCb);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    gi_release((IUnknown**)&oldCs);
    gi_release((IUnknown**)&oldCb);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav);
    // the combine reads ours; the game's come back after its draw (rt4_after_draw)
    ctx->PSGetShaderResources(13, 1, &t_rt4GiOldT13);
    t_rt4GiOldT9 = diffuse;   // our reference is kept until the restore
    diffuse = NULL;
    ctx->PSSetShaderResources(9, 1, &outSrv);
    ctx->PSSetShaderResources(13, 1, &g_rt4GiWhite);
    t_rt4GiCtx = ctx;
    t_rt4GiPending = 1;
    InterlockedIncrement(&g_rt4GiApplied);
    gi_release((IUnknown**)&depth);
    gi_release((IUnknown**)&dev);
}

// After a fullscreen draw (Rt4DrawScope): the game's diffuse light and occlusion back where the combine found them.
static void rt4_after_draw(ID3D11DeviceContext* ctx)
{
    if (!t_rt4GiPending || t_rt4GiCtx != ctx)
    {
        return;
    }
    t_rt4GiPending = 0;
    ctx->PSSetShaderResources(9, 1, &t_rt4GiOldT9);
    ctx->PSSetShaderResources(13, 1, &t_rt4GiOldT13);
    gi_release((IUnknown**)&t_rt4GiOldT9);
    gi_release((IUnknown**)&t_rt4GiOldT13);
}

// While the ray-traced GI is on, our own GI, AO and voxel world step aside (they would add a second bounce and a second
// occlusion over the traced light); their settings come back when it goes off. Once a frame (rt4_frame_end): a menu
// change to them while it is on is put back to off.
static int s_rt4GiOn = 0;
static int s_rt4GiHave = 0;   // the three below hold the player's own settings
static int s_rt4GiSavedGi = 0, s_rt4GiSavedAo = 0, s_rt4GiSavedVx = 0;

static void rt4_gi_exclusive(void)
{
    int& s_on = s_rt4GiOn;
    int& s_have = s_rt4GiHave;
    int& s_gi = s_rt4GiSavedGi;
    int& s_ao = s_rt4GiSavedAo;
    int& s_vx = s_rt4GiSavedVx;
    const int on = g_rt4On && g_rt4Gi;
    if (on && !s_on && !s_have)
    {
        s_gi = g_giLive;
        s_ao = g_aoLive;
        s_vx = g_vxLive;
        s_have = 1;
        log_core("mgsvcs_core: rt4: ray-traced GI on: our GI, AO and voxel world step aside (their settings kept)");
    }
    if (on)
    {
        g_giLive = 0;
        g_aoLive = 0;
        g_vxLive = 0;
    }
    else if (s_on && s_have && !g_menuAllOff)
    {
        // End (every effect off) also turns the GI off: ours stay off with it and come back with End, as End saved them; only
        // a real "GI off" gives the player's own settings back
        g_giLive = s_gi;
        g_aoLive = s_ao;
        g_vxLive = s_vx;
        s_have = 0;
        log_core("mgsvcs_core: rt4: ray-traced GI off: our GI, AO and voxel world back as they were");
    }
    s_on = on;
}

// am. 19: the player menu turned the ray-traced GI off (g_rt4Gi = 0 first): our GI, AO and voxel world come back at once, so
// the menu's own choice for them, made right after, is not undone by next frame's hand-over
static void rt4_gi_release(void)
{
    if (s_rt4GiHave && !g_menuAllOff)
    {
        g_giLive = s_rt4GiSavedGi;
        g_aoLive = s_rt4GiSavedAo;
        g_vxLive = s_rt4GiSavedVx;
        s_rt4GiHave = 0;
        log_core("mgsvcs_core: rt4: ray-traced GI off (menu): our GI, AO and voxel world back as they were");
    }
    s_rt4GiOn = 0;
}

// am. 14 (human, 2026-10-26: "just copy the mod's lighting", for their own testing): one switch, Phantom FX's lighting in every
// slot we have of theirs (the rays' sun shadow, their GI; GI's own exclusivity turns our GI, GTAO and voxel world off) and our
// other lighting layers off, so the game's own light fills the slots of theirs not copied yet (their sun shader, lamps,
// GTVBAO, fog). The player's settings are kept and come back when it goes off. End and the autotest set the switches
// themselves: while either does, this leaves them alone.
static volatile int* const kRt4PfxOff[] = { &g_csLive, &g_llsLive, &g_shaftLive, &g_rcLive, &g_svLive, &g_ssfOn, &g_atmoOn,
    &g_atmoFogOn };
static const int kRt4PfxOffN = (int)(sizeof(kRt4PfxOff) / sizeof(kRt4PfxOff[0]));

static int s_rt4LookOn = 0;
static int s_rt4LookSaved[kRt4PfxOffN];
static int s_rt4LookGi = 0, s_rt4LookApply = 0, s_rt4LookSun = 0, s_rt4LookLights = 0;

static void rt4_pfx_look(void)
{
    int& s_on = s_rt4LookOn;
    int* const s_saved = s_rt4LookSaved;
    int& s_gi = s_rt4LookGi;
    int& s_apply = s_rt4LookApply;
    int& s_sun = s_rt4LookSun;
    int& s_lights = s_rt4LookLights;
    const int on = g_rt4On && g_rt4PfxLook;
    if (g_menuAllOff || at_busy())
    {
        return;
    }
    if (on && !s_on)
    {
        for (int i = 0; i < kRt4PfxOffN; ++i)
        {
            s_saved[i] = *kRt4PfxOff[i];
        }
        s_gi = g_rt4Gi;
        s_apply = g_rt4SunApply;
        s_sun = g_sunLive;
        s_lights = g_rt4Lights;
        log_core("mgsvcs_core: rt4: Phantom FX lighting on: their sun shadow, GI and lamps, our other lighting off (settings kept)");
    }
    if (on)
    {
        for (int i = 0; i < kRt4PfxOffN; ++i)
        {
            *kRt4PfxOff[i] = 0;
        }
        g_rt4Gi = 1;
        g_rt4SunApply = 1;
        g_rt4Lights = 1;
        if (sun_armed())
        {
            g_sunLive = 1;   // the rays shade through our sun pass
        }
    }
    else if (s_on)
    {
        for (int i = 0; i < kRt4PfxOffN; ++i)
        {
            *kRt4PfxOff[i] = s_saved[i];
        }
        g_rt4Gi = s_gi;
        g_rt4SunApply = s_apply;
        g_sunLive = s_sun;
        g_rt4Lights = s_lights;
        log_core("mgsvcs_core: rt4: Phantom FX lighting off: your lighting back as it was");
    }
    s_on = on;
}

// am. 19: the player menu took over (a choice made while PHANTOM FX LIGHTING runs): the switch goes off and saves so, and the
// player's settings come back at once, before the choice is applied
static void rt4_pfx_look_release(void)
{
    if (!s_rt4LookOn || g_menuAllOff)
    {
        return;
    }
    for (int i = 0; i < kRt4PfxOffN; ++i)
    {
        *kRt4PfxOff[i] = s_rt4LookSaved[i];
    }
    g_rt4Gi = s_rt4LookGi;
    g_rt4SunApply = s_rt4LookApply;
    g_sunLive = s_rt4LookSun;
    g_rt4Lights = s_rt4LookLights;
    s_rt4LookOn = 0;
    g_rt4PfxLook = 0;
    ini_set_int("rt_world", "rt4_pfx_look", 0);
    log_core("mgsvcs_core: rt4: Phantom FX lighting off (a choice in the menu): your lighting back as it was, then the choice");
}
