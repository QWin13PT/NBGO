// GAME_BUILD: 1.0.15.4
// IHHook plugin: CreatePixelShader hash dump + optional Present tint overlay.
// See tools/build_plugin.bat. Does not replace d3d11.dll.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#include <d3d11_4.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <string>
#include <vector>
#include <dxgi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unordered_map>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
static void photo_note_combine(ID3D11DeviceContext* ctx);   // mgsvcs_photo.h (ADR-0045 focus overlay)
static int photo_scene_wanted(void);   // mgsvcs_photo.h: photo mode needs the scene constants on the CPU
static float photo_exposure_scale(void);   // mgsvcs_photo.h: photo mode Exposure (EV) on the combine's factor
static void photo_dof_on_create_ps(ID3D11PixelShader* ps, unsigned long long hash);   // mgsvcs_photodof.h (ADR-0055)
#ifdef MGSVCS_DLAA
// Built only when third_party/dlss-sdk exists (tools/fetch_dlss_sdk.py). ADR-0024.
#include <memory>
#include "mgsvcs_bridge.h"
#include "mgsvcs_dlaa.h"
#include "mgsvcs_scene_shader.h"
#include "mgsvcs_lightmodel.h"
// Plugin snapshots (ADR-0040 U2b): defined in mgsvcs_snapshot.h (included near the draw hooks, after the globals it reads).
static void snap_on_draw(ID3D11DeviceContext* ctx);
static void snap_light_buffer(ID3D11DeviceContext* ctx, const char* tag);
static void snap_combine(ID3D11DeviceContext* ctx);
static void snap_geom(ID3D11DeviceContext* ctx, int kind, UINT count, UINT instances, UINT start, INT base, UINT startInst, void* fn);
static void snap_tick(void);
static void snap_after_execute(ID3D11DeviceContext* ctx);
static void ground_after_execute(ID3D11DeviceContext* ctx);   // ground relief read-backs (mgsvcs_ground.h)
static void wall_relief_on_create(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D* tex);   // ADR-0062
static void wall_relief_on_create_ps(const void* bytecode, SIZE_T length, ID3D11PixelShader* ps);   // ADR-0062 W1b
#include "mgsvcs_wall_relief_scope.h"   // ADR-0062 W1b + W4: WallReliefScope at Fox's draws
static void wall_relief_after_execute(ID3D11DeviceContext* ctx);   // ADR-0062 W1b
static void snap_after_blit(ID3D11DeviceContext* ctx);   // the snapshot's final screen image (mgsvcs_snapshot.h)
static void snap_voxel_nf(ID3D11DeviceContext* ctx, ID3D11Buffer* scene, const float* np);
static void snap_probe_voxels(ID3D11DeviceContext* ctx, ID3D11Buffer* scene);   // ADR-0064 P4-1 (mgsvcs_snapshot.h)
static int snap_parse_key(const char* section, const char* line, const char* eq);
// Hardware ray tracing test (ADR-0042 step 1b): defined in mgsvcs_rt.h (included after mgsvcs_snapshot.h).
static void rt_stream_draw(ID3D11DeviceContext* ctx, ID3D11Device* dev, const float* E, int kind, void* issue, int instanced,
    UINT count, UINT instances, UINT start, INT base, UINT startInstance);
static void rt_sun_bind(ID3D11DeviceContext* ctx);
static void rt_radiance(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* albedo, ID3D11ShaderResourceView* diffuse);
static ID3D11ShaderResourceView* rt_refl_resolve(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth,
    ID3D11ShaderResourceView* normal, ID3D11Buffer* sceneCb);   // mgsvcs_rt.h: RT stage R1, the reflections for t23
static void rt_sun_unbind(ID3D11DeviceContext* ctx);
static void rt_lamp_bind(ID3D11DeviceContext* ctx);
static void rt_lamp_unbind(ID3D11DeviceContext* ctx);
static void rt_prep(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal, UINT fw, UINT fh);
static void rt_amb_cap(ID3D11DeviceContext* ctx, int phase);   // ADR-0044 B1: Fox's ambient around our ambient pass, for the bounce
static void rt_after_execute(ID3D11DeviceContext* ctx);
static void atmo_update(void);
static void probe_update(void);   // mgsvcs_probe.h ([probe] enable)
static void atmo_readback(ID3D11DeviceContext* ctx);
static void sunvis_tick(ID3D11DeviceContext* ctx);     // ADR-0056 T1 (mgsvcs_sunvis.h): terrain sun visibility, once a frame
static void sunvis_bind(ID3D11DeviceContext* ctx);     // ... b10 / t17 round our sun draws
static void sunvis_unbind(ID3D11DeviceContext* ctx);
static int sunvis_terrain_live(void);
static void sunvis_bind_at(ID3D11DeviceContext* ctx, UINT cbSlot, UINT srvSlot, ID3D11Buffer** oldCb, ID3D11ShaderResourceView** oldSrv);
static void sunvis_unbind_at(ID3D11DeviceContext* ctx, UINT cbSlot, UINT srvSlot, ID3D11Buffer** oldCb, ID3D11ShaderResourceView** oldSrv);
static void atmo_after_blit(ID3D11DeviceContext* ctx);
static void skydome_classify(ID3D11Device* device, const void* bytes, SIZE_T size, void* ps);
static ID3D11PixelShader* skydome_bind(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader);
static ID3D11PixelShader* film_bind(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader);   // ADR-0047 (mgsvcs_film.h)
static void film_on_create_ps(ID3D11PixelShader* ps, uint64_t hash);
static int clouds_wanted(void);   // atmosphere stage 5 (mgsvcs_clouds.h)
static void clouds_send_params(void);   // ADR-0070 am. 3: the cloud settings to NBGO Lighting's physical sky, once a frame
static void clouds_on_create_ps(const void* bytes, SIZE_T size, ID3D11PixelShader* ps, uint64_t hash);
static void backdrop_on_create_ps(ID3D11PixelShader* ps, uint64_t hash);   // mgsvcs_backdrop.h (Lighting v1)
static int atmo_fog_wanted(void);
static int atmo_fog_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* foxFog,
    ID3D11Buffer* sceneCb, ID3D11SamplerState* linSmp);
static int atmo_fog_fox_ok(ID3D11ShaderResourceView* foxFog);   // mgsvcs_atmo.h: the game's fog volume usable for the thickness
static ID3D11ShaderResourceView* g_atmoFogSrvPub = NULL;   // = g_atmoFogSrv once created (mgsvcs_atmo.h)
static void rt_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void rt_after_execute_list(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static ID3D11ShaderResourceView* rt_fill_pyramid(ID3D11DeviceContext* ctx);
static void rt_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void rt_after_blit(ID3D11DeviceContext* ctx);
// ADR-0069 ray-traced lighting v4 (mgsvcs_rt4.h, included after mgsvcs_rt.h): the vendored Phantom FX core's feed
static void rt4_vs_created(const void* code, SIZE_T length, ID3D11VertexShader* vs);
static void rt4_ps_created(const void* code, SIZE_T length, ID3D11PixelShader* ps);
static void rt4_vs_bound(ID3D11DeviceContext* ctx, ID3D11VertexShader* vs);
static void rt4_map(ID3D11Resource* res, D3D11_MAP type, void* data);
static void rt4_unmap(ID3D11Resource* res);
static int rt4_draw(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT first, UINT firstInstance, INT vertexOffset, int indexed);
static void pfx_set_fps(int on);                              // ADR-0069 am. 16 (mgsvcs_rt4.h), for the menu
static void pfx_set_draw_distance(int mode);
static void pfx_draw_distance_problem(char* out, size_t size);
static void pfx_up_options(void);                            // ADR-0069 am. 16 step 2 (mgsvcs_rt4.h): the upscaler's switches, live
static void pfx_up_status(char* out, size_t size);
static void pfx_atmo_options(void);                           // ADR-0069 am. 16 step 3 (mgsvcs_rt4.h): their fog + sky, live
static void pfx_atmo_problem(char* out, size_t size);
static int pfx_atmo_creating(UINT* width, UINT* height, DXGI_FORMAT format, int renderTarget);   // CreateTexture2D: the fog texture
static void pfx_atmo_created(ID3D11Texture2D* texture);
static void rt4_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void rt4_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void rt4_after_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void rt4_after_blit(ID3D11DeviceContext* ctx);
static void rt4_sun_bind(ID3D11DeviceContext* ctx);
static void rt4_sun_unbind(ID3D11DeviceContext* ctx);
static void rt4_after_draw(ID3D11DeviceContext* ctx);
static void rt4_configure(void);
static void rt4_pfx_look_release(void);   // am. 19: a player-menu choice ends the developer tools' PHANTOM FX LIGHTING switch
static void rt4_gi_release(void);
static void companion_set_enhancements(int on);   // ADR-0070: every effect off / on includes the lighting add-on         // am. 19: the ray-traced GI's hand-over gives our GI / AO / voxel world back now
static void rt4_menu_status(char* out, size_t size);   // the developer tools' NOW TESTING line
// A fullscreen (non-indexed) draw: rt4_draw before it, rt4_after_draw after it (L4 GI puts the game's bindings back)
struct Rt4DrawScope
{
    ID3D11DeviceContext* ctx;
    int taken;   // ADR-0069 am. 16: their upscaler made the draw itself (or leaves it out): the hook must not draw it
    Rt4DrawScope(ID3D11DeviceContext* c, UINT count, UINT instances, UINT first, UINT firstInstance) : ctx(c)
    {
        taken = rt4_draw(c, count, instances, first, firstInstance, 0, 0);
    }
    ~Rt4DrawScope()
    {
        rt4_after_draw(ctx);
    }
};
static int rt_resolve(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* normal,
    ID3D11ShaderResourceView* nfB, ID3D11ShaderResourceView* nfR, ID3D11ShaderResourceView* skyMap, UINT hw, UINT hh, int atmoSky);
static ID3D11ShaderResourceView* g_rtResSrv[2] = { NULL, NULL };   // ray-resolved near-field B, R (mgsvcs_rt.h)
// SMAA lookup tables (Jimenez et al. 2013, MIT, reference/smaa/LICENSE.txt).
#include "smaa_areatex.h"
#include "../../reference/smaa/SearchTex.h"
#include <unordered_map>
#pragma comment(lib, "nvsdk_ngx_d.lib")
#pragma comment(lib, "advapi32.lib")  // NGX reads the driver path from the registry
#endif

// ID3D11DeviceVtbl — SDK 10.0.28000.0 um/d3d11.h (IUnknown 0–2, then device)
static const UINT kCreateTexture2DSlot = 5;
static const UINT kCreateShaderResourceViewSlot = 7;
static const UINT kCreateUnorderedAccessViewSlot = 8;
static const UINT kCreateRenderTargetViewSlot = 9;
static const UINT kCreateDepthStencilViewSlot = 10;
static const UINT kCreatePixelShaderSlot = 15;
static const UINT kCreateComputeShaderSlot = 18;
static const UINT kCreateDeferredContextSlot = 27;
static const UINT kGetImmediateContextSlot = 40;
// ID3D11Device1Vtbl extras (same header family)
static const UINT kGetImmediateContext1Slot = 43;
static const UINT kCreateDeferredContext1Slot = 44;
// ID3D11DeviceContextVtbl
static const UINT kPSSetShaderSlot = 9;
static const UINT kDrawIndexedSlot = 12;
static const UINT kDrawSlot = 13;
static const UINT kVSSetShaderSlot = 11;
static const UINT kDrawIndexedInstancedSlot = 20;
static const UINT kDrawInstancedSlot = 21;
static const UINT kDrawIndexedInstancedIndirectSlot = 39;
static const UINT kDrawInstancedIndirectSlot = 40;
static const UINT kCreateVertexShaderSlot = 12;
static const UINT kMapSlot = 14;
static const UINT kUnmapSlot = 15;
static const UINT kUpdateSubresourceSlot = 48;
static const UINT kExecuteCommandListSlot = 58;
static const UINT kFinishCommandListSlot = 114;
static const UINT kCSSetShaderSlot = 69;
// IDXGISwapChainVtbl Present (after DXGI IUnknown + IDXGIObject + IDXGIDeviceSubObject)
static const UINT kPresentSlot = 8;
static const size_t kMaxUniquePs = 4096;

typedef HRESULT(STDMETHODCALLTYPE* CreatePixelShaderFn)(
    ID3D11Device* self,
    const void* bytecode,
    SIZE_T length,
    ID3D11ClassLinkage* linkage,
    ID3D11PixelShader** out_shader);

typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(
    IDXGISwapChain* self,
    UINT sync_interval,
    UINT flags);

typedef HRESULT(STDMETHODCALLTYPE* CreateTexture2DFn)(
    ID3D11Device* self,
    const D3D11_TEXTURE2D_DESC* desc,
    const D3D11_SUBRESOURCE_DATA* initial,
    ID3D11Texture2D** out_tex);

typedef HRESULT(STDMETHODCALLTYPE* CreateRenderTargetViewFn)(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_RENDER_TARGET_VIEW_DESC* desc,
    ID3D11RenderTargetView** out_view);

typedef HRESULT(STDMETHODCALLTYPE* CreateDepthStencilViewFn)(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_DEPTH_STENCIL_VIEW_DESC* desc,
    ID3D11DepthStencilView** out_view);

typedef HRESULT(STDMETHODCALLTYPE* CreateUnorderedAccessViewFn)(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_UNORDERED_ACCESS_VIEW_DESC* desc,
    ID3D11UnorderedAccessView** out_view);

typedef HRESULT(STDMETHODCALLTYPE* CreateComputeShaderFn)(
    ID3D11Device* self,
    const void* bytecode,
    SIZE_T length,
    ID3D11ClassLinkage* linkage,
    ID3D11ComputeShader** out_shader);

typedef HRESULT(STDMETHODCALLTYPE* CreateDeferredContextFn)(
    ID3D11Device* self,
    UINT flags,
    ID3D11DeviceContext** out_ctx);

typedef HRESULT(STDMETHODCALLTYPE* CreateDeferredContext1Fn)(
    ID3D11Device* self,
    UINT flags,
    ID3D11DeviceContext1** out_ctx);

typedef void(STDMETHODCALLTYPE* GetImmediateContextFn)(
    ID3D11Device* self,
    ID3D11DeviceContext** out_ctx);

typedef void(STDMETHODCALLTYPE* GetImmediateContext1Fn)(
    ID3D11Device* self,
    ID3D11DeviceContext1** out_ctx);

typedef void(STDMETHODCALLTYPE* PSSetShaderFn)(
    ID3D11DeviceContext* self,
    ID3D11PixelShader* shader,
    ID3D11ClassInstance* const* instances,
    UINT num_instances);

typedef void(STDMETHODCALLTYPE* CSSetShaderFn)(
    ID3D11DeviceContext* self,
    ID3D11ComputeShader* shader,
    ID3D11ClassInstance* const* instances,
    UINT num_instances);

static CreatePixelShaderFn g_origCreatePs = NULL;
static CreateComputeShaderFn g_origCreateCs = NULL;
static CreateDeferredContextFn g_origCreateDef = NULL;
static CreateDeferredContext1Fn g_origCreateDef1 = NULL;
static GetImmediateContextFn g_origGetImm = NULL;
static GetImmediateContext1Fn g_origGetImm1 = NULL;
static PSSetShaderFn g_origPSSet = NULL;
static CSSetShaderFn g_origCSSet = NULL;
static CreateTexture2DFn g_origCreateTex2D = NULL;
static CreateRenderTargetViewFn g_origCreateRtv = NULL;
static CreateDepthStencilViewFn g_origCreateDsv = NULL;
static CreateUnorderedAccessViewFn g_origCreateUav = NULL;
static PresentFn g_origPresent = NULL;
static CRITICAL_SECTION g_logCs;
static int g_csReady = 0;
static uint64_t g_seen[kMaxUniquePs];
static size_t g_seenCount = 0;
static int g_dumpEnabled = 1;
static int g_dumpTextures = 1;
static int g_dumpViews = 1;
static const size_t kMaxUniqueTex = 2048;
static const size_t kMaxUniqueView = 2048;

struct UniqueTex
{
    UINT width;
    UINT height;
    UINT mips;
    UINT samples;
    UINT bind;
    DXGI_FORMAT format;
};

static UniqueTex g_seenTex[kMaxUniqueTex];
static size_t g_seenTexCount = 0;

struct UniqueView
{
    UINT width;
    UINT height;
    UINT depth;
    UINT array_size;
    UINT mip;
    UINT flags;
    UINT kind;
    UINT dim;
    DXGI_FORMAT res_fmt;
    DXGI_FORMAT view_fmt;
};

static UniqueView g_seenView[kMaxUniqueView];
static size_t g_seenViewCount = 0;
static int g_tintEnabled = 0;
static int g_presentHookEnabled = 0;
// Draw and Present vtable hooks both crashed (ADR-0007, ADR-0008).
static const int kTintOverlayAllowed = 0;
static const int kPresentHookAllowed = 0;
static float g_tintAlpha = 0.28f;
static int g_tintReadyLogged = 0;
static int g_presentNoopLogged = 0;
static int g_tintSimplePs = 0;
static int g_statusHud = 0;
static int g_menuEnable = 1;  // ADR-0028 in-game ImGui menu
static int g_menuHotkey = VK_INSERT;
static char g_menuGameFont[MAX_PATH] = "mgsvcs_ui\\font_def_ltn.ffnt";  // [menu] game_font: MGSV's UI font, "" = ImGui's
static float g_menuGameFontSize = 17.0f;                                // [menu] game_font_size: line height at 1080p / 1.25
static int g_requireOfflineExe = 1;      // [core] require_offline_exe: stay idle in the Steam exe (online-capable, no hook-check patch)
static int g_disableInRenderdoc = 1;     // [core] disable_in_renderdoc: no hooks while RenderDoc is injected (captures show Fox's frame)
static int g_pluginIdle = 0;             // [core] idle: the plugin does nothing this session (ADR-0070: Phantom FX alone)
// ADR-0070 (2026-10-27): companion mode. Phantom FX runs as its author ships it (a ReShade add-on); ours steps aside wherever
// the two overlap. [phantom_fx] companion: -1 auto (on when PhantomFX.addon* is in the game folder), 0 off, 1 on.
static int g_companionMode = -1;
static int g_companion = 0;              // companion mode is on this session
static int g_reshadeDraw = 0;            // ADR-0070: menu, photo mode and hit marker drawn at ReShade's reshade_present
static HMODULE g_selfModule = NULL;      // this plugin (mgsvcs_core.asi), for ReShade's add-on registration
extern "C" int reshade_glue_register(HMODULE self, void (*callback)(ID3D11DeviceContext* context, ID3D11Resource* backBuffer));static int g_llLog = 0;                  // [local_lights] log_budget (ADR-0035 B1)
static int g_spLog = 0;                  // [sun_shadow] preset_log (ADR-0041 step 1, mgsvcs_sunpreset.h)
static int g_rtwSceneLog = 0;            // [rt_world] scene_log (ADR-0069 L1a, mgsvcs_rtw_scene.h): census of Fox's scene, log only
static int g_rt4On = 0;                  // [rt_world] rt4 (ADR-0069 am. 1, mgsvcs_rt4.h): Phantom FX's ray-tracing core (restart)
static int g_rt4Shadows = 1;             // [rt_world] rt4_sun_rays: trace the sun's shadow through the engine scene
static int g_rt4Debug = 1;               // [rt_world] rt4_debug: their shadow debug view over the image + the centre probe log
static float g_rt4SunSize = 0.53f;       // [rt_world] rt4_sun_size: the sun's angular diameter, degrees
static int g_atEnable = 0;               // [autotest] enable (ADR-0069 am. 4, mgsvcs_autotest.h; also works with rt4 = 0)
static int g_rt4SunApply = 0;
static int g_rt4Gi = 0;                  // [rt_world] rt4_gi (L4, live): Phantom FX's ray-traced GI in place of ours (needs rt4 = 1)
static int g_rt4GiRays = 2;              // [rt_world] rt4_gi_rays: the light's rays per light pixel, 1 / 2 / 4 (cost ~ rays)
static int g_rt4Lights = 0;              // [rt_world] rt4_lights (ADR-0069 am. 15, L3, live): their ray-traced lamps + flashlights
static int g_rt4SmoothSun = 0;           // [rt_world] rt4_smooth_sun (am. 15, start-up): their patch, the sun moves every frame
static int g_rt4PfxLook = 0;
// ADR-0069 am. 19: both switches act at start-up; the menus show and write what the NEXT start uses (-1 = as this session)
static int g_rt4Next = -1;               // [rt_world] rt4 as last written by a menu
static int g_rt4SmoothNext = -1;         // [rt_world] rt4_smooth_sun as last written by a menu
// ADR-0069 am. 16: Phantom FX's game hooks beyond the lighting ([phantom_fx], mgsvcs_rt4.h pfx_extras_start). The hooks go in
// at start-up when either is on there; then both switch live.
static int g_pfxFps = 0;                 // [phantom_fx] unlock_fps: the main loop runs uncapped (their frame_rate.cpp)
static int g_pfxDrawDist = 0;            // [phantom_fx] draw_distance: 0 the game's, 1 Extended, 2 Far (their draw_distance.cpp)
static int g_pfxHooked = 0;              // the hooks went in this session
// ADR-0069 am. 16 step 2: their upscaler ([phantom_fx] upscale_*). It starts at start-up only when upscale_mode != 0 (then our
// DLAA stays off for the session: both use the FXAA slot and NVIDIA's NGX); after that the mode and the rest switch live.
static int g_upMode = 0;                 // [phantom_fx] upscale_mode: 0 off, 1 DLAA, 2 Quality, 3 Balanced, 4 Performance, 5 Ultra Perf., 6 Custom
static int g_upFsr = 0;                  // [phantom_fx] upscaler: 0 DLSS, 1 FSR
static int g_upPreset = 0;               // [phantom_fx] dlss_preset: 0 the DLL's, 10 J, 11 K, 12 L, 13 M
static float g_upSharpness = 0.33f;      // [phantom_fx] sharpness (RCAS)
static float g_upScale = 0.75f;          // [phantom_fx] custom_scale
static float g_upMipBias = 0.0f;         // [phantom_fx] mip_bias_offset
// ADR-0069 am. 16 step 3: their volumetric fog + light shafts and physical sky (atmosphere.cpp). Armed at start-up only when
// volumetric_fog = 1 (the game's fog texture is made larger as the game creates it); then on / off, look and haze switch live.
static int g_pfxFog = 0;                 // [phantom_fx] volumetric_fog
static int g_pfxFogArmed = 0;            // armed this session
static int g_pfxFogLook = 0;             // [phantom_fx] atmosphere_look: 0 the game's colours, 1 physical sky and air
static float g_pfxFogHaze = 0.0f;        // [phantom_fx] atmosphere_haze: the physical look's share of the game's haze, 0..1
static int g_upOn = 0;                   // the upscaler started this session             // [rt_world] rt4_pfx_look (ADR-0069 am. 14, live): Phantom FX's lighting in every slot, ours off
static float g_rt4GiStrength = 1.0f;     // [rt_world] rt4_gi_strength: multiplies the traced light            // [rt_world] rt4_sun_apply (L2b): 0 off, 1 the rays are the sun's shadow, 2 darker of maps / rays
static float g_spRangeMul = 0.0f;        // [sun_shadow] range_mult: the sun shadow presets' range scale x this (ADR-0041 step 2 =
                                         // ADR-0056 N1; 0 = the game's own; read at start-up; 1.5 tried 2026-10-22 ("even worse"),
                                         // back to 0 for the diagnostics build: the logger must see the game's own set-ups)
static int g_llStatic = 0;               // [local_lights] static_max (0 = leave the game's value)
static int g_llDynamic = 0;              // [local_lights] dynamic_max
static int g_allOffHotkey = VK_END;      // [core] all_effects_hotkey: every effect off / back on (0 = none)
static int g_hangDumpHotkey = VK_PRIOR;  // [core] hang_dump_hotkey: write a thread dump when the game seems stuck
static void write_hang_dump(void);
static int g_blitCapturedLogged = 0;
static int g_blitPsBindLogged = 0;
static int g_blitBindsLogged = 0;
static UINT g_blitImageSlot = 0;
static ID3D11PixelShader* g_blitOrigPs = NULL;
static ID3D11PixelShader* g_blitHudPs[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static ID3D11Device* g_blitHudDevice = NULL;
static int g_aoProbe = 0;
static int g_aoEnable = 0;
static float g_aoIntensity = 1.0f;
static float g_aoRadius = 2.0f;
static volatile int g_aoLive = 0;
static volatile DWORD g_aoFoxTick = 0;   // the last time the game bound its own SSAO generate PS (our GTAO replaces it there)
static volatile LONG g_aoStandIn = 0;    // 1 = the game drew no AO pass lately: the GI pass's bitmask AO stands in (menu, log)
static int g_aoHotkey = VK_F8;
static int g_bloomProbe = 0;
static int g_bloomEnable = 0;
static float g_bloomIntensity = 1.0f;
static float g_bloomThreshold = 0.12f;
static volatile int g_bloomLive = 0;
static int g_bloomHotkey = VK_F9;
static int g_gradeProbe = 0;
static int g_gradeEnable = 0;
static volatile int g_gradeLive = 0;
static int g_gradeHotkey = VK_F10;
static float g_gradeContrast = 1.0f;
static float g_gradeSaturation = 1.0f;
static int g_gradeDither = 1;
static int g_dumpAsm = 1;
static int g_logCombine = 1;
static int g_toneProbe = 0;
static volatile int g_toneLive = 0;
static int g_toneHotkey = VK_F11;
static float g_toneHue = 0.0f;
static int g_toneSourceLog = 0;   // [tonemap] source_log: read-only log of Fox's tonemap render object every 2 s
static int g_probeEnable = 0;     // [probe] enable: read-only log lines of the Ghidra recon (mgsvcs_probe.h); also turns on the line above
static int g_smaaEnable = 0;
static volatile int g_smaaLive = 0;
static int g_smaaHotkey = VK_F5;
static int g_smaaDebug = 0;
static int g_csEnable = 0;
static volatile int g_csLive = 0;
static int g_csHotkey = VK_F4;
static int g_csSamples = 60;
static float g_csThickness = 0.005f;
static float g_csBilinear = 0.02f;
static float g_csContrast = 4.0f;
static float g_csAxis[3] = { 1.0f, 1.0f, 1.0f };
static float g_csStrength = 0.45f;
static float g_csFadeStart = 30.0f;
static float g_csFadeRange = 20.0f;
static float g_csFoliage = 0.35f;
// Sun pass copy with soft shadows (ADR-0032): [sun_shadow]. g_sunLive: 0 = Fox's pass, 1 = ours (soft shadows),
// 2 = ours with Fox's shadow filter (the exact copy, for A/B).
static int g_sunEnable = 0;
static volatile int g_sunLive = 0;
static volatile int g_sunFailed = 0;
static int g_sunPcss = 0;                // ADR-0069 am. 12: 1 = Phantom FX's PCSS in our sun pass (Light > PCSS Soft Shadows = PHANTOM FX)
static float g_sunSoftness = 0.12f;     // penumbra = blocker distance x 2 x (sun disc radius x softness)
static float g_sunMaxPen = 0.5f;       // widest penumbra (m)
static float g_sunContrast = 2.0f;     // edge contrast: lit = (1 - blocked)^contrast (Fox squares)
static int g_sunBlockerTaps = 12;
static int g_sunFilterTaps = 16;
static float g_sunBias = 0.01f;        // receiver bias (m)
// Sun BRDF (analysis/materials.md, src/shaders/common/sun_brdf.hlsli): [sun_brdf]. Only in our pass (g_sunLive 1).
static int g_brdfGgx = 1;               // 0 = Fox's specular lobe, 1 = GGX matched to Fox's width and energy
static float g_brdfSkin = 1.0f;         // dual-lobe sheen on skin (material 110)
static float g_brdfBurley = 0.0f;       // Burley retro-reflective diffuse amount (0 = Lambert, Fox)
static float g_brdfGrazing = 0.0f;      // Smith visibility amount (0 = Fox-like view independence)
// Light shafts (ADR-0034): [shafts]. Runs next to GI at the lighting combine (needs [gi] and [tonemap] on).
// Local-light shadows (screen space) for the lights Fox draws without a shadow map: [local_light_shadows].
static int g_llsEnable = 0;
static volatile int g_llsLive = 0;
static volatile int g_llsFailed = 0;
static float g_llsStrength = 1.0f;     // 0..1 how dark the shadow is
static float g_llsRay = 1.0f;          // longest shadow ray (m)
static float g_llsThickness = 0.35f;   // occluders thicker than this (m) are ignored
static int g_llsSteps = 24;
static float g_llsBody = 0.3f;         // radius (m) around the light centre that never shadows (its lantern)
static float g_llsBias = 0.03f;        // m
// World radiance cache (ADR-0036 M1, per-frame): [radiance_cache]. Rides on the GI pass (needs [gi] on).
// Voxel world probe (ADR-0038 feasibility): [voxel_gi]. Needs [gi] on for its debug view and per-frame clear.
static int g_vxEnable = 0;
static volatile int g_vxLive = 0;
static volatile int g_vxDebug = 0;
static volatile int g_vxFailed = 0;
static volatile LONG g_ambRuns = 0;         // voxel AO passes run on the ambient light
static volatile LONG g_ambMiss = 0;         // skipped (no depth / scene constants / normal yet)
static ID3D11ShaderResourceView* g_densSrv = NULL;   // density volume (voxel_dens_cs.hlsl), rebuilt each frame at the ambient draw
static ID3D11SamplerState* g_aoSmp = NULL;
static volatile DWORD g_densTick = 0;                  // GetTickCount() of the last build
static float g_llsVoxel = 1.0f;                       // 0..1 how much voxel-traced shadows count for lamps ([local_light_shadows] voxel_shadows)
static float g_vxAoPower = 1.5f;
static volatile int g_vxGiLive = 0;         // RTGI through the voxel world (ADR-0039 step 5): [voxel_gi] rt_gi
static float g_vxGiIntensity = 1.0f;
static float g_vxGiReach = 20.0f;           // metres
static float g_llsLightSize = 0.15f;        // lamp source radius (m) for the soft voxel penumbra
static volatile int g_vxLightLive = 0;      // light the voxels: sun + sky + lamps (ADR-0039 steps 3-4): [voxel_gi] rt_light
static volatile int g_vxReflLive = 0;       // voxel reflections (ADR-0039 step 6): [voxel_gi] rt_refl
static float g_vxReflStrength = 1.0f;
static float g_vxReflMaxRough = 0.7f;
static float g_vxReflCone = 1.0f;
static ID3D11ShaderResourceView* g_sunMatSrv[4] = { NULL, NULL, NULL, NULL };   // sun PS t1 specular G-buffer, t9 fresnel LUT, t10 material table, t15 sky reflection map
static int g_vrfRanThisFrame = 0;
// Slower eye adaptation ([exposure]): the combine darkens by (slow exposure / Fox exposure)^strength.
static int g_expEnable = 1;
static float g_expStrength = 0.6f;
static float g_expSeconds = 45.0f;
static float g_expMinK = 0.15f;
static float g_expK = 0.0f;            // factor sent to the combine (0 = off)
static double g_expLogSlow = 0.0;
static LARGE_INTEGER g_expLast = {};
static float g_expFox = 0.0f;   // last Fox exposure (menu)
static float g_expNight = 0.0f;          // night limit strength (0 = off: exposure alone cannot tell night from overcast / shade)
static float g_expNightAllow = 3.0f;     // exposure may rise this many times above the daytime one before the night limit darkens
// ADR-0063 am. 3 (2026-10-28, human: "at night is way to light (moon is producing way to light), and eye adaption is not
// wokring"): Fox lifts a moonlit night ~7 stops, to about a day's brightness (its exposure 0.004-0.03 at night, 5e-5-2e-4 by
// day, 2026-10 logs); the night limit above took back half a stop. [exposure] night_darkness: how many stops darker than a clear
// day a night looks with eye adaptation NATURAL or HUMAN, by the time of day (g_atmo.day), never more than Fox lifted it above
// the day's exposure (the lowest seen by day this session, else kExpNightDayRef). 0 = off (the night limit above then applies).
static float g_expNightDark = 3.0f;
static float g_expDayLit = 0.0f;               // the lowest Fox exposure seen in full day this session (0 = none yet)
static const float kExpNightDayRef = 4.0e-5f;  // a clear day's exposure when none was seen yet (3e-5 .. 2e-4 in the logs)
static float g_expNightShown = 0.0f;           // the last night darkening (stops), for the log

// The night's darkening in stops for Fox's exposure `fox`: night_darkness x the night's weight, at most Fox's lift above the
// day's exposure. 0 by day, without a time of day, or with night_darkness 0.
static double exposure_night_stops(float fox)
{
    if (g_atmo.todHours < 0.0f || !(fox > 0.0f))
    {
        g_expNightShown = 0.0f;
        return 0.0;
    }
    const float day = g_atmo.day < 0.0f ? 0.0f : (g_atmo.day > 1.0f ? 1.0f : g_atmo.day);
    if (day > 0.99f && (g_expDayLit <= 0.0f || fox < g_expDayLit))
    {
        g_expDayLit = fox;
    }
    if (!(g_expNightDark > 0.0f))
    {
        g_expNightShown = 0.0f;
        return 0.0;
    }
    const double ref = g_expDayLit > 0.0f ? (double)g_expDayLit : (double)kExpNightDayRef;
    double stops = (double)g_expNightDark * (1.0 - (double)day);
    const double lift = log2((double)fox / ref);
    stops = stops > lift ? lift : stops;
    stops = stops < 0.0 ? 0.0 : stops;
    g_expNightShown = (float)stops;
    return stops;
}
// Eye adaptation OFF (2026-10-22, human: "can we add a off option to the eye adjustment setting, with a exposure slider? that
// way we can manage better the lighting"): a fixed exposure. Fox exposes every light by its own auto exposure (cPSScene
// [23].z); the combine multiplies by fixed / Fox's, so the picture's exposure stays put whatever the game's meter does (its
// meter still sees the vanilla image: the factor comes after it). [exposure] fixed, fixed_ev (EV 0 = a clear day, 8e-5).
static int g_expFixed = 0;
static float g_expFixedEv = 0.0f;
static const float kExpFixedRef = 8.0e-5f;   // Fox's exposure on a clear day (7.1e-5 .. 1.1e-4 in the 2026-10 snapshots)
// Eye adaptation HUMAN (ADR-0063 H1, 2026-10-25, off by default): our own centre-weighted meter after the combine, the eye makes
// up only part of a change, fast to brighter and slow (two steps) to darker light (mgsvcs_eye.h)
static int g_expHuman = 0;
static float eye_human_factor(float fox);
static void eye_meter_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth);
static void eye_readback(ID3D11DeviceContext* ctx);
// ADR-0070 am. 5: with the lighting add-on the eye factor goes into our grade copy (mgsvcs_eye.h)
static ID3D11PixelShader* eye_grade_ps(ID3D11DeviceContext* ctx);
static void eye_grade_bind(ID3D11DeviceContext* ctx);
static void companion_alias(void* ours, void* game);
static void companion_grade_twin(ID3D11DeviceContext* ctx, ID3D11PixelShader* ours);   // am. 6 (mgsvcs_nblight.h)
static void at_present(ID3D11DeviceContext* ctx, ID3D11Resource* backBuffer);   // mgsvcs_autotest.h: the test in companion mode
static int at_display_hdr(ID3D11Device* dev);   // mgsvcs_autotest.h: the game's display has Windows HDR on
static void fd_at_grade(ID3D11DeviceContext* ctx, ID3D11PixelShader* shader);   // mgsvcs_filterdump.h (ADR-0073 S0)
static void nbw_frame(ID3D11DeviceContext* ctx);   // ADR-0071 am. 1 (mgsvcs_rt_water.h): the water's rays to the lighting add-on
// am. 9 (2026-10-28, human: "Filter not working yet"): what the game's grade was drawn with, counted for a 10 s log line
static volatile LONG g_gradeBindFilter = 0, g_gradeBindCopy = 0, g_gradeBindGame = 0;
static void vg2_readback(ID3D11DeviceContext* ctx);   // ADR-0068 V2 (mgsvcs_vgi2.h): the pool's fill for the menu / log
static float g_expDay = 0.0f;            // daytime exposure: INI day_exposure, or the lowest seen this session (0 = not yet)
static int g_expDayFixed = 0;
static float g_vxAoContact = 0.5f;          // screen-space AO kept (contact detail) while the voxel AO runs
static float g_vxAmbKeep = 1.0f;            // Fox probe ambient kept while RTGI + voxel lighting run (it contains baked bounce)
static int g_vxWaterRefl = 1;               // voxel reflections behind the water SSR (ocean, river v3)
static float g_skyTakeover = 0.0f;          // ambient takeover (ADR-0039): Fox's baked probe ambient replaced by its sky light (0 = Fox)
static volatile int g_vxPathTrace = 1;      // voxel path tracing (ADR-0039): voxels lit by traced sky + unlimited bounce, no Fox ambient
static float g_vxPtBlend = 0.15f;           // path tracing: share of the new frame in the world-space average (0.15 = about 0.1 s)
static float g_vxPtReach = 40.0f;           // path tracing: ray length (m); rays that get this far see the sky
static ID3D11ShaderResourceView* g_skyMapSrv = NULL;   // Fox's sky irradiance map (g_sphericalMaps), captured at SkyLight_Encode
static ID3D11Buffer* g_skyObjCopy = NULL;              // copy of Fox's cPSObject (b5) at that draw (sky map rect scale)
static DWORD g_skyCapTick = 0;
static volatile int g_nfLive = 1;          // near-field traced ambient (ADR-0039 "near traced, far Fox"): replaces the voxel AO multiply
static float g_nfMix = 0.0f;                // 0 = Fox's ambient x traced ratio (B2), 1 = our light up close + Fox beyond (B)
static float g_nfReach = 12.0f;             // near-field cone length (m)
static volatile DWORD g_nfRanTick = 0;      // last frame the near-field pass ran (the RTGI gather then adds nothing: no double bounce)
static float g_vlEye[3] = { 0.0f, 0.0f, 0.0f };   // eye the lit grid (g_vl2Srv) was built around, last voxel lighting run
static int g_vlEyeValid = 0;
static volatile int g_vxPtPixels = 1;      // path-traced ambient on screen: Fox's ambient off, the voxel gather (sky + hits) replaces it
static int pt_pixels_on(void);
static int g_llsSpot = 1;                   // our copy of Fox's spot light without shadow map (the flashlight): shadows
static ID3D11ShaderResourceView* g_vxLitFinalSrv = NULL;   // lit voxel grid of this frame (after the second bounce): water reads it
static volatile DWORD g_vxLitTick = 0;
static float g_vxSsShare = 0.6f;           // share of the screen-space GI bounce kept while RTGI runs
static float g_lampMemSec = 8.0f;           // lamp memory: seconds a lamp keeps lighting the voxels after Fox stops drawing it
static float g_vxMultiBounce = 0.6f;        // second bounce in the voxel lighting (0 = off)
static float g_vxSunScale = 1.0f;
static float g_vxSkyScale = 1.0f;
static float g_vxLampScale = 1.0f;
static ID3D11Buffer* g_lampBuf = NULL;           // 32 x 144 bytes: cPSLight of each lamp drawn this frame
static ID3D11UnorderedAccessView* g_lampUav = NULL;
static ID3D11ShaderResourceView* g_lampSrv = NULL;
static volatile LONG g_lampNext[4] = { 0, 0, 0, 0 };   // per list: 0 SS points, 1 SS spots, 2 NA spots, 3 NA points
static volatile LONG g_lampSeen = 0;          // lamps captured (menu)
static volatile LONG g_lampSeenSpot = 0;
static std::unordered_map<void*, int>* g_lampTypes = NULL;   // Fox light PS -> list, classified at creation by its source name
static SRWLOCK g_lampLock = SRWLOCK_INIT;
static int g_lampLogged = 0;
           // contrast of the darkening
static volatile int g_vxAoLive = 0;         // ray-traced AO against the voxel world (ADR-0038 step 2): [voxel_gi] rt_ao
static float g_vxAoStrength = 1.0f;         // 0..1
static float g_vxAoRadius = 12.0f;           // metres
static int g_rcEnable = 0;
static int g_svEnable = 0;               // sky shadowing from the cache: [radiance_cache] sky_occlusion
static volatile int g_svLive = 0;
static volatile int g_svFailed = 0;
static float g_svStrength = 1.0f;       // 0..1 how much the sky visibility darkens ambient
static volatile int g_rcLive = 0;
static volatile int g_rcDebug = 0;   // paint the cache into the GI target (F3 "bounce only" view)
static volatile int g_rcFailed = 0;
static int g_shaftEnable = 0;
static volatile int g_shaftLive = 0;
static volatile int g_shaftFailed = 0;
static float g_shaftIntensity = 2.0f;  // scale on the scattered sunlight
static float g_shaftDensity = 0.0008f; // clear-air haze extinction (1/m), added to Fox's own fog
static float g_shaftFogScale = 1.5f;   // exponent on Fox's fog transmittance (1 = Fox's density, higher = denser)
static float g_shaftNight = 0.7f;      // 0..1 lift of moonlight toward a daylight level
static float g_shaftAniso = 0.55f;     // Henyey-Greenstein g (forward scattering)
static float g_shaftDist = 80.0f;      // march length limit (m)
static int g_shaftSteps = 16;
static float g_shaftExtinction = 0.5f; // fraction of the haze's own extinction applied to the scene
static int g_giEnable = 0;
static volatile int g_giLive = 0;
static int g_giHotkey = VK_F3;
static float g_giIntensity = 1.5f;   // [gi] intensity: 1.5 measured against the offline reference (ADR-0044 A2; 6 = 1.56x)
static float g_giRadius = 5.0f;
static int g_giSteps = 20;
static int g_giRotations = 4;
static float g_giThickness = 1.0f;
static float g_giExp = 1.0f;
static float g_giBackface = 0.0f;
static volatile int g_giFailed = 0;
static int g_giAoIndirect = 1;
static float g_giSaturation = 1.0f;          // bounce colour boost at equal brightness (1 = physical)
static int g_giAoSource = 2;                 // 0 = GTAO/Fox AO input, 1 = visibility bitmask, 2 = both
static float g_giAoStrength = 1.0f;          // power on the bitmask AO
static float g_giMultiBounce = 0.5f;         // 0..1 last frame's bounce fed back into the gather
static float g_giAmbient = 1.0f;             // scale on non-sun diffuse (ambient + lamps); needs the sun split
static int g_toneCurve = 1;                  // 0 = Fox TppTonemap, 1 = Gran Turismo (Uchimura) curve
static float g_gtMax = 1.0f;                 // GT: max brightness P
static float g_gtContrast = 1.0f;            // GT: contrast a
static float g_gtLinStart = 0.22f;           // GT: linear section start m
static float g_gtLinLength = 0.4f;           // GT: linear section length l
static float g_gtBlack = 1.33f;              // GT: black tightness c
static float g_gtPedestal = 0.0f;            // GT: pedestal b
static volatile int g_giNeedClear = 0;       // new GI targets: clear before first use (feedback)              // AO only on indirect light (needs contact shadows for the sun split)
static volatile int g_csSunFresh = 0;       // contact-shadow redirect produced this frame's sun-only light
static ID3D11PixelShader* g_toneOrigPs = NULL;
static ID3D11PixelShader* g_toneAltPs = NULL;
// S2 (ADR-0044 amendment 2026-10-17 (2)): Fox's RAIN lighting combine DR_TonemapRainFilter_ps [0] and its _NoIR variant [1],
// and our copies of them (src/shaders/replacements/<hash>-ps_replace.hlsl: the normal combine copy + Fox's rain sheen, checked
// against Fox's DXBC by tests/emu/run_rain_emu.bat), swapped in exactly like the normal combine, so our layers stay on in rain.
static ID3D11PixelShader* g_rainOrigPs[2] = { NULL, NULL };
static ID3D11PixelShader* g_rainAltPs[2] = { NULL, NULL };
static ID3D11PixelShader* g_rainDebugPs[2] = { NULL, NULL };
static ID3D11PixelShader* g_rainGiPs[2] = { NULL, NULL };
static int g_rainCopy = 1;           // [tonemap] rain_copy: start with our rain copies (1) or Fox's (0); the copies always
                                     // compile when Fox creates its rain combine, so the menu switch works either way (a
                                     // deploy resets this key: S2 test 2026-10-18 ran without it)
static int g_rainCompiled = 0;       // bit per variant [0] / [1] that compiled
static int g_rainBindLogged = 0;
// Fox's lighting combine as this draw's pixel shader: the normal one, or (S2 on) the rain one. The draw handlers that feed our
// combine copy (b12 settings, GI / shafts / caustics) key on this.
static inline int fox_combine_ps(ID3D11PixelShader* ps)
{
    return ps != NULL && (ps == g_toneOrigPs || (g_rainCopy && (ps == g_rainOrigPs[0] || ps == g_rainOrigPs[1])));
}
static ID3D11Device* g_toneDevice = NULL;
static int g_toneBindLogged = 0;
static int g_bloomCapturedLogged = 0;
static int g_bloomPsBindLogged = 0;
static int g_bloomExtractBindsLogged = 0;
static UINT g_bloomExtractSlot = 0;
static UINT g_bloomTexSlot = 2;
static UINT g_bloomImageSlot = 0;
static UINT g_gradeLutSlot = 1;
static UINT g_gradeSamplerSlot = 0;
static int g_bloomGradeBindsLogged = 0;
static int g_bloomGradeCapturedLogged = 0;
static int g_bloomGradePsBindLogged = 0;
static ID3D11PixelShader* g_bloomOrigPs = NULL;
static ID3D11PixelShader* g_bloomAltPs = NULL;
static ID3D11Device* g_bloomAltDevice = NULL;
static int g_bloomBlurHCapturedLogged = 0;
static int g_bloomBlurVCapturedLogged = 0;
static int g_bloomBlurHBindLogged = 0;
static int g_bloomBlurVBindLogged = 0;
static UINT g_bloomBlurSlot = 0;
static ID3D11PixelShader* g_bloomBlurHOrigPs = NULL;
static ID3D11PixelShader* g_bloomBlurHAltPs = NULL;
static ID3D11PixelShader* g_bloomBlurVOrigPs = NULL;
static ID3D11PixelShader* g_bloomBlurVAltPs = NULL;
static ID3D11Device* g_bloomBlurDevice = NULL;
static ID3D11PixelShader* g_bloomGradeOrigPs = NULL;
static ID3D11PixelShader* g_bloomGradeAltPs = NULL;
static ID3D11Device* g_bloomGradeDevice = NULL;
static int g_aoBindsLogged = 0;
static UINT g_aoDepthSlot = 0;
static UINT g_aoNormalSlot = 1;
static UINT g_aoReflectSlot = 2;
static int g_aoSlotsOk = 0;
static int g_inCreateMagenta = 0;
static ID3D11PixelShader* g_magentaPs = NULL;
static ID3D11Device* g_magentaDevice = NULL;
static ID3D11PixelShader* g_aoProbePs = NULL;
static ID3D11PixelShader* g_aoOrigPs = NULL;
static ID3D11Device* g_aoProbeDevice = NULL;
static ID3D11ComputeShader* g_aoProbeCs = NULL;
static ID3D11ComputeShader* g_aoOrigCs = NULL;
static ID3D11Device* g_aoCsDevice = NULL;
static int g_simpleReplaceCount = 0;
static int g_aoGenerateCapturedLogged = 0;
static int g_aoUpsampleCapturedLogged = 0;
static int g_aoPsBindLogged = 0;
static int g_aoCsBindLogged = 0;
static const SIZE_T kSimplePsMaxBytes = 4096;
static const uint64_t kAoGeneratePsHash = 0x5d24a5d512d7ed88ull;
static const uint64_t kAoUpsampleCsHash = 0x627c7dcb7f702d48ull;
static const uint64_t kBloomExtractPsHash = 0xc852433179703cedull;
static const uint64_t kBloomBlurHPsHash = 0xe0d3afb9baf01d49ull;
static const uint64_t kBloomBlurVPsHash = 0x6630cf9525bb2503ull;
static const uint64_t kBloomGradePsHash = 0x47d41359f6b415ceull;
static const uint64_t kBlitPsHash = 0x4ec0a8a72d2b4f2cull;
// ADR-0024 step (a): DLAA observe. Names from Nexus 2615 source (LIKELY); hashes VERIFIED created.
static const uint64_t kDlaaVelocityPsHash = 0x6c3754e98c3381c0ull;
static const uint64_t kDlaaFxaaPsHash = 0xb728ad3ba40157d9ull;
static int g_dlaaObserve = 0;
// ADR-0024 step (b): F7 replaces the FXAA output with a picture of Fox's object-velocity map.
static int g_dlaaDebugView = 0;
static volatile int g_dlaaDebugLive = 0;
static int g_dlaaHotkey = VK_F7;
static const UINT kDlaaDebugSlot = 10;
static ID3D11ShaderResourceView* volatile g_dlaaVelSrv = NULL;
// View 2: the velocity pass's own output (rt0). Nexus 2615 feeds it to DLSS as full motion
// (camera + objects), same 0.5-centred b/a encoding as t3 (LIKELY).
static ID3D11ShaderResourceView* volatile g_dlaaMotionSrv = NULL;
static ID3D11Resource* g_dlaaMotionRes = NULL;
// ADR-0024 step (c): log cPSScene (cb2, 480 B) as uploaded by the CPU, at the velocity draw.
static int g_dlaaCamera = 0;
// ADR-0024 step (f-lite): DLAA after FXAA. enable=1 arms it; F6 toggles it live (A/B vs FXAA).
static int g_dlaaEnable = 0;
static volatile int g_dlaaLive = 0;
static volatile int g_dlaaResetNext = 1;
static int g_dlaaToggleKey = VK_F6;
// 1 = feed DLAA FXAA's input (sharper, FXAA effectively replaced); 0 = FXAA's output.
static int g_dlaaInput = 1;
// 1 = float camera motion from cPSScene (step e); 0 = Fox's 8-bit rt0 motion only.
static int g_dlaaMotionPrecise = 1;
// Float velocity: create Fox's velocity textures (creation numbers, VERIFIED stable #6/#7 at
// 2560x1440 over two launches 2026-10-04) as RGBA16F instead of BGRA8, and remap their views.
static int g_dlaaFloatVel = 0;
// Step (d): sub-pixel camera jitter (Halton 2,3, 16 phases) written into the main-camera cPSScene
// uploads; DLAA is told the offset. jitter_object_fix adds the offset back to Fox's object motion.
static int g_dlaaJitter = 1;
static int g_dlaaJitterObjFix = 1;
// Jitter v2 (after two load hangs with global upload patching): per-draw private cPSScene copies,
// only for classified scene shaders on the main depth at full viewport, only while DLAA is live.
// Follows the Nexus 2615 design (SceneJitterDraw / projection_jitter_runtime.hpp).
static volatile LONG g_jitterFrame = 1;      // advances at each velocity draw (record order)
static volatile LONG g_jitteredDraws = 0;    // geometry draws jittered since the last velocity draw
static volatile LONG g_frameJitterIdx = 0;   // index the frame just closed by the velocity draw used (0 = none)
static volatile DWORD g_lastDlaaEvalTick = 0;
static ID3D11Resource* volatile g_mainDepth = NULL;
static volatile LONG g_jitterMisses = 0;
static volatile int g_dlaaJitterOk = 1;
// Jitter probe (diagnostic, [dlaa] probe = 1): which jitter index the object-velocity draws and the
// other jittered draws actually used, and what the object-velocity texture really contains.
static int g_dlaaProbe = 0;
// Fox's draws of a frame are recorded after that frame's camera-velocity draw (which closes the frame
// label), so the geometry carries the jitter of label+1. Measured 2026-10-06: object velocity matches
// -j[label+1] in 119 of 188 probe lines (offset 0: 4). DLAA must be told the same index.
static int g_dlaaJitterOffset = 1;
// Fox's 8x8 g_tex_mesh dither (VERIFIED River Africa capture EID 1568 t15, 2026-10-11): BGRA8, R = 4 * Bayer rank + 1,
// G = B = 1, A = 64; 52 of 62 G-buffer PS read it at SV_Position / 8 (point wrap) for their dithered fade / alpha test.
// A fixed pattern survives DLAA as dots (foliage, hair). pt-pc (P.T. port, MIT, docs/upscaling.md Frame 2) steps each
// pixel's rank by 39 a frame (mod 64, odd and about 64 / phi) so the history averages all 64 references.
static int g_dlaaDitherRotate = 1;
static ID3D11Texture2D* volatile g_meshDitherTex = NULL;
static unsigned char g_meshDitherRank[64];
static LONG g_meshDitherShift = 0;          // shift currently in the texture (immediate context only)
static LONG g_meshDitherFrame = 0;
// History reset on a camera cut (pt-pc: 3 m or 45 degrees).
static int g_dlaaCutReset = 1;
static unsigned g_dlaaPreset = 0;
static volatile LONG g_probeObjByIdx[64];
static volatile LONG g_probeGbByIdx[64];
static volatile LONG g_probeLines = 0;
// DLAA pipeline counters (logged by the probe once a second): where does the post-FXAA step stop?
static volatile LONG g_dbgFxaaSeen = 0;    // FXAA draws that reached the DLAA hook
static volatile LONG g_dbgSched = 0;       // successful cuts (action queued)
static volatile LONG g_dbgRun = 0;         // actions executed on the immediate context
static volatile LONG g_dbgSkip[6];         // schedule early-outs: 0 state, 1 no finish fn, 2 no rtv/depth, 3 cut failed
// DLAA health (logged every 5 s while [dlaa] probe = 1): why the history was reset, and whether the camera block
// our jitter copies are built from is fresh.
static volatile LONG g_dbgCuts = 0;            // real camera cuts (jump held for two frames)
static volatile LONG g_dbgCutBounce = 0;       // jump that bounced back next frame: alternating camera data, not a cut
static volatile LONG g_dbgFlips = 0;           // DLAA frames whose jitter state changed (no reset any more)
static volatile LONG g_dbgStaleVel = 0;        // velocity draws that reused the previous upload (no new cb2 captured)
static volatile LONG g_dbgSceneUploads = 0;    // cPSScene uploads captured
static volatile LONG g_dbgMapLost = 0;         // scene-cb Map not tracked (more than 4 maps open on one thread)
static volatile LONG g_dbgUnmapUnmatched = 0;  // Unmap of a scene cb whose Map was not seen
static volatile LONG g_dbgTessDraws = 0;       // sampled main-view draws with a domain shader (jitter does not reach it)
static volatile LONG g_dbgUnjitDraws = 0;      // sampled main-view draws by a scene VS the classifier could not prove
static volatile LONG g_screenW = 0;
static volatile LONG g_screenH = 0;
// Default: only #6 (object velocity t3). #7 (rt0) also feeds Fox's motion blur; our float camera
// motion already covers the static world, so it stays 8-bit. -1 = unused slot.
static LONG g_dlaaFloatVelNumbers[2] = { 6, -1 };
static ID3D11PixelShader* g_dlaaDebugPs = NULL;
static ID3D11Device* g_dlaaDebugDevice = NULL;
static ID3D11PixelShader* g_dlaaVelPs = NULL;
static ID3D11PixelShader* g_dlaaFxaaPs = NULL;
// Last PS bound on this thread's context (deferred contexts are recorded on one thread each).
static __declspec(thread) ID3D11DeviceContext* t_lastPsCtx = NULL;
static __declspec(thread) ID3D11PixelShader* t_lastPs = NULL;
static __declspec(thread) ID3D11DeviceContext* t_lastVsCtx = NULL;
static __declspec(thread) ID3D11VertexShader* t_lastVs = NULL;

static int ao_armed(void)
{
    return g_aoProbe || g_aoEnable;
}

static int bloom_armed(void)
{
    return g_bloomProbe || g_bloomEnable;
}

static int grade_armed(void)
{
    return g_gradeProbe || g_gradeEnable;
}

static int cs_armed(void)
{
    return g_csEnable;
}

static int smaa_armed(void)
{
    return g_smaaEnable;
}

static int sun_armed(void)
{
    return g_sunEnable;
}

static int lls_armed(void)
{
    return g_llsEnable;
}

static int vx_armed(void)
{
    return g_vxEnable;
}

static int tone_armed(void)
{
    return g_toneProbe;
}

static int gi_armed(void)
{
    return g_giEnable && tone_armed();   // GI lives in our copy of the lighting combine
}

static int water_armed(void);   // mgsvcs_water.h
static int water_combine_wanted(void);   // mgsvcs_water.h: caustics / waterline weathering in the combine

// Our combine copy carries several independent effects (GI, light shafts, water caustics + waterline weathering).
// It is compiled and bound for any of them; each one runs on its own switch (ADR-0035 A1).
static int combine_ext_armed(void)
{
    return tone_armed() && (g_giEnable || g_shaftEnable || water_armed());
}

static int combine_extras_live(void)
{
    return (g_giLive && !g_giFailed) || (g_shaftLive && !g_shaftFailed) || (g_svLive && !g_svFailed) || (g_vxLive && g_vxGiLive) ||
        water_combine_wanted();
}

static int hud_armed(void)
{
    return g_statusHud;
}

static int dlaa_armed(void)
{
    return g_dlaaObserve || g_dlaaDebugView || g_dlaaCamera || g_dlaaEnable;
}

static void water_on_create_ps(const void* bytecode, SIZE_T length, ID3D11PixelShader* ps);
static void water_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs);
static void ground_on_create_ps(ID3D11PixelShader* ps, uint64_t h);   // ADR-0043 footprints
static void ground_note_gbuffer(ID3D11DeviceContext* ctx);
static void ground_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs);
static int ground_terrain_draw(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance);
static int grass_draw(ID3D11DeviceContext* ctx, void* fn, UINT count, UINT instances, UINT start, INT base,
    UINT startInstance);   // ADR-0065 G1 grass (mgsvcs_grass.h)
static void grass_note_terrain(ID3D11DeviceContext* ctx);
static void grass_on_finish(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void grass_before_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void grass_after_execute(ID3D11DeviceContext* ctx, ID3D11CommandList* list);
static void bike_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data);   // motorcycle layer
static void bike_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res);
static const void* bike_lf_update(ID3D11Resource* res, const D3D11_BOX* box, const void* data, float* scratch);   // bike lights
static void w1_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data);   // ADR-0056 W1 probe
static void w1_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res);
static void w1_probe_draw(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT start, INT base);
static void w1_probe_frame(void);
static void pg_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data);   // ADR-0064 am. 14
static void pg_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res);
static void fps_track_map(ID3D11DeviceContext* ctx, ID3D11Resource* res, D3D11_MAP type, void* data);   // ADR-0076 F0 probe
static void fps_on_unmap(ID3D11DeviceContext* ctx, ID3D11Resource* res);
static void fps_note_draw(ID3D11DeviceContext* ctx, UINT count);
static void fps_frame(void);
static void diag_note_sun(ID3D11DeviceContext* ctx);   // diagnostics (mgsvcs_diag.h): the game's sun shadow set-up
static void diag_tick(ID3D11DeviceContext* ctx);
static void bike_note_draw(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base);
static void bike_icon_on_create(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init,
    ID3D11Texture2D* tex);   // motorcycle: finds the game's vehicle icon atlas
static void ground_decal_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance);
static void ground_under_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance);
// ADR-0075 character light (mgsvcs_charlight.h)
static void cl_on_create_vs(const void* bytecode, SIZE_T length, ID3D11VertexShader* vs);
static void cl_on_create_ps(ID3D11PixelShader* ps, uint64_t hash);
static void cl_note_draw(ID3D11DeviceContext* ctx);
static void cl_on_bind_ps(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps);
static void cl_after_velocity(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance);
static void cl_present(void);
static void tblend_note_terrain(ID3D11DeviceContext* ctx);   // ADR-0072 terrain blending (mgsvcs_terrain_blend.h)
static void tblend_before_draw(void);
static void tblend_after_draw(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance);
static void tblend_mask_replay(ID3D11DeviceContext* ctx, void* fn, int instanced, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance, int jitter);   // also from ground_terrain_draw (the relief's carved terrain)
static void tblend_on_finish(ID3D11DeviceContext* ctx);   // ADR-0072 terrain over: per command list

static int hair_armed(void);   // mgsvcs_hair.h

static int replacements_armed(void)
{
    return ao_armed() || bloom_armed() || grade_armed() || tone_armed() || smaa_armed() || cs_armed() || gi_armed() || hud_armed() ||
        dlaa_armed() || water_armed() || g_menuEnable || sun_armed() || lls_armed() || vx_armed() || hair_armed();
}

static void log_core(const char* line);

#include "mgsvcs_hair.h"   // hair: soft edges + our hair shader (side project "Snake's hair"); uses the DLAA globals above
static void hair_groom_after_execute(ID3D11DeviceContext* imm);   // mgsvcs_hairgroom.h (strand hair test)
static void bike_icon_after_blit(ID3D11DeviceContext* ctx);   // mgsvcs_bike_icon.h: vehicle-icon readback (immediate only)
static void dog_icon_after_blit(ID3D11DeviceContext* ctx);    // mgsvcs_dog_icon.h: dog-icon readback (immediate only)

static const char kMagentaPsSrc[] =
    "float4 main(float4 position : SV_Position) : SV_Target\n"
    "{\n"
    "    return float4(1.0, 0.0, 1.0, 1.0 * saturate(position.w));\n"
    "}\n";

// Keep in sync with src/shaders/replacements/5d24a5d512d7ed88-ps_replace.hlsl
static const char kAoProbePsSrc[] =
    "float4 main(float4 position : SV_Position) : SV_Target\n"
    "{\n"
    "    return float4(0.0, 0.0, 0.0, saturate(position.w));\n"
    "}\n";

// Keep in sync with src/shaders/replacements/627c7dcb7f702d48-cs_replace.hlsl
static const char kAoProbeCsSrc[] =
    "RWTexture2D<float> resultBuffer : register(u0);\n"
    "[numthreads(16, 16, 1)]\n"
    "void main(uint3 id : SV_DispatchThreadID)\n"
    "{\n"
    "    resultBuffer[id.xy] = 0.0;\n"
    "}\n";

static int is_simple_small_ps(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    UINT type;
    int color0 = 0;

    if (bytecode == NULL || length == 0 || length >= kSimplePsMaxBytes)
    {
        return 0;
    }
    if (FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return 0;
    }
    if (FAILED(refl->GetDesc(&desc)))
    {
        refl->Release();
        return 0;
    }
    type = D3D11_SHVER_GET_TYPE(desc.Version);
    if (type != D3D11_SHVER_PIXEL_SHADER)
    {
        refl->Release();
        return 0;
    }
    for (i = 0; i < desc.OutputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC p = {};
        if (FAILED(refl->GetOutputParameterDesc(i, &p)))
        {
            refl->Release();
            return 0;
        }
        if (p.SystemValueType == D3D_NAME_DEPTH ||
            p.SystemValueType == D3D_NAME_COVERAGE ||
            p.SystemValueType == D3D_NAME_DEPTH_GREATER_EQUAL ||
            p.SystemValueType == D3D_NAME_DEPTH_LESS_EQUAL)
        {
            refl->Release();
            return 0;
        }
        if (p.SystemValueType == D3D_NAME_TARGET)
        {
            if (p.SemanticIndex != 0)
            {
                refl->Release();
                return 0;
            }
            color0 = 1;
        }
    }
    refl->Release();
    return color0;
}

static ID3D11PixelShader* magenta_ps_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_magentaPs != NULL && g_magentaDevice == device)
    {
        return g_magentaPs;
    }
    if (g_magentaPs != NULL)
    {
        g_magentaPs->Release();
        g_magentaPs = NULL;
        g_magentaDevice = NULL;
    }
    if (FAILED(D3DCompile(kMagentaPsSrc, strlen(kMagentaPsSrc), NULL, NULL, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        if (err)
        {
            err->Release();
        }
        log_core("mgsvcs_core: magenta PS compile failed");
        return NULL;
    }
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: magenta PS create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_magentaPs = ps;
    g_magentaDevice = device;
    return g_magentaPs;
}

// Object velocity (Fox t3 on 6c3754e98c3381c0), BGRA8. Decode per Nexus 2615 source (LIKELY):
// r = moving-object weight, b/a = screen motion encoded 0.5 = still, +-0.5 = +-64 px.
// Red = object mask, green/blue = |motion| x/y (x8, so 8 px already saturates).
static const char kDlaaDebugPsSrc[] =
    "Texture2D<float4> inVelocity : register(t10);\n"
    "float4 main(float4 position : SV_Position) : SV_Target\n"
    "{\n"
    "    float4 v = inVelocity.Load(int3(position.xy, 0));\n"
    "    float2 m = abs(v.ba - 0.5) * 8.0;\n"
    "    return float4(v.r, saturate(m.x), saturate(m.y), 1.0);\n"
    "}\n";

static ID3D11PixelShader* dlaa_debug_ps_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_dlaaDebugPs != NULL && g_dlaaDebugDevice == device)
    {
        return g_dlaaDebugPs;
    }
    if (FAILED(D3DCompile(kDlaaDebugPsSrc, strlen(kDlaaDebugPsSrc), "dlaa_velocity_debug", NULL, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        if (err)
        {
            log_core((const char*)err->GetBufferPointer());
            err->Release();
        }
        log_core("mgsvcs_core: dlaa debug PS compile failed");
        return NULL;
    }
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: dlaa debug PS create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    // Old device's shader is leaked on purpose: a deferred context may still reference it.
    g_dlaaDebugPs = ps;
    g_dlaaDebugDevice = device;
    log_core("mgsvcs_core: dlaa velocity debug PS compiled");
    return g_dlaaDebugPs;
}

static ID3D11PixelShader* ao_probe_ps_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_aoProbePs != NULL && g_aoProbeDevice == device)
    {
        return g_aoProbePs;
    }
    if (g_aoProbePs != NULL)
    {
        g_aoProbePs->Release();
        g_aoProbePs = NULL;
        g_aoProbeDevice = NULL;
    }
    if (FAILED(D3DCompile(kAoProbePsSrc, strlen(kAoProbePsSrc), NULL, NULL, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        if (err)
        {
            err->Release();
        }
        log_core("mgsvcs_core: ao probe PS compile failed");
        return NULL;
    }
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: ao probe PS create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_aoProbePs = ps;
    g_aoProbeDevice = device;
    return g_aoProbePs;
}

static ID3D11ComputeShader* ao_probe_cs_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11ComputeShader* cs = NULL;

    if (device == NULL || g_origCreateCs == NULL)
    {
        return NULL;
    }
    if (g_aoProbeCs != NULL && g_aoCsDevice == device)
    {
        return g_aoProbeCs;
    }
    if (g_aoProbeCs != NULL)
    {
        g_aoProbeCs->Release();
        g_aoProbeCs = NULL;
        g_aoCsDevice = NULL;
    }
    if (FAILED(D3DCompile(kAoProbeCsSrc, strlen(kAoProbeCsSrc), NULL, NULL, NULL, "main",
            "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        if (err)
        {
            err->Release();
        }
        log_core("mgsvcs_core: ao probe CS compile failed");
        return NULL;
    }
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreateCs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &cs)) || cs == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: ao probe CS create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_aoProbeCs = cs;
    g_aoCsDevice = device;
    return g_aoProbeCs;
}

static void log_ao_generate_binds(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    char line[192];

    if (g_aoBindsLogged || bytecode == NULL || length == 0)
    {
        return;
    }
    g_aoBindsLogged = 1;
    if (FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        log_core("mgsvcs_core: ao generate reflect failed");
        return;
    }
    if (FAILED(refl->GetDesc(&desc)))
    {
        refl->Release();
        log_core("mgsvcs_core: ao generate reflect desc failed");
        return;
    }
    for (i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC b = {};
        if (FAILED(refl->GetResourceBindingDesc(i, &b)))
        {
            continue;
        }
        sprintf_s(line, sizeof(line), "mgsvcs_core: ao gen bind %s type=%u slot=%u",
            b.Name ? b.Name : "?", (unsigned)b.Type, (unsigned)b.BindPoint);
        log_core(line);
        if (b.Name != NULL && _stricmp(b.Name, "inDepthBuffer") == 0)
        {
            g_aoDepthSlot = b.BindPoint;
            g_aoSlotsOk |= 1;
        }
        if (b.Name != NULL && _stricmp(b.Name, "inNormalBuffer") == 0)
        {
            g_aoNormalSlot = b.BindPoint;
            g_aoSlotsOk |= 2;
        }
        if (b.Name != NULL && _stricmp(b.Name, "inReflectTex") == 0)
        {
            g_aoReflectSlot = b.BindPoint;
        }
    }
    refl->Release();
}

static char* read_whole_file(const char* path)
{
    HANDLE h;
    DWORD size = 0;
    DWORD nread = 0;
    char* buf;

    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return NULL;
    }
    size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 256 * 1024)
    {
        CloseHandle(h);
        return NULL;
    }
    buf = (char*)malloc((size_t)size + 1);
    if (buf == NULL)
    {
        CloseHandle(h);
        return NULL;
    }
    if (!ReadFile(h, buf, size, &nread, NULL) || nread != size)
    {
        free(buf);
        CloseHandle(h);
        return NULL;
    }
    CloseHandle(h);
    buf[size] = 0;
    return buf;
}

#include "mgsvcs_shadercache.h"   // bytecode cache for the core's shaders (load time)

static ID3D11PixelShader* ao_gtao_ps_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;
    char* src = NULL;
    char depth_slot[16];
    char normal_slot[16];
    char reflect_slot[16];
    char intensity[32];
    char radius[32];
    D3D_SHADER_MACRO macros[6];

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_aoProbePs != NULL && g_aoProbeDevice == device && !g_aoProbe)
    {
        return g_aoProbePs;
    }
    if (g_aoProbePs != NULL)
    {
        g_aoProbePs->Release();
        g_aoProbePs = NULL;
        g_aoProbeDevice = NULL;
    }
    src = read_whole_file("mgsvcs_shaders\\5d24a5d512d7ed88-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: ao gtao hlsl missing (mgsvcs_shaders\\5d24a5d512d7ed88-ps_replace.hlsl)");
        return NULL;
    }
    sprintf_s(depth_slot, sizeof(depth_slot), "%u", (unsigned)g_aoDepthSlot);
    sprintf_s(normal_slot, sizeof(normal_slot), "%u", (unsigned)g_aoNormalSlot);
    sprintf_s(reflect_slot, sizeof(reflect_slot), "%u", (unsigned)g_aoReflectSlot);
    sprintf_s(intensity, sizeof(intensity), "%f", g_aoIntensity);
    sprintf_s(radius, sizeof(radius), "%f", g_aoRadius);
    macros[0].Name = "MGSVCS_DEPTH_SLOT";
    macros[0].Definition = depth_slot;
    macros[1].Name = "MGSVCS_NORMAL_SLOT";
    macros[1].Definition = normal_slot;
    macros[2].Name = "MGSVCS_REFLECT_SLOT";
    macros[2].Definition = reflect_slot;
    macros[3].Name = "MGSVCS_AO_INTENSITY";
    macros[3].Definition = intensity;
    macros[4].Name = "MGSVCS_AO_RADIUS";
    macros[4].Definition = radius;
    macros[5].Name = NULL;
    macros[5].Definition = NULL;
    if (FAILED(sc_D3DCompile(src, strlen(src), "5d24a5d512d7ed88-ps_replace.hlsl", macros, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        log_core("mgsvcs_core: ao gtao compile failed");
        if (err)
        {
            log_core((const char*)err->GetBufferPointer());
            err->Release();
        }
        free(src);
        return NULL;
    }
    free(src);
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: ao gtao create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_aoProbePs = ps;
    g_aoProbeDevice = device;
    log_core("mgsvcs_core: ao gtao generate compiled");
    return g_aoProbePs;
}

static void log_bloom_extract_binds(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    char line[192];

    if (g_bloomExtractBindsLogged || bytecode == NULL || length == 0)
    {
        return;
    }
    g_bloomExtractBindsLogged = 1;
    if (FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        log_core("mgsvcs_core: bloom extract reflect failed");
        return;
    }
    if (FAILED(refl->GetDesc(&desc)))
    {
        refl->Release();
        return;
    }
    for (i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC b = {};
        if (FAILED(refl->GetResourceBindingDesc(i, &b)))
        {
            continue;
        }
        sprintf_s(line, sizeof(line), "mgsvcs_core: bloom extract bind %s type=%u slot=%u",
            b.Name ? b.Name : "?", (unsigned)b.Type, (unsigned)b.BindPoint);
        log_core(line);
        if (b.Name != NULL && _stricmp(b.Name, "inImage") == 0)
        {
            g_bloomExtractSlot = b.BindPoint;
        }
    }
    refl->Release();
}

static ID3D11PixelShader* bloom_extract_ps_for_device(ID3D11Device* device, int kill)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;
    char* src = NULL;
    char kill_def[4];
    char slot_def[16];
    char intensity_def[16];
    char threshold_def[16];
    D3D_SHADER_MACRO macros[5];

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_bloomAltPs != NULL && g_bloomAltDevice == device)
    {
        return g_bloomAltPs;
    }
    if (g_bloomAltPs != NULL)
    {
        g_bloomAltPs->Release();
        g_bloomAltPs = NULL;
        g_bloomAltDevice = NULL;
    }
    src = read_whole_file("mgsvcs_shaders\\c852433179703ced-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: bloom hlsl missing (mgsvcs_shaders\\c852433179703ced-ps_replace.hlsl)");
        return NULL;
    }
    sprintf_s(kill_def, sizeof(kill_def), "%d", kill ? 1 : 0);
    sprintf_s(slot_def, sizeof(slot_def), "%u", (unsigned)g_bloomExtractSlot);
    sprintf_s(intensity_def, sizeof(intensity_def), "%.3f", (double)g_bloomIntensity);
    sprintf_s(threshold_def, sizeof(threshold_def), "%.3f", (double)g_bloomThreshold);
    macros[0].Name = "MGSVCS_BLOOM_KILL";
    macros[0].Definition = kill_def;
    macros[1].Name = "MGSVCS_IMAGE_SLOT";
    macros[1].Definition = slot_def;
    macros[2].Name = "MGSVCS_BLOOM_INTENSITY";
    macros[2].Definition = intensity_def;
    macros[3].Name = "MGSVCS_BLOOM_THRESHOLD";
    macros[3].Definition = threshold_def;
    macros[4].Name = NULL;
    macros[4].Definition = NULL;
    if (FAILED(sc_D3DCompile(src, strlen(src), "c852433179703ced-ps_replace.hlsl", macros, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        log_core("mgsvcs_core: bloom extract compile failed");
        if (err)
        {
            log_core((const char*)err->GetBufferPointer());
            err->Release();
        }
        free(src);
        return NULL;
    }
    free(src);
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: bloom extract create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_bloomAltPs = ps;
    g_bloomAltDevice = device;
    log_core(kill ? "mgsvcs_core: bloom extract kill compiled" : "mgsvcs_core: bloom extract quality compiled");
    return g_bloomAltPs;
}

static void release_bloom_blur(void)
{
    if (g_bloomBlurHAltPs != NULL)
    {
        g_bloomBlurHAltPs->Release();
        g_bloomBlurHAltPs = NULL;
    }
    if (g_bloomBlurVAltPs != NULL)
    {
        g_bloomBlurVAltPs->Release();
        g_bloomBlurVAltPs = NULL;
    }
    g_bloomBlurDevice = NULL;
}

static int bloom_blur_compile_all(ID3D11Device* device)
{
    char* src = NULL;
    char slot_def[16];
    char intensity_def[16];
    int axis;
    int ok = 1;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return 0;
    }
    if (g_bloomBlurHAltPs != NULL && g_bloomBlurVAltPs != NULL && g_bloomBlurDevice == device)
    {
        return 1;
    }
    release_bloom_blur();
    src = read_whole_file("mgsvcs_shaders\\bloom_separable_ps.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: bloom hlsl missing (mgsvcs_shaders\\bloom_separable_ps.hlsl)");
        return 0;
    }
    sprintf_s(slot_def, sizeof(slot_def), "%u", (unsigned)g_bloomBlurSlot);
    sprintf_s(intensity_def, sizeof(intensity_def), "%.3f", (double)g_bloomIntensity);
    for (axis = 0; axis < 2 && ok; ++axis)
    {
        ID3DBlob* blob = NULL;
        ID3DBlob* err = NULL;
        ID3D11PixelShader* ps = NULL;
        D3D_SHADER_MACRO macros[4];
        char axis_def[4];

        sprintf_s(axis_def, sizeof(axis_def), "%d", axis);
        macros[0].Name = "MGSVCS_IMAGE_SLOT";
        macros[0].Definition = slot_def;
        macros[1].Name = "MGSVCS_BLOOM_AXIS";
        macros[1].Definition = axis_def;
        macros[2].Name = "MGSVCS_BLOOM_INTENSITY";
        macros[2].Definition = intensity_def;
        macros[3].Name = NULL;
        macros[3].Definition = NULL;
        if (FAILED(sc_D3DCompile(src, strlen(src), "bloom_separable_ps.hlsl", macros, NULL, "main",
                "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
        {
            log_core("mgsvcs_core: bloom convolution compile failed");
            if (err)
            {
                log_core((const char*)err->GetBufferPointer());
                err->Release();
            }
            ok = 0;
            break;
        }
        if (err)
        {
            err->Release();
        }
        g_inCreateMagenta = 1;
        if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
        {
            blob->Release();
            g_inCreateMagenta = 0;
            log_core("mgsvcs_core: bloom convolution create failed");
            ok = 0;
            break;
        }
        g_inCreateMagenta = 0;
        blob->Release();
        if (axis == 0)
        {
            g_bloomBlurHAltPs = ps;
        }
        else
        {
            g_bloomBlurVAltPs = ps;
        }
    }
    free(src);
    if (!ok)
    {
        release_bloom_blur();
        return 0;
    }
    g_bloomBlurDevice = device;
    log_core("mgsvcs_core: bloom separable convolution compiled");
    return 1;
}

static void log_blit_binds(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    char line[192];

    if (g_blitBindsLogged || bytecode == NULL || length == 0)
    {
        return;
    }
    g_blitBindsLogged = 1;
    if (FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        log_core("mgsvcs_core: blit reflect failed");
        return;
    }
    if (FAILED(refl->GetDesc(&desc)))
    {
        refl->Release();
        return;
    }
    for (i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC b = {};
        if (FAILED(refl->GetResourceBindingDesc(i, &b)))
        {
            continue;
        }
        sprintf_s(line, sizeof(line), "mgsvcs_core: blit bind %s type=%u slot=%u",
            b.Name ? b.Name : "?", (unsigned)b.Type, (unsigned)b.BindPoint);
        log_core(line);
        if (b.Name != NULL && _stricmp(b.Name, "inImage") == 0)
        {
            g_blitImageSlot = b.BindPoint;
        }
    }
    refl->Release();
}

static void release_blit_hud(void)
{
    int i;
    for (i = 0; i < 8; ++i)
    {
        if (g_blitHudPs[i] != NULL)
        {
            g_blitHudPs[i]->Release();
            g_blitHudPs[i] = NULL;
        }
    }
    g_blitHudDevice = NULL;
}

static int blit_hud_compile_all(ID3D11Device* device)
{
    char* src = NULL;
    char image_slot[16];
    int ao;
    int bloom;
    int grade;
    int ok = 1;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return 0;
    }
    if (g_blitHudPs[0] != NULL && g_blitHudDevice == device)
    {
        return 1;
    }
    release_blit_hud();
    src = read_whole_file("mgsvcs_shaders\\4ec0a8a72d2b4f2c-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: hud hlsl missing (mgsvcs_shaders\\4ec0a8a72d2b4f2c-ps_replace.hlsl)");
        return 0;
    }
    sprintf_s(image_slot, sizeof(image_slot), "%u", (unsigned)g_blitImageSlot);
    for (ao = 0; ao < 2 && ok; ++ao)
    {
        for (bloom = 0; bloom < 2 && ok; ++bloom)
        {
            for (grade = 0; grade < 2; ++grade)
            {
            ID3DBlob* blob = NULL;
            ID3DBlob* err = NULL;
            ID3D11PixelShader* ps = NULL;
            D3D_SHADER_MACRO macros[5];
            char ao_def[4];
            char bloom_def[4];
            char grade_def[4];
            int idx = ao * 4 + bloom * 2 + grade;

            sprintf_s(ao_def, sizeof(ao_def), "%d", ao);
            sprintf_s(bloom_def, sizeof(bloom_def), "%d", bloom);
            sprintf_s(grade_def, sizeof(grade_def), "%d", grade);
            macros[0].Name = "MGSVCS_IMAGE_SLOT";
            macros[0].Definition = image_slot;
            macros[1].Name = "MGSVCS_AO_ON";
            macros[1].Definition = ao_def;
            macros[2].Name = "MGSVCS_BLOOM_ON";
            macros[2].Definition = bloom_def;
            macros[3].Name = "MGSVCS_GRADE_ON";
            macros[3].Definition = grade_def;
            macros[4].Name = NULL;
            macros[4].Definition = NULL;
            if (FAILED(sc_D3DCompile(src, strlen(src), "4ec0a8a72d2b4f2c-ps_replace.hlsl", macros, NULL, "main",
                    "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
            {
                log_core("mgsvcs_core: hud compile failed");
                if (err)
                {
                    log_core((const char*)err->GetBufferPointer());
                    err->Release();
                }
                ok = 0;
                break;
            }
            if (err)
            {
                err->Release();
            }
            g_inCreateMagenta = 1;
            if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
            {
                blob->Release();
                g_inCreateMagenta = 0;
                log_core("mgsvcs_core: hud create failed");
                ok = 0;
                break;
            }
            g_inCreateMagenta = 0;
            blob->Release();
            g_blitHudPs[idx] = ps;
            }
        }
    }
    free(src);
    if (!ok)
    {
        release_blit_hud();
        return 0;
    }
    g_blitHudDevice = device;
    log_core("mgsvcs_core: status hud compiled (blit 4ec0a8a72d2b4f2c)");
    return 1;
}

static void log_bloom_grade_binds(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    char line[192];

    if (g_bloomGradeBindsLogged || bytecode == NULL || length == 0)
    {
        return;
    }
    g_bloomGradeBindsLogged = 1;
    if (FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        log_core("mgsvcs_core: bloom grade reflect failed");
        return;
    }
    if (FAILED(refl->GetDesc(&desc)))
    {
        refl->Release();
        return;
    }
    for (i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC b = {};
        if (FAILED(refl->GetResourceBindingDesc(i, &b)))
        {
            continue;
        }
        sprintf_s(line, sizeof(line), "mgsvcs_core: grade bind %s type=%u slot=%u",
            b.Name ? b.Name : "?", (unsigned)b.Type, (unsigned)b.BindPoint);
        log_core(line);
        if (b.Name != NULL && _stricmp(b.Name, "inBloom") == 0)
        {
            g_bloomTexSlot = b.BindPoint;
        }
        if (b.Name != NULL && _stricmp(b.Name, "inImage") == 0)
        {
            g_bloomImageSlot = b.BindPoint;
        }
        if (b.Name != NULL && (_stricmp(b.Name, "inColorLUT") == 0 || _stricmp(b.Name, "inColorLut") == 0))
        {
            g_gradeLutSlot = b.BindPoint;
        }
        if (b.Type == D3D_SIT_SAMPLER)
        {
            g_gradeSamplerSlot = b.BindPoint;
        }
    }
    refl->Release();
}

static ID3D11PixelShader* grade_ps_for_device(ID3D11Device* device)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;
    char* src = NULL;
    char slot_def[16];
    char bloom_slot_def[16];
    char lut_slot_def[16];
    char samp_slot_def[16];
    char contrast_def[16];
    char saturation_def[16];
    char dither_def[4];
    D3D_SHADER_MACRO macros[9];

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_bloomGradeAltPs != NULL && g_bloomGradeDevice == device)
    {
        return g_bloomGradeAltPs;
    }
    if (g_bloomGradeAltPs != NULL)
    {
        g_bloomGradeAltPs->Release();
        g_bloomGradeAltPs = NULL;
        g_bloomGradeDevice = NULL;
    }
    src = read_whole_file("mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: grade hlsl missing (mgsvcs_shaders\\47d41359f6b415ce-ps_replace.hlsl)");
        return NULL;
    }
    sprintf_s(slot_def, sizeof(slot_def), "%u", (unsigned)g_bloomImageSlot);
    sprintf_s(bloom_slot_def, sizeof(bloom_slot_def), "%u", (unsigned)g_bloomTexSlot);
    sprintf_s(lut_slot_def, sizeof(lut_slot_def), "%u", (unsigned)g_gradeLutSlot);
    sprintf_s(samp_slot_def, sizeof(samp_slot_def), "%u", (unsigned)g_gradeSamplerSlot);
    macros[0].Name = "MGSVCS_IMAGE_SLOT";
    macros[0].Definition = slot_def;
    macros[1].Name = "MGSVCS_BLOOM_SLOT";
    macros[1].Definition = bloom_slot_def;
    macros[2].Name = "MGSVCS_LUT_SLOT";
    macros[2].Definition = lut_slot_def;
    macros[3].Name = "MGSVCS_SAMPLER_SLOT";
    macros[3].Definition = samp_slot_def;
    sprintf_s(contrast_def, sizeof(contrast_def), "%.3f", (double)g_gradeContrast);
    sprintf_s(saturation_def, sizeof(saturation_def), "%.3f", (double)g_gradeSaturation);
    sprintf_s(dither_def, sizeof(dither_def), "%d", g_gradeDither ? 1 : 0);
    macros[4].Name = "MGSVCS_GRADE_CONTRAST";
    macros[4].Definition = contrast_def;
    macros[5].Name = "MGSVCS_GRADE_SATURATION";
    macros[5].Definition = saturation_def;
    macros[6].Name = "MGSVCS_GRADE_DITHER";
    macros[6].Definition = dither_def;
    macros[7].Name = "MGSVCS_EYE";   // ADR-0070 am. 5: the eye step with the lighting add-on (0: the bytecode as before)
    macros[7].Definition = g_companion ? "1" : "0";
    macros[8].Name = NULL;
    macros[8].Definition = NULL;
    if (FAILED(sc_D3DCompile(src, strlen(src), "47d41359f6b415ce-ps_replace.hlsl", macros, NULL, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        log_core("mgsvcs_core: grade skip-LUT compile failed");
        if (err)
        {
            log_core((const char*)err->GetBufferPointer());
            err->Release();
        }
        free(src);
        return NULL;
    }
    free(src);
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)) || ps == NULL)
    {
        blob->Release();
        g_inCreateMagenta = 0;
        log_core("mgsvcs_core: grade skip-LUT create failed");
        return NULL;
    }
    g_inCreateMagenta = 0;
    blob->Release();
    g_bloomGradeAltPs = ps;
    g_bloomGradeDevice = device;
    log_core("mgsvcs_core: grade v1 compiled");
    return g_bloomGradeAltPs;
}

static const char kVsSrc[] =
    "float4 main(uint vid : SV_VertexID) : SV_Position\n"
    "{\n"
    "    float2 uv = float2((vid << 1) & 2, vid & 2);\n"
    "    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n";

static const char kPsSrc[] =
    "cbuffer TintParams : register(b0) { float4 g_Tint; };\n"
    "float4 main(float4 position : SV_Position) : SV_Target\n"
    "{\n"
    "    return float4(saturate(g_Tint.rgb), saturate(g_Tint.a) * saturate(position.w));\n"
    "}\n";

struct OverlayResources
{
    ID3D11Device* device;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11BlendState* blend;
    ID3D11DepthStencilState* depth;
    ID3D11RasterizerState* raster;
    ID3D11Buffer* cb;
};

static OverlayResources g_overlay = {};

static void log_line(const char* path, const char* line)
{
    FILE* f = NULL;
    if (fopen_s(&f, path, "a") != 0 || f == NULL)
    {
        return;
    }
    fputs(line, f);
    fputc('\n', f);
    fclose(f);
}

static void log_core(const char* line)
{
    log_line("mgsvcs_core.log", line);
}

static uint64_t fnv1a64(const void* data, size_t n)
{
    const unsigned char* p = (const unsigned char*)data;
    uint64_t h = 14695981039346656037ull;
    size_t i;
    for (i = 0; i < n; ++i)
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static void record_pixel_shader(const void* bytecode, SIZE_T length)
{
    char line[160];
    uint64_t hash;
    size_t i;
    int is_new = 1;

    if (!g_dumpEnabled || bytecode == NULL || length == 0)
    {
        return;
    }

    hash = fnv1a64(bytecode, (size_t)length);

    if (g_csReady)
    {
        EnterCriticalSection(&g_logCs);
    }

    for (i = 0; i < g_seenCount; ++i)
    {
        if (g_seen[i] == hash)
        {
            is_new = 0;
            break;
        }
    }
    if (is_new)
    {
        if (g_seenCount < kMaxUniquePs)
        {
            g_seen[g_seenCount++] = hash;
        }
        sprintf_s(line, sizeof(line), "ps %016llx bytes=%llu unique=%llu",
            (unsigned long long)hash,
            (unsigned long long)length,
            (unsigned long long)g_seenCount);
        log_line("mgsvcs_shaders.log", line);
    }

    if (g_csReady)
    {
        LeaveCriticalSection(&g_logCs);
    }
}

// One-time disassembly of selected Fox shaders (Phase 5 lighting recon, local only:
// copy to analysis/raw/, gitignored). Roles come from reflected binding names:
//   1 combine       binds inAlbedo + inLightDiffuse (VERIFIED names at EID 13288)
//   2 gbuffer       binds a G-buffer name (inNormal, inNormalBuffer, inSpecular, inMaterialID*)
//   3 shadow        binds anything whose name contains "shadow"
//   4 light buffer  binds a name containing "LightDiffuse"/"LightSpecular" (e.g. a CS UAV)
static const uint64_t kLightCombinePsHash = 0xb94d5406d4afc98bull;
static const uint64_t kRainCombinePsHash[2] = { 0xd7138b85de8a18b7ull, 0xecc2ed5838132f1aull };   // S2: rain, rain _NoIR
static const size_t kMaxAsmDumps = 192;
static uint64_t g_asmDumped[kMaxAsmDumps];
static size_t g_asmDumpedCount = 0;
static const char* const kRoleNames[5] = { "none", "light combine permutation", "gbuffer reader", "shadow user",
    "light buffer" };

static int contains_nocase(const char* hay, const char* needle)
{
    size_t n = strlen(needle);
    for (; *hay != 0; ++hay)
    {
        if (_strnicmp(hay, needle, n) == 0)
        {
            return 1;
        }
    }
    return 0;
}

static int lighting_role(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    int albedo = 0;
    int diffuse = 0;
    int gbuffer = 0;
    int shadow = 0;
    int light = 0;

    if (bytecode == NULL || length == 0 ||
        FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return 0;
    }
    if (SUCCEEDED(refl->GetDesc(&desc)))
    {
        for (i = 0; i < desc.BoundResources; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC bd = {};
            if (FAILED(refl->GetResourceBindingDesc(i, &bd)) || bd.Name == NULL)
            {
                continue;
            }
            if (_stricmp(bd.Name, "inAlbedo") == 0)
            {
                albedo = 1;
            }
            if (_stricmp(bd.Name, "inLightDiffuse") == 0)
            {
                diffuse = 1;
            }
            if (_stricmp(bd.Name, "inNormal") == 0 || _stricmp(bd.Name, "inNormalBuffer") == 0 ||
                _stricmp(bd.Name, "inSpecular") == 0 || _strnicmp(bd.Name, "inMaterialID", 12) == 0)
            {
                gbuffer = 1;
            }
            if (contains_nocase(bd.Name, "shadow"))
            {
                shadow = 1;
            }
            if (contains_nocase(bd.Name, "LightDiffuse") || contains_nocase(bd.Name, "LightSpecular"))
            {
                light = 1;
            }
        }
    }
    refl->Release();
    if (albedo && diffuse)
    {
        return 1;
    }
    if (gbuffer)
    {
        return 2;
    }
    if (shadow)
    {
        return 3;
    }
    return light ? 4 : 0;
}

// AO family (dump only): the upsample CS binds aoBuffer + liaoBuffer, the LIAO upsample PS binds
// inSourceBuffer. None of these match lighting_role, so they are matched by name / hash here.
static const uint64_t kLiaoUpsamplePsHash = 0x5c6a1e771eacf073ull;

static int binds_ao_names(const void* bytecode, SIZE_T length)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC desc = {};
    UINT i;
    int found = 0;

    if (bytecode == NULL || length == 0 ||
        FAILED(D3DReflect(bytecode, length, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return 0;
    }
    if (SUCCEEDED(refl->GetDesc(&desc)))
    {
        for (i = 0; i < desc.BoundResources && !found; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC bd = {};
            if (SUCCEEDED(refl->GetResourceBindingDesc(i, &bd)) && bd.Name != NULL &&
                (contains_nocase(bd.Name, "liao") || _stricmp(bd.Name, "aoBuffer") == 0 ||
                 contains_nocase(bd.Name, "Occlusion")))
            {
                found = 1;
            }
        }
    }
    refl->Release();
    return found;
}

static int binds_light_combine_inputs(const void* bytecode, SIZE_T length)
{
    return lighting_role(bytecode, length) == 1;
}

// Main source file name from the disassembly's first #line, e.g. "Tonemap_ps.hlsl".
static void asm_source_name(const char* text, size_t n, char* out, size_t out_size)
{
    const char* end = text + n;
    const char* p = text;
    out[0] = 0;
    while (p + 7 < end)
    {
        if (memcmp(p, "#line ", 6) == 0)
        {
            const char* q = (const char*)memchr(p, '"', (size_t)(end - p));
            const char* r = q != NULL ? (const char*)memchr(q + 1, '"', (size_t)(end - q - 1)) : NULL;
            const char* base;
            size_t len;
            if (q == NULL || r == NULL)
            {
                return;
            }
            base = r;
            while (base > q + 1 && base[-1] != '\\' && base[-1] != '/')
            {
                --base;
            }
            len = (size_t)(r - base);
            if (len >= out_size)
            {
                len = out_size - 1;
            }
            memcpy(out, base, len);
            out[len] = 0;
            return;
        }
        p = (const char*)memchr(p, '\n', (size_t)(end - p));
        if (p == NULL)
        {
            return;
        }
        ++p;
    }
}

static void dump_ps_asm(const void* bytecode, SIZE_T length, uint64_t hash, const char* why)
{
    ID3DBlob* text = NULL;
    FILE* f = NULL;
    char path[64];
    char line[256];
    size_t i;

    if (!g_dumpAsm || bytecode == NULL || length == 0 || g_asmDumpedCount >= kMaxAsmDumps)
    {
        return;
    }
    for (i = 0; i < g_asmDumpedCount; ++i)
    {
        if (g_asmDumped[i] == hash)
        {
            return;
        }
    }
    g_asmDumped[g_asmDumpedCount++] = hash;
    if (FAILED(D3DDisassemble(bytecode, length, 0, NULL, &text)) || text == NULL)
    {
        sprintf_s(line, sizeof(line), "mgsvcs_core: asm %016llx disassemble failed", (unsigned long long)hash);
        log_core(line);
        return;
    }
    sprintf_s(path, sizeof(path), "mgsvcs_asm_%016llx.txt", (unsigned long long)hash);
    if (fopen_s(&f, path, "w") == 0 && f != NULL)
    {
        char src[96];
        fwrite(text->GetBufferPointer(), 1, text->GetBufferSize(), f);
        fclose(f);
        asm_source_name((const char*)text->GetBufferPointer(), text->GetBufferSize(), src, sizeof(src));
        sprintf_s(line, sizeof(line), "mgsvcs_core: asm written %s (%s) src=%s", path, why, src[0] ? src : "?");
        log_core(line);
    }
    text->Release();
}

// Voxel lighting (ADR-0039): which Fox pixel shaders draw lamps, and which attenuation they use. Reflection finds shaders with the
// 176-byte cPSLight; the disassembly's source file name tells the family (all variants, including ones never captured, such as
// the spot without shadow map the flashlight may use).
static void lls_spot_on_created(ID3D11Device* device, ID3D11PixelShader* ps);

static void lamp_classify(ID3D11Device* device, const void* bytes, SIZE_T size, void* ps)
{
    ID3D11ShaderReflection* refl = NULL;
    ID3D11ShaderReflectionConstantBuffer* cb;
    D3D11_SHADER_BUFFER_DESC bd = {};
    ID3DBlob* text = NULL;
    char src[96] = "";
    int type = -1;
    if (bytes == NULL || size == 0 || ps == NULL ||
        FAILED(D3DReflect(bytes, size, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return;
    }
    cb = refl->GetConstantBufferByName("cPSLight");
    int isLight = cb != NULL && SUCCEEDED(cb->GetDesc(&bd)) && bd.Size == 176;
    refl->Release();
    if (!isLight || FAILED(D3DDisassemble(bytes, size, 0, NULL, &text)) || text == NULL)
    {
        return;
    }
    asm_source_name((const char*)text->GetBufferPointer(), text->GetBufferSize(), src, sizeof(src));
    text->Release();
    if (strstr(src, "Stencil") != NULL || strstr(src, "_SH") != NULL || strstr(src, "Sky") != NULL)
    {
        return;
    }
    if (strstr(src, "Spot") != NULL)
    {
        type = strstr(src, "SSLighting2") != NULL ? 1 : 2;
        if (strcmp(src, "SSLighting2_Spot_NoShadow_ps.hlsl") == 0)
        {
            lls_spot_on_created(device, (ID3D11PixelShader*)ps);   // the flashlight's shader: lamp shadows for it too
        }
    }
    else if (strstr(src, "Point") != NULL)
    {
        type = strstr(src, "_NA") != NULL ? 3 : 0;   // Lighting_Point_NA*: the NA falloff, not SSLighting2's
    }
    if (type < 0)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_lampLock);
    if (g_lampTypes == NULL)
    {
        g_lampTypes = new std::unordered_map<void*, int>();
    }
    (*g_lampTypes)[ps] = type;
    ReleaseSRWLockExclusive(&g_lampLock);
    if (g_lampLogged < 24)
    {
        char line[200];
        ++g_lampLogged;
        sprintf_s(line, sizeof(line), "mgsvcs_core: voxel lighting lamp shader %s -> list %d", src, type);
        log_core(line);
    }
}

static int lamp_type(void* ps)
{
    int t = -1;
    AcquireSRWLockShared(&g_lampLock);
    if (g_lampTypes != NULL)
    {
        std::unordered_map<void*, int>::const_iterator it = g_lampTypes->find(ps);
        if (it != g_lampTypes->end())
        {
            t = it->second;
        }
    }
    ReleaseSRWLockShared(&g_lampLock);
    return t;
}

static void maybe_dump_ps_asm(const void* bytecode, SIZE_T length)
{
    uint64_t hash;
    if (!g_dumpAsm || bytecode == NULL || length == 0)
    {
        return;
    }
    hash = fnv1a64(bytecode, (size_t)length);
    if (hash == kBloomGradePsHash)
    {
        dump_ps_asm(bytecode, length, hash, "grade");
    }
    else if (hash == kLightCombinePsHash)
    {
        dump_ps_asm(bytecode, length, hash, "light combine");
    }
    else if (hash == kLiaoUpsamplePsHash || binds_ao_names(bytecode, length))
    {
        dump_ps_asm(bytecode, length, hash, "ao family");
    }
    else
    {
        int role = lighting_role(bytecode, length);
        if (role != 0)
        {
            dump_ps_asm(bytecode, length, hash, kRoleNames[role]);
        }
    }
}

// Live lighting census: which combine / G-buffer / shadow shaders (PS and CS) are actually bound
// during play. Bind counts are summed per 5 s window and written to mgsvcs_core.log.
static const size_t kMaxCombines = 192;
static void* g_combinePs[kMaxCombines];
static uint64_t g_combineHash[kMaxCombines];
static volatile LONG g_combineBinds[kMaxCombines];
static volatile LONG g_combineCount = 0;
static volatile LONG g_combineNextLogTick = 0;
static int g_combineLogLines = 0;
static const int kMaxCombineLogLines = 240;

static void register_combine_ps(void* ps, uint64_t hash, int role, int compute)
{
    LONG idx;
    char line[128];
    if (!g_logCombine || ps == NULL)
    {
        return;
    }
    idx = InterlockedIncrement(&g_combineCount) - 1;
    if (idx < 0 || (size_t)idx >= kMaxCombines)
    {
        InterlockedDecrement(&g_combineCount);
        return;
    }
    g_combineHash[idx] = hash;
    g_combineBinds[idx] = 0;
    MemoryBarrier();
    g_combinePs[idx] = ps;
    sprintf_s(line, sizeof(line), "mgsvcs_core: watch created %s %016llx (%s)", compute ? "cs" : "ps",
        (unsigned long long)hash, kRoleNames[role]);
    log_core(line);
}

// ADR-0063 am. 3: binds of the game's volumetric-fog combines (the lighting add-on's HDR permutations), the objects we hold
// and the ones we do not (mgsvcs_water.h), logged every 10 s in companion mode
static int water_is_volfog(ID3D11PixelShader* ps, int first, int count);
static int water_volfog_hash(uint64_t h);
static volatile LONG g_volfogBindHeld = 0, g_volfogBindMissed = 0;

static void note_combine_bind(void* ps)
{
    LONG n;
    LONG i;
    LONG now;
    LONG next;
    if (!g_logCombine || ps == NULL)
    {
        return;
    }
    n = g_combineCount;
    if (n > (LONG)kMaxCombines)
    {
        n = (LONG)kMaxCombines;
    }
    for (i = 0; i < n; ++i)
    {
        if (g_combinePs[i] == ps)
        {
            InterlockedIncrement(&g_combineBinds[i]);
            if (water_volfog_hash(g_combineHash[i]))
            {
                InterlockedIncrement(water_is_volfog((ID3D11PixelShader*)ps, 0, 4) ? &g_volfogBindHeld : &g_volfogBindMissed);
            }
            break;
        }
    }
    if (i == n)
    {
        return;
    }
    now = (LONG)GetTickCount();
    next = g_combineNextLogTick;
    if (next != 0 && now - next < 0)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_combineNextLogTick, now + 5000, next) != next)
    {
        return;
    }
    if (next == 0 || g_combineLogLines >= kMaxCombineLogLines)
    {
        return;
    }
    {
        char line[4096];
        size_t len;
        sprintf_s(line, sizeof(line), "mgsvcs_core: watch binds t=%lu:", (unsigned long)now);
        len = strlen(line);
        for (i = 0; i < n && len + 32 < sizeof(line); ++i)
        {
            LONG c = InterlockedExchange(&g_combineBinds[i], 0);
            if (c > 0)
            {
                sprintf_s(line + len, sizeof(line) - len, " %016llx=%ld",
                    (unsigned long long)g_combineHash[i], (long)c);
                len = strlen(line);
            }
        }
        ++g_combineLogLines;
        log_core(line);
    }
}

static void dlaa_capture_ps(ID3D11PixelShader* ps, uint64_t hash)
{
    ID3D11PixelShader** slot = NULL;
    char line[96];
    if (hash == kDlaaVelocityPsHash)
    {
        slot = &g_dlaaVelPs;
    }
    else if (hash == kDlaaFxaaPsHash)
    {
        slot = &g_dlaaFxaaPs;
    }
    if (slot == NULL || *slot == ps)
    {
        return;
    }
    // Keep the first instance; later duplicates would only confuse the census.
    if (*slot != NULL)
    {
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa duplicate create %016llx ignored",
            (unsigned long long)hash);
        log_core(line);
        return;
    }
    ps->AddRef();
    *slot = ps;
    sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa captured %016llx", (unsigned long long)hash);
    log_core(line);
}

static void dlaa_prepare_debug(ID3D11Device* device, uint64_t hash)
{
    if (g_dlaaDebugView && hash == kDlaaFxaaPsHash)
    {
        dlaa_debug_ps_for_device(device);
    }
}

// Shader classes for jitter: 1 = vertex scene projector, 2 = pixel reconstructs from projection.
static SRWLOCK g_classLock = SRWLOCK_INIT;
static std::unordered_map<void*, unsigned char>* g_shaderClass = NULL;

static void vs_remember_hash(void* shader, const void* bytes, SIZE_T size);

static void classify_shader(void* shader, const void* bytes, SIZE_T size, int vertex)
{
#ifdef MGSVCS_DLAA
    unsigned char cls = 0;
    if (!g_dlaaEnable || !g_dlaaJitter || shader == NULL || bytes == NULL || size == 0)
    {
        return;
    }
    if (!mgsv_scene_shader::Reflect(bytes, size).scene)
    {
        return;  // no 480-byte b2: cannot use the camera, skip the disassembly
    }
    if (vertex)
    {
        mgsv_scene_shader::Classification cv = mgsv_scene_shader::ClassifyVertex(bytes, size);
        // 8 = reads the scene block but SV_Position is not proven to come from its projection rows (census only).
        cls = cv.vertexProjector ? 1 : (mgsv_scene_shader::Reflect(bytes, size).vertexId ? 0 : 8);
    }
    else
    {
        cls = mgsv_scene_shader::ClassifyPixel(bytes, size).reconstructPS ? 2 : 0;
    }
    if (cls == 0)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_classLock);
    if (g_shaderClass == NULL)
    {
        g_shaderClass = new std::unordered_map<void*, unsigned char>();
    }
    (*g_shaderClass)[shader] = cls;
    ReleaseSRWLockExclusive(&g_classLock);
#else
    (void)shader;
    (void)bytes;
    (void)size;
    (void)vertex;
#endif
}

static unsigned char shader_class(void* shader)
{
    unsigned char cls = 0;
    if (shader == NULL)
    {
        return 0;
    }
    AcquireSRWLockShared(&g_classLock);
    if (g_shaderClass != NULL)
    {
        std::unordered_map<void*, unsigned char>::const_iterator it = g_shaderClass->find(shader);
        if (it != g_shaderClass->end())
        {
            cls = it->second;
        }
    }
    ReleaseSRWLockShared(&g_classLock);
    return cls;
}

typedef HRESULT(STDMETHODCALLTYPE* CreateVertexShaderFn)(ID3D11Device* self, const void* bytecode, SIZE_T length,
    ID3D11ClassLinkage* linkage, ID3D11VertexShader** out);
static CreateVertexShaderFn g_origCreateVs = NULL;
#include "mgsvcs_dof.h"   // ADR-0050 cutscene lens test: our copies of Fox's cutscene DOF bake PS / bokeh sprite VS
static void vx_classify_vs(void* shader, const void* bytes, SIZE_T size);

static HRESULT STDMETHODCALLTYPE HookCreateVertexShader(ID3D11Device* self, const void* bytecode, SIZE_T length,
    ID3D11ClassLinkage* linkage, ID3D11VertexShader** out)
{
    HRESULT hr = g_origCreateVs != NULL ? g_origCreateVs(self, bytecode, length, linkage, out) : E_FAIL;
    if (SUCCEEDED(hr) && out != NULL && *out != NULL)
    {
        classify_shader(*out, bytecode, length, 1);
        vs_remember_hash(*out, bytecode, length);
        rt4_vs_created(bytecode, length, *out);   // ADR-0069: terrain / skinned vertex shaders for the engine scene
        vx_classify_vs(*out, bytecode, length);
        water_on_create_vs(bytecode, length, *out);
        ground_on_create_vs(bytecode, length, *out);   // ADR-0043 amendment 4: terrain VS for the tessellated prints
        cl_on_create_vs(bytecode, length, *out);       // ADR-0075: the solid object-velocity VS (the character light's mask)
        dof_on_create_vs(self, *out, bytecode, length);   // ADR-0050 cutscene lens: Fox's bokeh sprite VS
    }
    return hr;
}

// Our copy of Fox's live lighting combine (DR_VolFog_TppTonemap_ps) with tonemap options.
// F11 cycles: 0 = Fox original, 1 = ours (INI hue), 2 = ours debug view.
static ID3D11PixelShader* g_toneDebugPs = NULL;

// Tonemap source log ([tonemap] source_log, Lighting v1 recon: analysis/ghidra_lighting_recon.md §1 and §3 item 1). Read
// only: no write, no call into game code. Fox keeps its tone curve in a small render object, pointer at exe+2be5c10 (getter
// exe+70a780): threshold T and range R (the white point) in 4 priority slots each, lowest set slot wins. exe+70a7b0 turns
// the active pair into the vector exe+79f2a0 writes to the combine's cPSMaterial[0] (what the F11 debug bars show):
//   f = (R - 1) / ((R - T)(1 - T)), (a, T, b) = (f*f, T, 1/f), when the enable byte, both slot masks and T <= 0.999 allow;
//   otherwise the start-up fallback at exe+2be5c20 (1000, 999, 0.0316) = no curve.
// The fallback is printed as read: (1000, 999, 0.0316) also confirms the addresses fit this exe.
static int ll_readable(const void* p, size_t n);
static const size_t kToneObjRva = 0x2be5c10;
static const size_t kToneFallbackRva = 0x2be5c20;

static void tone_source_log(void)
{
    static DWORD lastTick = 0;
    char line[640];
    char wx[64];
    char fbText[96];
    const unsigned char* exe;
    const unsigned char* obj = NULL;
    float fb[4] = { 1000.0f, 999.0f, 0.0316f, 0.0f };
    int fbRead = 0;
    DWORD now;

    if (!g_toneSourceLog && !g_probeEnable)   // [probe] enable turns this line on too
    {
        return;
    }
    now = GetTickCount();
    if (lastTick != 0 && now - lastTick < 2000)
    {
        return;
    }
    lastTick = now;
    exe = (const unsigned char*)GetModuleHandleW(NULL);
    if (exe == NULL)
    {
        return;
    }
    if (ll_readable(exe + kToneFallbackRva, sizeof(fb)))
    {
        memcpy(fb, exe + kToneFallbackRva, sizeof(fb));
        fbRead = 1;
    }
    if (ll_readable(exe + kToneObjRva, sizeof(void*)))
    {
        obj = *(const unsigned char* const*)(exe + kToneObjRva);
    }
    if (g_atmo.known)
    {
        _snprintf_s(wx, sizeof(wx), _TRUNCATE, "%s->%s %.2f h", atmo_weather_name(g_atmo.weather[0]),
            atmo_weather_name(g_atmo.weather[2]), (double)g_atmo.todHours);
    }
    else
    {
        _snprintf_s(wx, sizeof(wx), _TRUNCATE, "wx ? %.2f h", (double)g_atmo.todHours);
    }
    _snprintf_s(fbText, sizeof(fbText), _TRUNCATE, "fallback%s (%.4g, %.4g, %.4g)", fbRead ? "" : " (not read)",
        (double)fb[0], (double)fb[1], (double)fb[2]);
    if (obj == NULL || ((size_t)obj & 3) != 0 || !ll_readable(obj, 0x34))
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: tonemap source: %s | render object %s | %s", wx,
            obj == NULL ? "not made yet ([exe+2be5c10] = null)" : "not readable", fbText);
        log_core(line);
        return;
    }
    {
        unsigned char o[0x34];
        float thr[4];
        float rng[4];
        unsigned tMask, tAct, rMask, rAct;
        int enable, tOk, rOk;
        float T, R;
        float v[3] = { fb[0], fb[1], fb[2] };
        const char* state = "curve";

        memcpy(o, obj, sizeof(o));   // one snapshot: the game thread may write while we read
        memcpy(thr, o + 0x00, sizeof(thr));
        memcpy(&tMask, o + 0x10, 4);
        memcpy(&tAct, o + 0x14, 4);
        memcpy(rng, o + 0x18, sizeof(rng));
        memcpy(&rMask, o + 0x28, 4);
        memcpy(&rAct, o + 0x2C, 4);
        enable = o[0x30] != 0;
        // exe+70a750: a slot's value counts only if its mask has the active slot's bit
        tOk = tAct < 4 && ((tMask >> tAct) & 1) != 0;
        rOk = rAct < 4 && ((rMask >> rAct) & 1) != 0;
        T = tOk ? thr[tAct] : 999.0f;
        R = rOk ? rng[rAct] : 1000.0f;
        if (!enable)
        {
            state = "fallback: enable byte 0";
        }
        else if (!tOk || !rOk)
        {
            state = "fallback: no active slot";
        }
        else if (!(T <= 0.999f))
        {
            state = "fallback: T > 0.999";
        }
        else
        {
            float f = (R - 1.0f) / ((R - T) * (1.0f - T));
            if (!(f > 0.0f) || f * f > 3.0e38f)
            {
                state = "degenerate (R <= 1 or R = T): Fox's own maths would give inf / 0 here";
            }
            else
            {
                v[0] = f * f;
                v[1] = T;
                v[2] = 1.0f / sqrtf(v[0]);
            }
        }
        _snprintf_s(line, sizeof(line), _TRUNCATE,
            "mgsvcs_core: tonemap source: %s | enable %d, T slots 0x%x active %u, R slots 0x%x active %u | T [%.4g %.4g %.4g "
            "%.4g] R(white) [%.4g %.4g %.4g %.4g] | %s: T %.4g R %.4g -> (a, T, b) = (%.4f, %.4f, %.4f) | F11 bars: T %.3f, "
            "T+b %.3f, a*b*b %.3f | %s",
            wx, enable, tMask, tAct, rMask, rAct, (double)thr[0], (double)thr[1], (double)thr[2], (double)thr[3],
            (double)rng[0], (double)rng[1], (double)rng[2], (double)rng[3], state, (double)T, (double)R, (double)v[0],
            (double)v[1], (double)v[2], (double)v[1], (double)(v[1] + v[2]), (double)(v[0] * v[2] * v[2]), fbText);
        log_core(line);
    }
}

static void gi_prepare(ID3D11Device* device);
static void gi_on_sun_created(ID3D11PixelShader* ps, uint64_t hash);
static ID3D11PixelShader* g_toneGiPs = NULL;   // our combine copy + screen-space indirect light (t14)

static ID3D11PixelShader* tone_compile_named(ID3D11Device* device, const char* src, const char* name, int debug, int gi);

static ID3D11PixelShader* tone_compile(ID3D11Device* device, const char* src, int debug, int gi)
{
    return tone_compile_named(device, src, "mgsvcs_shaders\\b94d5406d4afc98b-ps_replace.hlsl", debug, gi);
}

// name: the source's path (its folder resolves the includes; the rain copies include the normal copy)
static ID3D11PixelShader* tone_compile_named(ID3D11Device* device, const char* src, const char* name, int debug, int gi)
{
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11PixelShader* ps = NULL;
    char hue_def[16];
    char debug_def[4];
    char gi_def[4];
    char gi_int_def[16];
    D3D_SHADER_MACRO macros[5];

    sprintf_s(hue_def, sizeof(hue_def), "%.3f", (double)g_toneHue);
    sprintf_s(debug_def, sizeof(debug_def), "%d", debug ? 1 : 0);
    macros[0].Name = "MGSVCS_TONE_HUE";
    macros[0].Definition = hue_def;
    macros[1].Name = "MGSVCS_TONE_DEBUG";
    macros[1].Definition = debug_def;
    sprintf_s(gi_def, sizeof(gi_def), "%d", gi ? 1 : 0);
    sprintf_s(gi_int_def, sizeof(gi_int_def), "%.4f", (double)g_giIntensity);
    macros[2].Name = "MGSVCS_TONE_GI";
    macros[2].Definition = gi_def;
    macros[3].Name = "MGSVCS_GI_INTENSITY";
    macros[3].Definition = gi_int_def;
    macros[4].Name = NULL;
    macros[4].Definition = NULL;
    // Source name with its folder + the standard include handler: the GI variant includes water_caustics.hlsli.
    if (FAILED(sc_D3DCompile(src, strlen(src), name, macros,
            D3D_COMPILE_STANDARD_FILE_INCLUDE, "main",
            "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        log_core("mgsvcs_core: tonemap compile failed");
        if (err)
        {
            log_core((const char*)err->GetBufferPointer());
            err->Release();
        }
        return NULL;
    }
    if (err)
    {
        err->Release();
    }
    g_inCreateMagenta = 1;
    if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)))
    {
        ps = NULL;
        log_core("mgsvcs_core: tonemap create failed");
    }
    g_inCreateMagenta = 0;
    blob->Release();
    return ps;
}

static ID3D11PixelShader* tone_ps_for_device(ID3D11Device* device)
{
    char* src = NULL;

    if (device == NULL || g_origCreatePs == NULL)
    {
        return NULL;
    }
    if (g_toneAltPs != NULL && g_toneDevice == device)
    {
        return g_toneAltPs;
    }
    if (g_toneAltPs != NULL)
    {
        g_toneAltPs->Release();
        g_toneAltPs = NULL;
        g_toneDevice = NULL;
    }
    if (g_toneDebugPs != NULL)
    {
        g_toneDebugPs->Release();
        g_toneDebugPs = NULL;
    }
    src = read_whole_file("mgsvcs_shaders\\b94d5406d4afc98b-ps_replace.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: tonemap hlsl missing (mgsvcs_shaders\\b94d5406d4afc98b-ps_replace.hlsl)");
        return NULL;
    }
    g_toneAltPs = tone_compile(device, src, 0, 0);
    g_toneDebugPs = tone_compile(device, src, 1, 0);
    if (combine_ext_armed())
    {
        g_toneGiPs = tone_compile(device, src, 0, 1);
        gi_prepare(device);
    }
    free(src);
    if (g_toneAltPs == NULL)
    {
        return NULL;
    }
    g_toneDevice = device;
    log_core(g_toneDebugPs != NULL ? "mgsvcs_core: tonemap combine compiled (+debug view)"
                                   : "mgsvcs_core: tonemap combine compiled (debug view failed)");
    return g_toneAltPs;
}

// S2: our copies of rain combine ri (0 rain, 1 _NoIR), compiled when Fox creates it, with the normal copy's variants
// (plain, debug view, GI / extras when armed).
static void rain_ps_compile(ID3D11Device* device, int ri)
{
    char path[96];
    char line[200];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "mgsvcs_shaders\\%016llx-ps_replace.hlsl", (unsigned long long)kRainCombinePsHash[ri]);
    char* wrap = read_whole_file(path);
    char* base = read_whole_file("mgsvcs_shaders\\b94d5406d4afc98b-ps_replace.hlsl");
    if (wrap == NULL || base == NULL)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: rain combine copy missing (%s or the normal copy): Fox's rain "
            "combine stays", path);
        log_core(line);
        free(wrap);
        free(base);
        return;
    }
    // The wrapper's #include of the normal copy, inlined here: the shader cache keys on the source text and the *.hlsli files
    // only, so an included .hlsl would leave a stale rain copy in the cache after the normal copy changes.
    const char* inc = strstr(wrap, "#include \"b94d5406d4afc98b-ps_replace.hlsl\"");
    char* src = NULL;
    if (inc != NULL)
    {
        const char* after = strchr(inc, '\n');
        after = after != NULL ? after + 1 : inc + strlen(inc);
        const size_t n1 = (size_t)(inc - wrap), n2 = strlen(base), n3 = strlen(after);
        src = (char*)malloc(n1 + n2 + n3 + 2);
        if (src != NULL)
        {
            memcpy(src, wrap, n1);
            memcpy(src + n1, base, n2);
            src[n1 + n2] = '\n';
            memcpy(src + n1 + n2 + 1, after, n3 + 1);
        }
    }
    free(base);
    if (src == NULL)
    {
        log_core("mgsvcs_core: rain combine copy: the wrapper does not include the normal copy as expected; compiled as is");
        src = wrap;
    }
    else
    {
        free(wrap);
    }
    ID3D11PixelShader** v[3] = { &g_rainAltPs[ri], &g_rainDebugPs[ri], &g_rainGiPs[ri] };
    for (int k = 0; k < 3; ++k)
    {
        if (*v[k] != NULL)
        {
            (*v[k])->Release();
            *v[k] = NULL;
        }
    }
    g_rainAltPs[ri] = tone_compile_named(device, src, path, 0, 0);
    g_rainDebugPs[ri] = tone_compile_named(device, src, path, 1, 0);
    if (combine_ext_armed())
    {
        g_rainGiPs[ri] = tone_compile_named(device, src, path, 0, 1);
    }
    free(src);
    g_rainCompiled = g_rainAltPs[ri] != NULL ? (g_rainCompiled | (1 << ri)) : (g_rainCompiled & ~(1 << ri));
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: rain combine copy %016llx compiled: plain %s, debug %s, extras %s",
        (unsigned long long)kRainCombinePsHash[ri], g_rainAltPs[ri] ? "ok" : "FAILED", g_rainDebugPs[ri] ? "ok" : "failed",
        g_rainGiPs[ri] ? "ok" : (combine_ext_armed() ? "failed" : "not armed"));
    log_core(line);
}

static void smaa_on_fxaa_created(ID3D11Device* device, ID3D11PixelShader* fxaa);
static ID3D11ShaderResourceView* cs_mask_view_srv(void);
static ID3D11ShaderResourceView* gi_view_srv(void);
static void cs_on_sun_created(ID3D11Device* device, ID3D11PixelShader* ps, uint64_t hash);
static void sun_on_created(ID3D11Device* device, ID3D11PixelShader* ps, uint64_t hash);
static void amb_on_created(ID3D11PixelShader* ps);
static void sky_on_created(ID3D11Device* device, ID3D11PixelShader* ps);
static void amb_after_draw(ID3D11DeviceContext* ctx);
static void lls_on_created(ID3D11Device* device, ID3D11PixelShader* ps);
static void lls_spot_on_created(ID3D11Device* device, ID3D11PixelShader* ps);

static HRESULT STDMETHODCALLTYPE HookCreatePixelShader(
    ID3D11Device* self,
    const void* bytecode,
    SIZE_T length,
    ID3D11ClassLinkage* linkage,
    ID3D11PixelShader** out_shader)
{
    HRESULT hr;
    if (g_origCreatePs == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreatePs(self, bytecode, length, linkage, out_shader);
    if (SUCCEEDED(hr))
    {
        record_pixel_shader(bytecode, length);
        maybe_dump_ps_asm(bytecode, length);
        if (!g_inCreateMagenta && out_shader != NULL && *out_shader != NULL)
        {
            water_on_create_ps(bytecode, length, *out_shader);
            wall_relief_on_create_ps(bytecode, length, *out_shader);   // ADR-0062 W1b: the Blinn families
            rt4_ps_created(bytecode, length, *out_shader);   // ADR-0069: Fox's passes the ray tracing hears of
        }
        if (g_logCombine && bytecode != NULL && length != 0 && out_shader != NULL && *out_shader != NULL)
        {
            int role = lighting_role(bytecode, length);
            if (role != 0)
            {
                register_combine_ps(*out_shader, fnv1a64(bytecode, (size_t)length), role, 0);
            }
        }
        if (!g_inCreateMagenta && tone_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kLightCombinePsHash)
        {
            if (g_toneOrigPs != NULL && g_toneOrigPs != *out_shader)
            {
                g_toneOrigPs->Release();
                g_toneOrigPs = NULL;
            }
            if (g_toneOrigPs == NULL)
            {
                g_toneOrigPs = *out_shader;
                g_toneOrigPs->AddRef();
            }
            tone_ps_for_device(self);
            log_core("mgsvcs_core: tonemap combine captured b94d5406d4afc98b");
        }
        if (!g_inCreateMagenta && tone_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL)
        {
            const uint64_t rainHash = fnv1a64(bytecode, (size_t)length);
            for (int ri = 0; ri < 2; ++ri)
            {
                if (rainHash != kRainCombinePsHash[ri])
                {
                    continue;
                }
                if (g_rainOrigPs[ri] != NULL && g_rainOrigPs[ri] != *out_shader)
                {
                    g_rainOrigPs[ri]->Release();
                    g_rainOrigPs[ri] = NULL;
                }
                if (g_rainOrigPs[ri] == NULL)
                {
                    g_rainOrigPs[ri] = *out_shader;
                    g_rainOrigPs[ri]->AddRef();
                }
                rain_ps_compile(self, ri);
                char line[96];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: rain combine captured %016llx (S2)", (unsigned long long)rainHash);
                log_core(line);
            }
        }
        if (!g_inCreateMagenta && smaa_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL && fnv1a64(bytecode, (size_t)length) == kDlaaFxaaPsHash)
        {
            smaa_on_fxaa_created(self, *out_shader);
        }
        if (!g_inCreateMagenta && cs_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL)
        {
            uint64_t sun_hash = fnv1a64(bytecode, (size_t)length);
            if (sun_hash == 0x94ebfbaef8847e35ull || sun_hash == 0x88bb7688e2536007ull)
            {
                cs_on_sun_created(self, *out_shader, sun_hash);
            }
        }
        if (!g_inCreateMagenta && vx_armed() && bytecode != NULL && length != 0 && out_shader != NULL && *out_shader != NULL)
        {
            lamp_classify(self, bytecode, length, *out_shader);
        }
        if (!g_inCreateMagenta && bytecode != NULL && length != 0 && out_shader != NULL && *out_shader != NULL)
        {
            skydome_classify(self, bytecode, length, *out_shader);   // ADR-0030 extended: Fox's visible sky
            clouds_on_create_ps(bytecode, length, *out_shader, fnv1a64(bytecode, (size_t)length));   // its clouds and stars
            backdrop_on_create_ps(*out_shader, fnv1a64(bytecode, (size_t)length));   // its far mountain backdrop
            film_on_create_ps(*out_shader, fnv1a64(bytecode, (size_t)length));   // ADR-0047: HUD / blit = grain point
            cl_on_create_ps(*out_shader, fnv1a64(bytecode, (size_t)length));    // ADR-0075: the sky light pass (normals)
        }
        if (!g_inCreateMagenta && vx_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL && fnv1a64(bytecode, (size_t)length) == 0x21753ba508632260ull)
        {
            amb_on_created(*out_shader);
        }
        if (!g_inCreateMagenta && vx_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL && fnv1a64(bytecode, (size_t)length) == 0x0e9ee951836c5a19ull)
        {
            sky_on_created(self, *out_shader);
        }
        if (!g_inCreateMagenta && lls_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL && fnv1a64(bytecode, (size_t)length) == 0xba4c81e1f2d4e250ull)
        {
            lls_on_created(self, *out_shader);
        }
        if (!g_inCreateMagenta && sun_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL)
        {
            uint64_t sun_hash = fnv1a64(bytecode, (size_t)length);
            if (sun_hash == 0x94ebfbaef8847e35ull || sun_hash == 0x88bb7688e2536007ull ||
                sun_hash == 0xed19abbea3709f3eull || sun_hash == 0x5be2263f291b5ed3ull)   // + the distant pass (S5)
            {
                sun_on_created(self, *out_shader, sun_hash);
            }
        }
        if (!g_inCreateMagenta && combine_ext_armed() && bytecode != NULL && length != 0 && out_shader != NULL &&
            *out_shader != NULL)
        {
            uint64_t sun_hash = fnv1a64(bytecode, (size_t)length);
            if (sun_hash == 0x94ebfbaef8847e35ull || sun_hash == 0x88bb7688e2536007ull)
            {
                gi_on_sun_created(*out_shader, sun_hash);
            }
        }
        if (dlaa_armed() && bytecode != NULL && length != 0 && out_shader != NULL && *out_shader != NULL)
        {
            classify_shader(*out_shader, bytecode, length, 0);
            dlaa_capture_ps(*out_shader, fnv1a64(bytecode, (size_t)length));
            dlaa_prepare_debug(self, fnv1a64(bytecode, (size_t)length));
        }
        if (!g_inCreateMagenta && bytecode != NULL && length != 0 && out_shader != NULL && *out_shader != NULL)
        {
            ground_on_create_ps(*out_shader, fnv1a64(bytecode, (size_t)length));   // ADR-0043 footprints
            if (hair_armed())
            {
                hair_on_create_ps(self, *out_shader, fnv1a64(bytecode, (size_t)length));   // hair: edges + our hair shader
            }
            if (dof_armed())
            {
                dof_on_create_ps(self, *out_shader, fnv1a64(bytecode, (size_t)length));   // ADR-0050 cutscene lens
            }
            photo_dof_on_create_ps(*out_shader, fnv1a64(bytecode, (size_t)length));   // ADR-0055: Fox's DOF_0_ImageBlend
        }
        if (!g_inCreateMagenta && ao_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kAoGeneratePsHash)
        {
            if (g_aoOrigPs != NULL && g_aoOrigPs != *out_shader)
            {
                g_aoOrigPs->Release();
                g_aoOrigPs = NULL;
            }
            if (g_aoOrigPs == NULL)
            {
                g_aoOrigPs = *out_shader;
                g_aoOrigPs->AddRef();
            }
            log_ao_generate_binds(bytecode, length);
            if (g_aoProbe)
            {
                ao_probe_ps_for_device(self);
            }
            else
            {
                ao_gtao_ps_for_device(self);
            }
            if (!g_aoGenerateCapturedLogged)
            {
                g_aoGenerateCapturedLogged = 1;
                log_core("mgsvcs_core: ao generate captured 5d24a5d512d7ed88");
            }
        }
        else if (!g_inCreateMagenta && bloom_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kBloomExtractPsHash)
        {
            if (g_bloomOrigPs != NULL && g_bloomOrigPs != *out_shader)
            {
                g_bloomOrigPs->Release();
                g_bloomOrigPs = NULL;
            }
            if (g_bloomOrigPs == NULL)
            {
                g_bloomOrigPs = *out_shader;
                g_bloomOrigPs->AddRef();
            }
            log_bloom_extract_binds(bytecode, length);
            if (g_bloomProbe)
            {
                bloom_extract_ps_for_device(self, 1);
            }
            if (!g_bloomCapturedLogged)
            {
                g_bloomCapturedLogged = 1;
                log_core("mgsvcs_core: bloom extract captured c852433179703ced");
            }
        }
        else if (!g_inCreateMagenta && bloom_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kBloomBlurHPsHash)
        {
            if (g_bloomBlurHOrigPs != NULL && g_bloomBlurHOrigPs != *out_shader)
            {
                g_bloomBlurHOrigPs->Release();
                g_bloomBlurHOrigPs = NULL;
            }
            if (g_bloomBlurHOrigPs == NULL)
            {
                g_bloomBlurHOrigPs = *out_shader;
                g_bloomBlurHOrigPs->AddRef();
            }
            g_bloomBlurSlot = g_bloomExtractSlot;
            if (g_bloomEnable && !g_bloomProbe)
            {
                bloom_blur_compile_all(self);
            }
            if (!g_bloomBlurHCapturedLogged)
            {
                g_bloomBlurHCapturedLogged = 1;
                log_core("mgsvcs_core: bloom blur H captured e0d3afb9baf01d49");
            }
        }
        else if (!g_inCreateMagenta && bloom_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kBloomBlurVPsHash)
        {
            if (g_bloomBlurVOrigPs != NULL && g_bloomBlurVOrigPs != *out_shader)
            {
                g_bloomBlurVOrigPs->Release();
                g_bloomBlurVOrigPs = NULL;
            }
            if (g_bloomBlurVOrigPs == NULL)
            {
                g_bloomBlurVOrigPs = *out_shader;
                g_bloomBlurVOrigPs->AddRef();
            }
            g_bloomBlurSlot = g_bloomExtractSlot;
            if (g_bloomEnable && !g_bloomProbe)
            {
                bloom_blur_compile_all(self);
            }
            if (!g_bloomBlurVCapturedLogged)
            {
                g_bloomBlurVCapturedLogged = 1;
                log_core("mgsvcs_core: bloom blur V captured 6630cf9525bb2503");
            }
        }
        else if (!g_inCreateMagenta && grade_armed() && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kBloomGradePsHash)
        {
            if (g_bloomGradeOrigPs != NULL && g_bloomGradeOrigPs != *out_shader)
            {
                g_bloomGradeOrigPs->Release();
                g_bloomGradeOrigPs = NULL;
            }
            if (g_bloomGradeOrigPs == NULL)
            {
                g_bloomGradeOrigPs = *out_shader;
                g_bloomGradeOrigPs->AddRef();
            }
            log_bloom_grade_binds(bytecode, length);
            if (g_gradeProbe)
            {
                grade_ps_for_device(self);
            }
            if (!g_bloomGradeCapturedLogged)
            {
                g_bloomGradeCapturedLogged = 1;
                log_core("mgsvcs_core: grade captured 47d41359f6b415ce");
            }
        }
        else if (!g_inCreateMagenta && (hud_armed() || g_menuEnable) && bytecode != NULL && length != 0 &&
            out_shader != NULL && *out_shader != NULL &&
            fnv1a64(bytecode, (size_t)length) == kBlitPsHash)
        {
            if (g_blitOrigPs != NULL && g_blitOrigPs != *out_shader)
            {
                g_blitOrigPs->Release();
                g_blitOrigPs = NULL;
            }
            if (g_blitOrigPs == NULL)
            {
                g_blitOrigPs = *out_shader;
                g_blitOrigPs->AddRef();
            }
            log_blit_binds(bytecode, length);
            blit_hud_compile_all(self);
            if (!g_blitCapturedLogged)
            {
                g_blitCapturedLogged = 1;
                log_core("mgsvcs_core: blit captured 4ec0a8a72d2b4f2c");
            }
        }
        else if (!g_inCreateMagenta && g_tintSimplePs && out_shader != NULL && *out_shader != NULL &&
            is_simple_small_ps(bytecode, length))
        {
            ID3D11PixelShader* magenta = magenta_ps_for_device(self);
            if (magenta != NULL)
            {
                (*out_shader)->Release();
                magenta->AddRef();
                *out_shader = magenta;
                g_simpleReplaceCount += 1;
                if (g_simpleReplaceCount == 1)
                {
                    log_core("mgsvcs_core: replacing simple pixel shaders with magenta");
                }
            }
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateComputeShader(
    ID3D11Device* self,
    const void* bytecode,
    SIZE_T length,
    ID3D11ClassLinkage* linkage,
    ID3D11ComputeShader** out_shader)
{
    HRESULT hr;
    if (g_origCreateCs == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreateCs(self, bytecode, length, linkage, out_shader);
    if (SUCCEEDED(hr) && !g_inCreateMagenta && (g_dumpAsm || g_logCombine) && bytecode != NULL && length != 0 &&
        out_shader != NULL && *out_shader != NULL)
    {
        int role = lighting_role(bytecode, length);
        if (role != 0)
        {
            uint64_t hash = fnv1a64(bytecode, (size_t)length);
            dump_ps_asm(bytecode, length, hash, kRoleNames[role]);
            register_combine_ps(*out_shader, hash, role, 1);
        }
        else if (g_dumpAsm && binds_ao_names(bytecode, length))
        {
            dump_ps_asm(bytecode, length, fnv1a64(bytecode, (size_t)length), "ao family");
        }
    }
    if (SUCCEEDED(hr) && !g_inCreateMagenta && g_aoProbe && bytecode != NULL && length != 0 &&
        out_shader != NULL && *out_shader != NULL &&
        fnv1a64(bytecode, (size_t)length) == kAoUpsampleCsHash)
    {
        if (g_aoOrigCs != NULL && g_aoOrigCs != *out_shader)
        {
            g_aoOrigCs->Release();
            g_aoOrigCs = NULL;
        }
        if (g_aoOrigCs == NULL)
        {
            g_aoOrigCs = *out_shader;
            g_aoOrigCs->AddRef();
        }
        ao_probe_cs_for_device(self);
        if (!g_aoUpsampleCapturedLogged)
        {
            g_aoUpsampleCapturedLogged = 1;
            log_core("mgsvcs_core: ao upsample captured 627c7dcb7f702d48");
        }
    }
    return hr;
}

static void STDMETHODCALLTYPE HookPSSetShader(
    ID3D11DeviceContext* self,
    ID3D11PixelShader* shader,
    ID3D11ClassInstance* const* instances,
    UINT num_instances)
{
    ID3D11PixelShader* bind = shader;
    if (t_nestPs > 0)
    {
        lm_note_nested("PSSetShader");
        if (g_origPSSet != NULL)
        {
            g_origPSSet(self, shader, instances, num_instances);
        }
        return;
    }
    NestScope nestPs(&t_nestPs);
    note_combine_bind(shader);
    t_lastPsCtx = self;
    t_lastPs = shader;
    cl_on_bind_ps(self, shader);   // ADR-0075 am. 3: the sun's direction for the character light, at Fox's sun shader
    if (ID3D11PixelShader* hairPs = hair_bind_ps(shader))
    {
        bind = hairPs;   // our hair shader in place of Fox's (t_lastPs stays Fox's, so the draw still knows it is hair)
    }
    if (ID3D11PixelShader* dofPs = dof_bind_ps(shader))
    {
        bind = dofPs;   // ADR-0050: our cutscene DOF bake in place of Fox's (t_lastPs stays Fox's)
    }
    if (g_aoOrigPs != NULL && g_aoProbePs != NULL &&
        (shader == g_aoOrigPs || shader == g_aoProbePs))
    {
        bind = g_aoLive ? g_aoProbePs : g_aoOrigPs;
        g_aoFoxTick = GetTickCount();   // the game draws its AO pass (the stand-in at the combine stays off)
        if (!g_aoPsBindLogged)
        {
            g_aoPsBindLogged = 1;
            log_core("mgsvcs_core: ao ps bind-time swap active");
        }
    }
    if (g_bloomOrigPs != NULL && g_bloomAltPs != NULL &&
        (shader == g_bloomOrigPs || shader == g_bloomAltPs))
    {
        bind = g_bloomLive ? g_bloomAltPs : g_bloomOrigPs;
        if (!g_bloomPsBindLogged)
        {
            g_bloomPsBindLogged = 1;
            log_core("mgsvcs_core: bloom ps bind-time swap active");
        }
    }
    if (g_bloomBlurHOrigPs != NULL && g_bloomBlurHAltPs != NULL &&
        (shader == g_bloomBlurHOrigPs || shader == g_bloomBlurHAltPs))
    {
        bind = g_bloomLive ? g_bloomBlurHAltPs : g_bloomBlurHOrigPs;
        if (!g_bloomBlurHBindLogged)
        {
            g_bloomBlurHBindLogged = 1;
            log_core("mgsvcs_core: bloom conv H bind-time swap active");
        }
    }
    if (g_bloomBlurVOrigPs != NULL && g_bloomBlurVAltPs != NULL &&
        (shader == g_bloomBlurVOrigPs || shader == g_bloomBlurVAltPs))
    {
        bind = g_bloomLive ? g_bloomBlurVAltPs : g_bloomBlurVOrigPs;
        if (!g_bloomBlurVBindLogged)
        {
            g_bloomBlurVBindLogged = 1;
            log_core("mgsvcs_core: bloom conv V bind-time swap active");
        }
    }
    if (g_bloomGradeOrigPs != NULL && g_bloomGradeAltPs != NULL &&
        (shader == g_bloomGradeOrigPs || shader == g_bloomGradeAltPs))
    {
        bind = g_gradeLive ? g_bloomGradeAltPs : g_bloomGradeOrigPs;
        if (!g_bloomGradePsBindLogged)
        {
            g_bloomGradePsBindLogged = 1;
            log_core("mgsvcs_core: grade bind-time swap active");
        }
    }
    if (g_companion && shader != NULL && shader == g_bloomGradeOrigPs && bind == shader)
    {
        // ADR-0070 am. 5: eye adaptation with the lighting add-on: the grade copy with the eye step (mgsvcs_eye.h)
        if (ID3D11PixelShader* eye = eye_grade_ps(self))
        {
            bind = eye;
        }
    }
    // ADR-0070 am. 7 (2026-10-28, human: "hdr off is buggy, looks like theres no lighting"): with the lighting add-on the game's
    // combine is the add-on's to change (its light, bounce and fog go into it); with its HDR off the game binds b94d5406, which
    // these swaps matched, and our copy (for the water caustics' extras) hid the pass from it. No combine swaps in companion mode.
    if (!g_companion && g_toneOrigPs != NULL && g_toneAltPs != NULL &&
        (shader == g_toneOrigPs || shader == g_toneAltPs || (shader == g_toneDebugPs && shader != NULL) ||
            (shader == g_toneGiPs && shader != NULL)))
    {
        bind = g_toneLive == 2 && g_toneDebugPs != NULL ? g_toneDebugPs : (g_toneLive ? g_toneAltPs : g_toneOrigPs);
        if (g_toneLive != 2 && g_toneGiPs != NULL && combine_extras_live())
        {
            bind = g_toneGiPs;   // GI / shafts / caustics each on its own switch; the Tonemap switch only picks the curve
        }
        if (!g_toneBindLogged)
        {
            g_toneBindLogged = 1;
            log_core("mgsvcs_core: tonemap bind-time swap active");
        }
    }
    for (int ri = 0; ri < 2; ++ri)
    {
        // S2: the rain combine, chosen exactly as the normal one above; [tonemap] rain_copy / the menu switch off = Fox's
        if (!g_companion && g_rainOrigPs[ri] != NULL && g_rainAltPs[ri] != NULL &&
            (shader == g_rainOrigPs[ri] || shader == g_rainAltPs[ri] || (shader == g_rainDebugPs[ri] && shader != NULL) ||
                (shader == g_rainGiPs[ri] && shader != NULL)))
        {
            bind = g_toneLive == 2 && g_rainDebugPs[ri] != NULL ? g_rainDebugPs[ri] : (g_toneLive ? g_rainAltPs[ri] : g_rainOrigPs[ri]);
            if (g_toneLive != 2 && g_rainGiPs[ri] != NULL && combine_extras_live())
            {
                bind = g_rainGiPs[ri];
            }
            if (!g_rainCopy)
            {
                bind = g_rainOrigPs[ri];
            }
            if (!g_rainBindLogged && bind != g_rainOrigPs[ri])
            {
                g_rainBindLogged = 1;
                log_core("mgsvcs_core: rain combine bind-time swap active (S2: our lighting in rain)");
            }
        }
    }
    if (g_statusHud && g_blitOrigPs != NULL)
    {
        int i;
        int family = shader == g_blitOrigPs ? 1 : 0;
        for (i = 0; i < 8; ++i)
        {
            if (shader == g_blitHudPs[i])
            {
                family = 1;
            }
        }
        if (family)
        {
            int idx = (g_aoLive ? 4 : 0) + (g_bloomLive ? 2 : 0) + (g_gradeLive ? 1 : 0);
            if (g_blitHudPs[idx] != NULL)
            {
                bind = g_blitHudPs[idx];
            }
            else
            {
                bind = g_blitOrigPs;
            }
            if (!g_blitPsBindLogged)
            {
                g_blitPsBindLogged = 1;
                log_core("mgsvcs_core: status hud bind-time swap active");
            }
        }
    }
    int tookFilm = 0;
    {
        // ADR-0047: the film print variant of our grade copy (and Fox's t20..t22 / b12 back after it)
        fd_at_grade(self, shader);   // ADR-0073 S0: the grade's inputs, when the automatic run asked
        ID3D11PixelShader* film = film_bind(self, shader);
        if (film != NULL)
        {
            bind = film;
            tookFilm = 1;
        }
    }
    {
        // ADR-0030 extended: Fox's visible sky -> our copy (and Fox's t4 / b13 back after it)
        ID3D11PixelShader* sky = skydome_bind(self, shader);
        if (sky != NULL)
        {
            bind = sky;
        }
    }
    if (g_companion && shader != NULL && shader == g_bloomGradeOrigPs)
    {
        // am. 9: what the grade was drawn with (the filter's copy, another copy of ours, the game's own)
        InterlockedIncrement(tookFilm ? &g_gradeBindFilter : (bind != shader ? &g_gradeBindCopy : &g_gradeBindGame));
    }
    if (g_companion && shader != NULL && bind != shader && (shader == g_bloomGradeOrigPs || shader == g_blitOrigPs ||
            shader == g_bloomOrigPs || shader == g_bloomBlurHOrigPs || shader == g_bloomBlurVOrigPs))
    {
        // ADR-0070 am. 5: the lighting add-on knows these passes by their shader (its upscaler and HDR at the grade and
        // GammaControl, its HDR's 4x reduction, which may be the bloom extract): our copy counts as Fox's there
        companion_alias(bind, shader);
        if (shader == g_bloomGradeOrigPs)
        {
            eye_grade_bind(self);   // the curve and factor for the copy's eye step
            companion_grade_twin(self, bind);   // am. 6: with HDR on, the copy's HDR form for the add-on
        }
    }
    if (g_origPSSet != NULL)
    {
        g_origPSSet(self, bind, instances, num_instances);
    }
}

static void STDMETHODCALLTYPE HookCSSetShader(
    ID3D11DeviceContext* self,
    ID3D11ComputeShader* shader,
    ID3D11ClassInstance* const* instances,
    UINT num_instances)
{
    ID3D11ComputeShader* bind = shader;
    note_combine_bind(shader);
    if (g_aoOrigCs != NULL && g_aoProbeCs != NULL &&
        (shader == g_aoOrigCs || shader == g_aoProbeCs))
    {
        bind = g_aoLive ? g_aoProbeCs : g_aoOrigCs;
        if (!g_aoCsBindLogged)
        {
            g_aoCsBindLogged = 1;
            log_core("mgsvcs_core: ao cs bind-time swap active");
        }
    }
    if (g_origCSSet != NULL)
    {
        g_origCSSet(self, bind, instances, num_instances);
    }
}

static void patch_context(ID3D11DeviceContext* ctx);

static HRESULT STDMETHODCALLTYPE HookCreateDeferredContext(
    ID3D11Device* self,
    UINT flags,
    ID3D11DeviceContext** out_ctx)
{
    HRESULT hr;
    if (g_origCreateDef == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreateDef(self, flags, out_ctx);
    if (SUCCEEDED(hr) && out_ctx != NULL)
    {
        patch_context(*out_ctx);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateDeferredContext1(
    ID3D11Device* self,
    UINT flags,
    ID3D11DeviceContext1** out_ctx)
{
    HRESULT hr;
    if (g_origCreateDef1 == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreateDef1(self, flags, out_ctx);
    if (SUCCEEDED(hr) && out_ctx != NULL)
    {
        patch_context(*out_ctx);
    }
    return hr;
}

static void STDMETHODCALLTYPE HookGetImmediateContext(
    ID3D11Device* self,
    ID3D11DeviceContext** out_ctx)
{
    if (g_origGetImm == NULL)
    {
        return;
    }
    g_origGetImm(self, out_ctx);
    if (out_ctx != NULL)
    {
        patch_context(*out_ctx);
    }
}

static void STDMETHODCALLTYPE HookGetImmediateContext1(
    ID3D11Device* self,
    ID3D11DeviceContext1** out_ctx)
{
    if (g_origGetImm1 == NULL)
    {
        return;
    }
    g_origGetImm1(self, out_ctx);
    if (out_ctx != NULL)
    {
        patch_context(*out_ctx);
    }
}

static const char* dxgi_format_name(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "R16G16B16A16_TYPELESS";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R16G16_TYPELESS: return "R16G16_TYPELESS";
    case DXGI_FORMAT_R16G16_FLOAT: return "R16G16_FLOAT";
    case DXGI_FORMAT_R16G16_UNORM: return "R16G16_UNORM";
    case DXGI_FORMAT_R32_TYPELESS: return "R32_TYPELESS";
    case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
    case DXGI_FORMAT_R32_UINT: return "R32_UINT";
    case DXGI_FORMAT_R32_SINT: return "R32_SINT";
    case DXGI_FORMAT_R24G8_TYPELESS: return "R24G8_TYPELESS";
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return "R32_FLOAT_X8X24_TYPELESS";
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: return "X32_TYPELESS_G8X24_UINT";
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return "R24_UNORM_X8_TYPELESS";
    case DXGI_FORMAT_X24_TYPELESS_G8_UINT: return "X24_TYPELESS_G8_UINT";
    case DXGI_FORMAT_R8_TYPELESS: return "R8_TYPELESS";
    case DXGI_FORMAT_R8_UNORM: return "R8_UNORM";
    case DXGI_FORMAT_A8_UNORM: return "A8_UNORM";
    case DXGI_FORMAT_R16_UNORM: return "R16_UNORM";
    case DXGI_FORMAT_BC1_UNORM: return "BC1_UNORM";
    case DXGI_FORMAT_BC1_UNORM_SRGB: return "BC1_UNORM_SRGB";
    case DXGI_FORMAT_BC3_UNORM: return "BC3_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R32G8X24_TYPELESS: return "R32G8X24_TYPELESS";
    case DXGI_FORMAT_D32_FLOAT: return "D32_FLOAT";
    case DXGI_FORMAT_D24_UNORM_S8_UINT: return "D24_UNORM_S8_UINT";
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "D32_FLOAT_S8X24_UINT";
    default: return NULL;
    }
}

static void record_texture2d(const D3D11_TEXTURE2D_DESC* desc)
{
    char line[256];
    char bind[48];
    const char* fmt;
    size_t i;
    int is_new = 1;

    if (!g_dumpTextures || desc == NULL)
    {
        return;
    }

    bind[0] = '\0';
    if (desc->BindFlags & D3D11_BIND_RENDER_TARGET)
    {
        strcat_s(bind, "RT+");
    }
    if (desc->BindFlags & D3D11_BIND_DEPTH_STENCIL)
    {
        strcat_s(bind, "DS+");
    }
    if (desc->BindFlags & D3D11_BIND_SHADER_RESOURCE)
    {
        strcat_s(bind, "SRV+");
    }
    if (desc->BindFlags & D3D11_BIND_UNORDERED_ACCESS)
    {
        strcat_s(bind, "UAV+");
    }
    if (bind[0] == '\0')
    {
        strcat_s(bind, "none+");
    }
    bind[strlen(bind) - 1] = '\0';

    if (g_csReady)
    {
        EnterCriticalSection(&g_logCs);
    }
    for (i = 0; i < g_seenTexCount; ++i)
    {
        if (g_seenTex[i].width == desc->Width &&
            g_seenTex[i].height == desc->Height &&
            g_seenTex[i].mips == desc->MipLevels &&
            g_seenTex[i].samples == desc->SampleDesc.Count &&
            g_seenTex[i].bind == desc->BindFlags &&
            g_seenTex[i].format == desc->Format)
        {
            is_new = 0;
            break;
        }
    }
    if (is_new && g_seenTexCount < kMaxUniqueTex)
    {
        g_seenTex[g_seenTexCount].width = desc->Width;
        g_seenTex[g_seenTexCount].height = desc->Height;
        g_seenTex[g_seenTexCount].mips = desc->MipLevels;
        g_seenTex[g_seenTexCount].samples = desc->SampleDesc.Count;
        g_seenTex[g_seenTexCount].bind = desc->BindFlags;
        g_seenTex[g_seenTexCount].format = desc->Format;
        g_seenTexCount += 1;
        fmt = dxgi_format_name(desc->Format);
        if (fmt != NULL)
        {
            sprintf_s(line, sizeof(line), "tex2d %ux%u fmt=%s bind=%s mips=%u samples=%u unique=%llu",
                desc->Width, desc->Height, fmt, bind, desc->MipLevels, desc->SampleDesc.Count,
                (unsigned long long)g_seenTexCount);
        }
        else
        {
            sprintf_s(line, sizeof(line), "tex2d %ux%u fmt=%u bind=%s mips=%u samples=%u unique=%llu",
                desc->Width, desc->Height, (unsigned)desc->Format, bind, desc->MipLevels,
                desc->SampleDesc.Count, (unsigned long long)g_seenTexCount);
        }
        log_line("mgsvcs_textures.log", line);
    }
    if (g_csReady)
    {
        LeaveCriticalSection(&g_logCs);
    }
}

// ---- Float object-velocity research (ADR-0024 follow-up): which created texture is Fox's velocity? ----
// Candidates = screen-sized BGRA8 render targets (velocity t3 and rt0 are 2560x1440 B8G8R8A8_TYPELESS,
// VERIFIED). Each gets a creation number per size; the velocity draw logs which numbers it uses.
// If the numbers repeat across launches, a later build can create that texture as 16-bit float.
struct TexCandidate
{
    ID3D11Texture2D* tex;
    UINT width;
    UINT height;
    LONG number;
};
static const size_t kMaxTexCandidates = 256;
static TexCandidate g_texCandidates[kMaxTexCandidates];
static size_t g_texCandidateNext = 0;
static LONG g_texCandidateCount = 0;
static UINT g_texCandidateW = 0;
static UINT g_texCandidateH = 0;
static SRWLOCK g_texCandidateLock = SRWLOCK_INIT;

static int dlaa_armed(void);

static const size_t kMaxUpgraded = 8;
static ID3D11Resource* g_upgradedTex[kMaxUpgraded];
static size_t g_upgradedNext = 0;
static int g_srgbOnUpgradedLogged = 0;

static int is_upgraded_texture(ID3D11Resource* res)
{
    size_t i;
    if (res == NULL)
    {
        return 0;
    }
    for (i = 0; i < kMaxUpgraded; ++i)
    {
        if (g_upgradedTex[i] == res)
        {
            return 1;
        }
    }
    return 0;
}

static int is_texture_candidate(const D3D11_TEXTURE2D_DESC* desc)
{
    return desc != NULL && desc->Width >= 640 && desc->MipLevels == 1 && desc->ArraySize == 1 &&
        desc->SampleDesc.Count == 1 && (desc->BindFlags & D3D11_BIND_RENDER_TARGET) != 0 &&
        (desc->Format == DXGI_FORMAT_B8G8R8A8_TYPELESS || desc->Format == DXGI_FORMAT_B8G8R8A8_UNORM);
}

// Number the next candidate before it is created (same scheme as the probe that found #6/#7).
static LONG claim_texture_candidate(const D3D11_TEXTURE2D_DESC* desc)
{
    LONG n;
    if (!dlaa_armed() || !is_texture_candidate(desc))
    {
        return 0;
    }
    AcquireSRWLockExclusive(&g_texCandidateLock);
    if (desc->Width != g_texCandidateW || desc->Height != g_texCandidateH)
    {
        // New size (startup, resolution change): numbering restarts for that size.
        g_texCandidateW = desc->Width;
        g_texCandidateH = desc->Height;
        g_texCandidateCount = 0;
    }
    n = ++g_texCandidateCount;
    ReleaseSRWLockExclusive(&g_texCandidateLock);
    return n;
}

static void bind_texture_candidate(LONG number, const D3D11_TEXTURE2D_DESC* desc, ID3D11Texture2D* tex)
{
    if (number == 0 || tex == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_texCandidateLock);
    g_texCandidates[g_texCandidateNext].tex = tex;
    g_texCandidates[g_texCandidateNext].width = desc->Width;
    g_texCandidates[g_texCandidateNext].height = desc->Height;
    g_texCandidates[g_texCandidateNext].number = number;
    g_texCandidateNext = (g_texCandidateNext + 1) % kMaxTexCandidates;
    ReleaseSRWLockExclusive(&g_texCandidateLock);
}

static LONG texture_candidate_number(ID3D11Resource* res)
{
    LONG n = 0;
    size_t i;
    AcquireSRWLockShared(&g_texCandidateLock);
    for (i = 0; i < kMaxTexCandidates; ++i)
    {
        if (g_texCandidates[i].tex != NULL && static_cast<ID3D11Resource*>(g_texCandidates[i].tex) == res)
        {
            n = g_texCandidates[i].number;
        }
    }
    ReleaseSRWLockShared(&g_texCandidateLock);
    return n;
}

// Is this Fox's g_tex_mesh? 8x8 BGRA8 with initial data, G = B = 1, A = 64, R = 4 * rank + 1 covering all 64 ranks.
static int is_mesh_dither(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, unsigned char* ranks)
{
    unsigned long long seen = 0;
    UINT x, y;
    if (d == NULL || init == NULL || init->pSysMem == NULL || d->Width != 8 || d->Height != 8 || d->MipLevels > 1 ||
        d->ArraySize != 1 || (d->Format != DXGI_FORMAT_B8G8R8A8_UNORM && d->Format != DXGI_FORMAT_B8G8R8A8_TYPELESS))
    {
        return 0;
    }
    for (y = 0; y < 8; ++y)
    {
        const unsigned char* row = static_cast<const unsigned char*>(init->pSysMem) + (size_t)y * init->SysMemPitch;
        for (x = 0; x < 8; ++x)
        {
            const unsigned char* px = row + x * 4;  // B G R A
            if (px[0] != 1 || px[1] != 1 || px[3] != 64 || (px[2] & 3) != 1)
            {
                return 0;
            }
            ranks[y * 8 + x] = (unsigned char)(px[2] >> 2);
            seen |= 1ull << (px[2] >> 2);
        }
    }
    return seen == ~0ull;
}

static HRESULT STDMETHODCALLTYPE HookCreateTexture2D(
    ID3D11Device* self,
    const D3D11_TEXTURE2D_DESC* desc,
    const D3D11_SUBRESOURCE_DATA* initial,
    ID3D11Texture2D** out_tex)
{
    HRESULT hr;
    if (g_origCreateTex2D == NULL)
    {
        return E_FAIL;
    }
    if (g_pfxFogArmed && desc != NULL && out_tex != NULL && desc->ArraySize == 1)
    {
        // ADR-0069 am. 16 step 3: their volumetric fog makes the game's 512 x 256 fog texture larger, same layout, with
        // unordered access (their glue's create_resource event)
        UINT width = desc->Width, height = desc->Height;
        if (pfx_atmo_creating(&width, &height, desc->Format, (desc->BindFlags & D3D11_BIND_RENDER_TARGET) != 0))
        {
            D3D11_TEXTURE2D_DESC up = *desc;
            up.Width = width;
            up.Height = height;
            up.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
            hr = g_origCreateTex2D(self, &up, initial, out_tex);
            pfx_atmo_created(SUCCEEDED(hr) ? *out_tex : NULL);
            if (SUCCEEDED(hr))
            {
                record_texture2d(&up);
                return hr;
            }
            log_core("mgsvcs_core: pfx: volumetric fog: the larger fog texture could not be made; the game's stays");
        }
    }
    LONG number = claim_texture_candidate(desc);
    // Width >= 1024: numbering restarts per size, and run 2026-10-04 also hit an unrelated 640x360 #6
    // (game hung on the next load).
    if (g_dlaaFloatVel && number != 0 && initial == NULL && out_tex != NULL && desc->Width >= 1024 &&
        (number == g_dlaaFloatVelNumbers[0] || number == g_dlaaFloatVelNumbers[1]))
    {
        D3D11_TEXTURE2D_DESC up = *desc;
        up.Format = DXGI_FORMAT_R16G16B16A16_TYPELESS;
        hr = g_origCreateTex2D(self, &up, NULL, out_tex);
        if (SUCCEEDED(hr) && *out_tex != NULL)
        {
            char line[128];
            g_upgradedTex[g_upgradedNext] = *out_tex;  // lookup key only
            g_upgradedNext = (g_upgradedNext + 1) % kMaxUpgraded;
            record_texture2d(desc);
            bind_texture_candidate(number, desc, *out_tex);
            sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa float velocity: texture #%ld (%ux%u) created as RGBA16F",
                (long)number, desc->Width, desc->Height);
            log_core(line);
            return hr;
        }
        log_core("mgsvcs_core: dlaa float velocity: RGBA16F create failed; kept BGRA8");
    }
    unsigned char ranks[64];
    if (hair_armed() && is_mesh_dither(desc, initial, ranks))
    {
        hair_note_mesh_ranks(ranks);   // soft hair edges: the hair copy keeps Fox's fade pattern
    }
    if (g_dlaaEnable && g_dlaaDitherRotate && out_tex != NULL && is_mesh_dither(desc, initial, ranks))
    {
        // Same texture, but updatable (the game makes it IMMUTABLE) so the rank can move each frame.
        D3D11_TEXTURE2D_DESC up = *desc;
        up.Usage = D3D11_USAGE_DEFAULT;
        up.CPUAccessFlags = 0;
        hr = g_origCreateTex2D(self, &up, initial, out_tex);
        if (SUCCEEDED(hr) && *out_tex != NULL)
        {
            ID3D11Texture2D* old;
            (*out_tex)->AddRef();
            memcpy(g_meshDitherRank, ranks, sizeof(ranks));
            old = static_cast<ID3D11Texture2D*>(
                InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_meshDitherTex), *out_tex));
            if (old != NULL)
            {
                old->Release();
            }
            g_meshDitherShift = 0;
            record_texture2d(desc);
            bind_texture_candidate(number, desc, *out_tex);
            log_core("mgsvcs_core: dlaa found Fox's g_tex_mesh dither (8x8 Bayer); its rank moves each DLAA frame");
            return hr;
        }
    }
    hr = g_origCreateTex2D(self, desc, initial, out_tex);
    if (SUCCEEDED(hr))
    {
        record_texture2d(desc);
        bind_texture_candidate(number, desc, out_tex != NULL ? *out_tex : NULL);
        bike_icon_on_create(self, desc, initial, out_tex != NULL ? *out_tex : NULL);   // motorcycle: the HUD icon atlas
        wall_relief_on_create(desc, initial, out_tex != NULL ? *out_tex : NULL);   // ADR-0062: picked wall textures
    }
    return hr;
}

static void format_token(DXGI_FORMAT format, char* out, size_t out_size)
{
    const char* name = dxgi_format_name(format);
    if (name != NULL)
    {
        sprintf_s(out, out_size, "%s", name);
        return;
    }
    if (format == DXGI_FORMAT_UNKNOWN)
    {
        sprintf_s(out, out_size, "inherit");
        return;
    }
    sprintf_s(out, out_size, "%u", (unsigned)format);
}

static const char* rtv_dim_name(D3D11_RTV_DIMENSION dim)
{
    switch (dim)
    {
    case D3D11_RTV_DIMENSION_TEXTURE2D: return "TEX2D";
    case D3D11_RTV_DIMENSION_TEXTURE2DARRAY: return "TEX2DARRAY";
    case D3D11_RTV_DIMENSION_TEXTURE2DMS: return "TEX2DMS";
    case D3D11_RTV_DIMENSION_TEXTURE3D: return "TEX3D";
    case D3D11_RTV_DIMENSION_UNKNOWN: return "DEFAULT";
    default: return "OTHER";
    }
}

static const char* dsv_dim_name(D3D11_DSV_DIMENSION dim)
{
    switch (dim)
    {
    case D3D11_DSV_DIMENSION_TEXTURE2D: return "TEX2D";
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY: return "TEX2DARRAY";
    case D3D11_DSV_DIMENSION_TEXTURE2DMS: return "TEX2DMS";
    case D3D11_DSV_DIMENSION_UNKNOWN: return "DEFAULT";
    default: return "OTHER";
    }
}

static const char* uav_dim_name(D3D11_UAV_DIMENSION dim)
{
    switch (dim)
    {
    case D3D11_UAV_DIMENSION_TEXTURE2D: return "TEX2D";
    case D3D11_UAV_DIMENSION_TEXTURE2DARRAY: return "TEX2DARRAY";
    case D3D11_UAV_DIMENSION_TEXTURE3D: return "TEX3D";
    case D3D11_UAV_DIMENSION_BUFFER: return "BUFFER";
    case D3D11_UAV_DIMENSION_UNKNOWN: return "DEFAULT";
    default: return "OTHER";
    }
}

static int resource_extent(
    ID3D11Resource* resource,
    UINT* width,
    UINT* height,
    UINT* depth,
    UINT* array_size,
    DXGI_FORMAT* format)
{
    ID3D11Texture2D* tex2 = NULL;
    ID3D11Texture3D* tex3 = NULL;
    D3D11_TEXTURE2D_DESC d2 = {};
    D3D11_TEXTURE3D_DESC d3 = {};

    if (resource == NULL)
    {
        return 0;
    }
    if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex2))) && tex2 != NULL)
    {
        tex2->GetDesc(&d2);
        tex2->Release();
        *width = d2.Width;
        *height = d2.Height;
        *depth = 1;
        *array_size = d2.ArraySize;
        *format = d2.Format;
        return 2;
    }
    if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture3D), reinterpret_cast<void**>(&tex3))) && tex3 != NULL)
    {
        tex3->GetDesc(&d3);
        tex3->Release();
        *width = d3.Width;
        *height = d3.Height;
        *depth = d3.Depth;
        *array_size = 1;
        *format = d3.Format;
        return 3;
    }
    return 0;
}

static void record_view(
    const char* kind_name,
    UINT kind,
    UINT width,
    UINT height,
    UINT depth,
    UINT array_size,
    DXGI_FORMAT res_fmt,
    DXGI_FORMAT view_fmt,
    UINT dim,
    UINT mip,
    UINT flags,
    const char* dim_name)
{
    UniqueView row;
    char line[320];
    char res_name[48];
    char view_name[48];
    size_t i;
    int is_new = 1;

    if (!g_dumpViews)
    {
        return;
    }

    row.width = width;
    row.height = height;
    row.depth = depth;
    row.array_size = array_size;
    row.mip = mip;
    row.flags = flags;
    row.kind = kind;
    row.dim = dim;
    row.res_fmt = res_fmt;
    row.view_fmt = view_fmt;

    if (g_csReady)
    {
        EnterCriticalSection(&g_logCs);
    }
    for (i = 0; i < g_seenViewCount; ++i)
    {
        if (g_seenView[i].width == row.width &&
            g_seenView[i].height == row.height &&
            g_seenView[i].depth == row.depth &&
            g_seenView[i].array_size == row.array_size &&
            g_seenView[i].mip == row.mip &&
            g_seenView[i].flags == row.flags &&
            g_seenView[i].kind == row.kind &&
            g_seenView[i].dim == row.dim &&
            g_seenView[i].res_fmt == row.res_fmt &&
            g_seenView[i].view_fmt == row.view_fmt)
        {
            is_new = 0;
            break;
        }
    }
    if (is_new && g_seenViewCount < kMaxUniqueView)
    {
        g_seenView[g_seenViewCount] = row;
        g_seenViewCount += 1;
        format_token(res_fmt, res_name, sizeof(res_name));
        format_token(view_fmt, view_name, sizeof(view_name));
        sprintf_s(line, sizeof(line),
            "%s %ux%ux%u arr=%u res=%s view=%s dim=%s mip=%u flags=%u unique=%llu",
            kind_name, width, height, depth, array_size, res_name, view_name, dim_name, mip, flags,
            (unsigned long long)g_seenViewCount);
        log_line("mgsvcs_views.log", line);
    }
    if (g_csReady)
    {
        LeaveCriticalSection(&g_logCs);
    }
}

// Views on an upgraded velocity texture: Fox asks for B8G8R8A8; give it the float equivalent.
static DXGI_FORMAT upgraded_view_format(DXGI_FORMAT asked)
{
    if ((asked == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || asked == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB) &&
        !g_srgbOnUpgradedLogged)
    {
        g_srgbOnUpgradedLogged = 1;
        log_core("mgsvcs_core: dlaa float velocity: sRGB view requested on velocity texture (mapped to float)");
    }
    return DXGI_FORMAT_R16G16B16A16_FLOAT;
}

typedef HRESULT(STDMETHODCALLTYPE* CreateSrvFn)(ID3D11Device* self, ID3D11Resource* res,
    const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out);
static CreateSrvFn g_origCreateSrv = NULL;

static HRESULT STDMETHODCALLTYPE HookCreateShaderResourceView(ID3D11Device* self, ID3D11Resource* res,
    const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out)
{
    if (g_origCreateSrv == NULL)
    {
        return E_FAIL;
    }
    if (is_upgraded_texture(res))
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
        if (desc != NULL)
        {
            d = *desc;
        }
        else
        {
            d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            d.Texture2D.MipLevels = 1;
        }
        d.Format = upgraded_view_format(d.Format);
        return g_origCreateSrv(self, res, &d, out);
    }
    return g_origCreateSrv(self, res, desc, out);
}

static HRESULT STDMETHODCALLTYPE HookCreateRenderTargetView(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_RENDER_TARGET_VIEW_DESC* desc,
    ID3D11RenderTargetView** out_view)
{
    HRESULT hr;
    UINT width = 0;
    UINT height = 0;
    UINT depth = 0;
    UINT array_size = 1;
    DXGI_FORMAT res_fmt = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT view_fmt = DXGI_FORMAT_UNKNOWN;
    UINT dim = (UINT)D3D11_RTV_DIMENSION_UNKNOWN;
    UINT mip = 0;

    if (g_origCreateRtv == NULL)
    {
        return E_FAIL;
    }
    if (is_upgraded_texture(resource))
    {
        D3D11_RENDER_TARGET_VIEW_DESC d = {};
        if (desc != NULL)
        {
            d = *desc;
        }
        else
        {
            d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        }
        d.Format = upgraded_view_format(d.Format);
        return g_origCreateRtv(self, resource, &d, out_view);
    }
    hr = g_origCreateRtv(self, resource, desc, out_view);
    if (SUCCEEDED(hr) && resource_extent(resource, &width, &height, &depth, &array_size, &res_fmt))
    {
        if (desc != NULL)
        {
            view_fmt = desc->Format;
            dim = (UINT)desc->ViewDimension;
            if (desc->ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D)
            {
                mip = desc->Texture2D.MipSlice;
            }
            else if (desc->ViewDimension == D3D11_RTV_DIMENSION_TEXTURE3D)
            {
                mip = desc->Texture3D.MipSlice;
            }
        }
        record_view("rtv", 1, width, height, depth, array_size, res_fmt, view_fmt, dim, mip, 0,
            rtv_dim_name(desc != NULL ? desc->ViewDimension : D3D11_RTV_DIMENSION_UNKNOWN));
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateDepthStencilView(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_DEPTH_STENCIL_VIEW_DESC* desc,
    ID3D11DepthStencilView** out_view)
{
    HRESULT hr;
    UINT width = 0;
    UINT height = 0;
    UINT depth = 0;
    UINT array_size = 1;
    DXGI_FORMAT res_fmt = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT view_fmt = DXGI_FORMAT_UNKNOWN;
    UINT dim = (UINT)D3D11_DSV_DIMENSION_UNKNOWN;
    UINT mip = 0;
    UINT flags = 0;

    if (g_origCreateDsv == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreateDsv(self, resource, desc, out_view);
    if (SUCCEEDED(hr) && resource_extent(resource, &width, &height, &depth, &array_size, &res_fmt))
    {
        if (desc != NULL)
        {
            view_fmt = desc->Format;
            dim = (UINT)desc->ViewDimension;
            flags = desc->Flags;
            if (desc->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D)
            {
                mip = desc->Texture2D.MipSlice;
            }
        }
        record_view("dsv", 2, width, height, depth, array_size, res_fmt, view_fmt, dim, mip, flags,
            dsv_dim_name(desc != NULL ? desc->ViewDimension : D3D11_DSV_DIMENSION_UNKNOWN));
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE HookCreateUnorderedAccessView(
    ID3D11Device* self,
    ID3D11Resource* resource,
    const D3D11_UNORDERED_ACCESS_VIEW_DESC* desc,
    ID3D11UnorderedAccessView** out_view)
{
    HRESULT hr;
    UINT width = 0;
    UINT height = 0;
    UINT depth = 0;
    UINT array_size = 1;
    DXGI_FORMAT res_fmt = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT view_fmt = DXGI_FORMAT_UNKNOWN;
    UINT dim = (UINT)D3D11_UAV_DIMENSION_UNKNOWN;
    UINT mip = 0;
    UINT flags = 0;
    ID3D11Buffer* buf = NULL;
    D3D11_BUFFER_DESC bd = {};

    if (g_origCreateUav == NULL)
    {
        return E_FAIL;
    }
    hr = g_origCreateUav(self, resource, desc, out_view);
    if (FAILED(hr))
    {
        return hr;
    }
    if (desc != NULL)
    {
        view_fmt = desc->Format;
        dim = (UINT)desc->ViewDimension;
        if (desc->ViewDimension == D3D11_UAV_DIMENSION_TEXTURE2D)
        {
            mip = desc->Texture2D.MipSlice;
        }
        else if (desc->ViewDimension == D3D11_UAV_DIMENSION_TEXTURE3D)
        {
            mip = desc->Texture3D.MipSlice;
        }
        else if (desc->ViewDimension == D3D11_UAV_DIMENSION_BUFFER)
        {
            flags = desc->Buffer.Flags;
        }
    }
    if (resource_extent(resource, &width, &height, &depth, &array_size, &res_fmt))
    {
        record_view("uav", 3, width, height, depth, array_size, res_fmt, view_fmt, dim, mip, flags,
            uav_dim_name(desc != NULL ? desc->ViewDimension : D3D11_UAV_DIMENSION_UNKNOWN));
    }
    else if (resource != NULL &&
        SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) &&
        buf != NULL)
    {
        buf->GetDesc(&bd);
        buf->Release();
        record_view("uav", 3, bd.ByteWidth, 0, 0, 1, DXGI_FORMAT_UNKNOWN, view_fmt, dim, 0, flags,
            uav_dim_name(desc != NULL ? desc->ViewDimension : D3D11_UAV_DIMENSION_BUFFER));
    }
    return hr;
}

static int patch_slot(void* com_object, UINT slot, void* hook, void** orig_storage)
{
    void** vtable;
    DWORD old_protect = 0;
    DWORD tmp = 0;
    void* current;

    if (com_object == NULL)
    {
        return 0;
    }

    vtable = *reinterpret_cast<void***>(com_object);
    current = vtable[slot];
    if (current == hook)
    {
        return 1;
    }
    if (orig_storage != NULL && *orig_storage == NULL)
    {
        *orig_storage = current;
    }

    if (!VirtualProtect(&vtable[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect))
    {
        log_core("mgsvcs_core: VirtualProtect on vtable failed");
        return 0;
    }
    vtable[slot] = hook;
    VirtualProtect(&vtable[slot], sizeof(void*), old_protect, &tmp);
    return 1;
}

// ---- ADR-0024 step (a): DLAA observe (log only, never changes a draw) ----
// Draw / DrawIndexed are patched per vtable: immediate and deferred contexts may use
// different d3d11 implementations, so each vtable keeps its own original pointer.
typedef void(STDMETHODCALLTYPE* DrawFn)(ID3D11DeviceContext* self, UINT count, UINT start);
typedef void(STDMETHODCALLTYPE* DrawIndexedFn)(ID3D11DeviceContext* self, UINT count, UINT start, INT base);

struct VtableOrig
{
    void** vtable;
    void* orig;
};
static const size_t kMaxDrawVtables = 64;
static VtableOrig g_drawOrig[kMaxDrawVtables];
static VtableOrig g_drawIndexedOrig[kMaxDrawVtables];
static volatile LONG g_dlaaVelDraws = 0;
static volatile LONG g_dlaaVelDeferred = 0;
static volatile LONG g_dlaaFxaaDraws = 0;
static volatile LONG g_dlaaFxaaDeferred = 0;
static volatile LONG g_dlaaVelDetailLeft = 3;
static volatile LONG g_dlaaFxaaDetailLeft = 3;
static volatile LONG g_dlaaNextLogTick = 0;
static int g_dlaaLogLines = 0;
static const int kMaxDlaaLogLines = 240;

static void* find_vtable_orig(VtableOrig* table, void* com_object)
{
    void** vtable = *reinterpret_cast<void***>(com_object);
    size_t i;
    for (i = 0; i < kMaxDrawVtables; ++i)
    {
        if (table[i].vtable == vtable)
        {
            return table[i].orig;
        }
    }
    return NULL;
}

static SRWLOCK g_drawPatchLock = SRWLOCK_INIT;
static int g_drawTableFullLogged = 0;
static int g_drawOverwrittenLogged = 0;
static int g_drawRehookLogged = 0;

// Run 2026-10-03 logged "table full" every frame with 16 entries: MGSV either has more
// context vtables than that, or something rewrites the slot after us. Distinguish the two.
static void patch_slot_per_vtable(void* com_object, UINT slot, void* hook, VtableOrig* table, const char* name)
{
    void** vtable;
    size_t i;
    DWORD old_protect;
    DWORD tmp;
    char line[160];
    if (com_object == NULL)
    {
        return;
    }
    vtable = *reinterpret_cast<void***>(com_object);
    if (vtable[slot] == hook)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_drawPatchLock);
    for (i = 0; i < kMaxDrawVtables; ++i)
    {
        if (table[i].vtable == NULL || table[i].vtable == vtable)
        {
            break;
        }
    }
    if (i == kMaxDrawVtables)
    {
        if (!g_drawTableFullLogged)
        {
            g_drawTableFullLogged = 1;
            log_core("mgsvcs_core: dlaa vtable table full; some draws not hooked");
        }
    }
    else if (table[i].vtable == vtable && vtable[slot] == table[i].orig &&
        VirtualProtect(&vtable[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect))
    {
        // Slot holds the plain d3d11 function again (run 2026-10-03 saw this once):
        // likely a fresh vtable copy at a reused address. Re-hooking cannot chain anyone.
        vtable[slot] = hook;
        VirtualProtect(&vtable[slot], sizeof(void*), old_protect, &tmp);
        if (++g_drawRehookLogged <= 8)
        {
            sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa %s re-hooked vtable #%u (slot reset to original)",
                name, (unsigned)(i + 1));
            log_core(line);
        }
    }
    else if (table[i].vtable == vtable)
    {
        // Already ours once; another hooker replaced the slot. Do not chain over it.
        if (!g_drawOverwrittenLogged)
        {
            g_drawOverwrittenLogged = 1;
            sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa %s slot rewritten by someone else; left alone", name);
            log_core(line);
        }
    }
    else if (!VirtualProtect(&vtable[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect))
    {
        log_core("mgsvcs_core: VirtualProtect on draw vtable failed");
    }
    else
    {
        // Publish the original before the hook can run.
        table[i].orig = vtable[slot];
        MemoryBarrier();
        table[i].vtable = vtable;
        vtable[slot] = hook;
        VirtualProtect(&vtable[slot], sizeof(void*), old_protect, &tmp);
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa %s hooked vtable #%u", name, (unsigned)(i + 1));
        log_core(line);
    }
    ReleaseSRWLockExclusive(&g_drawPatchLock);
}

static void dlaa_log_view_texture(const char* tag, UINT slot, ID3D11View* view)
{
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    char line[224];
    if (view == NULL)
    {
        return;
    }
    view->GetResource(&res);
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex)
    {
        tex->GetDesc(&td);
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa   %s%u tex %ux%u %s mips=%u msaa=%u",
            tag, (unsigned)slot, (unsigned)td.Width, (unsigned)td.Height, dxgi_format_name(td.Format),
            (unsigned)td.MipLevels, (unsigned)td.SampleDesc.Count);
        tex->Release();
    }
    else
    {
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa   %s%u (not a 2D texture)", tag, (unsigned)slot);
    }
    if (res != NULL)
    {
        res->Release();
    }
    log_core(line);
}

static void dlaa_log_detail(ID3D11DeviceContext* ctx, const char* name, int indexed, UINT count)
{
    ID3D11ShaderResourceView* srvs[8] = {};
    ID3D11Buffer* cbs[8] = {};
    ID3D11RenderTargetView* rtvs[4] = {};
    ID3D11DepthStencilView* dsv = NULL;
    D3D11_VIEWPORT vp = {};
    UINT nvp = 1;
    UINT i;
    char line[224];

    sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa %s draw ctx=%s %s count=%u",
        name, ctx->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? "deferred" : "immediate",
        indexed ? "DrawIndexed" : "Draw", (unsigned)count);
    log_core(line);
    ctx->RSGetViewports(&nvp, &vp);
    if (nvp > 0)
    {
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa   viewport %.0fx%.0f at %.0f,%.0f",
            vp.Width, vp.Height, vp.TopLeftX, vp.TopLeftY);
        log_core(line);
    }
    ctx->PSGetShaderResources(0, 8, srvs);
    for (i = 0; i < 8; ++i)
    {
        dlaa_log_view_texture("t", i, srvs[i]);
        if (srvs[i] != NULL)
        {
            srvs[i]->Release();
        }
    }
    ctx->PSGetConstantBuffers(0, 8, cbs);
    for (i = 0; i < 8; ++i)
    {
        if (cbs[i] != NULL)
        {
            D3D11_BUFFER_DESC bd = {};
            cbs[i]->GetDesc(&bd);
            sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa   cb%u bytes=%u", (unsigned)i, (unsigned)bd.ByteWidth);
            log_core(line);
            cbs[i]->Release();
        }
    }
    ctx->OMGetRenderTargets(4, rtvs, &dsv);
    for (i = 0; i < 4; ++i)
    {
        dlaa_log_view_texture("rt", i, rtvs[i]);
        if (rtvs[i] != NULL)
        {
            rtvs[i]->Release();
        }
    }
    if (dsv != NULL)
    {
        dlaa_log_view_texture("ds", 0, dsv);
        dsv->Release();
    }
}

static void dlaa_census_tick(void)
{
    LONG now = (LONG)GetTickCount();
    LONG next = g_dlaaNextLogTick;
    char line[192];
    if (next != 0 && now - next < 0)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_dlaaNextLogTick, now + 5000, next) != next)
    {
        return;
    }
    if (next == 0 || g_dlaaLogLines >= kMaxDlaaLogLines)
    {
        return;
    }
    ++g_dlaaLogLines;
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: dlaa draws t=%lu velocity=%ld (deferred %ld) fxaa=%ld (deferred %ld)",
        (unsigned long)now,
        (long)InterlockedExchange(&g_dlaaVelDraws, 0), (long)InterlockedExchange(&g_dlaaVelDeferred, 0),
        (long)InterlockedExchange(&g_dlaaFxaaDraws, 0), (long)InterlockedExchange(&g_dlaaFxaaDeferred, 0));
    log_core(line);
}

// ---- step (c): CPU-side copies of every 480-byte constant buffer upload (cPSScene/cVSScene) ----
typedef HRESULT(STDMETHODCALLTYPE* MapFn)(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub,
    D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped);
typedef void(STDMETHODCALLTYPE* UnmapFn)(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub);
typedef void(STDMETHODCALLTYPE* UpdateSubresourceFn)(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub,
    const D3D11_BOX* box, const void* data, UINT row, UINT depth);

static const UINT kSceneCbBytes = 480;
static const size_t kMaxSceneUploads = 64;
struct SceneUpload
{
    ID3D11DeviceContext* ctx;
    ID3D11Resource* buffer;
    LONG serial;  // increases on every upload; keys the private jittered copies
    unsigned char bytes[480];
};
static VtableOrig g_mapOrig[kMaxDrawVtables];
static VtableOrig g_unmapOrig[kMaxDrawVtables];
static VtableOrig g_updateOrig[kMaxDrawVtables];
static SceneUpload g_sceneUploads[kMaxSceneUploads];
static size_t g_sceneNext = 0;
static SRWLOCK g_sceneLock = SRWLOCK_INIT;
// Open Maps of scene cbs per thread. Fox maps the VS and PS scene blocks back to back, so one slot lost one of them.
struct OpenMap
{
    ID3D11DeviceContext* ctx;
    ID3D11Resource* res;
    void* data;
};
static const int kMaxOpenMaps = 4;
static __declspec(thread) OpenMap t_openMaps[kMaxOpenMaps];
static __declspec(thread) int t_openMapCount = 0;
static volatile LONG g_dlaaCamNextTick = 0;
static int g_dlaaCamLines = 0;
static const int kMaxDlaaCamLines = 600;
static int g_dlaaCamFullLogged = 0;
static int g_dlaaCamMissLogged = 0;

static int scene_capture_armed(void)
{
    return g_dlaaCamera || g_dlaaEnable || g_vxEnable || g_expEnable || g_expFixed || g_expHuman || g_expLock || g_snapBusy || g_companion ||
        photo_scene_wanted() ||
        g_rt4On || g_upOn;   // ADR-0069: the ray tracing's camera / their upscaler's jitter come from the scene constants' Map
}

static int is_scene_cb(ID3D11Resource* res)
{
    D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_BUFFER_DESC bd = {};
    if (res == NULL)
    {
        return 0;
    }
    res->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        return 0;
    }
    static_cast<ID3D11Buffer*>(res)->GetDesc(&bd);
    return bd.ByteWidth == kSceneCbBytes && (bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0;
}

static volatile LONG g_sceneSerial = 0;

static void store_scene_upload(ID3D11DeviceContext* ctx, ID3D11Resource* res, const void* data)
{
    size_t i;
    AcquireSRWLockExclusive(&g_sceneLock);
    for (i = 0; i < kMaxSceneUploads; ++i)
    {
        if (g_sceneUploads[i].buffer == res && g_sceneUploads[i].ctx == ctx)
        {
            break;
        }
    }
    if (i == kMaxSceneUploads)
    {
        // Round-robin replace; only a lookup key, never dereferenced.
        i = g_sceneNext;
        g_sceneNext = (g_sceneNext + 1) % kMaxSceneUploads;
        g_sceneUploads[i].buffer = res;
        g_sceneUploads[i].ctx = ctx;
    }
    memcpy(g_sceneUploads[i].bytes, data, kSceneCbBytes);
    g_sceneUploads[i].serial = InterlockedIncrement(&g_sceneSerial);
    InterlockedIncrement(&g_dbgSceneUploads);
    ReleaseSRWLockExclusive(&g_sceneLock);
}

static int load_scene_upload(ID3D11DeviceContext* ctx, ID3D11Resource* res, float* out, LONG* serial = NULL)
{
    size_t i;
    int found = 0;
    AcquireSRWLockShared(&g_sceneLock);
    for (i = 0; i < kMaxSceneUploads; ++i)
    {
        if (g_sceneUploads[i].buffer == res && g_sceneUploads[i].ctx == ctx)
        {
            memcpy(out, g_sceneUploads[i].bytes, kSceneCbBytes);
            if (serial != NULL)
            {
                *serial = g_sceneUploads[i].serial;
            }
            found = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&g_sceneLock);
    return found;
}

// Same buffer uploaded on another context: newest copy (the scene constants are the same for the whole G-buffer pass).
static int load_scene_upload_any(ID3D11Resource* res, float* out)
{
    LONG best = -1;
    int found = 0;
    AcquireSRWLockShared(&g_sceneLock);
    for (size_t i = 0; i < kMaxSceneUploads; ++i)
    {
        if (g_sceneUploads[i].buffer == res && g_sceneUploads[i].serial > best)
        {
            best = g_sceneUploads[i].serial;
            memcpy(out, g_sceneUploads[i].bytes, kSceneCbBytes);
            found = 1;
        }
    }
    ReleaseSRWLockShared(&g_sceneLock);
    return found;
}

static float halton(LONG index, LONG base)
{
    float f = 1.0f;
    float r = 0.0f;
    while (index > 0)
    {
        f /= (float)base;
        r += f * (float)(index % base);
        index /= base;
    }
    return r;
}

// Pixel offset in [-0.5, 0.5); x right, y down. Index 0 = no jitter.
static void jitter_sample(LONG index, float* jx, float* jy)
{
    LONG i = index <= 0 ? 0 : ((index - 1) % 16) + 1;
    *jx = i ? halton(i, 2) - 0.5f : 0.0f;
    *jy = i ? halton(i, 3) - 0.5f : 0.0f;
}

static HRESULT STDMETHODCALLTYPE HookMap(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub,
    D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped)
{
    MapFn orig = reinterpret_cast<MapFn>(find_vtable_orig(g_mapOrig, self));
    HRESULT hr = orig != NULL ? orig(self, res, sub, type, flags, mapped) : E_FAIL;
    if (SUCCEEDED(hr) && mapped != NULL)
    {
        bike_track_map(self, res, type, mapped->pData);   // motorcycle layer (off unless [bike] enable = 1)
        w1_track_map(self, res, type, mapped->pData);     // ADR-0056 W1 probe (log only; inside its 1 s windows)
        pg_track_map(self, res, type, mapped->pData);     // ADR-0064 am. 14: object place + bone pose (probe GI on)
        fps_track_map(self, res, type, mapped->pData);    // ADR-0076 F0: Snake's world + bones ([fps] probe, log only)
        rt4_map(res, type, mapped->pData);                // ADR-0069: the constants the ray tracing reads (camera, bones)
    }
    if (SUCCEEDED(hr) && scene_capture_armed() && type != D3D11_MAP_READ && mapped != NULL && mapped->pData != NULL &&
        is_scene_cb(res))
    {
        if (t_openMapCount < kMaxOpenMaps)
        {
            t_openMaps[t_openMapCount].ctx = self;
            t_openMaps[t_openMapCount].res = res;
            t_openMaps[t_openMapCount].data = mapped->pData;
            ++t_openMapCount;
        }
        else
        {
            InterlockedIncrement(&g_dbgMapLost);
        }
    }
    return hr;
}

static void STDMETHODCALLTYPE HookUnmap(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub)
{
    UnmapFn orig = reinterpret_cast<UnmapFn>(find_vtable_orig(g_unmapOrig, self));
    bike_on_unmap(self, res);   // motorcycle layer: may lean the bike's / rider's bones before the GPU gets them
    w1_on_unmap(self, res);     // ADR-0056 W1 probe: the cVSObject world translation of this upload
    pg_on_unmap(self, res);     // ADR-0064 am. 14: hashes of this object upload (probe GI static test)
    fps_on_unmap(self, res);    // ADR-0076 F0: copies Snake's world / bones near the camera (log only)
    rt4_unmap(res);             // ADR-0069: the ray tracing copies what it noted at Map
    {
        int k;
        for (k = t_openMapCount - 1; k >= 0; --k)
        {
            if (t_openMaps[k].res == res && t_openMaps[k].ctx == self)
            {
                break;
            }
        }
        if (k >= 0)
        {
            // Copy before Unmap: the pointer is invalid afterwards. The game's data is only modified by the exposure
            // lock (ADR-0040, off unless switched on in the menu).
            lm_exposure_patch(t_openMaps[k].data);
            store_scene_upload(self, res, t_openMaps[k].data);
            for (; k + 1 < t_openMapCount; ++k)
            {
                t_openMaps[k] = t_openMaps[k + 1];
            }
            --t_openMapCount;
        }
        else if (scene_capture_armed() && is_scene_cb(res))
        {
            InterlockedIncrement(&g_dbgUnmapUnmatched);
        }
    }
    if (orig != NULL)
    {
        orig(self, res, sub);
    }
}

static void STDMETHODCALLTYPE HookUpdateSubresource(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub,
    const D3D11_BOX* box, const void* data, UINT row, UINT depth)
{
    UpdateSubresourceFn orig = reinterpret_cast<UpdateSubresourceFn>(find_vtable_orig(g_updateOrig, self));
    float locked[kSceneCbBytes / 4];
    float bikeLight[44];   // the bike's lights follow its lean (motorcycle layer, [bike] lights_follow)
    const void* bikePatched = bike_lf_update(res, box, data, bikeLight);
    if (bikePatched != NULL)
    {
        data = bikePatched;
    }
    if (scene_capture_armed() && box == NULL && data != NULL && is_scene_cb(res))
    {
        // const data: the exposure lock patches a copy, which then goes to the GPU instead (unlocked: the copy only
        // feeds Fox's live exposure to the menu, the game's own data goes through untouched)
        memcpy(locked, data, kSceneCbBytes);
        lm_exposure_patch(locked);
        if (g_expLock)
        {
            data = locked;
        }
        store_scene_upload(self, res, data);
    }
    if (orig != NULL)
    {
        orig(self, res, sub, box, data, row, depth);
    }
}

static void dlaa_log_cam_row(const float* r, UINT row, const char* tag)
{
    char line[192];
    sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa cam %s r%02u % .6g % .6g % .6g % .6g",
        tag, (unsigned)row, r[row * 4 + 0], r[row * 4 + 1], r[row * 4 + 2], r[row * 4 + 3]);
    log_core(line);
}

// Called at the velocity draw. First time: all 30 rows. Then every 2 s: rows Nexus 2615 relies on
// (0..3 projection*view, 4..7 projection, 21, 22 viewport, 28).
static void dlaa_log_camera(ID3D11DeviceContext* ctx)
{
    static const UINT kRows[] = { 0, 1, 2, 3, 4, 5, 6, 7, 21, 22, 28 };
    ID3D11Buffer* cb = NULL;
    float r[120];
    LONG now;
    LONG next;
    UINT i;
    ctx->PSGetConstantBuffers(2, 1, &cb);
    if (cb == NULL)
    {
        return;
    }
    if (!load_scene_upload(ctx, cb, r))
    {
        cb->Release();
        if (!g_dlaaCamMissLogged)
        {
            g_dlaaCamMissLogged = 1;
            log_core("mgsvcs_core: dlaa cam: no CPU upload seen for velocity-pass cb2 yet");
        }
        return;
    }
    cb->Release();
    if (!g_dlaaCamFullLogged)
    {
        g_dlaaCamFullLogged = 1;
        for (i = 0; i < 30; ++i)
        {
            dlaa_log_cam_row(r, i, "full");
        }
    }
    now = (LONG)GetTickCount();
    next = g_dlaaCamNextTick;
    if (next != 0 && now - next < 0)
    {
        return;
    }
    if (InterlockedCompareExchange(&g_dlaaCamNextTick, now + 2000, next) != next)
    {
        return;
    }
    if (g_dlaaCamLines >= kMaxDlaaCamLines)
    {
        return;
    }
    {
        char line[64];
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa cam t=%lu", (unsigned long)now);
        log_core(line);
    }
    for (i = 0; i < sizeof(kRows) / sizeof(kRows[0]); ++i)
    {
        dlaa_log_cam_row(r, kRows[i], "");
    }
    g_dlaaCamLines += 12;
}

// ---- step (e): camera history for float reprojection ----
// clip = A * world with A[i][j] = cPSScene row i, component j (shader does dp4(v, cb2[row])).
// reproj = Aprev * inverse(Acur): current clip -> previous clip. Built in double so the large
// world translation (~400 units) cancels without float error.
static SRWLOCK g_camLock = SRWLOCK_INIT;
static double g_camPrevA[16];
static int g_camHavePrev = 0;
static float g_camPrevW = 0.0f;
static float g_camPrevH = 0.0f;
static float g_camReproj[16];
static int g_camReprojValid = 0;

static int invert4(const double* m, double* out)
{
    double a[4][8];
    int i, j, k;
    for (i = 0; i < 4; ++i)
    {
        for (j = 0; j < 4; ++j)
        {
            a[i][j] = m[i * 4 + j];
            a[i][j + 4] = i == j ? 1.0 : 0.0;
        }
    }
    for (i = 0; i < 4; ++i)
    {
        int pivot = i;
        double best = fabs(a[i][i]);
        for (k = i + 1; k < 4; ++k)
        {
            if (fabs(a[k][i]) > best)
            {
                best = fabs(a[k][i]);
                pivot = k;
            }
        }
        if (best < 1e-30)
        {
            return 0;
        }
        if (pivot != i)
        {
            for (j = 0; j < 8; ++j)
            {
                double t = a[i][j];
                a[i][j] = a[pivot][j];
                a[pivot][j] = t;
            }
        }
        for (j = 0; j < 8; ++j)
        {
            if (j != i)
            {
                a[i][j] /= a[i][i];
            }
        }
        a[i][i] = 1.0;
        for (k = 0; k < 4; ++k)
        {
            if (k != i && a[k][i] != 0.0)
            {
                double f = a[k][i];
                for (j = 0; j < 8; ++j)
                {
                    a[k][j] -= f * a[i][j];
                }
            }
        }
    }
    for (i = 0; i < 4; ++i)
    {
        for (j = 0; j < 4; ++j)
        {
            out[i * 4 + j] = a[i][j + 4];
        }
    }
    return 1;
}

// pt-pc's camera-cut rule: the eye moved 3 m or a view axis turned 45 degrees.
static int cam_far(const float* eye_a, const float* axes_a, const float* eye_b, const float* axes_b)
{
    int i;
    float dx = eye_a[0] - eye_b[0], dy = eye_a[1] - eye_b[1], dz = eye_a[2] - eye_b[2];
    if (dx * dx + dy * dy + dz * dz > 9.0f)
    {
        return 1;
    }
    for (i = 0; i < 3; ++i)
    {
        const float* a = &axes_a[i * 3];
        const float* b = &axes_b[i * 3];
        float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        float lb = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        if (la > 0.0f && lb > 0.0f && (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb) < 0.7071f)
        {
            return 1;
        }
    }
    return 0;
}

// Called at the velocity draw (once per frame), with that draw's cb2 still bound.
static void dlaa_track_camera(ID3D11DeviceContext* ctx)
{
    ID3D11Buffer* cb = NULL;
    float r[120];
    double cur[16];
    double inv[16];
    int i, j, k;
    LONG serial = 0;
    static LONG last_serial = 0;
    ctx->PSGetConstantBuffers(2, 1, &cb);
    if (cb == NULL)
    {
        return;
    }
    if (!load_scene_upload(ctx, cb, r, &serial))
    {
        cb->Release();
        AcquireSRWLockExclusive(&g_camLock);
        g_camHavePrev = 0;
        g_camReprojValid = 0;
        ReleaseSRWLockExclusive(&g_camLock);
        return;
    }
    cb->Release();
    if (serial == last_serial)
    {
        InterlockedIncrement(&g_dbgStaleVel);  // same upload as the previous frame: a capture was missed
    }
    last_serial = serial;
    g_screenW = (LONG)r[88];
    g_screenH = (LONG)r[89];
    for (i = 0; i < 16; ++i)
    {
        cur[i] = r[i];
    }
    if (g_dlaaCutReset)
    {
        // Camera cut (pt-pc rule, cam_far). The jump must hold against the last TWO frames: 2026-10-11 the
        // one-frame rule fired ~9 times in 20 s of standing still (data that bounces back is a capture
        // problem, logged as "bounce", not a cut). eye = m_eyepos (row 20), axes = m_view rows 8-10.
        static float eye_hist[2][3], axes_hist[2][9];
        static LONG serial_hist[2];
        static int have = 0;
        static int logged_cut = 0, logged_bounce = 0;
        float eye[3] = { r[80], r[81], r[82] };
        float axes[9];
        int far1, far2;
        char line[256];
        for (i = 0; i < 3; ++i)
        {
            axes[i * 3 + 0] = r[32 + i * 4 + 0];
            axes[i * 3 + 1] = r[32 + i * 4 + 1];
            axes[i * 3 + 2] = r[32 + i * 4 + 2];
        }
        far1 = have >= 1 && cam_far(eye, axes, eye_hist[0], axes_hist[0]);
        far2 = have >= 2 && cam_far(eye, axes, eye_hist[1], axes_hist[1]);
        if (far1 && far2)
        {
            g_dlaaResetNext = 1;
            InterlockedIncrement(&g_dbgCuts);
            if (logged_cut < 12)
            {
                ++logged_cut;
                sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa camera cut -> history reset: eye %.1f %.1f %.1f -> %.1f %.1f %.1f (serial %ld -> %ld)",
                    eye_hist[0][0], eye_hist[0][1], eye_hist[0][2], eye[0], eye[1], eye[2], (long)serial_hist[0], (long)serial);
                log_core(line);
            }
        }
        else if (far1 && have >= 2)
        {
            InterlockedIncrement(&g_dbgCutBounce);
            if (logged_bounce < 12)
            {
                ++logged_bounce;
                sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa camera bounce (not a cut): eye %.1f %.1f %.1f / %.1f %.1f %.1f -> %.1f %.1f %.1f (serials %ld %ld -> %ld, viewport %.0fx%.0f)",
                    eye_hist[1][0], eye_hist[1][1], eye_hist[1][2], eye_hist[0][0], eye_hist[0][1], eye_hist[0][2],
                    eye[0], eye[1], eye[2], (long)serial_hist[1], (long)serial_hist[0], (long)serial, r[88], r[89]);
                log_core(line);
            }
        }
        memcpy(eye_hist[1], eye_hist[0], sizeof(eye_hist[0]));
        memcpy(axes_hist[1], axes_hist[0], sizeof(axes_hist[0]));
        serial_hist[1] = serial_hist[0];
        memcpy(eye_hist[0], eye, sizeof(eye));
        memcpy(axes_hist[0], axes, sizeof(axes));
        serial_hist[0] = serial;
        if (have < 2)
        {
            ++have;
        }
    }
    AcquireSRWLockExclusive(&g_camLock);
    g_camReprojValid = 0;
    if (g_camHavePrev && g_camPrevW == r[88] && g_camPrevH == r[89] && invert4(cur, inv))
    {
        for (i = 0; i < 4; ++i)
        {
            for (j = 0; j < 4; ++j)
            {
                double sum = 0.0;
                for (k = 0; k < 4; ++k)
                {
                    sum += g_camPrevA[i * 4 + k] * inv[k * 4 + j];
                }
                g_camReproj[i * 4 + j] = (float)sum;
            }
        }
        g_camReprojValid = 1;
    }
    memcpy(g_camPrevA, cur, sizeof(cur));
    g_camPrevW = r[88];
    g_camPrevH = r[89];
    g_camHavePrev = 1;
    ReleaseSRWLockExclusive(&g_camLock);
}

static int dlaa_read_reproj(float* out)
{
    int ok;
    AcquireSRWLockShared(&g_camLock);
    ok = g_camReprojValid;
    if (ok)
    {
        memcpy(out, g_camReproj, sizeof(g_camReproj));
    }
    ReleaseSRWLockShared(&g_camLock);
    return ok;
}

static void dlaa_log_velocity_numbers(ID3D11DeviceContext* ctx)
{
    static LONG last_t3 = -1;
    static LONG last_rt0 = -1;
    ID3D11ShaderResourceView* srv = NULL;
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Resource* res = NULL;
    LONG t3 = 0;
    LONG rt0 = 0;
    char line[160];
    ctx->PSGetShaderResources(3, 1, &srv);
    if (srv != NULL)
    {
        srv->GetResource(&res);
        srv->Release();
        t3 = texture_candidate_number(res);
        if (res != NULL)
        {
            res->Release();
            res = NULL;
        }
    }
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv != NULL)
    {
        rtv->GetResource(&res);
        rtv->Release();
        rt0 = texture_candidate_number(res);
        if (res != NULL)
        {
            res->Release();
        }
    }
    if (t3 == last_t3 && rt0 == last_rt0)
    {
        return;
    }
    last_t3 = t3;
    last_rt0 = rt0;
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: dlaa velocity textures: t3 = BGRA8 RT #%ld, rt0 = BGRA8 RT #%ld (of %ld at %ux%u; 0 = unknown)",
        (long)t3, (long)rt0, (long)g_texCandidateCount, g_texCandidateW, g_texCandidateH);
    log_core(line);
}

static void dlaa_log_health(void);

// Jitter probe: log how many object-velocity / other jittered draws carry each frame label around this close.
static void dlaa_probe_close(LONG k)
{
    char line[400];
    LONG i;
    if (k % 300 == 0)
    {
        dlaa_log_health();
    }
    g_probeObjByIdx[(k + 32) & 63] = 0;  // slot about to be reused
    g_probeGbByIdx[(k + 32) & 63] = 0;
    if (k % 60 != 0 || g_probeLines >= 400)
    {
        return;
    }
    InterlockedIncrement(&g_probeLines);
    i = (k - 1) & 63;
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: dlaa probe close label=%ld draws obj/other: k-1=%ld/%ld k=%ld/%ld k+1=%ld/%ld | "
        "fxaa seen=%ld sched=%ld run=%ld skip(state/finish/rtv/cut)=%ld/%ld/%ld/%ld live=%d jitterOk=%d",
        (long)k, (long)g_probeObjByIdx[i], (long)g_probeGbByIdx[i], (long)g_probeObjByIdx[k & 63],
        (long)g_probeGbByIdx[k & 63], (long)g_probeObjByIdx[(k + 1) & 63], (long)g_probeGbByIdx[(k + 1) & 63],
        (long)g_dbgFxaaSeen, (long)g_dbgSched, (long)g_dbgRun, (long)g_dbgSkip[0], (long)g_dbgSkip[1],
        (long)g_dbgSkip[2], (long)g_dbgSkip[3], (int)g_dlaaLive, (int)g_dlaaJitterOk);
    log_core(line);
}

// Velocity draw = end of this frame's geometry. The velocity pass itself is never jittered.
static void dlaa_close_jitter_frame(ID3D11DeviceContext* ctx)
{
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11Resource* depth = NULL;
    LONG used = InterlockedExchange(&g_jitteredDraws, 0);
    if (g_dlaaProbe)
    {
        dlaa_probe_close(g_jitterFrame);
    }
    g_frameJitterIdx = used ? g_jitterFrame : 0;
    InterlockedIncrement(&g_jitterFrame);
    ctx->OMGetRenderTargets(0, NULL, &dsv);
    if (dsv != NULL)
    {
        dsv->GetResource(&depth);
        dsv->Release();
    }
    if (depth != NULL && depth != g_mainDepth)
    {
        // Keep the reference (old one leaked on purpose: resolution change only).
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_mainDepth), depth);
        log_core("mgsvcs_core: dlaa main depth learned (velocity pass DSV)");
    }
    else if (depth != NULL)
    {
        depth->Release();
    }
}

// Keep a reference to the velocity SRV Fox binds at t3 so the FXAA draw can show it.
// A replaced SRV (resolution change) is leaked on purpose: another thread may be using it.
static void dlaa_grab_velocity(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* srv = NULL;
    ctx->PSGetShaderResources(3, 1, &srv);
    if (srv == NULL)
    {
        return;
    }
    if (srv == g_dlaaVelSrv)
    {
        srv->Release();
        return;
    }
    // Keep the reference PSGetShaderResources gave us.
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_dlaaVelSrv), srv);
    log_core("mgsvcs_core: dlaa velocity SRV grabbed (t3)");
}

// Make (once per texture) a UNORM view of the velocity pass's render target.
static void dlaa_grab_motion(ID3D11DeviceContext* ctx)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    ID3D11Device* dev = NULL;
    ID3D11ShaderResourceView* srv = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    ctx->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv == NULL)
    {
        return;
    }
    rtv->GetResource(&res);
    rtv->Release();
    if (res == NULL || res == g_dlaaMotionRes)
    {
        if (res != NULL)
        {
            res->Release();
        }
        return;
    }
    if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) || tex == NULL)
    {
        res->Release();
        return;
    }
    tex->GetDesc(&td);
    tex->Release();
    if ((td.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0)
    {
        log_core("mgsvcs_core: dlaa motion rt0 not shader-readable; view 2 unavailable");
        g_dlaaMotionRes = res;  // remember, keep the reference, do not retry every frame
        return;
    }
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    ctx->GetDevice(&dev);
    if (dev != NULL && SUCCEEDED(dev->CreateShaderResourceView(res, &sd, &srv)) && srv != NULL)
    {
        // Old view leaked on purpose (resolution change only): another thread may be using it.
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_dlaaMotionSrv), srv);
        log_core("mgsvcs_core: dlaa motion rt0 view created");
    }
    else
    {
        log_core("mgsvcs_core: dlaa motion rt0 SRV create failed");
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    g_dlaaMotionRes = res;  // keeps a reference so the pointer cannot be reused
}

// Returns 1 when it drew the debug view in place of FXAA (caller must skip the original).
static int dlaa_debug_draw(ID3D11DeviceContext* ctx, DrawFn draw, UINT count, UINT start)
{
    ID3D11ShaderResourceView* prev = NULL;
    ID3D11ShaderResourceView* vel = g_dlaaDebugLive == 2 ? g_dlaaMotionSrv : g_dlaaVelSrv;
    ID3D11PixelShader* fxaa = g_dlaaFxaaPs;
    if (!g_dlaaDebugLive || g_dlaaDebugPs == NULL || vel == NULL || draw == NULL || g_origPSSet == NULL ||
        t_lastPsCtx != ctx || t_lastPs != fxaa || fxaa == NULL)
    {
        return 0;
    }
    ctx->PSGetShaderResources(kDlaaDebugSlot, 1, &prev);
    g_origPSSet(ctx, g_dlaaDebugPs, NULL, 0);
    ctx->PSSetShaderResources(kDlaaDebugSlot, 1, &vel);
    draw(ctx, count, start);
    ctx->PSSetShaderResources(kDlaaDebugSlot, 1, &prev);
    g_origPSSet(ctx, fxaa, NULL, 0);
    if (prev != NULL)
    {
        prev->Release();
    }
    return 1;
}

static void dlaa_observe_draw(ID3D11DeviceContext* ctx, int indexed, UINT count)
{
    ID3D11PixelShader* ps;
    int deferred;
    if (!dlaa_armed())
    {
        return;
    }
    ps = t_lastPsCtx == ctx ? t_lastPs : NULL;
    if (ps != NULL && ps == g_dlaaVelPs)
    {
        if (g_dlaaDebugView || g_dlaaEnable)
        {
            dlaa_grab_velocity(ctx);
        }
        if (g_dlaaEnable && g_dlaaMotionPrecise)
        {
            dlaa_track_camera(ctx);
        }
        if (g_dlaaEnable)
        {
            dlaa_close_jitter_frame(ctx);
        }
        dlaa_log_velocity_numbers(ctx);
        if (g_dlaaDebugView || g_dlaaEnable)
        {
            dlaa_grab_motion(ctx);
        }
        if (g_dlaaCamera)
        {
            dlaa_log_camera(ctx);
        }
    }
    if (!g_dlaaObserve)
    {
        return;
    }
    if (ps == NULL || (ps != g_dlaaVelPs && ps != g_dlaaFxaaPs))
    {
        dlaa_census_tick();
        return;
    }
    deferred = ctx->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    if (ps == g_dlaaVelPs)
    {
        InterlockedIncrement(&g_dlaaVelDraws);
        if (deferred)
        {
            InterlockedIncrement(&g_dlaaVelDeferred);
        }
        if (InterlockedDecrement(&g_dlaaVelDetailLeft) >= 0)
        {
            dlaa_log_detail(ctx, "velocity", indexed, count);
        }
    }
    else
    {
        InterlockedIncrement(&g_dlaaFxaaDraws);
        if (deferred)
        {
            InterlockedIncrement(&g_dlaaFxaaDeferred);
        }
        if (InterlockedDecrement(&g_dlaaFxaaDetailLeft) >= 0)
        {
            dlaa_log_detail(ctx, "fxaa", indexed, count);
        }
    }
    dlaa_census_tick();
}

#ifdef MGSVCS_DLAA
typedef HRESULT(STDMETHODCALLTYPE* FinishCommandListFn)(ID3D11DeviceContext* self, BOOL restore,
    ID3D11CommandList** out);
typedef void(STDMETHODCALLTYPE* ExecuteCommandListFn)(ID3D11DeviceContext* self, ID3D11CommandList* list,
    BOOL restore);
static VtableOrig g_finishOrig[kMaxDrawVtables];
static VtableOrig g_executeOrig[kMaxDrawVtables];
static void water_try_dump_after_execute(ID3D11DeviceContext* ctx);   // mgsvcs_water.h
static mgsvcs_bridge::Bridge g_bridge;
static mgsvcs_dlaa::Runtime g_dlaaRuntime(log_core);
static DWORD g_dlaaLastTick = 0;
static volatile int g_dlaaCutFailLogged = 0;

// Everything the immediate-context action needs, kept alive until the list runs or dies.
struct DlaaJob
{
    ID3D11ShaderResourceView* input = nullptr;  // FXAA's t0 when [dlaa] input = 1
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Resource* depth = nullptr;
    ID3D11Resource* motion = nullptr;
    ID3D11ShaderResourceView* object = nullptr;
    float reproj[16] = {};
    bool precise = false;
    float jitter_x = 0.0f;
    float jitter_y = 0.0f;
    LONG jitter_idx = 0;
    ~DlaaJob()
    {
        mgsvcs_dlaa::SafeRelease(object);
        mgsvcs_dlaa::SafeRelease(input);
        mgsvcs_dlaa::SafeRelease(rtv);
        mgsvcs_dlaa::SafeRelease(depth);
        mgsvcs_dlaa::SafeRelease(motion);
    }
};

// Writes g_tex_mesh with every pixel's Bayer rank moved by `shift` (0 = Fox's own pattern). Immediate context only.
static void mesh_dither_write(ID3D11DeviceContext* imm, LONG shift)
{
    unsigned char texels[8 * 8 * 4];
    int i;
    ID3D11Texture2D* tex = g_meshDitherTex;
    if (tex == NULL || shift == g_meshDitherShift)
    {
        return;
    }
    for (i = 0; i < 64; ++i)
    {
        texels[i * 4 + 0] = 1;
        texels[i * 4 + 1] = 1;
        texels[i * 4 + 2] = (unsigned char)(((g_meshDitherRank[i] + shift) & 63) * 4 + 1);
        texels[i * 4 + 3] = 64;
    }
    imm->UpdateSubresource(tex, 0, NULL, texels, 8 * 4, 0);
    g_meshDitherShift = shift;
}

// Runs on the immediate context, between the FXAA prefix and the rest of the frame.
static void dlaa_run(ID3D11DeviceContext* imm, const DlaaJob& job)
{
    InterlockedIncrement(&g_dbgRun);
    DWORD now = GetTickCount();
    float frame_ms = g_dlaaLastTick ? (float)(now - g_dlaaLastTick) : 16.667f;
    bool reset = InterlockedExchange(reinterpret_cast<volatile LONG*>(&g_dlaaResetNext), 0) != 0 ||
        frame_ms > 250.0f;
    g_dlaaLastTick = now;
    if (frame_ms < 1.0f || frame_ms > 250.0f)
    {
        frame_ms = 16.667f;
    }
    bool evaluated = g_dlaaRuntime.Evaluate(imm, job.input, job.rtv, job.depth, job.motion,
            job.precise ? job.reproj : nullptr, job.precise ? job.object : nullptr,
            job.jitter_x, job.jitter_y, g_dlaaJitterObjFix != 0, reset, frame_ms);
    if (evaluated && g_dlaaDitherRotate)
    {
        // Read by the next frame's G-buffer. 39 is odd, so every pixel visits all 64 ranks.
        mesh_dither_write(imm, (LONG)((++g_meshDitherFrame * 39) & 63));
    }
    if (evaluated)
    {
        hair_after_dlaa(imm);   // soft hair edges: the next frame's hair thresholds
    }
    if (evaluated)
    {
        g_lastDlaaEvalTick = GetTickCount();  // heartbeat: jitter only runs while this is fresh
        unsigned long long n = g_dlaaRuntime.Evaluations();
        if (n == 1 || n % 3600 == 0)
        {
            char line[128];
            sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa evaluations=%llu jitter=(%.3f, %.3f) misses=%ld", n,
                job.jitter_x, job.jitter_y, (long)g_jitterMisses);
            log_core(line);
        }
        if (g_dlaaProbe && job.object != nullptr && job.jitter_idx != 0 && n % 12 == 0)
        {
            static int lines = 0;
            mgsvcs_dlaa::Runtime::ObjectMotionStats st;
            if (lines < 240 && g_dlaaRuntime.ProbeObjectMotion(imm, job.object, st))
            {
                float px, py, nx, ny;
                char line[256];
                jitter_sample(job.jitter_idx + 15, &px, &py);  // previous phase in the 16-cycle
                jitter_sample(job.jitter_idx + 1, &nx, &ny);
                ++lines;
                sprintf_s(line, sizeof(line),
                    "mgsvcs_core: dlaa probe idx=%ld j=(%.3f,%.3f) prev=(%.3f,%.3f) next=(%.3f,%.3f) objN=%u "
                    "mean=(%.3f,%.3f) sd=(%.3f,%.3f)",
                    (long)job.jitter_idx, job.jitter_x, job.jitter_y, px, py, nx, ny, st.n, st.mx, st.my, st.sx,
                    st.sy);
                log_core(line);
            }
        }
    }
    else
    {
        g_dlaaJitterOk = 0;  // never leave the image jittering without DLAA to resolve it
    }
}

static void dlaa_log_formats_once(ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rtv)
{
    static volatile LONG logged = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_RENDER_TARGET_VIEW_DESC rd = {};
    char line[192];
    if (InterlockedExchange(&logged, 1) != 0)
    {
        return;
    }
    if (srv != NULL)
    {
        srv->GetDesc(&sd);
    }
    if (rtv != NULL)
    {
        rtv->GetDesc(&rd);
    }
    sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa input = FXAA t0 (%s), output = FXAA rt0 (%s)",
        srv ? dxgi_format_name(sd.Format) : "none", rtv ? dxgi_format_name(rd.Format) : "none");
    log_core(line);
}

// Called on the deferred context right after Fox's FXAA draw.
static void dlaa_schedule(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* depth_srv = NULL;
    FinishCommandListFn finish;
    std::shared_ptr<DlaaJob> job;
    HRESULT hr;
    InterlockedIncrement(&g_dbgFxaaSeen);
    if (!g_dlaaEnable || !g_dlaaLive || g_dlaaDebugLive || g_dlaaRuntime.Failed() ||
        g_dlaaMotionSrv == NULL || g_dlaaMotionRes == NULL || ctx->GetType() != D3D11_DEVICE_CONTEXT_DEFERRED)
    {
        InterlockedIncrement(&g_dbgSkip[0]);
        return;
    }
    finish = reinterpret_cast<FinishCommandListFn>(find_vtable_orig(g_finishOrig, ctx));
    if (finish == NULL)
    {
        InterlockedIncrement(&g_dbgSkip[1]);
        return;
    }
    job = std::make_shared<DlaaJob>();
    ctx->OMGetRenderTargets(1, &job->rtv, NULL);
    ctx->PSGetShaderResources(3, 1, &depth_srv);  // FXAA t3 = main D32S8 depth (VERIFIED 2026-10-03)
    if (depth_srv != NULL)
    {
        depth_srv->GetResource(&job->depth);
        depth_srv->Release();
    }
    job->motion = g_dlaaMotionRes;
    job->motion->AddRef();
    job->jitter_idx = g_frameJitterIdx != 0 ? g_frameJitterIdx + g_dlaaJitterOffset : 0;
    if (job->jitter_idx != 0)
    {
        jitter_sample(job->jitter_idx, &job->jitter_x, &job->jitter_y);
    }
    if (g_dlaaMotionPrecise && g_dlaaVelSrv != NULL && dlaa_read_reproj(job->reproj))
    {
        job->object = g_dlaaVelSrv;
        job->object->AddRef();
        job->precise = true;
    }
    if (g_dlaaInput == 1)
    {
        // FXAA's own input (before its edge blur); DLAA output then replaces FXAA's result.
        ctx->PSGetShaderResources(0, 1, &job->input);
        dlaa_log_formats_once(job->input, job->rtv);
    }
    if (job->rtv == NULL || job->depth == NULL)
    {
        InterlockedIncrement(&g_dbgSkip[2]);
        return;
    }
    hr = g_bridge.Cut(ctx, reinterpret_cast<mgsvcs_bridge::FinishFn>(finish),
        [job](ID3D11DeviceContext* imm) { dlaa_run(imm, *job); });
    if (SUCCEEDED(hr))
    {
        InterlockedIncrement(&g_dbgSched);
    }
    else
    {
        InterlockedIncrement(&g_dbgSkip[3]);
    }
    if (FAILED(hr) && !g_dlaaCutFailLogged)
    {
        char line[96];
        g_dlaaCutFailLogged = 1;
        sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa cut after FXAA failed hr=%08lx", (unsigned long)hr);
        log_core(line);
    }
}

static HRESULT STDMETHODCALLTYPE HookFinishCommandList(ID3D11DeviceContext* self, BOOL restore,
    ID3D11CommandList** out)
{
    FinishCommandListFn orig = reinterpret_cast<FinishCommandListFn>(find_vtable_orig(g_finishOrig, self));
    HRESULT hr = g_bridge.Finish(self, restore, out, reinterpret_cast<mgsvcs_bridge::FinishFn>(orig));
    if (SUCCEEDED(hr) && out != NULL)
    {
        rt_on_finish(self, *out);   // ADR-0042 same-frame tracing: what this list holds
        rt4_on_finish(self, *out);  // ADR-0069: this context's notes now belong to the list
        grass_on_finish(self, *out);   // ADR-0065 G1: this list's grass record is sealed
        tblend_on_finish(self);        // ADR-0072 terrain over: the next list copies target 2 again
    }
    return hr;
}

static void STDMETHODCALLTYPE HookExecuteCommandList(ID3D11DeviceContext* self, ID3D11CommandList* list,
    BOOL restore)
{
    ExecuteCommandListFn orig = reinterpret_cast<ExecuteCommandListFn>(find_vtable_orig(g_executeOrig, self));
    rt_before_execute(self, list);   // ADR-0042 same-frame: the shadow passes wait for this frame's rays
    rt4_before_execute(self, list);  // ADR-0069: the kick before the upscale's list, the wait before the sun / resolve list
    grass_before_execute(self, list);   // ADR-0065 G1: the plant pass before the first list after Fox's grass lists
    g_bridge.Execute(self, list, restore, reinterpret_cast<mgsvcs_bridge::ExecuteFn>(orig));
    grass_after_execute(self, list);    // ADR-0065 G1: a grass list ran: its record is pending
    rt_after_execute_list(self, list);   // ADR-0042 same-frame: the ray-input list ran: start this frame's rays
    rt4_after_execute(self, list);       // ADR-0069: the list with the final blit ran: the frame's end
    if (self->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
    {
        if (!g_companion)
        {
            atmo_update();   // ADR-0030 extended: the game's weather -> the atmosphere state (20 times a second)
        }
        atmo_readback(self);
        eye_readback(self);  // ADR-0063 H1: the eye's meter (HUMAN only)
        vg2_readback(self);  // ADR-0068 V2: the surface cache's pool fill (VOXEL 2 only)
        sunvis_tick(self);   // ADR-0056 T1: one terrain sun visibility job (bake or a quarter level of shadow tops)
        diag_tick(self);     // diagnostics: shadow set-up changes, flicker meter readings (read back, logged)
        tone_source_log();   // [tonemap] source_log: Fox's tonemap slots, read only, every 2 s
        probe_update();      // [probe] enable: read-only log lines of the Ghidra recon (mgsvcs_probe.h)
        fps_frame();         // ADR-0076 F0: [fps] probe, log only
    }
    if (g_meshDitherShift != 0 && self->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE &&
        (!g_dlaaLive || !g_dlaaDitherRotate || GetTickCount() - g_lastDlaaEvalTick > 300))
    {
        mesh_dither_write(self, 0);  // DLAA off (F6) or stalled: Fox's own fixed pattern for FXAA / SMAA
    }
    water_try_dump_after_execute(self);
    snap_after_execute(self);   // ADR-0040 U2b: snapshot readback on the immediate context
    ground_after_execute(self);   // ADR-0054: relief sigmas, fingerprints, road mask log (immediate context)
    wall_relief_after_execute(self);   // ADR-0062 W1b: the walls' normal-map read-backs (immediate context)
    hair_groom_after_execute(self);   // strand hair test: read-back and groom bake (immediate context)
    bike_icon_after_blit(self);       // motorcycle: vehicle-icon candidate readback (immediate context; the HUD's blit is deferred)
    dog_icon_after_blit(self);        // Ridgeback: dog-icon candidate readback (same place)
    rt_after_execute(self);     // ADR-0042 1b: ray pass of a submitted frame (immediate context)
}
#endif

typedef void(STDMETHODCALLTYPE* VSSetShaderFn)(ID3D11DeviceContext* self, ID3D11VertexShader* shader,
    ID3D11ClassInstance* const* instances, UINT count);
typedef void(STDMETHODCALLTYPE* DrawIndexedInstancedFn)(ID3D11DeviceContext* self, UINT count, UINT instances,
    UINT start, INT base, UINT startInstance);
typedef void(STDMETHODCALLTYPE* DrawInstancedFn)(ID3D11DeviceContext* self, UINT count, UINT instances,
    UINT start, UINT startInstance);
typedef void(STDMETHODCALLTYPE* DrawIndirectFn)(ID3D11DeviceContext* self, ID3D11Buffer* args, UINT offset);
static VtableOrig g_vsSetOrig[kMaxDrawVtables];
static VtableOrig g_diiOrig[kMaxDrawVtables];
static VtableOrig g_diOrig[kMaxDrawVtables];
static VtableOrig g_diiIndOrig[kMaxDrawVtables];
static VtableOrig g_diIndOrig[kMaxDrawVtables];

static void STDMETHODCALLTYPE HookVSSetShader(ID3D11DeviceContext* self, ID3D11VertexShader* shader,
    ID3D11ClassInstance* const* instances, UINT count)
{
    VSSetShaderFn orig = reinterpret_cast<VSSetShaderFn>(find_vtable_orig(g_vsSetOrig, self));
    if (t_nestVs > 0)
    {
        lm_note_nested("VSSetShader");
        if (orig != NULL)
        {
            orig(self, shader, instances, count);
        }
        return;
    }
    NestScope nestVs(&t_nestVs);
    t_lastVsCtx = self;
    t_lastVs = shader;
    rt4_vs_bound(self, shader);   // ADR-0069: Fox's vertex shader (terrain, skinned) for the engine scene
    ID3D11VertexShader* dofVs = dof_bind_vs(shader);   // ADR-0050: our bokeh sprite VS in place of Fox's (t_lastVs stays Fox's)
    if (orig != NULL)
    {
        orig(self, dofVs != NULL ? dofVs : shader, instances, count);
    }
}

// Private jittered copies of a cPSScene upload, shared by all draws of one frame.
struct JitterShadow
{
    ID3D11Resource* source;
    LONG serial;
    LONG frame;
    ID3D11Buffer* buffer;
};
static const size_t kMaxJitterShadows = 512;
static JitterShadow g_jitterShadows[kMaxJitterShadows];
static size_t g_jitterShadowNext = 0;
static SRWLOCK g_jitterShadowLock = SRWLOCK_INIT;

static int jitter_active(void)
{
    return g_dlaaEnable && g_dlaaJitter && g_dlaaLive && !g_dlaaDebugLive && g_dlaaJitterOk &&
        g_mainDepth != NULL && g_screenW > 0 && g_camReprojValid &&
        g_lastDlaaEvalTick != 0 && GetTickCount() - g_lastDlaaEvalTick < 1000;  // a 300 ms window flipped on every hitch
}

static ID3D11Buffer* jitter_shadow(ID3D11DeviceContext* ctx, ID3D11Buffer* source, LONG frame)
{
    float r[120];
    LONG serial = 0;
    float jx, jy, ox, oy;
    size_t i;
    int base, c;
    ID3D11Buffer* out = NULL;
    D3D11_BUFFER_DESC bd = {};
    D3D11_SUBRESOURCE_DATA init = {};
    ID3D11Device* dev = NULL;
    if (source == NULL || !load_scene_upload(ctx, source, r, &serial))
    {
        return NULL;
    }
    AcquireSRWLockExclusive(&g_jitterShadowLock);
    for (i = 0; i < kMaxJitterShadows; ++i)
    {
        JitterShadow& sh = g_jitterShadows[i];
        if (sh.buffer != NULL && sh.source == source && sh.serial == serial && sh.frame == frame)
        {
            out = sh.buffer;
            break;
        }
    }
    if (out == NULL)
    {
        jitter_sample(frame, &jx, &jy);
        ox = 2.0f * jx / (float)g_screenW;
        oy = -2.0f * jy / (float)g_screenH;
        // rows 0-3 proj*view and 4-7 proj: x += ox*w, y += oy*w; row 28 = projection centre (Fox
        // reconstruction subtracts it), shifted by the same offset (Nexus 2615 patchCenter).
        for (base = 0; base <= 16; base += 16)
        {
            for (c = 0; c < 4; ++c)
            {
                r[base + c] += ox * r[base + 12 + c];
                r[base + 4 + c] += oy * r[base + 12 + c];
            }
        }
        r[112] += ox;
        r[113] += oy;
        bd.ByteWidth = kSceneCbBytes;
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = r;
        ctx->GetDevice(&dev);
        if (dev != NULL && SUCCEEDED(dev->CreateBuffer(&bd, &init, &out)) && out != NULL)
        {
            // Reuse the oldest slot only if it is 4+ frames old: deferred lists may still bind it.
            JitterShadow& slot = g_jitterShadows[g_jitterShadowNext];
            if (slot.buffer == NULL || frame - slot.frame >= 4)
            {
                if (slot.buffer != NULL)
                {
                    slot.buffer->Release();
                }
                slot.source = source;
                slot.serial = serial;
                slot.frame = frame;
                slot.buffer = out;
                g_jitterShadowNext = (g_jitterShadowNext + 1) % kMaxJitterShadows;
            }
            else
            {
                out->Release();
                out = NULL;
            }
        }
        if (dev != NULL)
        {
            dev->Release();
        }
    }
    ReleaseSRWLockExclusive(&g_jitterShadowLock);
    return out;  // owned by the cache
}

static int ps_reads_main_depth(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* srvs[8] = {};
    int found = 0;
    UINT i;
    ctx->PSGetShaderResources(0, 8, srvs);
    for (i = 0; i < 8; ++i)
    {
        if (srvs[i] != NULL)
        {
            ID3D11Resource* res = NULL;
            srvs[i]->GetResource(&res);
            if (res != NULL)
            {
                found |= res == g_mainDepth;
                res->Release();
            }
            srvs[i]->Release();
        }
    }
    return found;
}

// Probe: is this draw writing Fox's object-velocity texture (t3 of the camera pass)?
static void probe_count_draw(ID3D11DeviceContext* c, LONG frame)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11ShaderResourceView* vel = g_dlaaVelSrv;
    int is_obj = 0;
    c->OMGetRenderTargets(1, &rtv, NULL);
    if (rtv != NULL)
    {
        ID3D11Resource* r = NULL;
        ID3D11Resource* v = NULL;
        rtv->GetResource(&r);
        if (vel != NULL)
        {
            vel->GetResource(&v);
        }
        is_obj = r != NULL && r == v;
        if (r != NULL)
        {
            r->Release();
        }
        if (v != NULL)
        {
            v->Release();
        }
        rtv->Release();
    }
    InterlockedIncrement(is_obj ? &g_probeObjByIdx[frame & 63] : &g_probeGbByIdx[frame & 63]);
}

// Sampled census of main-view draws the jitter cannot reach (scene VS not proven, or tessellated).
static SRWLOCK g_censusLock = SRWLOCK_INIT;
static const int kCensusSlots = 24;
static uint64_t g_censusHash[kCensusSlots];
static LONG g_censusCount[kCensusSlots];
static std::unordered_map<void*, uint64_t>* g_vsHash = NULL;   // VS object -> bytecode hash (under g_classLock)

static void vs_remember_hash(void* shader, const void* bytes, SIZE_T size)
{
    if (!g_dlaaEnable || !g_dlaaJitter || shader == NULL || bytes == NULL || size == 0)
    {
        return;
    }
    uint64_t h = fnv1a64(bytes, (size_t)size);
    AcquireSRWLockExclusive(&g_classLock);
    if (g_vsHash == NULL)
    {
        g_vsHash = new std::unordered_map<void*, uint64_t>();
    }
    (*g_vsHash)[shader] = h;
    ReleaseSRWLockExclusive(&g_classLock);
}

static void census_unjittered(ID3D11DeviceContext* c, ID3D11VertexShader* v)
{
    D3D11_VIEWPORT vp = {};
    UINT nvp = 1;
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11Resource* depth = NULL;
    ID3D11DomainShader* ds = NULL;
    uint64_t h = 0;
    int i;
    c->RSGetViewports(&nvp, &vp);
    if (nvp != 1 || fabsf(vp.Width - (float)g_screenW) > 1.0f || fabsf(vp.Height - (float)g_screenH) > 1.0f)
    {
        return;
    }
    c->OMGetRenderTargets(0, NULL, &dsv);
    if (dsv != NULL)
    {
        dsv->GetResource(&depth);
        dsv->Release();
    }
    if (depth == NULL || depth != g_mainDepth)
    {
        if (depth != NULL)
        {
            depth->Release();
        }
        return;
    }
    depth->Release();
    c->DSGetShader(&ds, NULL, NULL);
    if (ds != NULL)
    {
        ds->Release();
        InterlockedIncrement(&g_dbgTessDraws);
    }
    InterlockedIncrement(&g_dbgUnjitDraws);
    AcquireSRWLockShared(&g_classLock);
    if (g_vsHash != NULL)
    {
        std::unordered_map<void*, uint64_t>::const_iterator it = g_vsHash->find(v);
        if (it != g_vsHash->end())
        {
            h = it->second;
        }
    }
    ReleaseSRWLockShared(&g_classLock);
    AcquireSRWLockExclusive(&g_censusLock);
    for (i = 0; i < kCensusSlots; ++i)
    {
        if (g_censusCount[i] == 0 || g_censusHash[i] == h)
        {
            g_censusHash[i] = h;
            ++g_censusCount[i];
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_censusLock);
}

static void dlaa_log_health(void)
{
    static int lines = 0;
    char line[512];
    char top[200] = "";
    int i, n = 0;
    if (!g_dlaaProbe || lines >= 240)
    {
        return;
    }
    ++lines;
    AcquireSRWLockExclusive(&g_censusLock);
    for (i = 0; i < kCensusSlots && n < 5; ++i)
    {
        if (g_censusCount[i] > 0)
        {
            char one[40];
            sprintf_s(one, sizeof(one), " %016llx:%ld", (unsigned long long)g_censusHash[i], (long)g_censusCount[i]);
            strcat_s(top, sizeof(top), one);
            ++n;
        }
    }
    memset(g_censusCount, 0, sizeof(g_censusCount));
    ReleaseSRWLockExclusive(&g_censusLock);
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: dlaa health (5 s): resets cut=%ld bounce=%ld flips=%ld | cb2 uploads=%ld staleVel=%ld lostMap=%ld "
        "unmatchedUnmap=%ld | sampled main-view draws not jittered=%ld (tessellated %ld) top VS:%s",
        (long)InterlockedExchange(&g_dbgCuts, 0), (long)InterlockedExchange(&g_dbgCutBounce, 0),
        (long)InterlockedExchange(&g_dbgFlips, 0), (long)InterlockedExchange(&g_dbgSceneUploads, 0),
        (long)InterlockedExchange(&g_dbgStaleVel, 0), (long)InterlockedExchange(&g_dbgMapLost, 0),
        (long)InterlockedExchange(&g_dbgUnmapUnmatched, 0), (long)InterlockedExchange(&g_dbgUnjitDraws, 0),
        (long)InterlockedExchange(&g_dbgTessDraws, 0), top[0] ? top : " none");
    log_core(line);
}

// Binds jittered b2 for one draw and restores the game's buffers afterwards. Fail-closed:
// if any needed copy is missing, nothing is changed for this draw.
struct JitterScope
{
    ID3D11DeviceContext* ctx = NULL;
    ID3D11Buffer* old_vs = NULL;
    ID3D11Buffer* old_ps = NULL;
    bool vs = false;
    bool ps = false;

    explicit JitterScope(ID3D11DeviceContext* c)
    {
        ID3D11VertexShader* v;
        ID3D11PixelShader* p;
        bool vertex, pixel, main_target;
        D3D11_VIEWPORT vp = {};
        UINT nvp = 1;
        ID3D11DepthStencilView* dsv = NULL;
        ID3D11Resource* depth = NULL;
        ID3D11Buffer* new_vs = NULL;
        ID3D11Buffer* new_ps = NULL;
        LONG frame;
        if (!jitter_active())
        {
            return;
        }
        v = t_lastVsCtx == c ? t_lastVs : NULL;
        p = t_lastPsCtx == c ? t_lastPs : NULL;
        if (p != NULL && (p == g_dlaaVelPs || p == g_dlaaFxaaPs))
        {
            return;  // the camera-motion pass must stay unjittered
        }
        vertex = (shader_class(v) & 1) != 0;
        pixel = (shader_class(p) & 2) != 0;
        if (!vertex && !pixel)
        {
            if (g_dlaaProbe && (shader_class(v) & 8) != 0 && (g_jitterFrame & 15) == 0)
            {
                census_unjittered(c, v);  // a scene VS the classifier could not prove: unjittered geometry?
            }
            return;
        }
        c->RSGetViewports(&nvp, &vp);
        if (nvp != 1 || vp.TopLeftX != 0.0f || vp.TopLeftY != 0.0f || fabsf(vp.Width - (float)g_screenW) > 1.0f ||
            fabsf(vp.Height - (float)g_screenH) > 1.0f)
        {
            return;
        }
        c->OMGetRenderTargets(0, NULL, &dsv);
        if (dsv != NULL)
        {
            dsv->GetResource(&depth);
            dsv->Release();
        }
        main_target = depth != NULL && depth == g_mainDepth;
        if (depth != NULL)
        {
            depth->Release();
        }
        vertex = vertex && main_target;
        pixel = pixel && (main_target || ps_reads_main_depth(c));
        if (!vertex && !pixel)
        {
            return;
        }
        frame = g_jitterFrame;
        if (vertex)
        {
            c->VSGetConstantBuffers(2, 1, &old_vs);
            new_vs = jitter_shadow(c, old_vs, frame);
        }
        if (pixel)
        {
            c->PSGetConstantBuffers(2, 1, &old_ps);
            new_ps = jitter_shadow(c, old_ps, frame);
        }
        if ((vertex && new_vs == NULL) || (pixel && new_ps == NULL))
        {
            InterlockedIncrement(&g_jitterMisses);
            return;  // destructor releases old_* without rebinding
        }
        ctx = c;
        if (vertex)
        {
            c->VSSetConstantBuffers(2, 1, &new_vs);
            vs = true;
            InterlockedIncrement(&g_jitteredDraws);
            if (g_dlaaProbe)
            {
                probe_count_draw(c, frame);
            }
        }
        if (pixel)
        {
            c->PSSetConstantBuffers(2, 1, &new_ps);
            ps = true;
        }
    }

    ~JitterScope()
    {
        if (ctx != NULL && vs)
        {
            ctx->VSSetConstantBuffers(2, 1, &old_vs);
        }
        if (ctx != NULL && ps)
        {
            ctx->PSSetConstantBuffers(2, 1, &old_ps);
        }
        if (old_vs != NULL)
        {
            old_vs->Release();
        }
        if (old_ps != NULL)
        {
            old_ps->Release();
        }
    }
};

static void STDMETHODCALLTYPE HookDrawIndexedInstanced(ID3D11DeviceContext* self, UINT count, UINT instances,
    UINT start, INT base, UINT startInstance)
{
    DrawIndexedInstancedFn orig = reinterpret_cast<DrawIndexedInstancedFn>(find_vtable_orig(g_diiOrig, self));
    if (rt4_draw(self, count, instances, start, startInstance, base, 1))   // ADR-0069: instanced terrain and models
    {
        return;   // am. 15: a lamp draw their ray-traced lights drew themselves
    }
    ground_note_gbuffer(self);   // ADR-0043: terrain may be drawn instanced
    grass_note_terrain(self);    // ADR-0065 G1: copies of Fox's terrain inputs for the ground field
    tblend_note_terrain(self);   // ADR-0072: Fox's terrain textures and constants for terrain blending
    WallReliefScope wallRelief(self);   // ADR-0062: walls' normal maps recognised (W1b), listed walls with the march (W4)
    tblend_before_draw();
    {
        JitterScope jitter(self);
        HairEdgeScope hair(self);   // hair: soft edges t15, our hair shader's b12
        if (orig != NULL &&
            !grass_draw(self, reinterpret_cast<void*>(orig), count, instances, start, base, startInstance) &&   // ADR-0065 G1
            !ground_terrain_draw(self, reinterpret_cast<void*>(orig), 1, count, instances, start, base, startInstance))   // ADR-0043 real depth
        {
            orig(self, count, instances, start, base, startInstance);
        }
    }
    tblend_after_draw(self, reinterpret_cast<void*>(orig), 1, count, instances, start, base, startInstance);   // ADR-0072 terrain mask
    ground_decal_replay(self, reinterpret_cast<void*>(orig), 1, count, instances, start, base, startInstance);   // ADR-0043 road mask
    ground_under_replay(self, reinterpret_cast<void*>(orig), 1, count, instances, start, base, startInstance);   // ADR-0043 contact from below
    cl_after_velocity(self, reinterpret_cast<void*>(orig), 1, count, instances, start, base, startInstance);   // ADR-0075 character mask
}

static void after_blit_all(ID3D11DeviceContext* self);   // after Fox's final blit (defined before HookDraw)
// ADR-0063 am. 3 (mgsvcs_eye.h): the combine as the lighting add-on redraws it with its GI (DrawInstanced in place of the
// game's Draw, which it skips); 1 = drawn
static int eye_companion_combine_instanced(ID3D11DeviceContext* ctx, void* orig, UINT count, UINT instances, UINT start,
    UINT startInstance);

static void STDMETHODCALLTYPE HookDrawInstanced(ID3D11DeviceContext* self, UINT count, UINT instances,
    UINT start, UINT startInstance)
{
    DrawInstancedFn orig = reinterpret_cast<DrawInstancedFn>(find_vtable_orig(g_diOrig, self));
    Rt4DrawScope rt4Scope(self, count, instances, start, startInstance);   // ADR-0069 (L4 GI)
    if (rt4Scope.taken)
    {
        after_blit_all(self);   // am. 17: their upscaler drew GammaControl (our blit); what follows it still runs
        return;   // am. 16: their upscaler made it
    }
    if (g_companion && eye_companion_combine_instanced(self, reinterpret_cast<void*>(orig), count, instances, start, startInstance))
    {
        return;
    }
    JitterScope jitter(self);
    if (orig != NULL)
    {
        orig(self, count, instances, start, startInstance);
    }
}

static void STDMETHODCALLTYPE HookDrawIndexedInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* args,
    UINT offset)
{
    DrawIndirectFn orig = reinterpret_cast<DrawIndirectFn>(find_vtable_orig(g_diiIndOrig, self));
    JitterScope jitter(self);
    if (orig != NULL)
    {
        orig(self, args, offset);
    }
}

static void STDMETHODCALLTYPE HookDrawInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* args, UINT offset)
{
    DrawIndirectFn orig = reinterpret_cast<DrawIndirectFn>(find_vtable_orig(g_diIndOrig, self));
    JitterScope jitter(self);
    if (orig != NULL)
    {
        orig(self, args, offset);
    }
}

// ---------------------------------------------------------------------------
// SMAA 1x in place of Fox FXAA (ADR-0026). Fox's FXAA draw (Draw(3), fullscreen, often on a
// deferred context) is replaced by three passes with Fox's VS still bound:
// edges (RG8) -> blend weights (RGBA8) -> neighbourhood blend into FXAA's own render target.
static ID3D11PixelShader* g_smaaFxaaPs = NULL;
static ID3D11PixelShader* g_smaaPs[5] = { NULL, NULL, NULL, NULL, NULL };  // 3 = contact-shadow view, 4 = GI view
static SRWLOCK g_smaaLock = SRWLOCK_INIT;
static ID3D11Texture2D* g_smaaEdgesTex = NULL;
static ID3D11RenderTargetView* g_smaaEdgesRtv = NULL;
static ID3D11ShaderResourceView* g_smaaEdgesSrv = NULL;
static ID3D11Texture2D* g_smaaBlendTex = NULL;
static ID3D11RenderTargetView* g_smaaBlendRtv = NULL;
static ID3D11ShaderResourceView* g_smaaBlendSrv = NULL;
static ID3D11ShaderResourceView* g_smaaAreaSrv = NULL;
static ID3D11ShaderResourceView* g_smaaSearchSrv = NULL;
static ID3D11Buffer* g_smaaCb = NULL;
static ID3D11SamplerState* g_smaaSamplers[2] = { NULL, NULL };
static UINT g_smaaW = 0;
static UINT g_smaaH = 0;
static volatile int g_smaaFailed = 0;
static int g_smaaRanLogged = 0;
static const UINT kSmaaCbSlot = 13;

static void smaa_on_fxaa_created(ID3D11Device* device, ID3D11PixelShader* fxaa)
{
    char* src;
    int pass;
    if (!smaa_armed() || device == NULL || fxaa == NULL || g_smaaPs[0] != NULL)
    {
        return;
    }
    g_smaaFxaaPs = fxaa;
    g_smaaFxaaPs->AddRef();
    src = read_whole_file("mgsvcs_shaders\\smaa_ps.hlsl");
    if (src == NULL)
    {
        log_core("mgsvcs_core: smaa hlsl missing (mgsvcs_shaders\\smaa_ps.hlsl)");
        g_smaaFailed = 1;
        return;
    }
    for (pass = 0; pass < 5; ++pass)
    {
        ID3DBlob* blob = NULL;
        ID3DBlob* err = NULL;
        char pass_def[4];
        char debug_def[4];
        D3D_SHADER_MACRO macros[3];
        sprintf_s(pass_def, sizeof(pass_def), "%d", pass);
        sprintf_s(debug_def, sizeof(debug_def), "%d", g_smaaDebug ? 1 : 0);
        macros[0].Name = "MGSVCS_SMAA_PASS";
        macros[0].Definition = pass_def;
        macros[1].Name = "MGSVCS_SMAA_DEBUG";
        macros[1].Definition = debug_def;
        macros[2].Name = NULL;
        macros[2].Definition = NULL;
        // Source name is a path so #include "SMAA.hlsli" resolves next to it.
        if (FAILED(sc_D3DCompile(src, strlen(src), "mgsvcs_shaders\\smaa_ps.hlsl", macros,
                D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
        {
            log_core("mgsvcs_core: smaa compile failed");
            if (err)
            {
                log_core((const char*)err->GetBufferPointer());
                err->Release();
            }
            g_smaaFailed = 1;
            break;
        }
        if (err)
        {
            err->Release();
        }
        g_inCreateMagenta = 1;
        if (FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_smaaPs[pass])))
        {
            g_smaaPs[pass] = NULL;
            g_smaaFailed = 1;
        }
        g_inCreateMagenta = 0;
        blob->Release();
        if (g_smaaFailed)
        {
            log_core("mgsvcs_core: smaa create failed");
            break;
        }
    }
    free(src);
    if (!g_smaaFailed)
    {
        log_core("mgsvcs_core: smaa compiled (3 passes), fxaa b728ad3ba40157d9 captured");
    }
}

static void smaa_release_size_resources(void)
{
    ID3D11DeviceChild* items[7] = { g_smaaEdgesTex, g_smaaEdgesRtv, g_smaaEdgesSrv, g_smaaBlendTex, g_smaaBlendRtv,
        g_smaaBlendSrv, g_smaaCb };
    int i;
    for (i = 0; i < 7; ++i)
    {
        if (items[i] != NULL)
        {
            items[i]->Release();
        }
    }
    g_smaaEdgesTex = NULL;
    g_smaaEdgesRtv = NULL;
    g_smaaEdgesSrv = NULL;
    g_smaaBlendTex = NULL;
    g_smaaBlendRtv = NULL;
    g_smaaBlendSrv = NULL;
    g_smaaCb = NULL;
    g_smaaW = 0;
    g_smaaH = 0;
}

static int smaa_make_target(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT fmt, ID3D11Texture2D** tex,
    ID3D11RenderTargetView** rtv, ID3D11ShaderResourceView** srv)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(dev->CreateTexture2D(&td, NULL, tex)) && SUCCEEDED(dev->CreateRenderTargetView(*tex, NULL, rtv)) &&
        SUCCEEDED(dev->CreateShaderResourceView(*tex, NULL, srv));
}

static int smaa_make_lut(ID3D11Device* dev, UINT w, UINT h, UINT pitch, DXGI_FORMAT fmt, const void* bytes,
    ID3D11ShaderResourceView** srv)
{
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_SUBRESOURCE_DATA init = {};
    ID3D11Texture2D* tex = NULL;
    int ok;
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    init.pSysMem = bytes;
    init.SysMemPitch = pitch;
    if (FAILED(dev->CreateTexture2D(&td, &init, &tex)))
    {
        return 0;
    }
    ok = SUCCEEDED(dev->CreateShaderResourceView(tex, NULL, srv));
    tex->Release();
    return ok;
}

// Creates (once) the lookup textures and samplers, and (per size) the two targets + metrics.
// Caller holds g_smaaLock exclusively.
static int smaa_ensure_locked(ID3D11Device* dev, UINT w, UINT h)
{
    int ok = 1;
    if (g_smaaAreaSrv == NULL)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        ok = smaa_make_lut(dev, AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, DXGI_FORMAT_R8G8_UNORM, areaTexBytes,
                 &g_smaaAreaSrv) &&
            smaa_make_lut(dev, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, DXGI_FORMAT_R8_UNORM, searchTexBytes,
                &g_smaaSearchSrv) &&
            SUCCEEDED(dev->CreateSamplerState(&sd, &g_smaaSamplers[0]));
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &g_smaaSamplers[1]));
    }
    if (ok && (g_smaaW != w || g_smaaH != h))
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float metrics[4] = { 1.0f / (float)w, 1.0f / (float)h, (float)w, (float)h };
        smaa_release_size_resources();
        bd.ByteWidth = sizeof(metrics);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = metrics;
        ok = smaa_make_target(dev, w, h, DXGI_FORMAT_R8G8_UNORM, &g_smaaEdgesTex, &g_smaaEdgesRtv, &g_smaaEdgesSrv) &&
            smaa_make_target(dev, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, &g_smaaBlendTex, &g_smaaBlendRtv,
                &g_smaaBlendSrv) &&
            SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_smaaCb));
        if (ok)
        {
            char line[96];
            g_smaaW = w;
            g_smaaH = h;
            sprintf_s(line, sizeof(line), "mgsvcs_core: smaa targets %ux%u", w, h);
            log_core(line);
        }
        else
        {
            smaa_release_size_resources();
        }
    }
    if (!ok)
    {
        g_smaaFailed = 1;
        log_core("mgsvcs_core: smaa resource creation failed (falling back to Fox FXAA)");
    }
    return ok;
}

static void smaa_release_array(IUnknown** items, int n)
{
    int i;
    for (i = 0; i < n; ++i)
    {
        if (items[i] != NULL)
        {
            items[i]->Release();
        }
    }
}

// Returns 1 when SMAA replaced Fox's FXAA draw on this context.
static int smaa_draw(ID3D11DeviceContext* ctx, DrawFn draw, UINT count, UINT start)
{
    ID3D11RenderTargetView* rtv = NULL;
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11SamplerState* oldSamp[2] = { NULL, NULL };
    ID3D11Buffer* oldCb = NULL;
    ID3D11BlendState* oldBlend = NULL;
    FLOAT oldFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT oldMask = 0xffffffff;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    ID3D11Device* dev = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    ID3D11ShaderResourceView* srv[3];
    const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    int ok;

    if (!g_smaaLive || g_smaaFailed || g_smaaPs[2] == NULL || draw == NULL || g_origPSSet == NULL ||
        g_smaaFxaaPs == NULL || t_lastPsCtx != ctx || t_lastPs != g_smaaFxaaPs)
    {
        return 0;
    }
    ctx->OMGetRenderTargets(1, &rtv, &dsv);
    if (rtv == NULL)
    {
        if (dsv != NULL)
        {
            dsv->Release();
        }
        return 0;
    }
    rtv->GetResource(&res);
    if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
    {
        tex->GetDesc(&td);
        tex->Release();
    }
    if (res != NULL)
    {
        res->Release();
    }
    ctx->GetDevice(&dev);

    // Held for the whole pass so another thread cannot resize the targets under us.
    AcquireSRWLockExclusive(&g_smaaLock);
    ok = td.Width != 0 && dev != NULL && smaa_ensure_locked(dev, td.Width, td.Height);
    if (dev != NULL)
    {
        dev->Release();
    }
    if (!ok)
    {
        ReleaseSRWLockExclusive(&g_smaaLock);
        rtv->Release();
        if (dsv != NULL)
        {
            dsv->Release();
        }
        return 0;
    }

    ctx->PSGetShaderResources(0, 3, oldSrv);
    ctx->PSGetSamplers(0, 2, oldSamp);
    ctx->PSGetConstantBuffers(kSmaaCbSlot, 1, &oldCb);
    ctx->OMGetBlendState(&oldBlend, oldFactor, &oldMask);

    ctx->OMSetBlendState(NULL, zero, 0xffffffff);
    ctx->PSSetSamplers(0, 2, g_smaaSamplers);
    ctx->PSSetConstantBuffers(kSmaaCbSlot, 1, &g_smaaCb);

    // 1) edges. Edge detection discards non-edge pixels, so clear first.
    ctx->ClearRenderTargetView(g_smaaEdgesRtv, zero);
    ctx->OMSetRenderTargets(1, &g_smaaEdgesRtv, NULL);
    g_origPSSet(ctx, g_smaaPs[0], NULL, 0);
    srv[0] = oldSrv[0];
    srv[1] = NULL;
    srv[2] = NULL;
    ctx->PSSetShaderResources(0, 3, srv);
    draw(ctx, count, start);

    // 2) blend weights.
    ctx->ClearRenderTargetView(g_smaaBlendRtv, zero);
    ctx->OMSetRenderTargets(1, &g_smaaBlendRtv, NULL);
    g_origPSSet(ctx, g_smaaPs[1], NULL, 0);
    srv[0] = g_smaaEdgesSrv;
    srv[1] = g_smaaAreaSrv;
    srv[2] = g_smaaSearchSrv;
    ctx->PSSetShaderResources(0, 3, srv);
    draw(ctx, count, start);

    // 3) neighbourhood blend into Fox FXAA's own target (or the contact-shadow mask view).
    ctx->OMSetRenderTargets(1, &rtv, NULL);
    srv[0] = oldSrv[0];
    srv[1] = g_smaaBlendSrv;
    srv[2] = cs_mask_view_srv();
    {
        ID3D11PixelShader* last = srv[2] != NULL && g_smaaPs[3] != NULL ? g_smaaPs[3] : g_smaaPs[2];
        if (srv[2] == NULL && gi_view_srv() != NULL && g_smaaPs[4] != NULL)
        {
            srv[2] = gi_view_srv();
            last = g_smaaPs[4];
        }
        g_origPSSet(ctx, last, NULL, 0);
    }
    ctx->PSSetShaderResources(0, 3, srv);
    draw(ctx, count, start);
    ReleaseSRWLockExclusive(&g_smaaLock);

    // Restore Fox's state as if FXAA had drawn.
    ctx->OMSetRenderTargets(1, &rtv, dsv);
    ctx->PSSetShaderResources(0, 3, oldSrv);
    ctx->PSSetSamplers(0, 2, oldSamp);
    ctx->PSSetConstantBuffers(kSmaaCbSlot, 1, &oldCb);
    ctx->OMSetBlendState(oldBlend, oldFactor, oldMask);
    g_origPSSet(ctx, g_smaaFxaaPs, NULL, 0);

    smaa_release_array((IUnknown**)oldSrv, 3);
    smaa_release_array((IUnknown**)oldSamp, 2);
    if (oldCb != NULL)
    {
        oldCb->Release();
    }
    if (oldBlend != NULL)
    {
        oldBlend->Release();
    }
    rtv->Release();
    if (dsv != NULL)
    {
        dsv->Release();
    }
    if (!g_smaaRanLogged)
    {
        g_smaaRanLogged = 1;
        log_core("mgsvcs_core: smaa replaced fxaa draw (first frame)");
    }
    return 1;
}

// ---------------------------------------------------------------------------
// GPU profiler (ADR-0035 A3): timestamp queries around our own passes, read back a few frames later and shown in the
// menu (Performance). Fox records on deferred contexts; queries recorded there resolve once the command list ran.
enum { PROF_SUN, PROF_BEND, PROF_GI, PROF_SHAFTS, PROF_RC, PROF_VXAO, PROF_COMBINE, PROF_PROBES, PROF_PROBEAPPLY,
    PROF_COUNT };
static const char* const kProfNames[PROF_COUNT] = { "Sun pass (Fox's or ours)", "Contact-shadow mask (Bend)",
    "Indirect light (GI)", "Light shafts", "Voxel RTGI (inject + light voxels + bounce rays)", "Voxel AO (density + rays + apply)", "Lighting combine (tonemap + extras)",
    "Probe GI / voxel GI v2: traced (pixels + blocks + rays)", "Probe GI / voxel GI v2: light on screen (apply)" };
struct ProfQuery
{
    ID3D11Query* dj;
    ID3D11Query* t0;
    ID3D11Query* t1;
    int slot;
    DWORD born;
};
static volatile int g_profOn = 0;
static SRWLOCK g_profLock = SRWLOCK_INIT;
static ProfQuery g_profFree[48];
static int g_profFreeN = 0;
static ProfQuery g_profPending[48];
static int g_profPendingN = 0;
static int g_profCreated = 0;
static float g_profMs[PROF_COUNT];
static DWORD g_profLastSample[PROF_COUNT];

static void prof_destroy(ProfQuery* q)
{
    if (q->dj != NULL)
    {
        q->dj->Release();
    }
    if (q->t0 != NULL)
    {
        q->t0->Release();
    }
    if (q->t1 != NULL)
    {
        q->t1->Release();
    }
    q->dj = q->t0 = q->t1 = NULL;
    --g_profCreated;
}

static int prof_begin(ID3D11DeviceContext* ctx, int slot, ProfQuery* out)
{
    ProfQuery q = {};
    ID3D11Device* dev = NULL;
    int create = 0;
    if (!g_profOn || ctx == NULL)
    {
        return 0;
    }
    AcquireSRWLockExclusive(&g_profLock);
    if (g_profFreeN > 0)
    {
        q = g_profFree[--g_profFreeN];
    }
    else if (g_profCreated < 48)
    {
        ++g_profCreated;
        create = 1;
    }
    ReleaseSRWLockExclusive(&g_profLock);
    if (create)
    {
        D3D11_QUERY_DESC qd = {};
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
            dev->CreateQuery(&qd, &q.dj);
            qd.Query = D3D11_QUERY_TIMESTAMP;
            dev->CreateQuery(&qd, &q.t0);
            dev->CreateQuery(&qd, &q.t1);
            dev->Release();
        }
        if (q.dj == NULL || q.t0 == NULL || q.t1 == NULL)
        {
            AcquireSRWLockExclusive(&g_profLock);
            prof_destroy(&q);
            ReleaseSRWLockExclusive(&g_profLock);
            return 0;
        }
    }
    if (q.dj == NULL)
    {
        return 0;
    }
    q.slot = slot;
    q.born = GetTickCount();
    ctx->Begin(q.dj);
    ctx->End(q.t0);
    *out = q;
    return 1;
}

static void prof_end(ID3D11DeviceContext* ctx, const ProfQuery* q)
{
    ctx->End(q->t1);
    ctx->End(q->dj);
    AcquireSRWLockExclusive(&g_profLock);
    g_profPending[g_profPendingN++] = *q;
    ReleaseSRWLockExclusive(&g_profLock);
}

// Immediate context only (the menu's draw): collect finished timings, smooth them, recycle the queries.
static void prof_poll(ID3D11Device* dev)
{
    ID3D11DeviceContext* ic = NULL;
    DWORD now = GetTickCount();
    if (dev == NULL)
    {
        return;
    }
    dev->GetImmediateContext(&ic);
    if (ic == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_profLock);
    for (int i = 0; i < g_profPendingN;)
    {
        ProfQuery q = g_profPending[i];
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd = {};
        UINT64 a = 0;
        UINT64 b = 0;
        int done = 0;
        int drop = 0;
        if (ic->GetData(q.dj, &dd, sizeof(dd), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ic->GetData(q.t1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK)
        {
            done = 1;
            if (!dd.Disjoint && dd.Frequency != 0 && b >= a)
            {
                float ms = (float)((double)(b - a) / (double)dd.Frequency * 1000.0);
                g_profMs[q.slot] = g_profLastSample[q.slot] == 0 ? ms : g_profMs[q.slot] * 0.9f + ms * 0.1f;
                g_profLastSample[q.slot] = now;
            }
        }
        else if (now - q.born > 4000)
        {
            drop = 1;   // never resolved (its command list was dropped)
        }
        if (done)
        {
            g_profFree[g_profFreeN++] = q;
        }
        if (drop)
        {
            prof_destroy(&q);
        }
        if (done || drop)
        {
            g_profPending[i] = g_profPending[--g_profPendingN];
        }
        else
        {
            ++i;
        }
    }
    ReleaseSRWLockExclusive(&g_profLock);
    ic->Release();
}

// ---------------------------------------------------------------------------
// Contact shadows (ADR-0027: sun-pass redirect + Bend Studio screen-space shadows, Apache-2.0).
// At Fox's sun draw (SunLight_DL_CS_ES_ps 94ebfbaef8847e35 / SunLight_DL_CS_ps 88bb7688e2536007):
//   1) bend_setup_cs (1 thread) builds Bend's dispatch list on the GPU from Fox's cPSScene/cPSLight;
//   2) bend_sss_cs runs up to 8 DispatchIndirect calls writing a full-res shadow mask (cleared to 1);
//   3) Fox's sun PS draws unchanged into two temporaries;
//   4) contact_shadows_ps writes temporaries x mask into Fox's light buffers with Fox's blend state.
// g_csLive: 0 = Fox, 1 = ours, 2 = Bend mask view, 3 = axis diagnostic.
static const uint64_t kSunEsPsHash = 0x94ebfbaef8847e35ull;
static const uint64_t kSunPsHash = 0x88bb7688e2536007ull;
static ID3D11PixelShader* g_csSunPs[2] = { NULL, NULL };
static ID3D11PixelShader* g_csPsMode[1] = { NULL };   // composite
static ID3D11ComputeShader* g_csSetupCs = NULL;
static ID3D11ComputeShader* g_csBendCs = NULL;
static SRWLOCK g_csLock = SRWLOCK_INIT;
static ID3D11Texture2D* g_csTex[2] = { NULL, NULL };
static ID3D11RenderTargetView* g_csRtv[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_csSrv[2] = { NULL, NULL };
static ID3D11Texture2D* g_csMaskTex = NULL;
static ID3D11UnorderedAccessView* g_csMaskUav = NULL;
static ID3D11ShaderResourceView* g_csMaskSrv = NULL;
static ID3D11Texture2D* g_csDarkTex = NULL;            // applied darkness (1 - shadow), for the mask view
static ID3D11RenderTargetView* g_csDarkRtv = NULL;
static ID3D11ShaderResourceView* g_csDarkSrv = NULL;
static ID3D11BlendState* g_csBlendFox = NULL;          // Fox's sun blend state the cache below was built from
static ID3D11BlendState* g_csBlendOurs = NULL;         // same for targets 0/1, plain write for target 2
static ID3D11Buffer* g_csSetupCb = NULL;
static ID3D11Buffer* g_csArgs = NULL;
static ID3D11UnorderedAccessView* g_csArgsUav = NULL;
static ID3D11Buffer* g_csData = NULL;
static ID3D11UnorderedAccessView* g_csDataUav = NULL;
static ID3D11ShaderResourceView* g_csDataSrv = NULL;
static ID3D11Buffer* g_csIndexCb[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static ID3D11SamplerState* g_csBorder = NULL;
static UINT g_csW = 0;
static UINT g_csH = 0;
static DXGI_FORMAT g_csFmt[2] = { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN };
static volatile int g_csFailed = 0;
static int g_csRanLogged = 0;
static const UINT kCsSrvSlot = 5;  // t5/t6/t7: unused by Fox's sun PS (VERIFIED bindings)

static void cs_release(IUnknown** p)
{
    if (*p != NULL)
    {
        (*p)->Release();
        *p = NULL;
    }
}

static int cs_compile(ID3D11Device* device, const char* file, const char* target, const D3D_SHADER_MACRO* macros,
    ID3DBlob** blob)
{
    char path[160];
    char* src;
    ID3DBlob* err = NULL;
    int ok;
    sprintf_s(path, sizeof(path), "mgsvcs_shaders\\%s", file);
    src = read_whole_file(path);
    if (src == NULL)
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: contact shadows missing %s", path);
        log_core(line);
        return 0;
    }
    // Source name is the path so #include "bend_sss_gpu.hlsli" resolves next to it.
    ok = SUCCEEDED(sc_D3DCompile(src, strlen(src), path, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &err));
    free(src);
    if (!ok)
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: contact shadows compile failed: %s", file);
        log_core(line);
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
    }
    if (err != NULL)
    {
        err->Release();
    }
    (void)device;
    return ok;
}

static void cs_on_sun_created(ID3D11Device* device, ID3D11PixelShader* ps, uint64_t hash)
{
    int slot = hash == kSunEsPsHash ? 0 : 1;
    char defs[8][24];
    D3D_SHADER_MACRO macros[8];
    ID3DBlob* blob = NULL;

    if (!cs_armed() || device == NULL || ps == NULL || g_csSunPs[slot] != NULL)
    {
        return;
    }
    g_csSunPs[slot] = ps;
    g_csSunPs[slot]->AddRef();
    log_core(slot == 0 ? "mgsvcs_core: contact shadows captured sun ES 94ebfbaef8847e35"
                       : "mgsvcs_core: contact shadows captured sun 88bb7688e2536007");
    if (g_csPsMode[0] != NULL || g_csFailed)
    {
        return;
    }

    g_inCreateMagenta = 1;
    // Composite PS.
    sprintf_s(defs[0], sizeof(defs[0]), "%.4f", (double)g_csStrength);
    sprintf_s(defs[1], sizeof(defs[1]), "%.4f", (double)g_csFadeStart);
    sprintf_s(defs[2], sizeof(defs[2]), "%.4f", (double)g_csFadeRange);
    sprintf_s(defs[3], sizeof(defs[3]), "%.4f", (double)g_csFoliage);
    macros[0].Name = "MGSVCS_CS_STRENGTH";
    macros[0].Definition = defs[0];
    macros[1].Name = "MGSVCS_CS_FADE_START";
    macros[1].Definition = defs[1];
    macros[2].Name = "MGSVCS_CS_FADE_RANGE";
    macros[2].Definition = defs[2];
    macros[3].Name = "MGSVCS_CS_FOLIAGE";
    macros[3].Definition = defs[3];
    macros[4].Name = NULL;
    macros[4].Definition = NULL;
    if (!cs_compile(device, "contact_shadows_ps.hlsl", "ps_5_0", macros, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_csPsMode[0])))
    {
        g_csPsMode[0] = NULL;
        g_csFailed = 1;
    }
    if (blob != NULL)
    {
        blob->Release();
        blob = NULL;
    }
    // Bend setup + main compute shaders.
    if (!g_csFailed)
    {
        macros[0].Name = NULL;
        macros[0].Definition = NULL;
        if (!cs_compile(device, "bend_setup_cs.hlsl", "cs_5_0", macros, &blob) ||
            FAILED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_csSetupCs)))
        {
            g_csSetupCs = NULL;
            g_csFailed = 1;
        }
        if (blob != NULL)
        {
            blob->Release();
            blob = NULL;
        }
    }
    if (!g_csFailed)
    {
        sprintf_s(defs[0], sizeof(defs[0]), "%d", g_csSamples);
        sprintf_s(defs[1], sizeof(defs[1]), "%.5f", (double)g_csThickness);
        sprintf_s(defs[2], sizeof(defs[2]), "%.5f", (double)g_csBilinear);
        sprintf_s(defs[3], sizeof(defs[3]), "%.3f", (double)g_csContrast);
        macros[0].Name = "SAMPLE_COUNT";
        macros[0].Definition = defs[0];
        macros[1].Name = "MGSVCS_BEND_THICKNESS";
        macros[1].Definition = defs[1];
        macros[2].Name = "MGSVCS_BEND_BILINEAR";
        macros[2].Definition = defs[2];
        macros[3].Name = "MGSVCS_BEND_CONTRAST";
        macros[3].Definition = defs[3];
        macros[4].Name = NULL;
        macros[4].Definition = NULL;
        if (!cs_compile(device, "bend_sss_cs.hlsl", "cs_5_0", macros, &blob) ||
            FAILED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_csBendCs)))
        {
            g_csBendCs = NULL;
            g_csFailed = 1;
        }
        if (blob != NULL)
        {
            blob->Release();
            blob = NULL;
        }
    }
    g_inCreateMagenta = 0;
    log_core(g_csFailed ? "mgsvcs_core: contact shadows disabled (shader build failed, sun stays vanilla)"
                        : "mgsvcs_core: contact shadows compiled (Bend SSS + composite)");
}

static void cs_release_targets(void)
{
    for (int i = 0; i < 2; ++i)
    {
        cs_release((IUnknown**)&g_csSrv[i]);
        cs_release((IUnknown**)&g_csRtv[i]);
        cs_release((IUnknown**)&g_csTex[i]);
        g_csFmt[i] = DXGI_FORMAT_UNKNOWN;
    }
    cs_release((IUnknown**)&g_csMaskSrv);
    cs_release((IUnknown**)&g_csDarkSrv);
    cs_release((IUnknown**)&g_csDarkRtv);
    cs_release((IUnknown**)&g_csDarkTex);
    cs_release((IUnknown**)&g_csMaskUav);
    cs_release((IUnknown**)&g_csMaskTex);
    cs_release((IUnknown**)&g_csSetupCb);
    g_csW = 0;
    g_csH = 0;
}

// Size-independent objects, created once. Caller holds g_csLock.
static int cs_ensure_static_locked(ID3D11Device* dev)
{
    D3D11_BUFFER_DESC bd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_SAMPLER_DESC smp = {};
    int ok = 1;
    if (g_csBorder != NULL)
    {
        return 1;
    }
    // Indirect args: 8 x uint3, written by bend_setup_cs through a raw UAV.
    bd.ByteWidth = 8 * 12;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_csArgs));
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 8 * 3;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_csArgs, &ud, &g_csArgsUav));
    // Per-dispatch wave offsets [0..7] + light coordinate [8].
    bd.ByteWidth = 9 * 16;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_csData));
    ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(g_csData, NULL, &g_csDataUav));
    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = 9;
    ok = ok && SUCCEEDED(dev->CreateShaderResourceView(g_csData, &sd, &g_csDataSrv));
    // Dispatch index constant buffers (b12), one per DispatchIndirect.
    for (int i = 0; i < 8 && ok; ++i)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        int v[4] = { i, 0, 0, 0 };
        cb.ByteWidth = 16;
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_csIndexCb[i]));
    }
    // Point sampler, clamp-to-border with border = far depth (0), as Bend requires.
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
    smp.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
    smp.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(dev->CreateSamplerState(&smp, &g_csBorder));
    if (!ok)
    {
        g_csFailed = 1;
        log_core("mgsvcs_core: contact shadows buffer creation failed (sun stays vanilla)");
    }
    return ok;
}

// Temporaries match Fox's light buffers (size and RTV format); mask + setup constants per size.
// Caller holds g_csLock.
static int cs_ensure_locked(ID3D11Device* dev, UINT w, UINT h, const DXGI_FORMAT fmt[2])
{
    int ok = cs_ensure_static_locked(dev);
    if (!ok)
    {
        return 0;
    }
    if (g_csW == w && g_csH == h && g_csFmt[0] == fmt[0] && g_csFmt[1] == fmt[1])
    {
        return 1;
    }
    cs_release_targets();
    for (int i = 0; i < 2 && ok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = fmt[i];
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_csTex[i])) &&
            SUCCEEDED(dev->CreateRenderTargetView(g_csTex[i], NULL, &g_csRtv[i])) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_csTex[i], NULL, &g_csSrv[i]));
    }
    if (ok)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_csMaskTex)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_csMaskTex, NULL, &g_csMaskUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_csMaskTex, NULL, &g_csMaskSrv));
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        td.Format = DXGI_FORMAT_R8G8_UNORM;   // r = applied darkness, g = covered by the sun pass
        ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_csDarkTex)) &&
            SUCCEEDED(dev->CreateRenderTargetView(g_csDarkTex, NULL, &g_csDarkRtv)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_csDarkTex, NULL, &g_csDarkSrv));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float v[8] = { (float)w, (float)h, 0.0f, 0.0f, g_csAxis[0], g_csAxis[1], g_csAxis[2], 0.0f };
        cb.ByteWidth = sizeof(v);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_csSetupCb));
    }
    if (ok)
    {
        char line[160];
        g_csW = w;
        g_csH = h;
        g_csFmt[0] = fmt[0];
        g_csFmt[1] = fmt[1];
        sprintf_s(line, sizeof(line), "mgsvcs_core: contact shadows targets %ux%u fmt %u/%u axis %.0f %.0f %.0f", w,
            h, (unsigned)fmt[0], (unsigned)fmt[1], (double)g_csAxis[0], (double)g_csAxis[1], (double)g_csAxis[2]);
        log_core(line);
    }
    else
    {
        cs_release_targets();
        g_csFailed = 1;
        log_core("mgsvcs_core: contact shadows target creation failed (sun stays vanilla)");
    }
    return ok;
}

static void cs_log_states_once(ID3D11DeviceContext* ctx, int indexed, UINT count)
{
    ID3D11BlendState* bs = NULL;
    ID3D11DepthStencilState* ds = NULL;
    FLOAT f[4];
    UINT mask = 0;
    UINT ref = 0;
    D3D11_BLEND_DESC bd = {};
    D3D11_DEPTH_STENCIL_DESC dd = {};
    char line[256];
    ctx->OMGetBlendState(&bs, f, &mask);
    ctx->OMGetDepthStencilState(&ds, &ref);
    if (bs != NULL)
    {
        bs->GetDesc(&bd);
        bs->Release();
    }
    if (ds != NULL)
    {
        ds->GetDesc(&dd);
        ds->Release();
    }
    sprintf_s(line, sizeof(line),
        "mgsvcs_core: sun draw %s(%u) blend=%d src=%d dst=%d op=%d (rt1 blend=%d) depth=%d write=%d func=%d "
        "stencil=%d ref=%u read=%02x write=%02x front(func=%d pass=%d fail=%d dfail=%d) back(func=%d pass=%d)",
        indexed ? "DrawIndexed" : "Draw", count, bs != NULL ? (int)bd.RenderTarget[0].BlendEnable : -1,
        (int)bd.RenderTarget[0].SrcBlend, (int)bd.RenderTarget[0].DestBlend, (int)bd.RenderTarget[0].BlendOp,
        (int)bd.RenderTarget[1].BlendEnable, ds != NULL ? (int)dd.DepthEnable : -1, (int)dd.DepthWriteMask,
        (int)dd.DepthFunc, (int)dd.StencilEnable, ref, (unsigned)dd.StencilReadMask, (unsigned)dd.StencilWriteMask,
        (int)dd.FrontFace.StencilFunc, (int)dd.FrontFace.StencilPassOp, (int)dd.FrontFace.StencilFailOp,
        (int)dd.FrontFace.StencilDepthFailOp, (int)dd.BackFace.StencilFunc, (int)dd.BackFace.StencilPassOp);
    log_core(line);
}

// Bend's compute passes on this context. Saves and restores every CS binding it touches.
static void cs_run_bend(ID3D11DeviceContext* ctx, ID3D11Buffer* const foxCb[2], ID3D11ShaderResourceView* depth)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };
    ID3D11Buffer* oldCb12[2] = { NULL, NULL };
    ID3D11ShaderResourceView* oldSrv[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* uav[2];
    ID3D11ShaderResourceView* srv[2];
    ID3D11UnorderedAccessView* nullUav[2] = { NULL, NULL };
    ID3D11ShaderResourceView* nullSrv[2] = { NULL, NULL };
    const FLOAT one[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 2, oldCb);
    ctx->CSGetConstantBuffers(12, 2, oldCb12);
    ctx->CSGetShaderResources(0, 2, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSGetSamplers(0, 1, &oldSmp);

    // 1) Dispatch list from Fox's live camera + sun.
    ctx->CSSetShader(g_csSetupCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 2, foxCb);
    ctx->CSSetConstantBuffers(13, 1, &g_csSetupCb);
    uav[0] = g_csArgsUav;
    uav[1] = g_csDataUav;
    ctx->CSSetUnorderedAccessViews(0, 2, uav, NULL);
    ctx->Dispatch(1, 1, 1);

    // 2) Shadow mask: clear to lit, then Bend's wavefronts.
    ctx->ClearUnorderedAccessViewFloat(g_csMaskUav, one);
    uav[0] = g_csMaskUav;
    uav[1] = NULL;
    ctx->CSSetUnorderedAccessViews(0, 2, uav, NULL);
    srv[0] = depth;
    srv[1] = g_csDataSrv;
    ctx->CSSetShaderResources(0, 2, srv);
    ctx->CSSetSamplers(0, 1, &g_csBorder);
    ctx->CSSetShader(g_csBendCs, NULL, 0);
    for (UINT i = 0; i < 8; ++i)
    {
        ctx->CSSetConstantBuffers(12, 1, &g_csIndexCb[i]);
        ctx->DispatchIndirect(g_csArgs, i * 12);
    }

    // Unbind ours before restoring (the mask is read as an SRV next).
    ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
    ctx->CSSetShaderResources(0, 2, nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 2, oldCb);
    ctx->CSSetConstantBuffers(12, 2, oldCb12);
    ctx->CSSetShaderResources(0, 2, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    ctx->CSSetSamplers(0, 1, &oldSmp);

    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    for (int i = 0; i < 2; ++i)
    {
        cs_release((IUnknown**)&oldCb[i]);
        cs_release((IUnknown**)&oldCb12[i]);
        cs_release((IUnknown**)&oldSrv[i]);
        cs_release((IUnknown**)&oldUav[i]);
    }
    cs_release((IUnknown**)&oldSmp);
}

typedef void (*CsDrawFn)(ID3D11DeviceContext* ctx, void* fn, UINT a, UINT b, INT c);

static void cs_issue_draw(ID3D11DeviceContext* ctx, void* fn, UINT a, UINT b, INT c)
{
    reinterpret_cast<DrawFn>(fn)(ctx, a, b);
    (void)c;
}

static void cs_issue_draw_indexed(ID3D11DeviceContext* ctx, void* fn, UINT a, UINT b, INT c)
{
    reinterpret_cast<DrawIndexedFn>(fn)(ctx, a, b, c);
}

// Fox's sun blend state for targets 0/1, plus a plain write to our darkness target 2 (so a zero write
// mask or Fox's additive mode on an unused slot cannot hide it). Cached per Fox state. Lock held.
static ID3D11BlendState* cs_blend_locked(ID3D11Device* dev, ID3D11BlendState* fox)
{
    D3D11_BLEND_DESC bd = {};
    if (fox == g_csBlendFox && g_csBlendOurs != NULL)
    {
        return g_csBlendOurs;
    }
    cs_release((IUnknown**)&g_csBlendOurs);
    cs_release((IUnknown**)&g_csBlendFox);
    if (fox != NULL)
    {
        fox->GetDesc(&bd);
    }
    else
    {
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    }
    if (!bd.IndependentBlendEnable)
    {
        // Without independent blending every target uses slot 0's settings.
        for (int i = 1; i < 8; ++i)
        {
            bd.RenderTarget[i] = bd.RenderTarget[0];
        }
        bd.IndependentBlendEnable = TRUE;
    }
    bd.RenderTarget[2] = bd.RenderTarget[0];
    bd.RenderTarget[2].BlendEnable = FALSE;
    bd.RenderTarget[2].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(dev->CreateBlendState(&bd, &g_csBlendOurs)))
    {
        g_csBlendOurs = NULL;
        return NULL;
    }
    g_csBlendFox = fox;
    if (fox != NULL)
    {
        fox->AddRef();
    }
    return g_csBlendOurs;
}

// ---------------------------------------------------------------------------
// Sun pass copy with soft shadows (ADR-0032). sun_light_ps.hlsl is Fox's SunLight_DL_CS[_ES]_ps rewritten from its
// disassembly (same bindings and outputs; with mode 0 it reproduces Fox's pixels, tests/emu/sun_emu.cpp) whose
// shadow factor can be a contact-hardening (PCSS) filter on Fox's own cascaded shadow atlas. At the sun draw we bind
// our PS instead of Fox's (settings in b12), either inside the contact-shadow redirect (its temporaries then hold
// our light) or on its own when contact shadows are off.
// 0 = ES (94ebfb..), 1 = no env specular (88bb76..); Lighting v1 S5, the distant pass beyond the cascade box: 2 = ES
// (ed19ab..), 3 = rain (5be226..), our copies compiled with MGSVCS_SUN_DISTANT
static ID3D11PixelShader* g_sunFoxPs[4] = { NULL, NULL, NULL, NULL };
static ID3D11PixelShader* g_sunOurPs[4] = { NULL, NULL, NULL, NULL };
static ID3D11Buffer* g_sunCb = NULL;
static float g_sunCbVals[24] = { -1.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
static SRWLOCK g_sunLock = SRWLOCK_INIT;

static void sun_on_created(ID3D11Device* device, ID3D11PixelShader* ps, uint64_t hash)
{
    int slot = hash == kSunEsPsHash ? 0 : (hash == kSunPsHash ? 1 : (hash == 0xed19abbea3709f3eull ? 2 : 3));
    ID3DBlob* blob = NULL;
    D3D_SHADER_MACRO macros[3];
    char def[8];

    if (!sun_armed() || device == NULL || ps == NULL || g_sunFoxPs[slot] != NULL)
    {
        return;
    }
    g_sunFoxPs[slot] = ps;
    g_sunFoxPs[slot]->AddRef();
    static const char* const kCaptured[4] = { "mgsvcs_core: sun soft shadows captured sun ES 94ebfbaef8847e35",
        "mgsvcs_core: sun soft shadows captured sun 88bb7688e2536007",
        "mgsvcs_core: sun captured the distant sun ES ed19abbea3709f3e (S5)",
        "mgsvcs_core: sun captured the distant sun 5be2263f291b5ed3 (rain, S5)" };
    log_core(kCaptured[slot]);
    g_inCreateMagenta = 1;
    sprintf_s(def, sizeof(def), "%d", (slot == 0 || slot == 2) ? 1 : 0);
    macros[0].Name = "MGSVCS_SUN_ES";
    macros[0].Definition = def;
    macros[1].Name = slot >= 2 ? "MGSVCS_SUN_DISTANT" : NULL;
    macros[1].Definition = slot >= 2 ? "1" : NULL;
    macros[2].Name = NULL;
    macros[2].Definition = NULL;
    if (!cs_compile(device, "sun_light_ps.hlsl", "ps_5_0", macros, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_sunOurPs[slot])))
    {
        g_sunOurPs[slot] = NULL;
        if (slot < 2)
        {
            g_sunFailed = 1;
            log_core("mgsvcs_core: sun soft shadows disabled (shader build failed, sun stays vanilla)");
        }
        else
        {
            log_core("mgsvcs_core: sun: the distant copy failed to build (Fox's distant sun stays: no cloud shadows past the cascades)");
        }
    }
    else
    {
        static const char* const kCompiled[4] = { "mgsvcs_core: sun soft shadows compiled (ES variant)",
            "mgsvcs_core: sun soft shadows compiled (no env specular variant)",
            "mgsvcs_core: sun distant copy compiled (ES, S5)", "mgsvcs_core: sun distant copy compiled (rain, S5)" };
        log_core(kCompiled[slot]);
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    g_inCreateMagenta = 0;
}

// Our PS for the sun PS Fox just bound, or NULL while Fox's own stays (off, failed, not captured).
static ID3D11PixelShader* sun_our_ps(ID3D11PixelShader* fox)
{
    if (!g_sunEnable || g_sunLive <= 0 || g_sunFailed || fox == NULL)
    {
        return NULL;
    }
    if (fox == g_sunFoxPs[0])
    {
        return g_sunOurPs[0];
    }
    if (fox == g_sunFoxPs[1])
    {
        return g_sunOurPs[1];
    }
    if (g_sunDistantCopy && fox == g_sunFoxPs[2])
    {
        return g_sunOurPs[2];
    }
    if (g_sunDistantCopy && fox == g_sunFoxPs[3])
    {
        return g_sunOurPs[3];
    }
    return NULL;
}

// Settings buffer for b12 (immutable, rebuilt when a value changes; the command lists Fox records keep the old one).
static ID3D11Buffer* sun_settings_cb(ID3D11Device* dev)
{
    float v[24];
    ID3D11Buffer* out;
    // ADR-0044 B2: while the volumetric clouds' shadow map is valid the clouds dim the sun themselves (t16), so the weather's
    // guessed softening and shadow fade below are not applied
    const int clouds = g_sunLive == 1 && cloud_shadow_valid();
    // the atmosphere (weather) widens the soft filter and fades the shadows; quantised so a weather change does not rebuild
    // this buffer every frame
    const float softMul = clouds ? 1.0f : floorf(g_atmo.softMul * 32.0f + 0.5f) / 32.0f;
    v[0] = g_sunLive == 1 ? (g_sunPcss ? 2.0f : 1.0f) : 0.0f;   // 2 = Phantom FX's PCSS (pfx_pcss.hlsli)
    v[1] = g_sunSoftness * softMul;
    v[2] = g_sunMaxPen * softMul;
    v[3] = g_sunContrast;
    v[4] = (float)g_sunBlockerTaps;
    v[5] = (float)g_sunFilterTaps;
    v[6] = g_sunBias;
    v[7] = (g_sunLive == 1 && g_sunSourceView) ? 5.0f : 0.0f;   // developer test view: where each shadow comes from
    v[8] = (g_sunLive == 1 && g_brdfGgx) ? 1.0f : 0.0f;   // the A/B copy of Fox (mode 2) stays exact
    v[9] = g_brdfSkin;
    v[10] = g_brdfBurley;
    v[11] = g_brdfGrazing;
    v[12] = (g_sunLive == 1 && !clouds) ? floorf(g_atmo.fade * 64.0f + 0.5f) / 64.0f : 0.0f;   // the A/B copy (mode 2) stays exact
    // ADR-0030 extended (B): the sun's colour through the model's air (only while the pass draws the sun, not the moon), and
    // the haze of the air now (extra dimming in bad weather); quantised like the rest
    v[13] = (g_sunLive == 1 && g_atmoOn && g_atmoSkyOn) ? floorf(g_atmoSun * g_atmo.day * 64.0f + 0.5f) / 64.0f : 0.0f;
    v[14] = floorf(g_atmo.haze * 16.0f + 0.5f) / 16.0f;
    v[15] = clouds ? (g_cloudShadowDebug ? 2.0f : 1.0f) : 0.0f;   // t16 in place of Fox's cloud texture (2 = debug view)
    v[16] = clouds ? g_cloudShadowMap[0] : 0.0f;   // its placement (origin snapped to 2.5 km: rarely a new buffer)
    v[17] = clouds ? g_cloudShadowMap[1] : 0.0f;
    v[18] = clouds ? 1.0f / g_cloudShadowMap[2] : 0.0f;
    v[19] = clouds ? g_cloudShadowMap[3] : 0.0f;
    // [lighting] true_sun: the sunlight colour at the visible sun's height (state [25], read back; quantised), -2 = the light's
    const int trueSun = g_atmoTrueSun && g_atmoFox.useSun[3] > 1.5f && GetTickCount() - g_atmoFox.tick < 2000;
    v[20] = trueSun ? floorf(g_atmoFox.useSun[1] * 256.0f + 0.5f) / 256.0f : -2.0f;
    v[21] = tanf(g_rt4SunSize * 0.5f * 3.14159265f / 180.0f);   // mode 2: their sun tangent (the real sun: 0.53 deg, as the rays)
    v[22] = 0.0f;   // mode 2: their disc turn; still (their behaviour without DLSS accumulation): no new buffer each frame
    v[23] = 0.0f;
    AcquireSRWLockExclusive(&g_sunLock);
    if (g_sunCb == NULL || memcmp(v, g_sunCbVals, sizeof(v)) != 0)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        ID3D11Buffer* nb = NULL;
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)))
        {
            if (g_sunCb != NULL)
            {
                g_sunCb->Release();
            }
            g_sunCb = nb;
            memcpy(g_sunCbVals, v, sizeof(v));
        }
    }
    out = g_sunCb;
    if (out != NULL)
    {
        out->AddRef();
    }
    ReleaseSRWLockExclusive(&g_sunLock);
    return out;
}

#include "mgsvcs_ssfar.h"   // ADR-0061 X1 (2026-10-23, NOW TESTING, off): screen-space far sun shadows (ssf_bind / ssf_unbind)

// Binds our sun PS and its settings for the draw that follows. Returns 0 (nothing bound) if no buffer exists.
static int sun_bind(ID3D11DeviceContext* ctx, ID3D11PixelShader* ours)
{
    ID3D11Device* dev = NULL;
    ID3D11Buffer* cb = NULL;
    ctx->GetDevice(&dev);
    if (dev != NULL)
    {
        cb = sun_settings_cb(dev);
        dev->Release();
    }
    if (cb == NULL)
    {
        return 0;
    }
    ctx->PSSetConstantBuffers(12, 1, &cb);
    cb->Release();
    rt_sun_bind(ctx);   // ADR-0042: ray-traced sun shadow inputs (b13, t13, t14)
    sunvis_bind(ctx);   // ADR-0056 T1: terrain sun visibility (b10, t17)
    ssf_bind(ctx, ours == g_sunOurPs[0] || ours == g_sunOurPs[1]);   // ADR-0061 X1: the far mask (made at the near draw; b9, t19)
    rt4_sun_bind(ctx);  // ADR-0069 L2b: the ray-traced shadow through the engine scene (b7, t20)
    w1_probe_frame();   // ADR-0056 W1 probe: one sun draw = one frame (opens / closes its windows)
    g_origPSSet(ctx, ours, NULL, 0);
    return 1;
}

// ---------------------------------------------------------------------------
// Local-light shadows without a shadow map (ADR-0035 B1 route 2). Fox draws most lanterns, lamps and fires with
// SSLighting2_Point_NoShadow (ba4c81e1f2d4e250): no shadow at all. local_light_ps.hlsl is that shader (Fox-exact at
// strength 0, tests/emu/light_emu.cpp) plus a short march through the depth buffer toward the light centre. At those
// draws we bind our PS and its settings (b12) in place of Fox's.
static ID3D11PixelShader* g_llsFoxPs = NULL;
static ID3D11PixelShader* g_llsOurPs = NULL;
static ID3D11PixelShader* g_llsSpotFoxPs = NULL;   // SSLighting2_Spot_NoShadow_ps (found by source name)
static ID3D11PixelShader* g_llsSpotOurPs = NULL;   // local_light_ps.hlsl with LL_SPOT
static ID3D11Buffer* g_llsCb = NULL;
static float g_llsCbVals[12] = { -1.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
static SRWLOCK g_llsLock = SRWLOCK_INIT;
static int g_llsLoggedDraw = 0;

static void lls_on_created(ID3D11Device* device, ID3D11PixelShader* ps)
{
    ID3DBlob* blob = NULL;
    if (!lls_armed() || device == NULL || ps == NULL || g_llsFoxPs != NULL)
    {
        return;
    }
    g_llsFoxPs = ps;
    g_llsFoxPs->AddRef();
    g_inCreateMagenta = 1;
    if (!cs_compile(device, "local_light_ps.hlsl", "ps_5_0", NULL, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_llsOurPs)))
    {
        g_llsOurPs = NULL;
        g_llsFailed = 1;
        log_core("mgsvcs_core: local light shadows disabled (shader build failed, Fox's lights stay)");
    }
    else
    {
        log_core("mgsvcs_core: local light shadows compiled (point light, no shadow map variant)");
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    g_inCreateMagenta = 0;
}

// The spot light without shadow map (Fox: SSLighting2_Spot_NoShadow_ps, e.g. the flashlight): our copy with LL_SPOT.
static void lls_spot_on_created(ID3D11Device* device, ID3D11PixelShader* ps)
{
    ID3DBlob* blob = NULL;
    D3D_SHADER_MACRO m[2];
    if (!lls_armed() || !g_llsSpot || device == NULL || ps == NULL || g_llsSpotFoxPs != NULL)
    {
        return;
    }
    g_llsSpotFoxPs = ps;
    g_llsSpotFoxPs->AddRef();
    m[0].Name = "LL_SPOT";
    m[0].Definition = "1";
    m[1].Name = NULL;
    m[1].Definition = NULL;
    g_inCreateMagenta = 1;
    if (!cs_compile(device, "local_light_ps.hlsl", "ps_5_0", m, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_llsSpotOurPs)))
    {
        g_llsSpotOurPs = NULL;
        log_core("mgsvcs_core: spot lamp shadows disabled (shader build failed)");
    }
    else
    {
        log_core("mgsvcs_core: spot lamp shadows compiled (spot light without shadow map, e.g. the flashlight)");
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    g_inCreateMagenta = 0;
}

// Ambient takeover (ADR-0039): our copy of Fox's SSLighting2_SH_SkyLight_Encode_ps (sky_light_ps.hlsl), swapped in at draw time.
// Fox's half-res ambient = (1 - shMask) x (w x sky(N) + (1 - w) x probes); with takeover t the baked probe part (the indoor / sheltered
// ambient, with Fox's baked bounce) blends toward Fox's own sky light, so indoors the voxel AO decides how much sky arrives and RTGI
// brings the bounce. t = 0: Fox's pass is drawn untouched.
static ID3D11PixelShader* g_skyFoxPs = NULL;
static ID3D11PixelShader* g_skyOurPs = NULL;
static ID3D11Buffer* g_skyCb = NULL;
static float g_skyCbVal = -1.0f;
static int g_skyLogged = 0;

static void sky_on_created(ID3D11Device* device, ID3D11PixelShader* ps)
{
    ID3DBlob* blob = NULL;
    if (device == NULL || ps == NULL || g_skyFoxPs != NULL)
    {
        return;
    }
    g_skyFoxPs = ps;
    g_skyFoxPs->AddRef();
    g_inCreateMagenta = 1;
    if (!cs_compile(device, "sky_light_ps.hlsl", "ps_5_0", NULL, &blob) ||
        FAILED(g_origCreatePs(device, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_skyOurPs)))
    {
        g_skyOurPs = NULL;
        log_core("mgsvcs_core: ambient takeover disabled (sky light shader build failed, Fox's ambient stays)");
    }
    else
    {
        log_core("mgsvcs_core: ambient takeover ready (our copy of Fox's sky light pass)");
    }
    if (blob != NULL)
    {
        blob->Release();
    }
    g_inCreateMagenta = 0;
}

// Returns 1 when it drew Fox's sky light pass with our shader.
// Keeps Fox's sky irradiance map and its cPSObject for the voxel path tracing (voxel_light_cs.hlsl reads the sky per direction).
static void sky_capture(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* map = NULL;
    ID3D11Buffer* obj = NULL;
    ctx->PSGetShaderResources(3, 1, &map);
    ctx->PSGetConstantBuffers(5, 1, &obj);
    if (map != NULL && obj != NULL)
    {
        D3D11_BUFFER_DESC od = {};
        obj->GetDesc(&od);
        if (g_skyObjCopy == NULL && od.ByteWidth >= 208)
        {
            ID3D11Device* dev = NULL;
            D3D11_BUFFER_DESC bd = {};
            ctx->GetDevice(&dev);
            bd.ByteWidth = 208;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            if (dev != NULL)
            {
                dev->CreateBuffer(&bd, NULL, &g_skyObjCopy);
                dev->Release();
            }
        }
        if (g_skyObjCopy != NULL && od.ByteWidth >= 208)
        {
            D3D11_BOX box = { 0, 0, 0, 208, 1, 1 };
            ctx->CopySubresourceRegion(g_skyObjCopy, 0, 0, 0, 0, obj, 0, &box);
            if (g_skyMapSrv != map)
            {
                if (g_skyMapSrv != NULL)
                {
                    g_skyMapSrv->Release();
                }
                g_skyMapSrv = map;
                g_skyMapSrv->AddRef();
            }
            g_skyCapTick = GetTickCount();
        }
    }
    if (map != NULL)
    {
        map->Release();
    }
    if (obj != NULL)
    {
        obj->Release();
    }
}

static int sky_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11Buffer* old12 = NULL;
    float t = g_skyTakeover < 0.0f ? 0.0f : (g_skyTakeover > 1.0f ? 1.0f : g_skyTakeover);
    t = lm_deprecated_allowed() ? t : 0.0f;   // ambient takeover is deprecated in the Unified model (ADR-0040)
    if (g_skyFoxPs != NULL && t_lastPsCtx == ctx && t_lastPs == g_skyFoxPs)
    {
        sky_capture(ctx);
    }
    float ptPix = pt_pixels_on() ? 1.0f : 0.0f;
    if ((t <= 0.0f && ptPix <= 0.0f) || g_skyOurPs == NULL || g_skyFoxPs == NULL || fn == NULL || g_origPSSet == NULL ||
        t_lastPsCtx != ctx || t_lastPs != g_skyFoxPs)
    {
        return 0;
    }
    if (g_skyCb == NULL || g_skyCbVal != t + 2.0f * ptPix)
    {
        ID3D11Device* dev = NULL;
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float v[4] = { t, ptPix, 0.0f, 0.0f };
        ID3D11Buffer* nb = NULL;
        ctx->GetDevice(&dev);
        if (dev == NULL)
        {
            return 0;
        }
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)))
        {
            if (g_skyCb != NULL)
            {
                g_skyCb->Release();
            }
            g_skyCb = nb;
            g_skyCbVal = t + 2.0f * ptPix;
        }
        dev->Release();
        if (g_skyCb == NULL)
        {
            return 0;
        }
    }
    ctx->PSGetConstantBuffers(12, 1, &old12);
    ctx->PSSetConstantBuffers(12, 1, &g_skyCb);
    g_origPSSet(ctx, g_skyOurPs, NULL, 0);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, g_skyFoxPs, NULL, 0);
    ctx->PSSetConstantBuffers(12, 1, &old12);
    if (old12 != NULL)
    {
        old12->Release();
    }
    if (!g_skyLogged)
    {
        g_skyLogged = 1;
        log_core("mgsvcs_core: ambient takeover drew Fox's sky light pass (first)");
    }
    return 1;
}

static ID3D11Buffer* lls_settings_cb(ID3D11Device* dev)
{
    float v[12];
    ID3D11Buffer* out;
    v[0] = g_llsStrength;
    v[1] = g_llsRay;
    v[2] = g_llsThickness;
    v[3] = (float)g_llsSteps;
    v[4] = g_llsBody;
    v[5] = g_llsBias;
    v[6] = (g_llsVoxel > 0.0f && g_densSrv != NULL && GetTickCount() - g_densTick < 500) ? g_llsVoxel : 0.0f;
    v[7] = g_llsLightSize;
    v[8] = g_brdfGgx ? 1.0f : 0.0f;   // [sun_brdf], shared with the sun pass
    v[9] = g_brdfSkin;
    v[10] = g_brdfBurley;
    v[11] = g_brdfGrazing;
    AcquireSRWLockExclusive(&g_llsLock);
    if (g_llsCb == NULL || memcmp(v, g_llsCbVals, sizeof(v)) != 0)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA init = {};
        ID3D11Buffer* nb = NULL;
        bd.ByteWidth = sizeof(v);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &nb)))
        {
            if (g_llsCb != NULL)
            {
                g_llsCb->Release();
            }
            g_llsCb = nb;
            memcpy(g_llsCbVals, v, sizeof(v));
        }
    }
    out = g_llsCb;
    if (out != NULL)
    {
        out->AddRef();
    }
    ReleaseSRWLockExclusive(&g_llsLock);
    return out;
}

// Returns 1 when it drew this light with our shader.
static int lls_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11Device* dev = NULL;
    ID3D11Buffer* cb = NULL;
    ID3D11Buffer* old12 = NULL;
    ID3D11PixelShader* fox;
    if (!g_llsEnable || g_llsLive <= 0 || g_llsFailed || g_llsOurPs == NULL || fn == NULL || g_origPSSet == NULL ||
        t_lastPsCtx != ctx || t_lastPs == NULL ||
        (t_lastPs != g_llsFoxPs && !(g_llsSpot && g_llsSpotOurPs != NULL && t_lastPs == g_llsSpotFoxPs)))
    {
        return 0;
    }
    ID3D11PixelShader* ourPs = t_lastPs == g_llsFoxPs ? g_llsOurPs : g_llsSpotOurPs;
    fox = t_lastPs;
    ctx->GetDevice(&dev);
    if (dev != NULL)
    {
        cb = lls_settings_cb(dev);
        dev->Release();
    }
    if (cb == NULL)
    {
        return 0;
    }
    ID3D11ShaderResourceView* oldDens = NULL;
    ID3D11SamplerState* oldSmp = NULL;
    int voxel = g_llsVoxel > 0.0f && g_densSrv != NULL && g_aoSmp != NULL && GetTickCount() - g_densTick < 500;
    ctx->PSGetConstantBuffers(12, 1, &old12);
    ctx->PSSetConstantBuffers(12, 1, &cb);
    if (voxel)
    {
        ctx->PSGetShaderResources(20, 1, &oldDens);
        ctx->PSGetSamplers(13, 1, &oldSmp);
        ctx->PSSetShaderResources(20, 1, &g_densSrv);
        ctx->PSSetSamplers(13, 1, &g_aoSmp);
    }
    rt_lamp_bind(ctx);   // ADR-0042: ray-traced lamp shadow inputs (b13, t13..t15)
    g_origPSSet(ctx, ourPs, NULL, 0);
    issue(ctx, fn, a, b, c);
    g_origPSSet(ctx, fox, NULL, 0);
    rt_lamp_unbind(ctx);
    if (voxel)
    {
        ctx->PSSetShaderResources(20, 1, &oldDens);
        ctx->PSSetSamplers(13, 1, &oldSmp);
        if (oldDens != NULL)
        {
            oldDens->Release();
        }
        if (oldSmp != NULL)
        {
            oldSmp->Release();
        }
    }
    ctx->PSSetConstantBuffers(12, 1, &old12);
    cb->Release();
    if (old12 != NULL)
    {
        old12->Release();
    }
    if (!g_llsLoggedDraw)
    {
        g_llsLoggedDraw = 1;
        log_core("mgsvcs_core: local light shadows drew a light (first)");
    }
    return 1;
}

// Returns 1 when the sun draw was redirected through contact shadows.
static int cs_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c, int indexed)
{
    ID3D11RenderTargetView* rtv[2] = { NULL, NULL };
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* depth = NULL;
    ID3D11Buffer* foxCb[2] = { NULL, NULL };
    ID3D11BlendState* oldBlend = NULL;
    ID3D11BlendState* ourBlend = NULL;
    ID3D11RenderTargetView* rtv3[3];
    FLOAT oldFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    UINT oldMask = 0xffffffff;
    ID3D11PixelShader* sun;
    ID3D11PixelShader* composite;
    ID3D11ShaderResourceView* srv[3];
    ID3D11Device* dev = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    DXGI_FORMAT fmt[2] = { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN };
    const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    int live = g_csLive;
    int ok = 1;

    if (live <= 0 || live > 2 || g_csFailed || g_csPsMode[0] == NULL || g_csBendCs == NULL || fn == NULL ||
        g_origPSSet == NULL || t_lastPsCtx != ctx || t_lastPs == NULL ||
        (t_lastPs != g_csSunPs[0] && t_lastPs != g_csSunPs[1]))
    {
        // No contact-shadow redirect: our sun pass alone (soft shadows), or Fox's untouched.
        if (fn != NULL && g_origPSSet != NULL && t_lastPsCtx == ctx && t_lastPs != NULL)
        {
            ID3D11PixelShader* ours = sun_our_ps(t_lastPs);
            if (ours != NULL)
            {
                ID3D11Buffer* old12 = NULL;
                ID3D11PixelShader* fox = t_lastPs;
                ctx->PSGetConstantBuffers(12, 1, &old12);
                if (sun_bind(ctx, ours))
                {
                    ProfQuery pq;
                    int pr = prof_begin(ctx, PROF_SUN, &pq);
                    issue(ctx, fn, a, b, c);
                    if (pr)
                    {
                        prof_end(ctx, &pq);
                    }
                    g_origPSSet(ctx, fox, NULL, 0);
                    ctx->PSSetConstantBuffers(12, 1, &old12);
                    rt_sun_unbind(ctx);
                    sunvis_unbind(ctx);
                    ssf_unbind(ctx);    // ADR-0061 X1
                    rt4_sun_unbind(ctx);   // ADR-0069 L2b
                    cs_release((IUnknown**)&old12);
                    return 1;
                }
                cs_release((IUnknown**)&old12);
            }
        }
        return 0;
    }
    composite = g_csPsMode[0];   // mask view (live 2) is drawn by SMAA's last pass instead
    sun = t_lastPs;
    ctx->OMGetRenderTargets(2, rtv, &dsv);
    for (int i = 0; i < 2 && ok; ++i)
    {
        ID3D11Resource* res = NULL;
        ID3D11Texture2D* tex = NULL;
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        if (rtv[i] == NULL)
        {
            ok = 0;
            break;
        }
        rtv[i]->GetDesc(&rd);
        fmt[i] = rd.Format;
        rtv[i]->GetResource(&res);
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
        {
            D3D11_TEXTURE2D_DESC d = {};
            tex->GetDesc(&d);
            if (i == 0)
            {
                td = d;
            }
            else if (d.Width != td.Width || d.Height != td.Height)
            {
                ok = 0;
            }
            tex->Release();
        }
        if (res != NULL)
        {
            res->Release();
        }
    }
    ctx->PSGetShaderResources(2, 1, &depth);
    ctx->PSGetConstantBuffers(2, 2, foxCb);
    ok = ok && td.Width != 0 && depth != NULL && foxCb[0] != NULL && foxCb[1] != NULL;
    if (ok)
    {
        ctx->GetDevice(&dev);
    }
    AcquireSRWLockExclusive(&g_csLock);
    ok = ok && dev != NULL && cs_ensure_locked(dev, td.Width, td.Height, fmt);
    if (ok)
    {
        ctx->OMGetBlendState(&oldBlend, oldFactor, &oldMask);
        ourBlend = cs_blend_locked(dev, oldBlend);
        ok = ourBlend != NULL;
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    if (ok)
    {
        if (!g_csRanLogged)
        {
            g_csRanLogged = 1;
            cs_log_states_once(ctx, indexed, a);
        }

        // 1+2) Bend screen-space shadow mask.
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_BEND, &pq);
            cs_run_bend(ctx, foxCb, depth);
            if (pr)
            {
                prof_end(ctx, &pq);
            }
        }

        ctx->PSGetShaderResources(kCsSrvSlot, 3, oldSrv);

        // 3) Fox's sun, unchanged, into our temporaries (overwrite: same values Fox would output).
        // No depth-stencil view here: Fox's sun state tests *and writes* stencil, so drawing it twice
        // with the DSV bound made the second (our) draw fail the stencil test everywhere. Without a
        // DSV this draw covers every pixel; draw 4 then applies Fox's depth/stencil exactly once.
        ctx->ClearRenderTargetView(g_csRtv[0], zero);
        ctx->ClearRenderTargetView(g_csRtv[1], zero);
        ctx->OMSetRenderTargets(2, g_csRtv, NULL);
        ctx->OMSetBlendState(NULL, zero, 0xffffffff);
        {
            // Our copy of the sun pass (soft shadows) instead of Fox's, when it is on.
            ID3D11PixelShader* ours = sun_our_ps(sun);
            ID3D11Buffer* old12 = NULL;
            int swapped = 0;
            if (ours != NULL)
            {
                ctx->PSGetConstantBuffers(12, 1, &old12);
                swapped = sun_bind(ctx, ours);
            }
            {
                ProfQuery pq;
                int pr = prof_begin(ctx, PROF_SUN, &pq);
                issue(ctx, fn, a, b, c);
                if (pr)
                {
                    prof_end(ctx, &pq);
                }
            }
            if (swapped)
            {
                ctx->PSSetConstantBuffers(12, 1, &old12);
                rt_sun_unbind(ctx);
                sunvis_unbind(ctx);
                ssf_unbind(ctx);    // ADR-0061 X1
                rt4_sun_unbind(ctx);   // ADR-0069 L2b
            }
            cs_release((IUnknown**)&old12);
        }

        // 4) Ours into Fox's buffers with Fox's blend state: temporaries x mask; target 2 = darkness.
        ctx->ClearRenderTargetView(g_csDarkRtv, zero);
        rtv3[0] = rtv[0];
        rtv3[1] = rtv[1];
        rtv3[2] = g_csDarkRtv;
        ctx->OMSetRenderTargets(3, rtv3, dsv);
        ctx->OMSetBlendState(ourBlend, oldFactor, oldMask);
        g_origPSSet(ctx, composite, NULL, 0);
        srv[0] = g_csSrv[0];
        srv[1] = g_csSrv[1];
        srv[2] = g_csMaskSrv;
        ctx->PSSetShaderResources(kCsSrvSlot, 3, srv);
        issue(ctx, fn, a, b, c);

        g_csSunFresh = 1;

        // Restore as if Fox's sun had drawn.
        ctx->OMSetRenderTargets(2, rtv, dsv);
        ctx->OMSetBlendState(oldBlend, oldFactor, oldMask);
        ctx->PSSetShaderResources(kCsSrvSlot, 3, oldSrv);
        g_origPSSet(ctx, sun, NULL, 0);
    }
    ReleaseSRWLockExclusive(&g_csLock);

    for (int i = 0; i < 3; ++i)
    {
        cs_release((IUnknown**)&oldSrv[i]);
    }
    for (int i = 0; i < 2; ++i)
    {
        cs_release((IUnknown**)&rtv[i]);
        cs_release((IUnknown**)&foxCb[i]);
    }
    cs_release((IUnknown**)&depth);
    cs_release((IUnknown**)&oldBlend);
    cs_release((IUnknown**)&dsv);
    return ok;
}

// Mask view for SMAA's last pass: Bend's mask, only while F4 is on the mask view.
static ID3D11ShaderResourceView* cs_mask_view_srv(void)
{
    return (g_csLive == 2 && !g_csFailed) ? g_csDarkSrv : NULL;
}

// ---------------------------------------------------------------------------
// Screen-space indirect light (ADR-0029, SSILVB / visibility bitmask, adapted from SSRT3, MIT).
// Runs at Fox's lighting-combine draw (b94d5406d4afc98b) while our combine copy is live:
//   1) ssilvb_cs (half res) gathers one bounce from Fox's diffuse light x albedo, depth and the
//      G-buffer normal captured at this frame's sun pass;
//   2) ssilvb_blur_cs: edge-aware 5x5 blur;
//   3) our combine copy (GI variant) upsamples it and adds it to diffuse light before x albedo.
// g_giLive: 0 = off, 1 = on, 2 = on + indirect-only view (SMAA's last pass).
static const uint64_t kGiSunEsPsHash = 0x94ebfbaef8847e35ull;
static const uint64_t kGiSunPsHash = 0x88bb7688e2536007ull;
static ID3D11PixelShader* g_giSunPs[2] = { NULL, NULL };
static ID3D11ComputeShader* g_giCs = NULL;
static ID3D11ComputeShader* g_giCsNormals = NULL;   // diagnostic variant (live 3)
static ID3D11ComputeShader* g_giBlurCs = NULL;
static SRWLOCK g_giLock = SRWLOCK_INIT;
static ID3D11ShaderResourceView* g_giNormalSrv = NULL;   // Fox G-buffer normal, from this frame's sun draw
// Also kept at the sun draw, for caustics in the combine (water_caustics.hlsli): Fox's shadow map (t3), its
// comparison sampler (s15) and a copy of the sun's cPSLight (b3: direction, colour, shadow fade). cPSLight is
// reused by later lights, so it is copied while the sun's values are bound.
static ID3D11ShaderResourceView* g_sunShadowSrv = NULL;
static ID3D11SamplerState* g_sunShadowSmp = NULL;
static ID3D11Buffer* g_sunLightCopy = NULL;
static int g_sunLightCopied = 0;
static ID3D11ShaderResourceView* water_wet_srv(void);   // wet line on walls (mgsvcs_water.h)
static int water_caustics_prepare(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb, ID3D11ShaderResourceView** surf,
    ID3D11ShaderResourceView** fftSlope, ID3D11Buffer** waterCb, ID3D11Buffer** seaCb);   // mgsvcs_water.h
static void water_caustics_bind_extra(ID3D11DeviceContext* ctx);     // mgsvcs_water.h: b9, t24, t25 for the caustics
static void water_caustics_unbind_extra(ID3D11DeviceContext* ctx);
static ID3D11Texture2D* g_giTex[2] = { NULL, NULL };     // 0 = raw, 1 = blurred (half res RGBA16F)
static ID3D11UnorderedAccessView* g_giUav[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_giSrv[2] = { NULL, NULL };
static ID3D11Buffer* g_giCb = NULL;
static ID3D11Buffer* g_giParamsCb = NULL;   // b12: live settings (CS + combine PS)
static ID3D11ComputeShader* g_shaftCs = NULL;                // sun_shafts_cs.hlsl (ADR-0034)
static ID3D11Texture2D* g_shaftTex = NULL;                   // half res RGBA16F: scattered sunlight, a = mean visibility
static ID3D11UnorderedAccessView* g_shaftUav = NULL;
static ID3D11ShaderResourceView* g_shaftSrv = NULL;
static int g_shaftRanLogged = 0;
static ID3D11ComputeShader* g_vxDebugCs = NULL;    // voxel_debug_cs.hlsl
static ID3D11ComputeShader* g_vxCarveCs = NULL;    // voxel_carve_cs.hlsl
static ID3D11ComputeShader* g_vgInjectCs = NULL;   // voxel_rad_inject_cs.hlsl
static ID3D11ComputeShader* g_vgGatherCs = NULL;   // voxel_gi_cs.hlsl
static ID3D11ComputeShader* g_vgBlurCs = NULL;     // voxel_gi_blur_cs.hlsl
static ID3D11ComputeShader* g_vlCs = NULL;         // voxel_light_cs.hlsl
static ID3D11ComputeShader* g_vrfCs = NULL;        // voxel_refl_cs.hlsl
static ID3D11ComputeShader* g_vlampCs = NULL;      // voxel_lamps_cs.hlsl
static ID3D11ComputeShader* g_vbCs = NULL;         // voxel_bounce_cs.hlsl
static ID3D11ComputeShader* g_rcInjectCs = NULL;   // radiance_cache_cs.hlsl
static ID3D11ComputeShader* g_rcDebugCs = NULL;
static ID3D11ComputeShader* g_svBuildCs = NULL;    // sky_vis_cs.hlsl
static ID3D11ComputeShader* g_svApplyCs = NULL;
static const UINT kShaftPsSlot = 22;                         // unused by Fox's combine and by our caustics (t17..t21)
static UINT g_giW = 0;
static UINT g_giH = 0;
static int g_giRanLogged = 0;
static int g_giOffCleared = 0;       // GI targets hold zeros while GI is off
static const UINT kGiPsSlot = 14;   // unused by Fox's combine (t8..t13, VERIFIED bindings)

static void gi_release(IUnknown** p)
{
    if (*p != NULL)
    {
        (*p)->Release();
        *p = NULL;
    }
}

static void gi_on_sun_created(ID3D11PixelShader* ps, uint64_t hash)
{
    int slot = hash == kGiSunEsPsHash ? 0 : 1;
    if (!combine_ext_armed() || ps == NULL || g_giSunPs[slot] != NULL)
    {
        return;
    }
    g_giSunPs[slot] = ps;
    g_giSunPs[slot]->AddRef();
}

static ID3D11ComputeShader* gi_compile_cs(ID3D11Device* device, const char* file, const D3D_SHADER_MACRO* macros)
{
    char path[160];
    char* src;
    ID3DBlob* blob = NULL;
    ID3DBlob* err = NULL;
    ID3D11ComputeShader* cs = NULL;
    sprintf_s(path, sizeof(path), "mgsvcs_shaders\\%s", file);
    src = read_whole_file(path);
    if (src == NULL)
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: gi missing %s", path);
        log_core(line);
        return NULL;
    }
    if (FAILED(sc_D3DCompile(src, strlen(src), path, macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)))
    {
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: gi compile failed: %s", file);
        log_core(line);
        if (err != NULL)
        {
            log_core((const char*)err->GetBufferPointer());
        }
    }
    else
    {
        g_inCreateMagenta = 1;
        if (FAILED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &cs)))
        {
            cs = NULL;
        }
        g_inCreateMagenta = 0;
    }
    free(src);
    if (blob != NULL)
    {
        blob->Release();
    }
    if (err != NULL)
    {
        err->Release();
    }
    return cs;
}

// Compiles the two compute shaders once (called when our combine copy is compiled).
static void gi_prepare(ID3D11Device* device)
{
    D3D_SHADER_MACRO macros[2];
    static int prepared = 0;
    if (!combine_ext_armed() || device == NULL || prepared)
    {
        return;
    }
    prepared = 1;
    // All tuning values arrive every frame in constant buffer b12, so nothing here needs a restart.
    macros[0].Name = NULL;
    macros[0].Definition = NULL;
    macros[1].Name = NULL;
    macros[1].Definition = NULL;
    if (gi_armed())
    {
        g_giCs = gi_compile_cs(device, "ssilvb_cs.hlsl", macros);
        // Normal-check variant for the F3 diagnostic view (live 3).
        macros[0].Name = "MGSVCS_GI_DEBUG_NORMALS";
        macros[0].Definition = "1";
        g_giCsNormals = gi_compile_cs(device, "ssilvb_cs.hlsl", macros);
        macros[0].Name = NULL;
        macros[0].Definition = NULL;
        g_giBlurCs = gi_compile_cs(device, "ssilvb_blur_cs.hlsl", macros);
        if (g_giCs == NULL || g_giBlurCs == NULL)
        {
            g_giFailed = 1;
            log_core("mgsvcs_core: gi disabled (shader build failed)");
        }
        else
        {
            log_core("mgsvcs_core: gi compiled (SSILVB + blur)");
        }
    }
    if (g_rcEnable && gi_armed())
    {
        g_rcInjectCs = gi_compile_cs(device, "radiance_cache_cs.hlsl", macros);
        macros[0].Name = "RC_DEBUG";
        macros[0].Definition = "1";
        g_rcDebugCs = gi_compile_cs(device, "radiance_cache_cs.hlsl", macros);
        macros[0].Name = NULL;
        macros[0].Definition = NULL;
        if (g_svEnable)
        {
            macros[0].Name = "SV_BUILD";
            macros[0].Definition = "1";
            g_svBuildCs = gi_compile_cs(device, "sky_vis_cs.hlsl", macros);
            macros[0].Name = "SV_APPLY";
            g_svApplyCs = gi_compile_cs(device, "sky_vis_cs.hlsl", macros);
            macros[0].Name = NULL;
            macros[0].Definition = NULL;
            if (g_svBuildCs == NULL || g_svApplyCs == NULL)
            {
                g_svFailed = 1;
                log_core("mgsvcs_core: sky shadowing disabled (shader build failed)");
            }
            else
            {
                log_core("mgsvcs_core: sky shadowing compiled");
            }
        }
        if (g_rcInjectCs == NULL || g_rcDebugCs == NULL)
        {
            g_rcFailed = 1;
            log_core("mgsvcs_core: radiance cache disabled (shader build failed)");
        }
        else
        {
            log_core("mgsvcs_core: radiance cache compiled");
        }
    }
    if (g_vxEnable && gi_armed())
    {
        g_vxDebugCs = gi_compile_cs(device, "voxel_debug_cs.hlsl", macros);
        g_vxCarveCs = gi_compile_cs(device, "voxel_carve_cs.hlsl", macros);
        g_vgInjectCs = gi_compile_cs(device, "voxel_rad_inject_cs.hlsl", macros);
        g_vgGatherCs = gi_compile_cs(device, "voxel_gi_cs.hlsl", macros);
        g_vgBlurCs = gi_compile_cs(device, "voxel_gi_blur_cs.hlsl", macros);
        g_vlCs = gi_compile_cs(device, "voxel_light_cs.hlsl", macros);
        g_vrfCs = gi_compile_cs(device, "voxel_refl_cs.hlsl", macros);
        g_vlampCs = gi_compile_cs(device, "voxel_lamps_cs.hlsl", macros);
        g_vbCs = gi_compile_cs(device, "voxel_bounce_cs.hlsl", macros);
        if (g_vlampCs == NULL || g_vbCs == NULL)
        {
            log_core("mgsvcs_core: lamp memory / multi-bounce disabled (shader build failed)");
        }
        if (g_vrfCs == NULL)
        {
            log_core("mgsvcs_core: voxel reflections disabled (shader build failed)");
        }
        if (g_vgInjectCs == NULL || g_vgGatherCs == NULL || g_vgBlurCs == NULL || g_vlCs == NULL)
        {
            g_vgGatherCs = NULL;
            log_core("mgsvcs_core: RTGI disabled (shader build failed)");
        }
        if (g_vxDebugCs == NULL)
        {
            g_vxFailed = 1;
            log_core("mgsvcs_core: voxel probe disabled (debug shader build failed)");
        }
    }
    if (g_shaftEnable)
    {
        g_shaftCs = gi_compile_cs(device, "sun_shafts_cs.hlsl", macros);
        if (g_shaftCs == NULL)
        {
            g_shaftFailed = 1;
            log_core("mgsvcs_core: light shafts disabled (shader build failed)");
        }
        else
        {
            log_core("mgsvcs_core: light shafts compiled");
        }
    }
}

// Sun draw: remember this frame's G-buffer normal view (sun PS t0 g_NormalTexture, VERIFIED).
static void gi_note_sun_draw(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* n = NULL;
    if (!combine_ext_armed() || t_lastPsCtx != ctx || t_lastPs == NULL || (t_lastPs != g_giSunPs[0] && t_lastPs != g_giSunPs[1]))
    {
        return;
    }
    ctx->PSGetShaderResources(0, 1, &n);
    ID3D11ShaderResourceView* sh = NULL;
    ID3D11SamplerState* smp = NULL;
    ID3D11Buffer* light = NULL;
    ctx->PSGetShaderResources(3, 1, &sh);
    ctx->PSGetSamplers(15, 1, &smp);
    ID3D11ShaderResourceView* mats[4] = { NULL, NULL, NULL, NULL };
    ctx->PSGetShaderResources(1, 1, &mats[0]);
    ctx->PSGetShaderResources(9, 1, &mats[1]);
    ctx->PSGetShaderResources(10, 1, &mats[2]);
    ctx->PSGetShaderResources(15, 1, &mats[3]);
    ctx->PSGetConstantBuffers(3, 1, &light);
    AcquireSRWLockExclusive(&g_giLock);
    gi_release((IUnknown**)&g_giNormalSrv);
    g_giNormalSrv = n;   // keeps the reference from PSGetShaderResources
    gi_release((IUnknown**)&g_sunShadowSrv);
    g_sunShadowSrv = sh;
    gi_release((IUnknown**)&g_sunShadowSmp);
    g_sunShadowSmp = smp;
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&g_sunMatSrv[i]);
        g_sunMatSrv[i] = mats[i];   // keeps the reference from PSGetShaderResources
    }
    if (light != NULL)
    {
        D3D11_BUFFER_DESC ld = {};
        light->GetDesc(&ld);
        if (g_sunLightCopy == NULL)
        {
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                D3D11_BUFFER_DESC cd = {};
                cd.ByteWidth = ld.ByteWidth;
                cd.Usage = D3D11_USAGE_DEFAULT;
                cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                dev->CreateBuffer(&cd, NULL, &g_sunLightCopy);
                dev->Release();
            }
        }
        if (g_sunLightCopy != NULL)
        {
            D3D11_BUFFER_DESC cd = {};
            g_sunLightCopy->GetDesc(&cd);
            if (cd.ByteWidth == ld.ByteWidth)
            {
                ctx->CopyResource(g_sunLightCopy, light);
                g_sunLightCopied = 1;
            }
        }
        light->Release();
    }
    ReleaseSRWLockExclusive(&g_giLock);
}

static void gi_release_targets(void)
{
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&g_giSrv[i]);
        gi_release((IUnknown**)&g_giUav[i]);
        gi_release((IUnknown**)&g_giTex[i]);
    }
    gi_release((IUnknown**)&g_giCb);
    gi_release((IUnknown**)&g_shaftSrv);
    gi_release((IUnknown**)&g_shaftUav);
    gi_release((IUnknown**)&g_shaftTex);
    g_giW = 0;
    g_giH = 0;
}

// Half-res targets + sizes. Caller holds g_giLock.
static int gi_ensure_locked(ID3D11Device* dev, UINT fullW, UINT fullH)
{
    UINT w = (fullW + 1) / 2;
    UINT h = (fullH + 1) / 2;
    int ok = 1;
    if (g_giParamsCb == NULL)
    {
        D3D11_BUFFER_DESC pb = {};
        pb.ByteWidth = 160;   // 10 rows (row 9: probe GI, ADR-0064)
        pb.Usage = D3D11_USAGE_DEFAULT;
        pb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(dev->CreateBuffer(&pb, NULL, &g_giParamsCb)))
        {
            g_giParamsCb = NULL;
            g_giFailed = 1;
            log_core("mgsvcs_core: gi settings buffer creation failed");
            return 0;
        }
    }
    if (g_giW == w && g_giH == h && g_giCb != NULL)
    {
        return 1;
    }
    gi_release_targets();
    for (int i = 0; i < 2 && ok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_giTex[i])) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_giTex[i], NULL, &g_giUav[i])) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_giTex[i], NULL, &g_giSrv[i]));
    }
    if (ok && g_shaftCs != NULL)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (!(SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_shaftTex)) &&
                SUCCEEDED(dev->CreateUnorderedAccessView(g_shaftTex, NULL, &g_shaftUav)) &&
                SUCCEEDED(dev->CreateShaderResourceView(g_shaftTex, NULL, &g_shaftSrv))))
        {
            gi_release((IUnknown**)&g_shaftSrv);
            gi_release((IUnknown**)&g_shaftUav);
            gi_release((IUnknown**)&g_shaftTex);
            g_shaftFailed = 1;
            log_core("mgsvcs_core: light shafts target creation failed");
        }
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float v[4] = { (float)w, (float)h, (float)fullW, (float)fullH };
        cb.ByteWidth = sizeof(v);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_giCb));
    }
    if (ok)
    {
        char line[96];
        g_giW = w;
        g_giH = h;
        g_giNeedClear = 1;
        sprintf_s(line, sizeof(line), "mgsvcs_core: gi targets %ux%u (full %ux%u)", w, h, fullW, fullH);
        log_core(line);
    }
    else
    {
        gi_release_targets();
        g_giFailed = 1;
        log_core("mgsvcs_core: gi target creation failed");
    }
    return ok;
}

// Runs the two compute passes on this context. Saves/restores every CS binding it touches.
static void gi_run_cs(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb2 = NULL;
    ID3D11Buffer* oldCb12 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* nullSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* gather[5];
    ID3D11ShaderResourceView* blur[2];
    ID3D11UnorderedAccessView* nullUav = NULL;
    UINT gx = (g_giW + 7) / 8;
    UINT gy = (g_giH + 7) / 8;

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb2);
    ctx->CSGetConstantBuffers(12, 1, &oldCb12);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 5, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);

    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_giParamsCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);

    // 1) gather (half res)
    ctx->CSSetShader(g_giLive == 4 && g_giCsNormals != NULL ? g_giCsNormals : g_giCs, NULL, 0);
    gather[0] = in4[0];
    gather[1] = in4[1];
    gather[2] = in4[2];
    gather[3] = in4[3];
    gather[4] = g_giSrv[1];   // last frame's blurred bounce (multi-bounce feedback)
    ctx->CSSetShaderResources(0, 5, gather);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[0], NULL);
    ctx->Dispatch(gx, gy, 1);

    // 2) edge-aware blur
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    ctx->CSSetShader(g_giBlurCs, NULL, 0);
    blur[0] = g_giSrv[0];
    blur[1] = in4[0];         // depth (edge weights)
    ctx->CSSetShaderResources(0, 2, blur);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[1], NULL);
    ctx->Dispatch(gx, gy, 1);

    // Unbind ours (the blurred result is read by the combine PS next), then restore.
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb2);
    ctx->CSSetConstantBuffers(12, 1, &oldCb12);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 5, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);

    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb2);
    gi_release((IUnknown**)&oldCb12);
    gi_release((IUnknown**)&oldCb13);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav);
}

// ---------------------------------------------------------------------------
// World radiance cache, milestone 1 (ADR-0036), per-frame: a camera-centred, world-anchored 3D grid (3 levels) filled
// every frame from the lit screen (radiance_cache_cs.hlsl). The debug pass paints what the cache holds at each
// visible surface (1 m grid lines) into the GI target so the F3 "bounce only" view shows whether it is right.
static const UINT kRcVoxels = 64 * 32 * 64 * 3;   // 3 levels x 64 x 32 x 64, 16 bytes each
static ID3D11Buffer* g_rcBuf = NULL;
static ID3D11UnorderedAccessView* g_rcUav = NULL;
static ID3D11ShaderResourceView* g_rcSrv = NULL;
static int g_rcRanLogged = 0;

static int rc_ensure(ID3D11Device* dev)
{
    D3D11_BUFFER_DESC bd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    if (g_rcBuf != NULL)
    {
        return 1;
    }
    bd.ByteWidth = kRcVoxels * 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kRcVoxels * 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.NumElements = kRcVoxels * 4;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    if (FAILED(dev->CreateBuffer(&bd, NULL, &g_rcBuf)) || FAILED(dev->CreateUnorderedAccessView(g_rcBuf, &ud, &g_rcUav)) ||
        FAILED(dev->CreateShaderResourceView(g_rcBuf, &sd, &g_rcSrv)))
    {
        gi_release((IUnknown**)&g_rcSrv);
        gi_release((IUnknown**)&g_rcUav);
        gi_release((IUnknown**)&g_rcBuf);
        g_rcFailed = 1;
        log_core("mgsvcs_core: radiance cache disabled (buffer creation failed)");
        return 0;
    }
    return 1;
}

// in4 = depth, normal, diffuse light, albedo (as for the GI gather). Saves/restores what it touches.
static void rc_run_cs(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb, int debug)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb2 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* nullSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* srv[5];
    ID3D11UnorderedAccessView* nullUav = NULL;
    const UINT zero4[4] = { 0, 0, 0, 0 };
    UINT gx;
    UINT gy;

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb2);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 5, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    srv[0] = in4[0];
    srv[1] = NULL;
    srv[2] = in4[2];
    srv[3] = in4[3];
    srv[4] = debug ? g_rcSrv : NULL;
    ctx->CSSetShaderResources(0, 5, srv);
    if (!debug)
    {
        gx = ((g_giW * 2 + 3) / 4 + 7) / 8;
        gy = ((g_giH * 2 + 3) / 4 + 7) / 8;
        ctx->ClearUnorderedAccessViewUint(g_rcUav, zero4);
        ctx->CSSetShader(g_rcInjectCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_rcUav, NULL);
    }
    else
    {
        gx = (g_giW + 7) / 8;
        gy = (g_giH + 7) / 8;
        ctx->CSSetShader(g_rcDebugCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[1], NULL);
    }
    ctx->Dispatch(gx, gy, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb2);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 5, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb2);
    gi_release((IUnknown**)&oldCb13);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav);
}

// Sky visibility (ADR-0036 M2): build (per voxel, 16 upward rays through the cache) + apply (per half-res pixel: raises
// the occluded fraction in the GI target). Reads this frame's cache only: no history.
static ID3D11Texture3D* g_svTex = NULL;
static ID3D11UnorderedAccessView* g_svUav = NULL;
static ID3D11ShaderResourceView* g_svSrv = NULL;
static ID3D11SamplerState* g_svSmp = NULL;
static int g_svRanLogged = 0;

static int sv_ensure(ID3D11Device* dev)
{
    D3D11_TEXTURE3D_DESC td = {};
    D3D11_SAMPLER_DESC sd = {};
    if (g_svTex != NULL)
    {
        return 1;
    }
    td.Width = 64;
    td.Height = 32;
    td.Depth = 128;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R16_FLOAT;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev->CreateTexture3D(&td, NULL, &g_svTex)) || FAILED(dev->CreateUnorderedAccessView(g_svTex, NULL, &g_svUav)) ||
        FAILED(dev->CreateShaderResourceView(g_svTex, NULL, &g_svSrv)) || FAILED(dev->CreateSamplerState(&sd, &g_svSmp)))
    {
        gi_release((IUnknown**)&g_svSmp);
        gi_release((IUnknown**)&g_svSrv);
        gi_release((IUnknown**)&g_svUav);
        gi_release((IUnknown**)&g_svTex);
        g_svFailed = 1;
        log_core("mgsvcs_core: sky shadowing disabled (volume creation failed)");
        return 0;
    }
    return 1;
}

static void sv_run_cs(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb2 = NULL;
    ID3D11Buffer* oldCb12 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* nullSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* srv[5];
    ID3D11UnorderedAccessView* nullUav = NULL;

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb2);
    ctx->CSGetConstantBuffers(12, 1, &oldCb12);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 5, oldSrv);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_giParamsCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);

    // 1) build: 64 x 32 x (64 x 2 levels) voxels
    srv[0] = NULL;
    srv[1] = NULL;
    srv[2] = NULL;
    srv[3] = NULL;
    srv[4] = g_rcSrv;
    ctx->CSSetShaderResources(0, 5, srv);
    ctx->CSSetShader(g_svBuildCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_svUav, NULL);
    ctx->Dispatch(64 / 4, 32 / 4, 128 / 4);

    // 2) apply: depth, normal, blurred GI, visibility -> raw GI target
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    srv[0] = in4[0];
    srv[1] = in4[1];
    srv[2] = g_giSrv[1];
    srv[3] = g_svSrv;
    srv[4] = NULL;
    ctx->CSSetShaderResources(0, 5, srv);
    ctx->CSSetSamplers(0, 1, &g_svSmp);
    ctx->CSSetShader(g_svApplyCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[0], NULL);
    ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);

    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb2);
    ctx->CSSetConstantBuffers(12, 1, &oldCb12);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 5, oldSrv);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb2);
    gi_release((IUnknown**)&oldCb12);
    gi_release((IUnknown**)&oldCb13);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldUav);
}

// ---------------------------------------------------------------------------
// Voxel world probe (ADR-0038 feasibility): occupancy buffer + its debug view. The static G-buffer draws are re-issued into it
// by vx_after_draw (further down); this part owns the buffer and paints/clears it at the lighting combine.
static const UINT kVxVoxels = 128 * 64 * 128 * 6 / 32;   // occupancy words: 6 levels, one bit per voxel
static ID3D11Buffer* g_vxBuf = NULL;
static ID3D11UnorderedAccessView* g_vxUav = NULL;
static ID3D11ShaderResourceView* g_vxSrv = NULL;
static ID3D11Buffer* g_vxDynBuf = NULL;            // dynamic layer: skinned meshes, cleared every frame
static ID3D11UnorderedAccessView* g_vxDynUav = NULL;
static ID3D11ShaderResourceView* g_vxDynSrv = NULL;
static ID3D11Buffer* g_vxPrevOrgCb = NULL;         // carve: last frame's origin cells per level
static int g_vxPrevOrg[6][3];
static int g_vxPrevOrgValid = 0;
static int g_vxCarve = 1;   // 1 = persistent static layer kept honest by carving; 0 = rebuilt every frame (old behaviour)
static volatile LONG g_vxDraws = 0;     // static draws re-issued since start
static volatile LONG g_vxMissNoUpload = 0;   // no CPU copy of the scene constants found for the bound buffer
static volatile LONG g_vxInstanced = 0;      // instanced static draws voxelized
static volatile LONG g_vxTess = 0;     // tessellated draws voxelized by the 3-axis path
static volatile LONG g_vxNoGs = 0;     // draws skipped: no matching GS
static volatile LONG g_vxDynDraws = 0; // draws voxelized into the per-frame layer (bone shaders: characters, Mother Base)
static volatile LONG g_vxMiss = 0;      // static draws skipped (no CPU copy of the scene upload / no free slot)
static int g_vxRanLogged = 0;

static int vx_ensure(ID3D11Device* dev)
{
    D3D11_BUFFER_DESC bd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    if (g_vxBuf != NULL)
    {
        return 1;
    }
    bd.ByteWidth = kVxVoxels * 4;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kVxVoxels;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.NumElements = kVxVoxels;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    D3D11_BUFFER_DESC pc = {};
    pc.ByteWidth = 6 * 16;
    pc.Usage = D3D11_USAGE_DEFAULT;
    pc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    // a failure here (seen once, 2026-10-13: 1.5 MB buffers, so not memory) used to switch the voxel world - and with it the voxel
    // band and the hardware ray tracing - off for the whole session; now the reason is logged and it retries every 2 s (10 times)
    static int tries = 0;
    static DWORD lastTry = 0;
    if (tries > 0 && GetTickCount() - lastTry < 2000)
    {
        return 0;
    }
    lastTry = GetTickCount();
    HRESULT hr = dev->CreateBuffer(&bd, NULL, &g_vxBuf);
    hr = SUCCEEDED(hr) ? dev->CreateUnorderedAccessView(g_vxBuf, &ud, &g_vxUav) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateShaderResourceView(g_vxBuf, &sd, &g_vxSrv) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateBuffer(&bd, NULL, &g_vxDynBuf) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateUnorderedAccessView(g_vxDynBuf, &ud, &g_vxDynUav) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateShaderResourceView(g_vxDynBuf, &sd, &g_vxDynSrv) : hr;
    hr = SUCCEEDED(hr) ? dev->CreateBuffer(&pc, NULL, &g_vxPrevOrgCb) : hr;
    if (FAILED(hr))
    {
        gi_release((IUnknown**)&g_vxSrv);
        gi_release((IUnknown**)&g_vxUav);
        gi_release((IUnknown**)&g_vxBuf);
        gi_release((IUnknown**)&g_vxDynSrv);
        gi_release((IUnknown**)&g_vxDynUav);
        gi_release((IUnknown**)&g_vxDynBuf);
        gi_release((IUnknown**)&g_vxPrevOrgCb);
        ++tries;
        char line[200];
        sprintf_s(line, sizeof(line), "mgsvcs_core: voxel probe buffer creation failed (hr %08lx, device removed reason %08lx), try %d of 10",
            (unsigned long)hr, (unsigned long)dev->GetDeviceRemovedReason(), tries);
        log_core(line);
        if (tries >= 10)
        {
            g_vxFailed = 1;
            log_core("mgsvcs_core: voxel probe disabled (buffer creation failed 10 times)");
        }
        return 0;
    }
    if (tries > 0)
    {
        log_core("mgsvcs_core: voxel probe buffers created on a retry");
    }
    return 1;
}

// ADR-0068 V2 (2026-10-26, off by default): voxel GI v2 (mgsvcs_vgi2.h); the 6 cm bricks (mgsvcs_probes.h) come on with it
static int g_vg2Enable = 0;   // [vgi2] enable (menu-saved; Light > Global Illumination: VOXEL 2)
#include "mgsvcs_probes.h"   // ADR-0064 P4-1 (2026-10-25, NOW TESTING, off): probe GI's voxel bricks, whole-frame GPU timer

// ADR-0064 P4-1: the brick variants of the carve and debug passes, built the first time the bricks are on (nothing compiles while off)
static void pg_shaders(ID3D11Device* dev)
{
    if (g_pgShadersTried || dev == NULL)
    {
        return;
    }
    g_pgShadersTried = 1;
    D3D_SHADER_MACRO mc[2] = { { "VXCARVE_BRICK", "1" }, { NULL, NULL } };
    D3D_SHADER_MACRO md[2] = { { "VXDBG_BRICK", "1" }, { NULL, NULL } };
    g_pgCarveCs = gi_compile_cs(dev, "voxel_carve_cs.hlsl", mc);
    g_pgDebugCs = gi_compile_cs(dev, "voxel_debug_cs.hlsl", md);
    if (g_pgCarveCs == NULL)
    {
        g_pgBrickFailed = 1;
        log_core("mgsvcs_core: probe GI bricks off (the carve variant did not build)");
    }
}

// Persistent static layer upkeep at the combine (voxel_carve_cs.hlsl): clear voxels the camera sees through and slots re-used since
// the window moved. Needs last frame's origin cells (tracked here from the combine's own scene constants: eye = row 20).
static void vx_carve(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11Buffer* sceneCb)
{
    static const float cells[6] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };
    static const int dims[3] = { 128, 64, 128 };
    float r[120];
    int cur[6][3];
    if (g_vxCarveCs == NULL || g_vxPrevOrgCb == NULL || depth == NULL || sceneCb == NULL ||
        (!load_scene_upload(ctx, sceneCb, r) && !load_scene_upload_any(sceneCb, r)))
    {
        return;
    }
    for (int l = 0; l < 6; ++l)
    {
        for (int k = 0; k < 3; ++k)
        {
            cur[l][k] = (int)floorf(r[80 + k] / cells[l]) - dims[k] / 2;   // = VgOriginCell: floor(eye / cell) - size / 2
        }
    }
    if (!g_vxPrevOrgValid)
    {
        memcpy(g_vxPrevOrg, cur, sizeof(cur));
        g_vxPrevOrgValid = 1;
    }
    {
        int data[6][4];
        for (int l = 0; l < 6; ++l)
        {
            data[l][0] = g_vxPrevOrg[l][0];
            data[l][1] = g_vxPrevOrg[l][1];
            data[l][2] = g_vxPrevOrg[l][2];
            data[l][3] = 0;
        }
        ctx->UpdateSubresource(g_vxPrevOrgCb, 0, NULL, data, 0, 0);
    }
    memcpy(g_vxPrevOrg, cur, sizeof(cur));
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };
    ID3D11ShaderResourceView* oldSrv = NULL;
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* nullSrv = NULL;
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 1, &oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_vxPrevOrgCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    ctx->CSSetShaderResources(0, 1, &depth);
    ID3D11Device* pgDev = NULL;
    ctx->GetDevice(&pgDev);
    if (pg_bricks_on() && pgDev != NULL)
    {
        pg_shaders(pgDev);
    }
    const int pgCarve = pg_bricks_on() && g_pgCarveCs != NULL && pg_ensure(pgDev);
    gi_release((IUnknown**)&pgDev);
    ID3D11UnorderedAccessView* carveUav[2] = { g_vxUav, pgCarve ? g_pgBrickUav : NULL };
    ID3D11UnorderedAccessView* nullUav2[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav1 = NULL;
    ctx->CSGetUnorderedAccessViews(1, 1, &oldUav1);
    ctx->CSSetShader(pgCarve ? g_pgCarveCs : g_vxCarveCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, pgCarve ? 2 : 1, carveUav, NULL);
    ctx->Dispatch((kVxVoxels + 63) / 64, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, pgCarve ? 2 : 1, nullUav2, NULL);
    if (pgCarve)
    {
        ctx->CSSetUnorderedAccessViews(1, 1, &oldUav1, NULL);
    }
    gi_release((IUnknown**)&oldUav1);
    ctx->CSSetShaderResources(0, 1, &nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSSetShaderResources(0, 1, &oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    gi_release((IUnknown**)&oldSrv);
    gi_release((IUnknown**)&oldUav);
}

// Voxel reflections behind the water SSR (voxel_water.hlsli): this frame's density (t40) and lit grid (t41), linear sampler (s14),
// bound right before our ocean / river surface draws. NULL when the voxel lighting did not run, so the water keeps its own fallback.
static void vxw_bind(ID3D11DeviceContext* ctx)
{
    DWORD now = GetTickCount();
    int live = g_vxLive && g_vxGiLive && g_vxReflLive && g_vxWaterRefl && g_densSrv != NULL && g_vxLitFinalSrv != NULL &&
        g_aoSmp != NULL && now - g_densTick < 500 && now - g_vxLitTick < 500;
    ID3D11ShaderResourceView* srv[2] = { live ? g_densSrv : NULL, live ? g_vxLitFinalSrv : NULL };
    ID3D11SamplerState* smp = live ? g_aoSmp : NULL;
    ctx->PSSetShaderResources(40, 2, srv);
    if (smp != NULL)
    {
        ctx->PSSetSamplers(14, 1, &smp);
    }
}

// Debug view: paints "is the visible surface inside an occupied voxel" into the blurred GI target.
static void vx_debug_cs(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb2 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* nullSrv[5] = { NULL, NULL, NULL, NULL, NULL };
    ID3D11ShaderResourceView* srv[5];
    ID3D11UnorderedAccessView* nullUav = NULL;

    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb2);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 5, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    srv[0] = in4[0];
    srv[1] = NULL;
    srv[2] = NULL;
    srv[3] = g_vxDynSrv;
    srv[4] = g_vxSrv;
    ctx->CSSetShaderResources(0, 5, srv);
    const int pgDbg = g_pgBrickView && pg_bricks_on() && g_pgDebugCs != NULL && g_pgBrickSrv != NULL;
    ID3D11ShaderResourceView* oldSrv5 = NULL;
    if (pgDbg)
    {
        ctx->CSGetShaderResources(5, 1, &oldSrv5);
        ctx->CSSetShaderResources(5, 1, &g_pgBrickSrv);
    }
    ctx->CSSetShader(pgDbg ? g_pgDebugCs : g_vxDebugCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[1], NULL);
    ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 5, nullSrv);
    if (pgDbg)
    {
        ctx->CSSetShaderResources(5, 1, &oldSrv5);
        gi_release((IUnknown**)&oldSrv5);
    }
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb2);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 5, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb2);
    gi_release((IUnknown**)&oldCb13);
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav);
}

#include "mgsvcs_ssgi2.h"   // ADR-0066 S1 (2026-10-25, NOW TESTING, off): screen-space GI v2 (vg_run skips its bounce while it runs)

// ---------------------------------------------------------------------------
// RTGI, first version (ADR-0039 step 5): at the lighting combine, this frame's lit screen is injected into a coarse radiance grid
// (voxel_rad_inject_cs.hlsl), bounce rays per half-res pixel are traced through the voxel density volume (voxel_gi_cs.hlsl), then
// blurred edge-aware and added to the GI target (voxel_gi_blur_cs.hlsl). Per frame, no history.
static const UINT kVgCells = 6 * 64 * 32 * 64;          // radiance grid: 6 levels x 64x32x64
static const UINT kVgRadBytes = kVgCells * 40;            // per-frame accumulation (voxel_rad.hlsli VR_ACC_STRIDE)
static ID3D11Buffer* g_vsBuf = NULL;                       // persistent surface grid, 32 bytes per slot (surface + ambient)
static ID3D11UnorderedAccessView* g_vsUav = NULL;
static ID3D11Buffer* g_vlBuf = NULL;                       // lit grid, 8 bytes per cell
static ID3D11UnorderedAccessView* g_vlUav = NULL;
static ID3D11ShaderResourceView* g_vlSrv = NULL;
static ID3D11Buffer* g_vlParamCb = NULL;
static int g_vsNeedClear = 0;
static ID3D11ShaderResourceView* g_vsSrv = NULL;          // surface grid, read by the multi-bounce pass
static ID3D11Buffer* g_ltBuf = NULL;                       // lamp memory: 128 x 96 bytes, world space
static ID3D11UnorderedAccessView* g_ltUav = NULL;
static ID3D11ShaderResourceView* g_ltSrv = NULL;
static ID3D11Buffer* g_vl2Buf = NULL;                      // lit grid after the second bounce (gather + reflections read it)
static ID3D11UnorderedAccessView* g_vl2Uav = NULL;
static ID3D11ShaderResourceView* g_vl2Srv = NULL;
static ID3D11Buffer* g_lmParamCb = NULL;
static ID3D11Buffer* g_vbParamCb = NULL;
static DWORD g_vxStartTick = 0;
static ID3D11Buffer* g_vrBuf = NULL;
static ID3D11UnorderedAccessView* g_vrUav = NULL;
static ID3D11ShaderResourceView* g_vrSrv = NULL;
static ID3D11Texture2D* g_vgTex = NULL;
static ID3D11UnorderedAccessView* g_vgUav = NULL;
static ID3D11ShaderResourceView* g_vgSrv = NULL;
static UINT g_vgW = 0;
static UINT g_vgH = 0;
static ID3D11Buffer* g_vgParamCb = NULL;
static int g_vgRanLogged = 0;
static ID3D11Texture2D* g_vrfTex = NULL;           // half res RGBA16F: reflection change to the specular light
static ID3D11UnorderedAccessView* g_vrfUav = NULL;
static ID3D11ShaderResourceView* g_vrfSrv = NULL;
static ID3D11Buffer* g_vrfParamCb = NULL;

static int vg_ensure(ID3D11Device* dev)
{
    if (g_vrBuf == NULL)
    {
        D3D11_BUFFER_DESC bd = {};
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        D3D11_BUFFER_DESC cb = {};
        bd.ByteWidth = kVgRadBytes;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = kVgRadBytes / 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.NumElements = kVgRadBytes / 4;
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        cb.ByteWidth = 16;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        int okb = SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_vrBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_vrBuf, &ud, &g_vrUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_vrBuf, &sd, &g_vrSrv)) && SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_vgParamCb));
        cb.ByteWidth = 48;   // voxel_light_cs b12: g_lp, g_pt, g_pt2
        okb = okb && SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_vlParamCb));
        cb.ByteWidth = 16;
        // persistent surface grid (zeroed once: valid flag 0), lit grid, lamp list
        bd.ByteWidth = kVgCells * 32;   // surface + remembered ambient
        ud.Buffer.NumElements = kVgCells * 8;
        sd.BufferEx.NumElements = kVgCells * 8;
        okb = okb && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_vsBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_vsBuf, &ud, &g_vsUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_vsBuf, &sd, &g_vsSrv));
        bd.ByteWidth = kVgCells * 8;
        ud.Buffer.NumElements = kVgCells * 2;
        sd.BufferEx.NumElements = kVgCells * 2;
        okb = okb && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_vlBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_vlBuf, &ud, &g_vlUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_vlBuf, &sd, &g_vlSrv));
        okb = okb && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_vl2Buf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_vl2Buf, &ud, &g_vl2Uav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_vl2Buf, &sd, &g_vl2Srv));
        bd.ByteWidth = 128 * 96;   // lamp memory
        ud.Buffer.NumElements = 128 * 24;
        sd.BufferEx.NumElements = 128 * 24;
        okb = okb && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_ltBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_ltBuf, &ud, &g_ltUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_ltBuf, &sd, &g_ltSrv)) && SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_lmParamCb)) &&
            SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_vbParamCb));
        g_vxStartTick = GetTickCount();
        bd.ByteWidth = 4 * 32 * 176;   // four lamp lists
        ud.Buffer.NumElements = 4 * 32 * 44;
        sd.BufferEx.NumElements = 4 * 32 * 44;
        okb = okb && SUCCEEDED(dev->CreateBuffer(&bd, NULL, &g_lampBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_lampBuf, &ud, &g_lampUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_lampBuf, &sd, &g_lampSrv));
        g_vsNeedClear = okb;   // zeroed on the drawing context at the next run (the immediate context is not thread-safe)
        if (!okb)
        {
            g_vxGiLive = 0;
            log_core("mgsvcs_core: RTGI disabled (buffer creation failed)");
            return 0;
        }
    }
    if (g_vgW != g_giW || g_vgH != g_giH || g_vgTex == NULL)
    {
        D3D11_TEXTURE2D_DESC td = {};
        gi_release((IUnknown**)&g_vgSrv);
        gi_release((IUnknown**)&g_vgUav);
        gi_release((IUnknown**)&g_vgTex);
        td.Width = g_giW;
        td.Height = g_giH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, NULL, &g_vgTex)) || FAILED(dev->CreateUnorderedAccessView(g_vgTex, NULL, &g_vgUav)) ||
            FAILED(dev->CreateShaderResourceView(g_vgTex, NULL, &g_vgSrv)))
        {
            g_vxGiLive = 0;
            log_core("mgsvcs_core: RTGI disabled (target creation failed)");
            return 0;
        }
        gi_release((IUnknown**)&g_vrfSrv);
        gi_release((IUnknown**)&g_vrfUav);
        gi_release((IUnknown**)&g_vrfTex);
        if (SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_vrfTex)))
        {
            dev->CreateUnorderedAccessView(g_vrfTex, NULL, &g_vrfUav);
            dev->CreateShaderResourceView(g_vrfTex, NULL, &g_vrfSrv);
        }
        if (g_vrfParamCb == NULL)
        {
            D3D11_BUFFER_DESC cb = {};
            cb.ByteWidth = 16;
            cb.Usage = D3D11_USAGE_DEFAULT;
            cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            dev->CreateBuffer(&cb, NULL, &g_vrfParamCb);
        }
        g_vgW = g_giW;
        g_vgH = g_giH;
    }
    return 1;
}

// in4 = depth, normal, diffuse light, albedo. Writes base GI + voxel bounce into the raw GI slot (g_giUav[0]).
// RT lamps hook (2026-10-20): the lamp memory (Fox's lamps of the last seconds, world space: voxel_lamps_cs.hlsl) for the ray
// pass when the voxel GI (archived) does not run - its buffers made here if the voxel GI never made them, the same layout.
// RTGI v2's light memory lights the cells no pixel shows with it ([lighting] rtgi2_lamps; offline, fire + lamp snapshot
// 20261020_210912: 45 -> 81 % of the light placed, the truth's warm bounce), and the ray-traced lamp shadows read it.
static int rtlamp_ensure(ID3D11Device* dev)
{
    if (g_ltBuf != NULL && g_lampBuf != NULL && g_lmParamCb != NULL)
    {
        return 1;
    }
    if (dev == NULL || g_ltBuf != NULL || g_lampBuf != NULL)
    {
        return 0;   // half made elsewhere: leave it to vg_ensure
    }
    D3D11_BUFFER_DESC bd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_BUFFER_DESC cb = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    cb.ByteWidth = 16;
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<char> zero(4 * 32 * 176, 0);
    D3D11_SUBRESOURCE_DATA init = { zero.data(), 0, 0 };
    bd.ByteWidth = 128 * 96;   // lamp memory (empty: colour 0 = a free slot)
    ud.Buffer.NumElements = 128 * 24;
    sd.BufferEx.NumElements = 128 * 24;
    int ok = SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_ltBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_ltBuf, &ud, &g_ltUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_ltBuf, &sd, &g_ltSrv)) && SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_lmParamCb));
    bd.ByteWidth = 4 * 32 * 176;   // four lamp lists
    ud.Buffer.NumElements = 4 * 32 * 44;
    sd.BufferEx.NumElements = 4 * 32 * 44;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, &init, &g_lampBuf)) && SUCCEEDED(dev->CreateUnorderedAccessView(g_lampBuf, &ud, &g_lampUav)) &&
        SUCCEEDED(dev->CreateShaderResourceView(g_lampBuf, &sd, &g_lampSrv));
    if (g_vxStartTick == 0)
    {
        g_vxStartTick = GetTickCount();
    }
    log_core(ok ? "mgsvcs_core: lamp memory for the rays made (no voxel GI)" : "mgsvcs_core: lamp memory for the rays: buffer creation failed");
    return ok;
}

// The lamp memory merge alone (vg_run's step 1b): this frame's lamps into the table. No voxel density: the shadow target stays
// at the lamp (VgFreeLightPos finds nothing to lift it out of).
static void rtlamp_merge(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstN = 16;
    ID3D11Buffer* oldCb[2] = { NULL, NULL };   // b2, b12
    ID3D11ShaderResourceView* oldSrv[10] = {};
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11SamplerState* oldSmp = NULL;
    ctx->CSGetShader(&oldCs, oldInst, &oldInstN);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSGetShaderResources(0, 10, oldSrv);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    float lm[4] = { (float)(GetTickCount() - g_vxStartTick) * 0.001f, g_lampMemSec, 0.0f, 0.0f };
    ctx->UpdateSubresource(g_lmParamCb, 0, NULL, lm, 0, 0);
    ID3D11ShaderResourceView* srv[10] = {};
    srv[7] = g_lampSrv;
    ID3D11ShaderResourceView* nullSrv[10] = {};
    ID3D11UnorderedAccessView* nullUav = NULL;
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_lmParamCb);
    ctx->CSSetShaderResources(0, 10, srv);
    ctx->CSSetSamplers(0, 1, &g_aoSmp);
    ctx->CSSetShader(g_vlampCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_ltUav, NULL);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 10, nullSrv);
    ctx->CSSetShader(oldCs, oldInstN > 0 ? oldInst : NULL, oldInstN);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSSetShaderResources(0, 10, oldSrv);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    gi_release((IUnknown**)&oldCs);
    for (UINT i = 0; i < oldInstN && i < 16; ++i)
    {
        gi_release((IUnknown**)&oldInst[i]);
    }
    gi_release((IUnknown**)&oldCb[0]);
    gi_release((IUnknown**)&oldCb[1]);
    for (int i = 0; i < 10; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldUav);
    gi_release((IUnknown**)&oldSmp);
}

static void vg_run(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* const in4[4], ID3D11Buffer* sceneCb)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b12, b13
    ID3D11ShaderResourceView* oldSrv[10] = {};
    ID3D11SamplerState* oldSmp = NULL;
    ID3D11UnorderedAccessView* oldUav[2] = { NULL, NULL };
    ID3D11Buffer* oldCb11 = NULL;
    ID3D11Buffer* oldCb10 = NULL;
    ID3D11ShaderResourceView* nullSrv[10] = {};
    ID3D11UnorderedAccessView* nullUav[2] = { NULL, NULL };
    ID3D11ShaderResourceView* srv[10] = {};
    const UINT zero4[4] = { 0, 0, 0, 0 };
    int ptPix = pt_pixels_on();
    int nfOn = GetTickCount() - g_nfRanTick < 500;   // near-field ambient already holds the bounce up close
    // ADR-0044: Bounce light off (GI off) means no bounce from either path; the gather still runs for the voxel reflections.
    // B1: the ray-traced GI holds the bounce while it runs (no second bounce from the voxels)
    int bounceOff = (!g_giLive && !ptPix) || GetTickCount() - g_rtResolveTick < 500;
    float p[4] = { (nfOn || bounceOff) ? 0.0f : g_vxGiIntensity,
        ptPix ? (g_vxPtReach > g_vxGiReach ? g_vxPtReach : g_vxGiReach) : g_vxGiReach,
        ptPix ? 1.0f : 0.0f, g_vxSsShare };
    float lp[12] = { g_vxLightLive ? g_vxSkyScale : 0.0f, g_vxLightLive ? g_vxLampScale : 0.0f, g_vxLightLive ? g_vxSunScale : 0.0f, 1.0f };
    // voxel path tracing: needs last frame's eye (the lit grid it reads is laid out around it) and Fox's sky map of this frame
    static float s_prevEye[3] = { 0.0f, 0.0f, 0.0f };
    static float s_ptFrame = 0.0f;
    float sr[120];
    int skyOk = g_skyMapSrv != NULL && g_skyObjCopy != NULL && GetTickCount() - g_skyCapTick < 500;
    int sceneOk = load_scene_upload(ctx, sceneCb, sr) || load_scene_upload_any(sceneCb, sr);
    int ptOn = g_vxPathTrace && g_vxLightLive && skyOk && g_vl2Srv != NULL && sceneOk;
    if (sceneOk)
    {
        g_vlEye[0] = sr[80];   // the lit grid built below is laid out around this eye (the near field reads it next frame)
        g_vlEye[1] = sr[81];
        g_vlEye[2] = sr[82];
        g_vlEyeValid = 1;
    }
    lp[4] = s_prevEye[0];
    lp[5] = s_prevEye[1];
    lp[6] = s_prevEye[2];
    lp[7] = ptOn ? (g_vxPtBlend < 0.02f ? 0.02f : (g_vxPtBlend > 1.0f ? 1.0f : g_vxPtBlend)) : 0.0f;
    lp[8] = s_ptFrame;
    lp[9] = g_vxPtReach;
    lp[10] = skyOk ? 1.0f : 0.0f;
    lp[11] = 0.0f;
    s_ptFrame = s_ptFrame >= 4096.0f ? 0.0f : s_ptFrame + 1.0f;
    if (ptOn)
    {
        s_prevEye[0] = sr[80];
        s_prevEye[1] = sr[81];
        s_prevEye[2] = sr[82];
    }
    UINT fw = g_giW * 2;
    UINT fh = g_giH * 2;

    ctx->UpdateSubresource(g_vgParamCb, 0, NULL, p, 0, 0);
    ctx->UpdateSubresource(g_vlParamCb, 0, NULL, lp, 0, 0);
    if (g_vsNeedClear)
    {
        ctx->ClearUnorderedAccessViewUint(g_vsUav, zero4);
        ctx->ClearUnorderedAccessViewUint(g_lampUav, zero4);
        ctx->ClearUnorderedAccessViewUint(g_ltUav, zero4);
        g_vsNeedClear = 0;
    }
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSGetConstantBuffers(11, 1, &oldCb11);
    ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSGetShaderResources(0, 10, oldSrv);
    ctx->CSGetSamplers(0, 1, &oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 2, oldUav);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(12, 1, &g_vgParamCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    ctx->CSSetSamplers(0, 1, &g_aoSmp);
    // 1) inject
    ctx->ClearUnorderedAccessViewUint(g_vrUav, zero4);
    for (int i = 0; i < 8; ++i)
    {
        srv[i] = NULL;
    }
    srv[0] = in4[0];
    srv[1] = in4[1];
    srv[2] = in4[2];
    srv[3] = in4[3];
    srv[4] = g_vxSrv;
    srv[5] = g_vxDynSrv;
    ctx->CSSetShaderResources(0, 8, srv);
    ctx->CSSetShader(g_vgInjectCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_vrUav, NULL);
    ctx->Dispatch((fw / 2 + 7) / 8, (fh / 2 + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
    ctx->CSSetShaderResources(0, 8, nullSrv);
    // 1b) lamp memory: merge this frame's lamps into the world-space table (voxel_lamps_cs.hlsl, one thread)
    if (g_vlampCs != NULL && g_ltUav != NULL)
    {
        float lm[4] = { (float)(GetTickCount() - g_vxStartTick) * 0.001f, g_lampMemSec, 0.0f, 0.0f };
        ctx->UpdateSubresource(g_lmParamCb, 0, NULL, lm, 0, 0);
        for (int i = 0; i < 10; ++i)
        {
            srv[i] = NULL;
        }
        srv[5] = g_densSrv;   // lamp shadow target lifted out of its housing
        srv[7] = g_lampSrv;
        ctx->CSSetShaderResources(0, 10, srv);
        ctx->CSSetConstantBuffers(12, 1, &g_lmParamCb);
        ctx->CSSetShader(g_vlampCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_ltUav, NULL);
        ctx->Dispatch(1, 1, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
    }
    // 2) light the voxel world: surface memory + sun / sky / lamps (voxel_light_cs.hlsl)
    {
        ID3D11UnorderedAccessView* uav2[2] = { g_vsUav, g_vlUav };
        for (int i = 0; i < 10; ++i)
        {
            srv[i] = NULL;
        }
        srv[5] = g_densSrv;
        srv[6] = g_vrSrv;
        srv[7] = g_ltSrv;
        srv[8] = ptOn ? g_vl2Srv : NULL;          // last frame's lit grid (path tracing)
        srv[9] = skyOk ? g_skyMapSrv : NULL;      // Fox's sky irradiance map
        ctx->CSSetShaderResources(0, 10, srv);
        ctx->CSGetConstantBuffers(10, 1, &oldCb10);
        ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
        ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
        ctx->CSSetConstantBuffers(12, 1, &g_vlParamCb);
        ctx->CSSetShader(g_vlCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 2, uav2, NULL);
        ctx->Dispatch(64 / 4, 32 / 4, 64 * 6 / 4);
        ctx->CSSetUnorderedAccessViews(0, 2, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
        ctx->CSSetConstantBuffers(10, 1, &oldCb10);
        gi_release((IUnknown**)&oldCb10);
        ctx->CSSetConstantBuffers(12, 1, &g_vgParamCb);
    }
    // 2a) second bounce inside the voxel lighting (voxel_bounce_cs.hlsl): lit -> lit2
    ID3D11ShaderResourceView* litFinal = g_vlSrv;
    if (g_vbCs != NULL && g_vl2Uav != NULL && g_vsSrv != NULL)
    {
        float mb[4] = { (g_vxLightLive && !ptOn) ? g_vxMultiBounce : 0.0f, g_vxGiReach, 0.0f, 0.0f };   // path tracing: copy only
        ctx->UpdateSubresource(g_vbParamCb, 0, NULL, mb, 0, 0);
        for (int i = 0; i < 10; ++i)
        {
            srv[i] = NULL;
        }
        srv[5] = g_densSrv;
        srv[6] = g_vlSrv;
        srv[9] = g_vsSrv;
        ctx->CSSetShaderResources(0, 10, srv);
        ctx->CSSetConstantBuffers(12, 1, &g_vbParamCb);
        ctx->CSSetShader(g_vbCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_vl2Uav, NULL);
        ctx->Dispatch(64 / 4, 32 / 4, 64 * 6 / 4);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(0, 10, nullSrv);
        ctx->CSSetConstantBuffers(12, 1, &g_vgParamCb);
        litFinal = g_vl2Srv;
    }
    g_vxLitFinalSrv = litFinal;
    g_vxLitTick = GetTickCount();
    // 2b) reflections through the lit voxel world (voxel_refl_cs.hlsl)
    g_vrfRanThisFrame = 0;
    if (g_vxReflLive && g_vrfCs != NULL && g_vrfUav != NULL && g_vrfParamCb != NULL && g_sunMatSrv[0] != NULL &&
        g_sunMatSrv[1] != NULL && g_sunMatSrv[2] != NULL && g_sunMatSrv[3] != NULL && g_sunLightCopy != NULL)
    {
        float rp[4] = { g_vxReflStrength, g_vxReflMaxRough, g_vxReflCone, 0.0f };
        ctx->UpdateSubresource(g_vrfParamCb, 0, NULL, rp, 0, 0);
        srv[0] = in4[0];
        srv[1] = in4[1];
        srv[2] = g_sunMatSrv[0];
        srv[3] = g_sunMatSrv[2];
        srv[4] = g_sunMatSrv[1];
        srv[5] = g_densSrv;
        srv[6] = litFinal;
        srv[7] = NULL;
        srv[8] = g_sunMatSrv[3];
        ctx->CSSetShaderResources(0, 9, srv);
        ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
        ctx->CSSetConstantBuffers(12, 1, &g_vrfParamCb);
        ctx->CSSetShader(g_vrfCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_vrfUav, NULL);
        ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
        ctx->CSSetShaderResources(0, 9, nullSrv);
        ctx->CSSetConstantBuffers(12, 1, &g_vgParamCb);
        g_vrfRanThisFrame = 1;
    }
    srv[8] = NULL;
    // 3) gather (ADR-0066: not while screen-space GI v2 holds the GI this frame; the reflections above still ran)
    if (!g_ss2Ran)
    {
    for (int i = 0; i < 8; ++i)
    {
        srv[i] = NULL;
    }
    srv[0] = in4[0];
    srv[1] = in4[1];
    srv[5] = g_densSrv;
    srv[6] = litFinal;
    srv[8] = NULL;
    srv[9] = ptPix ? g_skyMapSrv : NULL;   // path-traced ambient: Fox's sky where the cones escape
    ctx->CSSetShaderResources(0, 10, srv);
    ctx->CSGetConstantBuffers(10, 1, &oldCb10);
    ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
    ctx->CSSetShader(g_vgGatherCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_vgUav, NULL);
    ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
    ctx->CSSetShaderResources(0, 10, nullSrv);
    ctx->CSSetConstantBuffers(10, 1, &oldCb10);
    gi_release((IUnknown**)&oldCb10);
    srv[9] = NULL;
    // 3) blur + add onto the blurred GI target, into the raw slot
    srv[0] = in4[0];
    srv[1] = in4[1];
    srv[2] = g_vgSrv;
    srv[3] = g_giSrv[1];
    srv[5] = NULL;
    srv[6] = NULL;
    ctx->CSSetShaderResources(0, 8, srv);
    ctx->CSSetShader(g_vgBlurCs, NULL, 0);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_giUav[0], NULL);
    ctx->Dispatch((g_giW + 7) / 8, (g_giH + 7) / 8, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, NULL);
    ctx->CSSetShaderResources(0, 8, nullSrv);
    }
    // restore
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
    ctx->CSSetConstantBuffers(11, 1, &oldCb11);
    ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
    ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
    ctx->CSSetShaderResources(0, 10, oldSrv);
    ctx->CSSetSamplers(0, 1, &oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 2, oldUav, NULL);
    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldCb[i]);
    }
    for (int i = 0; i < 10; ++i)
    {
        gi_release((IUnknown**)&oldSrv[i]);
    }
    gi_release((IUnknown**)&oldSmp);
    gi_release((IUnknown**)&oldUav[0]);
    gi_release((IUnknown**)&oldUav[1]);
    gi_release((IUnknown**)&oldCb11);
}

#include "mgsvcs_probe_light.h"   // ADR-0064 (2026-10-25, NOW TESTING, off): the probes' update and their light on screen
#include "mgsvcs_vgi2.h"   // ADR-0068 V2 (2026-10-26, off): voxel GI v2, the surface cache (uses pg_raw_buffer, the bricks)

// Lamp capture for voxel lighting: at each lamp draw, copy its cPSLight (b3, 176 bytes) into the next slot of its list for this frame.
static void lamp_capture(ID3D11DeviceContext* ctx)
{
    ID3D11Buffer* cb = NULL;
    D3D11_BUFFER_DESC bd = {};
    int type;
    // (g_rtWantsLamps: RT lamps hook, 2026-10-20 - the ray pass's lamp memory without the voxel GI)
    if (!((g_vxLive && g_vxGiLive && g_vxLightLive) || g_rtWantsLamps) || g_lampBuf == NULL || t_lastPsCtx != ctx || t_lastPs == NULL)
    {
        return;
    }
    type = lamp_type(t_lastPs);
    if (type < 0)
    {
        return;
    }
    ctx->PSGetConstantBuffers(3, 1, &cb);
    if (cb == NULL)
    {
        return;
    }
    cb->GetDesc(&bd);
    LONG slot = InterlockedIncrement(&g_lampNext[type]) - 1;
    if (bd.ByteWidth >= 176 && slot >= 0 && slot < 32)
    {
        D3D11_BOX box = { 0, 0, 0, 176, 1, 1 };
        ctx->CopySubresourceRegion(g_lampBuf, 0, (UINT)(type * 32 + slot) * 176, 0, 0, cb, 0, &box);
        InterlockedIncrement(&g_lampSeen);
        if (type == 1 || type == 2)
        {
            InterlockedIncrement(&g_lampSeenSpot);
        }
    }
    cb->Release();
}

// Light shafts: one half-res compute pass (sun_shafts_cs.hlsl) on this context. Saves/restores what it touches.
// Needs this frame's sun shadow atlas and cPSLight copy (captured at the sun draw). Returns 1 when it ran.
static int shafts_run_cs(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth, ID3D11Buffer* sceneCb,
    ID3D11ShaderResourceView* fog, ID3D11SamplerState* linSmp)
{
    ID3D11ComputeShader* oldCs = NULL;
    ID3D11ClassInstance* oldInst[16];
    UINT oldInstCount = 16;
    ID3D11Buffer* oldCb2 = NULL;
    ID3D11Buffer* oldCb11 = NULL;
    ID3D11Buffer* oldCb12 = NULL;
    ID3D11Buffer* oldCb13 = NULL;
    ID3D11ShaderResourceView* oldSrv[3] = { NULL, NULL, NULL };
    ID3D11SamplerState* oldSmp[2] = { NULL, NULL };
    ID3D11UnorderedAccessView* oldUav = NULL;
    ID3D11ShaderResourceView* in2[3];
    ID3D11SamplerState* smp2[2];
    ID3D11ShaderResourceView* nullSrv[3] = { NULL, NULL, NULL };
    ID3D11UnorderedAccessView* nullUav = NULL;
    UINT gx = (g_giW + 7) / 8;
    UINT gy = (g_giH + 7) / 8;

    if (g_shaftCs == NULL || g_shaftUav == NULL || !g_sunLightCopied || g_sunShadowSrv == NULL || g_sunShadowSmp == NULL ||
        g_sunLightCopy == NULL || depth == NULL || sceneCb == NULL || g_giCb == NULL || fog == NULL || linSmp == NULL)
    {
        return 0;
    }
    ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
    ctx->CSGetConstantBuffers(2, 1, &oldCb2);
    ctx->CSGetConstantBuffers(11, 1, &oldCb11);
    ctx->CSGetConstantBuffers(12, 1, &oldCb12);
    ctx->CSGetConstantBuffers(13, 1, &oldCb13);
    ctx->CSGetShaderResources(0, 3, oldSrv);
    ctx->CSGetSamplers(0, 2, oldSmp);
    ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);

    ctx->CSSetShader(g_shaftCs, NULL, 0);
    ctx->CSSetConstantBuffers(2, 1, &sceneCb);
    ctx->CSSetConstantBuffers(11, 1, &g_sunLightCopy);
    ctx->CSSetConstantBuffers(12, 1, &g_giParamsCb);
    ctx->CSSetConstantBuffers(13, 1, &g_giCb);
    in2[0] = depth;
    in2[1] = g_sunShadowSrv;
    in2[2] = fog;
    ctx->CSSetShaderResources(0, 3, in2);
    smp2[0] = g_sunShadowSmp;
    smp2[1] = linSmp;
    ctx->CSSetSamplers(0, 2, smp2);
    ctx->CSSetUnorderedAccessViews(0, 1, &g_shaftUav, NULL);
    ctx->Dispatch(gx, gy, 1);

    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
    ctx->CSSetShaderResources(0, 3, nullSrv);
    ctx->CSSetShader(oldCs, oldInst, oldInstCount);
    ctx->CSSetConstantBuffers(2, 1, &oldCb2);
    ctx->CSSetConstantBuffers(11, 1, &oldCb11);
    ctx->CSSetConstantBuffers(12, 1, &oldCb12);
    ctx->CSSetConstantBuffers(13, 1, &oldCb13);
    ctx->CSSetShaderResources(0, 3, oldSrv);
    ctx->CSSetSamplers(0, 2, oldSmp);
    ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);

    if (oldCs != NULL)
    {
        oldCs->Release();
    }
    for (UINT i = 0; i < oldInstCount && i < 16; ++i)
    {
        if (oldInst[i] != NULL)
        {
            oldInst[i]->Release();
        }
    }
    gi_release((IUnknown**)&oldCb2);
    gi_release((IUnknown**)&oldCb11);
    gi_release((IUnknown**)&oldCb12);
    gi_release((IUnknown**)&oldCb13);
    gi_release((IUnknown**)&oldSrv[0]);
    gi_release((IUnknown**)&oldSrv[1]);
    gi_release((IUnknown**)&oldSrv[2]);
    gi_release((IUnknown**)&oldSmp[0]);
    gi_release((IUnknown**)&oldSmp[1]);
    gi_release((IUnknown**)&oldUav);
    return 1;
}

// Light-shaft settings (shared b12 buffer, floats 24..31): intensity 0 = off for both the CS and the combine.
static void combine_shaft_params(float* params, int run)
{
    params[24] = run ? g_shaftIntensity : 0.0f;
    params[25] = g_shaftDensity;
    params[26] = g_shaftAniso;
    params[27] = g_shaftDist;
    params[28] = (float)g_shaftSteps;
    params[29] = g_shaftExtinction;
    params[30] = g_shaftFogScale;
    params[31] = g_shaftNight;
}

// Slower eye adaptation: update the slow average of Fox's exposure (cPSScene[23].z, CPU copy of this frame's upload) and the
// darkening factor. Called once per frame at the combine draw.
static void exposure_update(ID3D11DeviceContext* ctx, ID3D11Buffer* sceneCb)
{
    float r[120];
    LARGE_INTEGER now;
    LARGE_INTEGER freq;
    if (g_expHuman)
    {
        // eye adaptation HUMAN (ADR-0063 H1): our meter and eye; the game's own until the first meter reading
        g_expK = photo_exposure_scale() != 1.0f ? photo_exposure_scale() : 0.0f;
        if (sceneCb != NULL && (load_scene_upload(ctx, sceneCb, r) || load_scene_upload_any(sceneCb, r)) && r[94] > 0.0f)
        {
            g_expFox = r[94];
            const float k = eye_human_factor(r[94]);
            if (k > 0.0f)
            {
                g_expK = k * photo_exposure_scale();
            }
        }
        g_expLast.QuadPart = 0;   // back to NATURAL later: start adapted
        return;
    }
    if (g_expFixed)
    {
        // eye adaptation OFF: a fixed exposure (photo mode Exposure on top)
        if (sceneCb != NULL && (load_scene_upload(ctx, sceneCb, r) || load_scene_upload_any(sceneCb, r)) && r[94] > 0.0f)
        {
            g_expFox = r[94];
            double k = (double)kExpFixedRef * exp2((double)g_expFixedEv) / (double)r[94];
            k = k < 1.0 / 1024.0 ? 1.0 / 1024.0 : (k > 1024.0 ? 1024.0 : k);
            g_expK = (float)k * photo_exposure_scale();
        }
        g_expLast.QuadPart = 0;   // back to NATURAL later: start adapted
        return;
    }
    if (!g_expEnable || sceneCb == NULL || (!load_scene_upload(ctx, sceneCb, r) && !load_scene_upload_any(sceneCb, r)) || !(r[94] > 0.0f))
    {
        // photo mode Exposure still applies when the slow adaptation is off (0 = no factor at all)
        g_expK = photo_exposure_scale() != 1.0f ? photo_exposure_scale() : 0.0f;
        return;
    }
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    double dt = g_expLast.QuadPart != 0 ? (double)(now.QuadPart - g_expLast.QuadPart) / (double)freq.QuadPart : 1e9;
    g_expLast = now;
    double le = log((double)r[94]);
    g_expFox = r[94];
    if (dt > 3.0)
    {
        g_expLogSlow = le;   // first frame, or back from a pause / load: start adapted
    }
    else
    {
        double a = 1.0 - exp(-dt / (g_expSeconds > 0.5f ? g_expSeconds : 0.5f));
        g_expLogSlow += (le - g_expLogSlow) * a;
    }
    double k = exp((double)g_expStrength * (g_expLogSlow - le));
    k = k > 1.0 ? 1.0 : k;   // never brighten (a ratio above 1 lifted the image when looking at bright things)
    // night limit: Fox lifts night to about day brightness. Darken by how far the exposure rose above the daytime one.
    if (!g_expDayFixed && (g_expDay <= 0.0f || r[94] < g_expDay))
    {
        g_expDay = r[94];
    }
    if (g_expNight > 0.0f && g_expDay > 0.0f && !(g_expNightDark > 0.0f))
    {
        double allow = (double)g_expDay * (double)g_expNightAllow;
        if ((double)r[94] > allow)
        {
            k *= pow(allow / (double)r[94], (double)g_expNight);
        }
    }
    k = k < g_expMinK ? g_expMinK : k;   // max_darken bounds the slow adaptation, not the night (am. 3)
    k *= exp2(-exposure_night_stops(r[94]));
    g_expK = (float)k * photo_exposure_scale();   // photo mode Exposure (ADR-0045), 1 outside photo mode
}

// Voxel lighting settings for the combine (shared b12 buffer, floats 32..35).
// Path-traced ambient on screen (ADR-0039): only while every piece ran recently (voxel lighting with path tracing, the RTGI gather,
// Fox's sky map captured); otherwise Fox's ambient stays, so a stalled pass never leaves the shade black.
static int pt_pixels_on(void)
{
    DWORD now = GetTickCount();
    return lm_deprecated_allowed() && g_vxPtPixels && g_vxPathTrace && g_vxLive && g_vxLightLive && g_vxGiLive && g_skyMapSrv != NULL && g_skyObjCopy != NULL &&
        now - g_skyCapTick < 500 && now - g_vxLitTick < 500 && !(now - g_nfRanTick < 500);
}

static void combine_vx_params(float* params)
{
    // screen-space AO kept as contact detail while a traced ambient runs: the voxel AO, or the ray-traced GI (ADR-0044 B1)
    params[32] = ((g_vxLive && g_vxAoLive && GetTickCount() - g_densTick < 500) || GetTickCount() - g_rtResolveTick < 500) ?
        g_vxAoContact : 0.0f;
    params[33] = pt_pixels_on() ? 1.0f : 0.0f;   // path-traced ambient: the gi term holds the ambient (contact AO applies to it)
    params[34] = 0.0f;
    params[35] = 0.0f;
}

// Tonemap settings (shared b12 buffer, floats 16..23).
static void combine_tone_params(float* params)
{
    combine_vx_params(params);
    params[16] = g_gtMax;
    params[17] = g_gtContrast;
    params[18] = g_gtLinStart;
    params[19] = g_gtLinLength;
    params[20] = g_gtBlack;
    params[21] = g_gtPedestal;
    params[22] = g_expK;   // eye adaptation (0 = off)
    params[23] = g_toneLive == 1 ? (float)g_toneCurve : 0.0f;   // Tonemap "Fox" = Fox's curve, the copy stays for the extras
}

// At the combine draw with GI off: still feed our combine copy its live tonemap settings (b12).
// Returns 1 when it drew. GI on is handled by gi_draw (same buffer, all fields).
static int tone_params_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11Buffer* oldCb = NULL;
    ID3D11Device* dev = NULL;
    float params[40] = {};
    int ok = 0;
    if ((g_toneLive == 0 && !combine_extras_live()) || fn == NULL || t_lastPsCtx != ctx || t_lastPs == NULL ||
        !fox_combine_ps(t_lastPs))
    {
        return 0;
    }
    {
        ID3D11Buffer* sc = NULL;
        ctx->PSGetConstantBuffers(2, 1, &sc);
        exposure_update(ctx, sc);
        if (sc != NULL)
        {
            sc->Release();
        }
    }
    ctx->GetDevice(&dev);
    AcquireSRWLockExclusive(&g_giLock);
    if (g_giParamsCb == NULL && dev != NULL)
    {
        D3D11_BUFFER_DESC pb = {};
        pb.ByteWidth = 160;   // 10 rows (row 9: probe GI, ADR-0064)
        pb.Usage = D3D11_USAGE_DEFAULT;
        pb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(dev->CreateBuffer(&pb, NULL, &g_giParamsCb)))
        {
            g_giParamsCb = NULL;
        }
    }
    if (g_giParamsCb != NULL)
    {
        params[12] = 0.0f;   // no multi-bounce, AO options off: Fox maths apart from the curve
        params[13] = 1.0f;
        combine_tone_params(params);
        ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
        ctx->PSGetConstantBuffers(12, 1, &oldCb);
        ctx->PSSetConstantBuffers(12, 1, &g_giParamsCb);
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_COMBINE, &pq);
            snap_combine(ctx);   // ADR-0040 U2b: combine inputs (all our bindings set) + frame end
            photo_note_combine(ctx);   // ADR-0045: depth + scene for the focus overlay
            issue(ctx, fn, a, b, c);
            if (pr)
            {
                prof_end(ctx, &pq);
            }
        }
        if (g_expHuman)
        {
            ID3D11ShaderResourceView* depth = NULL;
            ctx->PSGetShaderResources(11, 1, &depth);
            eye_meter_run(ctx, depth);   // ADR-0063 H1: the eye's meter on what the combine just drew
            gi_release((IUnknown**)&depth);
        }
        ctx->PSSetConstantBuffers(12, 1, &oldCb);
        ok = 1;
    }
    ReleaseSRWLockExclusive(&g_giLock);
    if (oldCb != NULL)
    {
        oldCb->Release();
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    return ok;
}

// At the combine draw: compute GI and bind it at t14 for our combine copy. Returns 1 when it drew.
static int gi_draw(ID3D11DeviceContext* ctx, CsDrawFn issue, void* fn, UINT a, UINT b, INT c)
{
    ID3D11ShaderResourceView* combine[5] = { NULL, NULL, NULL, NULL, NULL };   // t8 albedo, t9 diffuse, t10 spec, t11 depth, t12 fog
    ID3D11SamplerState* linClamp = NULL;                                       // s11
    ID3D11ShaderResourceView* in4[4];
    ID3D11ShaderResourceView* oldPs[3] = { NULL, NULL, NULL };   // t14..t16
    ID3D11ShaderResourceView* psIn[3];
    ID3D11Buffer* oldPsCb12 = NULL;
    float params[40] = {};
    ID3D11Buffer* sceneCb = NULL;
    ID3D11Resource* res = NULL;
    ID3D11Texture2D* tex = NULL;
    ID3D11Device* dev = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    int ok;

    if (!combine_extras_live() || g_toneLive == 2 || g_toneGiPs == NULL || fn == NULL || t_lastPsCtx != ctx ||
        t_lastPs == NULL || !fox_combine_ps(t_lastPs))
    {
        return 0;
    }
    ctx->PSGetShaderResources(8, 5, combine);
    ctx->PSGetSamplers(11, 1, &linClamp);
    ctx->PSGetConstantBuffers(2, 1, &sceneCb);
    if (combine[1] != NULL)
    {
        combine[1]->GetResource(&res);
        if (res != NULL && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
        {
            tex->GetDesc(&td);
            tex->Release();
        }
        if (res != NULL)
        {
            res->Release();
        }
    }
    exposure_update(ctx, sceneCb);
    ctx->GetDevice(&dev);
    AcquireSRWLockExclusive(&g_giLock);
    ok = combine[0] != NULL && combine[1] != NULL && combine[3] != NULL && sceneCb != NULL && td.Width != 0 &&
        dev != NULL && gi_ensure_locked(dev, td.Width, td.Height);
    if (ok)
    {
        // GI on its own switch: off = neutral GI settings (no bounce, Fox's AO, no sun split, ambient x1)
        // AO stand-in (2026-10-23, ADR-0014 amendment): our AO must not depend on the game drawing its own SSAO pass, which our
        // GTAO replaces at bind time. The game skipped that pass in every session at the desktop's 1920 x 1080 with its config at
        // 2560 x 1440 (FINDINGS). When it has not drawn it for half a second, the GI pass's visibility-bitmask AO (our own pass,
        // any resolution) stands in: with the GI on, the combine takes the bitmask instead of the missing input; with the GI off,
        // the GI pass runs for its AO alone (no bounce).
        const int aoStandIn = g_aoLive && GetTickCount() - g_aoFoxTick > 500;
        if (aoStandIn != (int)g_aoStandIn)
        {
            InterlockedExchange(&g_aoStandIn, aoStandIn);
            log_core(aoStandIn ? "mgsvcs_core: ao: the game drew no AO pass lately: the GI pass's bitmask AO stands in"
                     : !g_aoLive ? "mgsvcs_core: ao: our AO switched off (menu, hotkey or all off): the stand-in stops"
                                 : "mgsvcs_core: ao: the game's AO pass is back: GTAO in its place again");
        }
        int giRun = (g_giLive || aoStandIn) && !g_giFailed && g_giCs != NULL && g_giBlurCs != NULL && g_giNormalSrv != NULL;
        int svRun = lm_deprecated_allowed() && g_svLive && !g_svFailed && g_svBuildCs != NULL && g_svApplyCs != NULL && g_rcLive && !g_rcFailed &&
            g_rcInjectCs != NULL && g_giNormalSrv != NULL;
        int svApplied = 0;
        int reflBound = 0;
        if (giRun)
        {
            params[0] = g_giLive ? g_giIntensity : 0.0f;   // the GI off (the AO stand-in alone): no bounce
            // Unified: contact band while a traced ambient (the voxel band, or the ray-traced GI, ADR-0044 B1) owns the rest;
            // while the rays own it, the ray contact band as a hard world-space limit (negative radius, ssilvb_cs; ADR-0044 A2)
            int raysOwn = lm_rays_own();
            params[1] = lm_gi_radius(g_giRadius, GetTickCount() - g_nfRanTick < 500 || GetTickCount() - g_rtResolveTick < 500);
            params[1] = raysOwn ? -params[1] : params[1];
            params[2] = g_giThickness;
            params[3] = g_giExp;
            params[4] = g_giBackface;
            params[5] = (float)g_giSteps;
            params[6] = (float)g_giRotations;
            params[7] = g_giAoIndirect ? 1.0f : 0.0f;
            params[8] = g_giLive == 2 ? 1.0f : (g_giLive == 3 ? 2.0f : (g_giLive == 5 ? 3.0f : 0.0f));   // views
            params[9] = g_giSaturation;
            params[10] = g_giAoStrength;
            params[11] = (raysOwn || aoStandIn) ? 1.0f : (float)g_giAoSource;   // rays own the shade / no game AO: the bitmask only
            params[12] = g_giMultiBounce;
            params[13] = g_giLive ? g_giAmbient : 1.0f;   // ambient level only with the GI itself on
            if (g_giLive && ss2_wanted())
            {
                // ADR-0066: t14 = screen-space GI v2 (rgb bounce, a = 1 - its adaptive AO): that AO alone, as is
                params[9] = 1.0f;    // bounce saturation
                params[10] = 1.0f;   // AO exponent
                params[11] = 1.0f;   // AO source: t14 only (not the game's AO slot)
            }
        }
        else
        {
            params[9] = 1.0f;
            params[10] = 1.0f;
            params[13] = 1.0f;
            if (svRun)
            {
                params[7] = 1.0f;    // GI off but sky shadowing on: the combine takes its occlusion from the GI target alpha only
                params[11] = 1.0f;
            }
        }
        params[14] = svRun ? g_svStrength : 0.0f;
        params[15] = 0.0f;
        combine_tone_params(params);
        if (giRun && g_giLive && ss2_wanted())
        {
            params[32] = 0.0f;   // ADR-0066: our AO in full (no voxel-AO share), not the path-traced ambient route
            params[33] = 0.0f;
        }
        // ADR-0030 extended stage 4: the atmosphere's volumetric fog takes the light shafts' place (same slot, own formula)
        const int fogOn = atmo_fog_wanted();
        int shaftRun = !fogOn && g_shaftLive && !g_shaftFailed && g_shaftCs != NULL && g_shaftSrv != NULL && g_sunLightCopied &&
            g_sunShadowSrv != NULL && g_sunShadowSmp != NULL && g_sunLightCopy != NULL;
        combine_shaft_params(params, shaftRun);
        // Lighting v1 (mgsvcs_backdrop.h): the sunbeams' haze dims what lies behind it, lerp(1, exp(-density x z), extinction);
        // at the far backdrop (~4 km, Fox's far plane) that is this factor
        g_backdropShaftDim = shaftRun ? 1.0f - g_shaftExtinction * (1.0f - expf(-g_shaftDensity * 4000.0f)) : 1.0f;
        InterlockedIncrement(&g_backdropCombineSeq);
        if (fogOn)
        {
            params[24] = 1.0f;               // the combine reads t22
            params[34] = 1.0f;               // ... as fog: hdr x a + rgb
            // Fox's own fog kept (+ hand-back); none while our clouds own the haze (its colour follows the weather)
            // ... nor while ours carries the game's own thickness (it would count twice)
            const float keep = (clouds_own_haze() || atmo_fog_fox_ok(combine[4])) ? 0.0f : g_atmoFoxFogKeep;
            params[35] = keep + (1.0f - keep) * atmo_fog_overcast();
        }
        if (g_giNeedClear || (!giRun && !g_giOffCleared))
        {
            // the combine reads t14 whenever it is our copy: with GI off it must read zeros
            const FLOAT zero4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearUnorderedAccessViewFloat(g_giUav[0], zero4);
            ctx->ClearUnorderedAccessViewFloat(g_giUav[1], zero4);
            g_giNeedClear = 0;
        }
        g_giOffCleared = giRun ? 0 : 1;
        const int vg2Bind = vg2_combine_params(params);   // ADR-0068 V2: voxel GI v2's light of this frame (t29, as the probes')
        const int pgBind = vg2Bind ? 0 : pg_combine_params(params);   // ADR-0064: the probes' light of this frame (t29)
        ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
        in4[0] = combine[3];       // depth
        in4[1] = g_giNormalSrv;    // normal
        in4[2] = combine[1];       // diffuse light
        in4[3] = combine[0];       // albedo
        rt_radiance(ctx, combine[0], combine[1]);   // ADR-0042: light leaving each visible surface, for the ray bounce
        // RT stage R1: the ray-traced reflections into t23 (ahead of the voxel reflections)
        ID3D11ShaderResourceView* rtRefl = rt_refl_resolve(ctx, combine[3], g_giNormalSrv, sceneCb);
        if (rtRefl != NULL)
        {
            params[15] = 1.0f;   // combine: add the reflection change (t23)
            ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
        }
        g_ss2Ran = 0;
        ID3D11ShaderResourceView* ss2Srv = NULL;
        if (giRun)
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_GI, &pq);
            ss2Srv = g_giLive && ss2_wanted() ? ss2_run(ctx, in4, sceneCb) : NULL;   // ADR-0066 S1, NOW TESTING
            if (ss2Srv == NULL)
            {
                gi_run_cs(ctx, in4, sceneCb);
            }
            if (pr)
            {
                prof_end(ctx, &pq);
            }
        }
        if (lm_deprecated_allowed() && g_rcLive && !g_rcFailed && g_rcInjectCs != NULL && g_rcDebugCs != NULL && rc_ensure(dev))
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_RC, &pq);
            rc_run_cs(ctx, in4, sceneCb, 0);
            if (svRun && sv_ensure(dev))
            {
                sv_run_cs(ctx, in4, sceneCb);
                svApplied = 1;
                if (!g_svRanLogged)
                {
                    g_svRanLogged = 1;
                    log_core("mgsvcs_core: sky shadowing ran at the lighting combine (first frame)");
                }
            }
            if (g_rcDebug && giRun)
            {
                rc_run_cs(ctx, in4, sceneCb, 1);
            }
            if (pr)
            {
                prof_end(ctx, &pq);
            }
            if (!g_rcRanLogged)
            {
                g_rcRanLogged = 1;
                log_core("mgsvcs_core: radiance cache ran at the lighting combine (first frame)");
            }
        }
        if (g_vxLive && g_vxGiLive && !svApplied && !g_vxDebug && g_vgGatherCs != NULL && g_densSrv != NULL && g_aoSmp != NULL &&
            GetTickCount() - g_densTick < 500 && g_giNormalSrv != NULL && vg_ensure(dev))
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_RC, &pq);
            vg_run(ctx, in4, sceneCb);
            svApplied = 1;   // result is in the raw GI slot
            if (g_vrfRanThisFrame)
            {
                params[15] = 1.0f;   // combine: add the voxel reflections (t23)
                ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
                reflBound = 1;
            }
            if (pr)
            {
                prof_end(ctx, &pq);
            }
            if (!g_vgRanLogged)
            {
                g_vgRanLogged = 1;
                log_core("mgsvcs_core: RTGI ran at the lighting combine (first frame)");
            }
        }
        else if (g_rtWantsLamps && g_vlampCs != NULL && rtlamp_ensure(dev))
        {
            rtlamp_merge(ctx, sceneCb);   // RT lamps hook (2026-10-20): the lamp memory for the ray pass, without the voxel GI
        }
        if (g_vxLive && !g_vxFailed && g_vxDebugCs != NULL && vx_ensure(dev))
        {
            const UINT z4[4] = { 0, 0, 0, 0 };
            if (g_vxDebug && giRun && g_giLive == 2)   // only in the bounce-only view: it would tint the normal image
            {
                vx_debug_cs(ctx, in4, sceneCb);
            }
            ctx->ClearUnorderedAccessViewUint(g_vxDynUav, z4);   // characters: next frame starts empty
            if (g_vxCarve)
            {
                vx_carve(ctx, in4[0], sceneCb);                   // static layer: erase seen-through space and stale slots
                snap_probe_voxels(ctx, sceneCb);                  // ADR-0064 P4-1: occupancy + bricks for the offline check
            }
            else
            {
                ctx->ClearUnorderedAccessViewUint(g_vxUav, z4);   // carving off: per-frame static layer, as before
            }
            if (!g_vxRanLogged)
            {
                g_vxRanLogged = 1;
                log_core("mgsvcs_core: voxel probe ran at the lighting combine (first frame)");
            }
        }
        pg_update(ctx, sceneCb);   // ADR-0064: trace the next probes (after the voxel lighting and the world's upkeep)
        vg2_update(ctx, in4, sceneCb);   // ADR-0068 V2: this frame's pixels into the surface cache, then its next cells lit
        if (fogOn)
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_SHAFTS, &pq);
            if (!atmo_fog_run(ctx, combine[3], combine[4], sceneCb, linClamp))
            {
                params[24] = 0.0f;
                params[34] = 0.0f;
                ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
            }
            if (pr)
            {
                prof_end(ctx, &pq);
            }
        }
        else if (shaftRun)
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_SHAFTS, &pq);
            shaftRun = shafts_run_cs(ctx, combine[3], sceneCb, combine[4], linClamp);
            if (pr)
            {
                prof_end(ctx, &pq);
            }
            if (!shaftRun)
            {
                params[24] = 0.0f;   // the combine must not read an unwritten term
                ctx->UpdateSubresource(g_giParamsCb, 0, NULL, params, 0, 0);
            }
            else if (!g_shaftRanLogged)
            {
                g_shaftRanLogged = 1;
                log_core("mgsvcs_core: light shafts ran at the lighting combine (first frame)");
            }
        }
        if (!g_giRanLogged)
        {
            g_giRanLogged = 1;
            log_core("mgsvcs_core: gi ran at the lighting combine (first frame)");
        }
        // t14 GI; t15/t16 this frame's sun-only light + applied darkness from the contact-shadow
        // redirect (left unbound when it did not run: the combine then keeps Fox's AO maths).
        int sunFresh = g_csSunFresh;
        g_csSunFresh = 0;
        psIn[0] = ss2Srv != NULL ? ss2Srv : (svApplied ? g_giSrv[0] : g_giSrv[1]);   // ss2 / sky shadowing (raw target)
        psIn[1] = sunFresh ? g_csSrv[0] : NULL;
        psIn[2] = sunFresh ? g_csDarkSrv : NULL;
        ctx->PSGetShaderResources(kGiPsSlot, 3, oldPs);
        ctx->PSGetConstantBuffers(12, 1, &oldPsCb12);
        ctx->PSSetShaderResources(kGiPsSlot, 3, psIn);
        ID3D11ShaderResourceView* oldShaft = NULL;
        ctx->PSGetShaderResources(kShaftPsSlot, 1, &oldShaft);
        ctx->PSSetShaderResources(kShaftPsSlot, 1, (fogOn && g_atmoFogSrvPub != NULL) ? &g_atmoFogSrvPub : &g_shaftSrv);
        ID3D11ShaderResourceView* oldRefl = NULL;
        ID3D11ShaderResourceView* reflSrv = rtRefl != NULL ? rtRefl : (reflBound ? g_vrfSrv : NULL);
        ctx->PSGetShaderResources(23, 1, &oldRefl);
        ctx->PSSetShaderResources(23, 1, &reflSrv);
        ID3D11ShaderResourceView* oldPg = NULL;
        ID3D11ShaderResourceView* pgSrv = vg2Bind ? g_vg2TexSrv : (pgBind ? g_pgTexSrv : NULL);
        ctx->PSGetShaderResources(kPgTexSlot, 1, &oldPg);
        ctx->PSSetShaderResources(kPgTexSlot, 1, &pgSrv);
        ctx->PSSetConstantBuffers(12, 1, &g_giParamsCb);
        // Caustics near water (water_caustics.hlsli): t17 surface map, t18 normal, t19 shadow map, s12, b11, b13.
        ID3D11ShaderResourceView* surf = NULL;
        ID3D11ShaderResourceView* fftSlope = NULL;
        ID3D11Buffer* waterCb = NULL;
        ID3D11Buffer* seaCb = NULL;
        ID3D11ShaderResourceView* oldCa[5] = { NULL, NULL, NULL, NULL, NULL };
        ID3D11SamplerState* oldCaSmp = NULL;
        ID3D11Buffer* oldCaCb[3] = { NULL, NULL, NULL };   // b11, b5 (sea level), b13
        int caustics = g_sunLightCopied && g_sunShadowSrv != NULL && g_sunShadowSmp != NULL &&
            water_caustics_prepare(ctx, sceneCb, &surf, &fftSlope, &waterCb, &seaCb);
        if (caustics)
        {
            ID3D11ShaderResourceView* ca[5] = { surf, g_giNormalSrv, g_sunShadowSrv, fftSlope, water_wet_srv() };   // t21: wet line
            ctx->PSGetShaderResources(17, 5, oldCa);
            ctx->PSGetSamplers(12, 1, &oldCaSmp);
            ctx->PSGetConstantBuffers(11, 1, &oldCaCb[0]);
            ctx->PSGetConstantBuffers(5, 1, &oldCaCb[1]);
            ctx->PSGetConstantBuffers(13, 1, &oldCaCb[2]);
            ctx->PSSetShaderResources(17, 5, ca);
            ctx->PSSetSamplers(12, 1, &g_sunShadowSmp);
            ctx->PSSetConstantBuffers(11, 1, &waterCb);
            ctx->PSSetConstantBuffers(5, 1, &seaCb);
            ctx->PSSetConstantBuffers(13, 1, &g_sunLightCopy);
            water_caustics_bind_extra(ctx);
        }
        {
            ProfQuery pq;
            int pr = prof_begin(ctx, PROF_COMBINE, &pq);
            snap_combine(ctx);   // ADR-0040 U2b: combine inputs (all our bindings set) + frame end
            photo_note_combine(ctx);   // ADR-0045: depth + scene for the focus overlay
            issue(ctx, fn, a, b, c);
            if (pr)
            {
                prof_end(ctx, &pq);
            }
        }
        eye_meter_run(ctx, combine[3]);   // ADR-0063 H1 (HUMAN only): the eye's meter on what the combine just drew
        if (caustics)
        {
            water_caustics_unbind_extra(ctx);
            ctx->PSSetShaderResources(17, 5, oldCa);
            ctx->PSSetSamplers(12, 1, &oldCaSmp);
            ctx->PSSetConstantBuffers(11, 1, &oldCaCb[0]);
            ctx->PSSetConstantBuffers(5, 1, &oldCaCb[1]);
            ctx->PSSetConstantBuffers(13, 1, &oldCaCb[2]);
            for (int i = 0; i < 5; ++i)
            {
                gi_release((IUnknown**)&oldCa[i]);
            }
            for (int i = 0; i < 3; ++i)
            {
                gi_release((IUnknown**)&oldCaCb[i]);
            }
            gi_release((IUnknown**)&oldCaSmp);
        }
        ctx->PSSetShaderResources(kGiPsSlot, 3, oldPs);
        ctx->PSSetShaderResources(kShaftPsSlot, 1, &oldShaft);
        gi_release((IUnknown**)&oldShaft);
        ctx->PSSetShaderResources(23, 1, &oldRefl);
        gi_release((IUnknown**)&oldRefl);
        ctx->PSSetShaderResources(kPgTexSlot, 1, &oldPg);
        gi_release((IUnknown**)&oldPg);
        ctx->PSSetConstantBuffers(12, 1, &oldPsCb12);
    }
    ReleaseSRWLockExclusive(&g_giLock);
    if (dev != NULL)
    {
        dev->Release();
    }
    for (int i = 0; i < 5; ++i)
    {
        gi_release((IUnknown**)&combine[i]);
    }
    gi_release((IUnknown**)&linClamp);
    gi_release((IUnknown**)&sceneCb);
    for (int i = 0; i < 3; ++i)
    {
        gi_release((IUnknown**)&oldPs[i]);
    }
    gi_release((IUnknown**)&oldPsCb12);
    return ok;
}

// Indirect-only view for SMAA's last pass.
static ID3D11ShaderResourceView* gi_view_srv(void)
{
    return (g_giLive == 4 && !g_giFailed) ? g_giSrv[1] : NULL;   // normal check only
}

static int parse_hotkey(const char* s);
#include "mgsvcs_water.h"
static int ll_readable(const void* p, size_t n);
#include "imgui.h"
#include "mgsvcs_ground.h"   // ADR-0043 footprints and tracks
#include "mgsvcs_grass.h"    // ADR-0065 G1: our grass (cards with the ground's rules, researched species plants)
#include "mgsvcs_wall_relief.h"   // ADR-0062 wall relief (W1: recognition of the picked wall textures)
#include "mgsvcs_terrain_blend.h"   // ADR-0072 terrain blending (after the ground module: its shader lists and helpers)
#include "mgsvcs_bike.h"     // motorcycle side project: lean layer
#include "mgsvcs_photo.h"   // ADR-0045 photo mode P1
#include "mgsvcs_photodof.h"   // ADR-0055 photo mode lens blur (after mgsvcs_photo.h)
#include "mgsvcs_underwater.h"   // ADR-0037 am. 31: underwater view in photo mode (uses g_photoActive and the water globals)
#include "mgsvcs_hitlua.h"  // ADR-0046 hitmarker: game hit messages from Lua
#include "mgsvcs_photolua.h"   // ADR-0045 photo mode pause through the game's Lua
#include "mgsvcs_dog.h"        // Ridgeback side project: second dog pack loader (Lua)
#include "mgsvcs_bikespawn.h"  // motorcycle side project: spawn recon through the game's Lua
#include "mgsvcs_atmo.h"    // ADR-0030 extended: atmosphere state from the game's weather (uses ph_struct)
#include "mgsvcs_probe.h"   // read-only probe of the Ghidra recon ([probe] enable, off by default)
#include "mgsvcs_fps.h"     // ADR-0076 F0 (2026-10-30): FPS mode feasibility probe ([fps] probe, off, log only)
// water caustics (mgsvcs_water.h): the atmosphere's transmittance for the reflected sun's colour, when the atmosphere ran
static ID3D11ShaderResourceView* water_atmo_trans_srv(void) { return atmo_sky_for_light() ? g_atmoLutSrv[0] : NULL; }
static const int g_waterAtmoTransReg = (g_waterAtmoTransFn = water_atmo_trans_srv, 0);
#include "mgsvcs_clouds.h"  // atmosphere stage 5: volumetric clouds at Fox's sky draw
#include "mgsvcs_backdrop.h"   // Lighting v1: Fox's far mountain backdrop takes the land's eye adaptation
#include "mgsvcs_cloudlight.h"   // ADR-0044 B2: the volumetric clouds in the lighting (cloud shadow map for the sun pass)
#include "mgsvcs_sunvis.h"   // ADR-0056 T1: terrain sun visibility at every distance (uses the river terrain capture, g_atmoFox)
#include "mgsvcs_w1probe.h"  // ADR-0056 W1 step 1: object-key probe (log only)
#include "mgsvcs_diag.h"     // diagnostics build 2026-10-22: shadow set-up logger, photo-mode flicker meter
#include "mgsvcs_film.h"   // ADR-0047 film print ("80s movie filter") at Fox's grade
#include "mgsvcs_charlight.h"   // ADR-0075 (2026-10-29, off): a rim light on the characters
#include "mgsvcs_eye.h"    // ADR-0063 H1 (2026-10-25, off): HUMAN eye adaptation (uses g_photoActive)
#include "mgsvcs_filterdump.h"   // ADR-0073 S0: the grade's inputs saved once per automatic test run
// photo mode filter "80s MOVIE" switches the film print (mgsvcs_photo.h forward-declares these)
// Photo mode's filter choice (mgsvcs_photo.h) = the Image page's filters (ADR-0047)
static int photo_filter_get(void) { return film_filter_get(); }
static void photo_filter_set(int v) { film_filter_set(v); }
static int photo_intensity_get(void) { return film_intensity_get(); }
static void photo_intensity_set(int v) { film_intensity_set(v); }
static struct { int film, e3, e3Int; float strength, flash, interlayer, contrast, timing; } g_phFilmState;
static void photo_film_save(void)
{
    g_phFilmState.film = g_filmOn;
    g_phFilmState.e3 = g_e3On;
    g_phFilmState.e3Int = g_e3Intensity;
    g_phFilmState.strength = g_filmStrength;
    g_phFilmState.flash = g_filmFlash;
    g_phFilmState.interlayer = g_filmInterlayer;
    g_phFilmState.contrast = g_filmPrintContrast;
    g_phFilmState.timing = g_filmTimingStrength;
}
static void photo_film_restore(void)
{
    g_filmOn = g_phFilmState.film;
    g_e3On = g_phFilmState.e3;
    g_e3Intensity = g_phFilmState.e3Int;
    g_filmStrength = g_phFilmState.strength;
    g_filmFlash = g_phFilmState.flash;
    g_filmInterlayer = g_phFilmState.interlayer;
    g_filmPrintContrast = g_phFilmState.contrast;
    g_filmTimingStrength = g_phFilmState.timing;
}
#include "mgsvcs_menu.h"
#include "mgsvcs_hitmarker.h"   // ADR-0046 hitmarker overlay (uses menu_target_size)
#include "mgsvcs_hairgroom.h"   // strand hair test, phase 1 (analysis/hair_strands_plan.md)

// After Fox's final blit (GammaControl, into the back buffer): our overlays and the frame's end. Also when Phantom FX's upscaler
// drew the blit itself (ADR-0069 am. 17).
static void after_blit_all(ID3D11DeviceContext* self)
{
    if (t_lastPsCtx != self || t_lastPs == NULL || t_lastPs != g_blitOrigPs)
    {
        return;
    }
    snap_after_blit(self);   // a snapshot frame's screen image, before our overlays
    if (g_rtLive)
    {
        rt_after_blit(self);   // ADR-0042 1b: ray test debug view, under the menu
    }
    if (g_rt4On || g_atEnable || g_upOn || g_pfxFogArmed)
    {
        rt4_after_blit(self);   // ADR-0069: shadow debug view, under the menu; the frame's end
    }
    if (g_atmoSkyView)
    {
        atmo_after_blit(self);   // ADR-0030 extended: model sky | Fox's sky map
    }
    if (g_hairStrands)
    {
        hair_groom_after_blit(self);   // strand hair test: the groom as lines
    }
    if (g_hmMarkerEnable && !g_reshadeDraw)
    {
        hitmarker_after_blit(self);   // ADR-0046: on top of the HUD, under the menu
    }
    bike_icon_after_blit(self);   // motorcycle: checks a vehicle-icon candidate seen near the bike
    dog_icon_after_blit(self);    // Ridgeback: checks a dog-icon candidate
    if ((g_menuVisible || photo_needs_frame()) && !g_reshadeDraw)
    {
        menu_after_blit(self);   // ADR-0070: under ReShade, at companion_present instead
    }
}

// ADR-0070 (2026-10-28, human: "our insert and delete didnt work to open photo mode and our mod menu"): under ReShade,
// Phantom FX builds the final picture (DLSS output, the HUD, HDR) after the game's last 2D pass, over what we drew there.
// ReShade's reshade_present comes after that, on the frame about to be shown (reshade_glue.cpp): the hit marker, the menu
// and photo mode are drawn there, into a view of the back buffer made for this frame only (held across frames it would
// keep the swap chain from resizing). The context is the native one: our hooks are not in its way.
static void companion_present(ID3D11DeviceContext* ctx, ID3D11Resource* backBuffer)
{
    wall_relief_immediate_tick(ctx);   // ADR-0062 am. 6: wall recognition + ground relief read-backs (none of our hooks sees
                                       // the native immediate context under the add-on: walls never recognised otherwise)
    eye_readback(ctx);   // ADR-0063 am. 4 (2026-10-29): HUMAN's meter, for the same reason: no reading ever came back under the
                         // add-on (no "eye HUMAN: meter" line in a whole session), so the eye and its night darkness never acted
    bike_icon_after_blit(ctx);   // 2026-10-30: the icon read-backs too - under the add-on the wolf / 4WD icon stayed (no
    dog_icon_after_blit(ctx);    // "ridgeback icon" line in a session): their after-execute and after-blit places never run
    clouds_send_params();   // ADR-0070 am. 3: once a frame, before the overlays
    local_air_send();       // ADR-0070 am. 22: the physical sky's air for this map
    cl_present();           // ADR-0075: the character light's frame
    fps_frame();            // ADR-0076 F0: [fps] probe (the immediate part of ExecuteCommandList never runs here)
    {
        // 2026-10-30: Windows HDR on the game's display, for the HDR row's warning (mgsvcs_nblight.h g_nlWinHdr)
        static DWORD hdrT = 0;
        const DWORD now = GetTickCount();
        if (hdrT == 0 || now - hdrT >= 2000)
        {
            hdrT = now != 0 ? now : 1;
            ID3D11Device* dev = NULL;
            ctx->GetDevice(&dev);
            if (dev != NULL)
            {
                const int was = g_nlWinHdr;
                g_nlWinHdr = at_display_hdr(dev);
                dev->Release();
                if (g_nlWinHdr != was)
                {
                    char line[160];
                    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: HDR: Windows HDR is %s for the game's display "
                        "(the HDR row is %s)", g_nlWinHdr ? "on" : "off", g_nl.hdr ? "ON" : "OFF");
                    log_core(line);
                }
            }
        }
    }
    at_present(ctx, backBuffer);   // the automatic test: its tick and its frame copy (the shown picture, before our overlays)
    {
        // am. 9: the grade's binds, every 10 s while something of ours took it
        static DWORD gradeLogT = 0;
        const DWORD now = GetTickCount();
        if (now - gradeLogT > 10000)
        {
            gradeLogT = now;
            {
                const LONG held = InterlockedExchange(&g_volfogBindHeld, 0), missed = InterlockedExchange(&g_volfogBindMissed, 0);
                if (held != 0 || missed != 0)
                {
                    char line[200];
                    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: volumetric-fog combine binds (10 s): %ld of objects we hold, "
                        "%ld of others (ADR-0063 am. 3)", (long)held, (long)missed);
                    log_core(line);
                }
            }
            const LONG f = InterlockedExchange(&g_gradeBindFilter, 0), c = InterlockedExchange(&g_gradeBindCopy, 0),
                gm = InterlockedExchange(&g_gradeBindGame, 0);
            if (f != 0 || c != 0 || g_filmOn || g_e3On)
            {
                char line[200];
                _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: grade binds (10 s): the filter's copy %ld, another copy of ours %ld, "
                    "the game's %ld (filter %s, HDR %s)", (long)f, (long)c, (long)gm, g_filmOn ? "80s" : (g_e3On ? "E3" : "off"),
                    g_nl.hdr ? "on" : "off");
                log_core(line);
            }
        }
    }
    nbw_frame(ctx);         // ADR-0071 am. 1: this frame's water ray requests to the lighting add-on
    if (!(g_menuVisible || photo_needs_frame() || g_hmMarkerEnable))
    {
        return;
    }
    ID3D11Device* device = NULL;
    ctx->GetDevice(&device);
    if (device == NULL)
    {
        return;
    }
    ID3D11RenderTargetView* rtv = NULL;
    const HRESULT hr = device->CreateRenderTargetView(backBuffer, NULL, &rtv);
    device->Release();
    if (FAILED(hr) || rtv == NULL)
    {
        return;
    }
    ID3D11Texture2D* tex = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    if (SUCCEEDED(backBuffer->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex != NULL)
    {
        tex->GetDesc(&desc);
        tex->Release();
    }
    ID3D11RenderTargetView* oldRtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* oldDsv = NULL;
    D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT nVp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oldRtv, &oldDsv);
    ctx->RSGetViewports(&nVp, oldVp);
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)desc.Width, (float)desc.Height, 0.0f, 1.0f };
    ctx->OMSetRenderTargets(1, &rtv, NULL);
    ctx->RSSetViewports(1, &vp);
    if (g_hmMarkerEnable)
    {
        hitmarker_after_blit(ctx);
    }
    if (g_menuVisible || photo_needs_frame())
    {
        menu_after_blit(ctx);
    }
    ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oldRtv, oldDsv);
    ctx->RSSetViewports(nVp, oldVp);
    for (int i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    {
        if (oldRtv[i] != NULL)
        {
            oldRtv[i]->Release();
        }
    }
    if (oldDsv != NULL)
    {
        oldDsv->Release();
    }
    rtv->Release();
}

static void STDMETHODCALLTYPE HookDraw(ID3D11DeviceContext* self, UINT count, UINT start)
{
    DrawFn orig = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, self));
    if (t_nestDraw > 0)
    {
        lm_note_nested("Draw");
        if (orig != NULL)
        {
            orig(self, count, start);
        }
        return;
    }
    NestScope nestDraw(&t_nestDraw);
    wall_relief_immediate_tick(self);   // ADR-0062 am. 6: relief read-backs at Fox's immediate-context passes (companion mode)
    Rt4DrawScope rt4Scope(self, count, 1, start, 0);   // ADR-0069: Fox's fullscreen passes (sky light, upscale, sun, resolve; L4 GI)
    if (rt4Scope.taken)
    {
        // am. 17: below the output size their upscaler draws GammaControl (our blit) itself; what follows the blit still runs
        // (the frame's end, the hit marker, the menu and photo mode)
        after_blit_all(self);
        return;   // am. 16: their upscaler made it (FXAA left out, the HUD and GammaControl at the output size)
    }
    snap_on_draw(self);
    cl_note_draw(self);   // ADR-0075: the G-buffer normals at the sky light pass
    dlaa_observe_draw(self, 0, count);
    if (g_waterDumpState == 2)
    {
        water_try_dump(self);
    }
    water_try_dump_after_execute(self);   // also polls 3D river diagnostics (immediate context only)
    gi_note_sun_draw(self);
    diag_note_sun(self);   // diagnostics: the game's sun shadow set-up (cascades, field of view)
    hair_strands_before_draw(self);   // strand hair (lit): at Fox's sun pass and before its lighting combine
    tblend_draw(self, orig);   // ADR-0072: terrain blending, on the finished G-buffer (before the footprints)
    ground_draw(self, orig);   // ADR-0043: at Fox's camera-velocity draw, before it runs
    if (t_lastPsCtx == self)
    {
        photo_dof_before_bloom(self, (void*)t_lastPs);   // ADR-0055 am. 1: our lens blur before Fox's bloom
    }
    if (t_lastPsCtx == self && photo_dof_draw(self, (void*)t_lastPs))
    {
        return;   // ADR-0055: our photo-mode lens blur drew in place of Fox's DOF_0_ImageBlend
    }
    if (water_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0, 0))
    {
        return;
    }
    if (eye_companion_combine(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        return;   // ADR-0070 am. 5: the combine with the lighting add-on (exposure, eye meter, photo focus)
    }
    lamp_capture(self);
    if (clouds_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        return;
    }
    if (backdrop_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        return;
    }
    if (sky_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        return;
    }
    if (cs_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0, 0))
    {
        return;
    }
    if (gi_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        lm_marker(self, L"mgsvcs:combine");   // ADR-0040 U2: the scene export finds our combine draw by this
        diag_after_combine(self);             // diagnostics: the flicker meter (photo mode, camera still)
        return;
    }
    if (tone_params_draw(self, cs_issue_draw, reinterpret_cast<void*>(orig), count, start, 0))
    {
        lm_marker(self, L"mgsvcs:combine");   // ADR-0040 U2: the scene export finds our combine draw by this
        diag_after_combine(self);             // diagnostics: the flicker meter (photo mode, camera still)
        return;
    }
    if (smaa_draw(self, orig, count, start))
    {
        return;
    }
    if (dlaa_debug_draw(self, orig, count, start))
    {
        return;
    }
    if (t_lastPsCtx == self && t_lastPs != NULL && t_lastPs == g_toneOrigPs)
    {
        snap_combine(self);   // Fox's own combine (no handler of ours took it): snapshot inputs + frame end
        photo_note_combine(self);   // ADR-0045: depth + scene for the focus overlay
    }
    if (orig != NULL)
    {
        JitterScope jitter(self);
        DofScope dof(self);   // ADR-0050: b12 for our cutscene DOF bake
        BikeIconScope bikeIcon(self, count);   // motorcycle: its own icon at the bike's prompt
        DogIconScope dogIcon(self, count);     // Ridgeback: its own icon at the "pet the dog" prompt
        orig(self, count, start);
    }
    snap_geom(self, 0, count, 1, start, 0, 0, reinterpret_cast<void*>(orig));
    amb_after_draw(self);
    after_blit_all(self);
#ifdef MGSVCS_DLAA
    if (g_dlaaEnable && t_lastPsCtx == self && t_lastPs != NULL && t_lastPs == g_dlaaFxaaPs)
    {
        dlaa_schedule(self);
    }
#endif
}

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Voxelizer (ADR-0038, ADR-0039 step 2: four nested levels). After every static G-buffer DrawIndexed, Fox's draw is re-issued
// ONCE with a private cVSScene that makes Fox's own VS output (world - E, 1) (E = eye snapped to 2 m: rows 0..3 = translate(-E),
// rows 4..7 = translate(-E) x inverse view, because Fox's VS computes m_projection x (m_viewWorld x pos) or m_projectionView x world),
// our geometry shader (voxel_vox_gs.hlsl, built per Fox VS so its input matches that VS's outputs) sends each triangle to every
// level along its dominant axis (12 viewports), and our PS sets the occupancy bits. Tessellated draws (a GS cannot follow Fox's
// domain shaders) keep the older path: one re-issue per level and axis with an orthographic matrix (12 draws).
static ID3D11PixelShader* g_vxPsGs = NULL;     // voxel_occ_ps.hlsl, VXPS_GS
static ID3D11PixelShader* g_vxPsAxis = NULL;   // voxel_occ_ps.hlsl, 3-axis path
static ID3D11RasterizerState* g_vxRs = NULL;
static ID3D11DepthStencilState* g_vxDss = NULL;
static ID3D11Buffer* g_vxAxisSettings[18] = {};   // 3-axis path: (axis, level)
static int g_vxPrepared = 0;
static SRWLOCK g_vxLock = SRWLOCK_INIT;
struct VxVsInfo
{
    std::string fields;   // GS input struct body matching the VS output signature
    std::string pos;      // the SV_Position field
    ID3D11GeometryShader* gs;
    int failed;
    int dynamic;          // skinned (BLENDINDICES / BLENDWEIGHT input): goes to the per-frame layer
    ID3D11GeometryShader* gsBrick;   // ADR-0064 P4-1: the same GS with VXGS_BRICK (built the first time the bricks are on)
    int failedBrick;
};
static std::unordered_map<void*, VxVsInfo>* g_vxVsMap = NULL;
static const int kVxLevels = 6;
static const float kVxCell[6] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };
static const float kVxDim[3] = { 128.0f, 64.0f, 128.0f };

static void vx_classify_vs(void* shader, const void* bytes, SIZE_T size)
{
    ID3D11ShaderReflection* refl = NULL;
    D3D11_SHADER_DESC sd = {};
    int scene = 0;
    if (!g_vxEnable || shader == NULL || bytes == NULL || size == 0)
    {
        return;
    }
    if (FAILED(D3DReflect(bytes, size, __uuidof(ID3D11ShaderReflection), (void**)&refl)) || refl == NULL)
    {
        return;
    }
    VxVsInfo info;
    info.gs = NULL;
    info.failed = 0;
    info.gsBrick = NULL;
    info.failedBrick = 0;
    info.dynamic = 0;
    if (SUCCEEDED(refl->GetDesc(&sd)))
    {
        for (UINT i = 0; i < sd.ConstantBuffers; ++i)
        {
            D3D11_SHADER_BUFFER_DESC bd = {};
            ID3D11ShaderReflectionConstantBuffer* cb = refl->GetConstantBufferByIndex(i);
            if (cb != NULL && SUCCEEDED(cb->GetDesc(&bd)) && bd.Name != NULL)
            {
                scene |= strcmp(bd.Name, "cVSScene") == 0;
            }
        }
        for (UINT i = 0; i < sd.InputParameters; ++i)
        {
            D3D11_SIGNATURE_PARAMETER_DESC pd = {};
            if (SUCCEEDED(refl->GetInputParameterDesc(i, &pd)) && pd.SemanticName != NULL &&
                (_stricmp(pd.SemanticName, "BLENDINDICES") == 0 || _stricmp(pd.SemanticName, "BLENDWEIGHT") == 0))
            {
                info.dynamic = 1;
            }
        }
        // GS input struct = the VS outputs in register order, same types and widths (so the compiler packs them the same way)
        std::vector<D3D11_SIGNATURE_PARAMETER_DESC> outs;
        for (UINT i = 0; i < sd.OutputParameters; ++i)
        {
            D3D11_SIGNATURE_PARAMETER_DESC pd = {};
            if (SUCCEEDED(refl->GetOutputParameterDesc(i, &pd)))
            {
                outs.push_back(pd);
            }
        }
        std::sort(outs.begin(), outs.end(), [](const D3D11_SIGNATURE_PARAMETER_DESC& x, const D3D11_SIGNATURE_PARAMETER_DESC& y) {
            if (x.Register != y.Register)
            {
                return x.Register < y.Register;
            }
            return (x.Mask & -x.Mask) < (y.Mask & -y.Mask);
        });
        for (size_t i = 0; i < outs.size(); ++i)
        {
            char f[160];
            int width = 0;
            for (int bit = 0; bit < 4; ++bit)
            {
                width += (outs[i].Mask >> bit) & 1;
            }
            const char* type = outs[i].ComponentType == D3D_REGISTER_COMPONENT_UINT32 ? "uint" :
                (outs[i].ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? "int" : "float");
            char sem[96];
            if (outs[i].SystemValueType == D3D_NAME_POSITION)
            {
                strcpy_s(sem, sizeof(sem), "SV_Position");
                char pn[16];
                sprintf_s(pn, sizeof(pn), "f%u", (unsigned)i);
                info.pos = pn;
            }
            else
            {
                sprintf_s(sem, sizeof(sem), "%s%u", outs[i].SemanticName != NULL ? outs[i].SemanticName : "TEXCOORD", outs[i].SemanticIndex);
            }
            if (width <= 1)
            {
                sprintf_s(f, sizeof(f), "%s f%u : %s; ", type, (unsigned)i, sem);
            }
            else
            {
                sprintf_s(f, sizeof(f), "%s%d f%u : %s; ", type, width, (unsigned)i, sem);
            }
            info.fields += f;
        }
    }
    refl->Release();
    if (scene && !info.pos.empty())
    {
        AcquireSRWLockExclusive(&g_vxLock);
        if (g_vxVsMap == NULL)
        {
            g_vxVsMap = new std::unordered_map<void*, VxVsInfo>();
        }
        (*g_vxVsMap)[shader] = info;
        ReleaseSRWLockExclusive(&g_vxLock);
    }
}

static int vx_vs_dynamic(void* shader)
{
    int r = 0;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        std::unordered_map<void*, VxVsInfo>::const_iterator it = g_vxVsMap->find(shader);
        r = it != g_vxVsMap->end() && it->second.dynamic;
    }
    ReleaseSRWLockShared(&g_vxLock);
    return r;
}

static int vx_is_static_vs(void* shader)
{
    int r = 0;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        r = g_vxVsMap->find(shader) != g_vxVsMap->end();
    }
    ReleaseSRWLockShared(&g_vxLock);
    return r;
}

// The GS for one Fox VS, compiled the first time that VS is voxelized. NULL when it cannot be built.
static ID3D11GeometryShader* vx_get_gs(ID3D11Device* dev, void* vs)
{
    ID3D11GeometryShader* gs = NULL;
    std::string fields;
    std::string pos;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        std::unordered_map<void*, VxVsInfo>::iterator it = g_vxVsMap->find(vs);
        if (it != g_vxVsMap->end())
        {
            if (it->second.gs != NULL || it->second.failed)
            {
                gs = it->second.gs;
                ReleaseSRWLockShared(&g_vxLock);
                return gs;
            }
            fields = it->second.fields;
            pos = it->second.pos;
        }
    }
    ReleaseSRWLockShared(&g_vxLock);
    if (fields.empty())
    {
        return NULL;
    }
    {
        D3D_SHADER_MACRO m[3];
        ID3DBlob* blob = NULL;
        m[0].Name = "VSOUT_FIELDS";
        m[0].Definition = fields.c_str();
        m[1].Name = "VSOUT_POS";
        m[1].Definition = pos.c_str();
        m[2].Name = NULL;
        m[2].Definition = NULL;
        if (!cs_compile(dev, "voxel_vox_gs.hlsl", "gs_5_0", m, &blob) ||
            FAILED(dev->CreateGeometryShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &gs)))
        {
            gs = NULL;
        }
        if (blob != NULL)
        {
            blob->Release();
        }
    }
    AcquireSRWLockExclusive(&g_vxLock);
    std::unordered_map<void*, VxVsInfo>::iterator it = g_vxVsMap->find(vs);
    if (it != g_vxVsMap->end())
    {
        if (it->second.gs == NULL)
        {
            it->second.gs = gs;
            it->second.failed = gs == NULL;
        }
        else if (gs != NULL)
        {
            gs->Release();   // another thread built it first
            gs = it->second.gs;
        }
    }
    ReleaseSRWLockExclusive(&g_vxLock);
    return gs;
}

// ADR-0064 P4-1: vx_get_gs's GS with VXGS_BRICK (levels 0-1 once more at 4x for the bricks), per Fox VS, built on first use
static ID3D11GeometryShader* vx_get_gs_brick(ID3D11Device* dev, void* vs)
{
    ID3D11GeometryShader* gs = NULL;
    std::string fields;
    std::string pos;
    AcquireSRWLockShared(&g_vxLock);
    if (g_vxVsMap != NULL)
    {
        std::unordered_map<void*, VxVsInfo>::iterator it = g_vxVsMap->find(vs);
        if (it != g_vxVsMap->end())
        {
            if (it->second.gsBrick != NULL || it->second.failedBrick)
            {
                gs = it->second.gsBrick;
                ReleaseSRWLockShared(&g_vxLock);
                return gs;
            }
            fields = it->second.fields;
            pos = it->second.pos;
        }
    }
    ReleaseSRWLockShared(&g_vxLock);
    if (fields.empty())
    {
        return NULL;
    }
    {
        D3D_SHADER_MACRO m[4];
        ID3DBlob* blob = NULL;
        m[0].Name = "VSOUT_FIELDS";
        m[0].Definition = fields.c_str();
        m[1].Name = "VSOUT_POS";
        m[1].Definition = pos.c_str();
        m[2].Name = "VXGS_BRICK";
        m[2].Definition = "1";
        m[3].Name = NULL;
        m[3].Definition = NULL;
        if (!cs_compile(dev, "voxel_vox_gs.hlsl", "gs_5_0", m, &blob) ||
            FAILED(dev->CreateGeometryShader(blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &gs)))
        {
            gs = NULL;
        }
        if (blob != NULL)
        {
            blob->Release();
        }
    }
    AcquireSRWLockExclusive(&g_vxLock);
    std::unordered_map<void*, VxVsInfo>::iterator it = g_vxVsMap->find(vs);
    if (it != g_vxVsMap->end())
    {
        if (it->second.gsBrick == NULL)
        {
            it->second.gsBrick = gs;
            it->second.failedBrick = gs == NULL;
        }
        else if (gs != NULL)
        {
            gs->Release();
            gs = it->second.gsBrick;
        }
    }
    ReleaseSRWLockExclusive(&g_vxLock);
    return gs;
}

// ADR-0064 P4-1: the voxelizer's pixel shader with the brick bits (VXPS_GS + VXPS_BRICK), built the first time the bricks are on
static ID3D11PixelShader* pg_brick_ps(ID3D11Device* dev)
{
    static int tried = 0;
    if (g_pgBrickPs != NULL || tried || dev == NULL)
    {
        return g_pgBrickPs;
    }
    tried = 1;
    D3D_SHADER_MACRO m[3] = { { "VXPS_GS", "1" }, { "VXPS_BRICK", "1" }, { NULL, NULL } };
    ID3DBlob* blob = NULL;
    g_inCreateMagenta = 1;
    if (!cs_compile(dev, "voxel_occ_ps.hlsl", "ps_5_0", m, &blob) ||
        FAILED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &g_pgBrickPs)))
    {
        g_pgBrickPs = NULL;
        g_pgBrickFailed = 1;
        log_core("mgsvcs_core: probe GI bricks off (the voxelizer's brick pixel shader did not build)");
    }
    g_inCreateMagenta = 0;
    if (blob != NULL)
    {
        blob->Release();
    }
    return g_pgBrickPs;
}

static int vx_inverse4(const double* m, double* inv)
{
    double t[16];
    double det;
    t[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    t[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    t[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    t[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    t[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    t[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    t[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    t[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    t[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    t[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    t[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    t[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    t[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    t[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    t[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    t[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    det = m[0] * t[0] + m[1] * t[4] + m[2] * t[8] + m[3] * t[12];
    if (fabs(det) < 1e-12)
    {
        return 0;
    }
    for (int i = 0; i < 16; ++i)
    {
        inv[i] = t[i] / det;
    }
    return 1;
}

// Per camera (view matrix + eye): the private cVSScene for the GS path, the GS level table, and the 12 orthographic cVSScene copies
// of the 3-axis path. One entry serves every draw of a frame.
struct VxCam
{
    float key[20];
    DWORD tick;
    ID3D11Buffer* scene;
    float E[3];            // the origin of this camera's world - E frame (eye snapped to 8 m)
    ID3D11Buffer* gsCb;
    ID3D11Buffer* orgCb;   // voxel_occ_ps b11: origin cells per level (toroidal slots)
    ID3D11Buffer* axis[18];
};
static const size_t kVxCamSlots = 8;
static VxCam g_vxCam[kVxCamSlots];
static SRWLOCK g_vxCamLock = SRWLOCK_INIT;

static void vx_cam_release(VxCam& c)
{
    gi_release((IUnknown**)&c.scene);
    gi_release((IUnknown**)&c.gsCb);
    gi_release((IUnknown**)&c.orgCb);
    for (int i = 0; i < 18; ++i)
    {
        gi_release((IUnknown**)&c.axis[i]);
    }
}

static ID3D11Buffer* vx_make_cb(ID3D11Device* dev, const void* data, UINT bytes)
{
    D3D11_BUFFER_DESC bd = {};
    D3D11_SUBRESOURCE_DATA init = {};
    ID3D11Buffer* b = NULL;
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    init.pSysMem = data;
    if (FAILED(dev->CreateBuffer(&bd, &init, &b)))
    {
        b = NULL;
    }
    return b;
}

static void vx_mul4(const double* a, const double* b, double* out)
{
    for (int i = 0; i < 4; ++i)
    {
        for (int j = 0; j < 4; ++j)
        {
            double s = 0.0;
            for (int k = 0; k < 4; ++k)
            {
                s += a[i * 4 + k] * b[k * 4 + j];
            }
            out[i * 4 + j] = s;
        }
    }
}

// Returns the slot (under no lock: entries are only replaced after 1 s unused) or NULL.
static VxCam* vx_cam(ID3D11DeviceContext* ctx, ID3D11Buffer* source)
{
    float r[120];
    float key[20];
    VxCam* hit = NULL;
    if (source == NULL || (!load_scene_upload(ctx, source, r) && !load_scene_upload_any(source, r)))
    {
        InterlockedIncrement(&g_vxMissNoUpload);
        return NULL;
    }
    memcpy(key, r + 32, 16 * sizeof(float));
    memcpy(key + 16, r + 80, 4 * sizeof(float));
    AcquireSRWLockExclusive(&g_vxCamLock);
    for (size_t i = 0; i < kVxCamSlots && hit == NULL; ++i)
    {
        if (g_vxCam[i].scene != NULL && memcmp(g_vxCam[i].key, key, sizeof(key)) == 0)
        {
            hit = &g_vxCam[i];
            hit->tick = GetTickCount();
        }
    }
    if (hit == NULL)
    {
        DWORD now = GetTickCount();
        size_t oldest = 0;
        for (size_t i = 0; i < kVxCamSlots; ++i)
        {
            if (g_vxCam[i].scene == NULL)
            {
                oldest = i;
                break;
            }
            if (now - g_vxCam[i].tick > now - g_vxCam[oldest].tick)
            {
                oldest = i;
            }
        }
        ID3D11Device* dev = NULL;
        double v[16];
        double vi[16];
        ctx->GetDevice(&dev);
        for (int i = 0; i < 16; ++i)
        {
            v[i] = r[32 + i];   // m_view (cVSScene rows 8..11): world -> camera
        }
        if (dev != NULL && vx_inverse4(v, vi))
        {
            VxCam c = {};
            float E[3];
            float gsData[24];
            float w[120];
            double T[16] = {};
            double P[16];
            for (int k = 0; k < 3; ++k)
            {
                E[k] = floorf(r[80 + k] / 8.0f) * 8.0f;   // m_eyepos snapped to the coarsest cell
            }
            T[0] = T[5] = T[10] = T[15] = 1.0;
            T[3] = -E[0];
            T[7] = -E[1];
            T[11] = -E[2];
            vx_mul4(T, vi, P);
            memcpy(w, r, sizeof(w));
            for (int i = 0; i < 16; ++i)
            {
                w[i] = (float)T[i];        // m_projectionView: world -> world - E
                w[16 + i] = (float)P[i];   // m_projection: camera -> world - E
            }
            c.scene = vx_make_cb(dev, w, kSceneCbBytes);
            c.E[0] = E[0];
            c.E[1] = E[1];
            c.E[2] = E[2];
            for (int l = 0; l < kVxLevels; ++l)
            {
                float cell = kVxCell[l];
                for (int k = 0; k < 3; ++k)
                {
                    float o = floorf(r[80 + k] / cell) * cell - kVxDim[k] * cell * 0.5f;
                    gsData[l * 4 + k] = o - E[k];
                }
                gsData[l * 4 + 3] = cell;
            }
            c.gsCb = vx_make_cb(dev, gsData, sizeof(gsData));
            {
                int orgData[6][4];
                for (int l = 0; l < kVxLevels; ++l)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        orgData[l][k] = (int)floorf(r[80 + k] / kVxCell[l]) - (int)kVxDim[k] / 2;
                    }
                    orgData[l][3] = 0;
                }
                c.orgCb = vx_make_cb(dev, orgData, sizeof(orgData));
            }
            for (int l = 0; l < kVxLevels; ++l)
            {
                float cell = kVxCell[l];
                float S[3];
                float o[3];
                for (int k = 0; k < 3; ++k)
                {
                    S[k] = kVxDim[k] * cell;
                    o[k] = floorf(r[80 + k] / cell) * cell - S[k] * 0.5f;
                }
                for (int axis = 0; axis < 3; ++axis)
                {
                    double M[16] = {};
                    double PP[16];
                    if (axis == 2)
                    {
                        M[0] = 2.0 / S[0]; M[3] = -2.0 * o[0] / S[0] - 1.0;
                        M[5] = 2.0 / S[1]; M[7] = -2.0 * o[1] / S[1] - 1.0;
                        M[10] = 1.0 / S[2]; M[11] = -o[2] / S[2];
                    }
                    else if (axis == 0)
                    {
                        M[2] = 2.0 / S[2]; M[3] = -2.0 * o[2] / S[2] - 1.0;
                        M[5] = 2.0 / S[1]; M[7] = -2.0 * o[1] / S[1] - 1.0;
                        M[8] = 1.0 / S[0]; M[11] = -o[0] / S[0];
                    }
                    else
                    {
                        M[0] = 2.0 / S[0]; M[3] = -2.0 * o[0] / S[0] - 1.0;
                        M[6] = 2.0 / S[2]; M[7] = -2.0 * o[2] / S[2] - 1.0;
                        M[9] = 1.0 / S[1]; M[11] = -o[1] / S[1];
                    }
                    M[15] = 1.0;
                    vx_mul4(M, vi, PP);
                    memcpy(w, r, sizeof(w));
                    for (int i = 0; i < 16; ++i)
                    {
                        w[i] = (float)M[i];
                        w[16 + i] = (float)PP[i];
                    }
                    c.axis[l * 3 + axis] = vx_make_cb(dev, w, kSceneCbBytes);
                }
            }
            int good = c.scene != NULL && c.gsCb != NULL && c.orgCb != NULL;
            for (int i = 0; i < 18; ++i)
            {
                good = good && c.axis[i] != NULL;
            }
            if (good)
            {
                vx_cam_release(g_vxCam[oldest]);
                g_vxCam[oldest] = c;
                memcpy(g_vxCam[oldest].key, key, sizeof(key));
                g_vxCam[oldest].tick = now;
                hit = &g_vxCam[oldest];
            }
            else
            {
                vx_cam_release(c);
            }
        }
        if (dev != NULL)
        {
            dev->Release();
        }
    }
    ReleaseSRWLockExclusive(&g_vxCamLock);
    return hit;
}

static ID3D11PixelShader* vx_make_ps(ID3D11Device* dev, const char* macro)
{
    D3D_SHADER_MACRO m[2];
    ID3DBlob* blob = NULL;
    ID3D11PixelShader* ps = NULL;
    m[0].Name = macro;
    m[0].Definition = "1";
    m[1].Name = NULL;
    m[1].Definition = NULL;
    g_inCreateMagenta = 1;
    if (!cs_compile(dev, "voxel_occ_ps.hlsl", "ps_5_0", macro != NULL ? m : NULL, &blob) ||
        FAILED(g_origCreatePs(dev, blob->GetBufferPointer(), blob->GetBufferSize(), NULL, &ps)))
    {
        ps = NULL;
    }
    g_inCreateMagenta = 0;
    if (blob != NULL)
    {
        blob->Release();
    }
    return ps;
}

static int vx_prepare(ID3D11Device* dev)
{
    D3D11_RASTERIZER_DESC rd = {};
    D3D11_DEPTH_STENCIL_DESC dd = {};
    AcquireSRWLockExclusive(&g_vxLock);
    if (g_vxPrepared)
    {
        ReleaseSRWLockExclusive(&g_vxLock);
        return g_vxPsGs != NULL;
    }
    g_vxPrepared = 1;
    ReleaseSRWLockExclusive(&g_vxLock);
    g_vxPsGs = vx_make_ps(dev, "VXPS_GS");
    g_vxPsAxis = vx_make_ps(dev, NULL);
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dd.DepthEnable = FALSE;
    dd.StencilEnable = FALSE;
    for (int i = 0; i < 18 && g_vxPsAxis != NULL; ++i)
    {
        float v[4] = { (float)(i % 3), (float)(i / 3), 0.0f, 0.0f };
        g_vxAxisSettings[i] = vx_make_cb(dev, v, sizeof(v));
    }
    if (g_vxPsGs == NULL || g_vxPsAxis == NULL || FAILED(dev->CreateRasterizerState(&rd, &g_vxRs)) ||
        FAILED(dev->CreateDepthStencilState(&dd, &g_vxDss)))
    {
        g_vxPsGs = NULL;
        g_vxFailed = 1;
        log_core("mgsvcs_core: voxel probe disabled (shader or state build failed)");
        return 0;
    }
    log_core("mgsvcs_core: voxel probe compiled (6 levels, single-pass GS)");
    return 1;
}

// ADR-0044 B1: the ray triangles of one G-buffer draw when the voxel world is off or not ready (its re-issue is where they are
// normally streamed): Fox's VS once more with the private cVSScene that outputs world - E (vx_cam needs only Fox's camera upload,
// not the voxel grid), streamed out, nothing rasterized. GS-less draws only, as in the voxel path.
static void rt_only_draw(ID3D11DeviceContext* ctx, ID3D11Device* dev, ID3D11Buffer* foxVsCb, UINT count, UINT instances,
    UINT start, INT base, UINT startInstance, void* issue, int instanced)
{
    VxCam* cam = foxVsCb != NULL ? vx_cam(ctx, foxVsCb) : NULL;
    if (cam == NULL)
    {
        return;
    }
    ID3D11RasterizerState* rs = NULL;
    ID3D11GeometryShader* oldGs = NULL;
    D3D11_RASTERIZER_DESC rd = {};
    rd.CullMode = D3D11_CULL_BACK;   // a NULL state is the default (back-face culling)
    ctx->RSGetState(&rs);
    if (rs != NULL)
    {
        rs->GetDesc(&rd);
    }
    ctx->GSGetShader(&oldGs, NULL, NULL);
    const int kind = vx_vs_dynamic(t_lastVs) ? (rd.CullMode == D3D11_CULL_NONE ? 5 : 3) :   // 5: two-sided skinned (2026-10-21); 4: Fox's terrain (flag 1.25: the relief lift's only lids, 2026-10-20)
        (ground_terrain_kind((ID3D11VertexShader*)t_lastVs) == 1 ? 4 : (rd.CullMode == D3D11_CULL_NONE ? 2 : 1));
    ctx->VSSetConstantBuffers(2, 1, &cam->scene);
    rt_stream_draw(ctx, dev, cam->E, kind, issue, instanced, count, instances, start, base, startInstance);
    ctx->VSSetConstantBuffers(2, 1, &foxVsCb);
    ctx->GSSetShader(oldGs, NULL, 0);
    gi_release((IUnknown**)&oldGs);
    gi_release((IUnknown**)&rs);
}

// RT capture census (2026-10-20, log only): for one frame every ~600 ray passes, the G-buffer draws the ray capture skips (a VS
// that is not a registered static VS, or Fox's own tessellation) with their triangles, VS hash and whether the ground code knows
// the VS as terrain - to find what draws the very far terrain (human 2026-10-20: "the very far terrain still doesn't cast any
// shadows"). Log line "RT capture skipped".
static volatile LONG g_rtSkipProbe = 0;
struct RtSkipRow
{
    uint64_t vs;
    UINT tris;
    UINT draws;
    int terrain;
    int tess;
};
static RtSkipRow g_rtSkipRows[16] = {};
static SRWLOCK g_rtSkipLock = SRWLOCK_INIT;

static void rt_skip_note(ID3D11DeviceContext* ctx, UINT count, UINT instances, int instanced, int tess)
{
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = NULL;
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    int nrt = 0;
    for (int i = 0; i < 8; ++i)
    {
        nrt += rtv[i] != NULL;
        gi_release((IUnknown**)&rtv[i]);
    }
    const int gbuffer = nrt >= 3 && dsv != NULL;
    gi_release((IUnknown**)&dsv);
    if (!gbuffer)
    {
        return;
    }
    uint64_t h = 0;
    AcquireSRWLockShared(&g_classLock);
    if (g_vsHash != NULL)
    {
        std::unordered_map<void*, uint64_t>::const_iterator it = g_vsHash->find(t_lastVs);
        if (it != g_vsHash->end())
        {
            h = it->second;
        }
    }
    ReleaseSRWLockShared(&g_classLock);
    const UINT tris = count / 3 * (instanced ? (instances < 1 ? 1 : instances) : 1);
    const int terrain = ground_terrain_kind((ID3D11VertexShader*)t_lastVs);
    AcquireSRWLockExclusive(&g_rtSkipLock);
    int slot = -1;
    for (int i = 0; i < 16; ++i)
    {
        if (g_rtSkipRows[i].draws > 0 && g_rtSkipRows[i].vs == h && g_rtSkipRows[i].tess == tess)
        {
            slot = i;
            break;
        }
        if (slot < 0 && g_rtSkipRows[i].draws == 0)
        {
            slot = i;
        }
    }
    if (slot >= 0)
    {
        g_rtSkipRows[slot].vs = h;
        g_rtSkipRows[slot].tris += tris;
        g_rtSkipRows[slot].draws += 1;
        g_rtSkipRows[slot].terrain = terrain;
        g_rtSkipRows[slot].tess = tess;
    }
    ReleaseSRWLockExclusive(&g_rtSkipLock);
}

// rt_kick: the sampled frame's skipped draws, largest first (4), then the table is emptied
static void rt_skip_report(void)
{
    RtSkipRow rows[16];
    AcquireSRWLockExclusive(&g_rtSkipLock);
    memcpy(rows, g_rtSkipRows, sizeof(rows));
    memset(g_rtSkipRows, 0, sizeof(g_rtSkipRows));
    ReleaseSRWLockExclusive(&g_rtSkipLock);
    UINT total = 0;
    UINT draws = 0;
    for (int i = 0; i < 16; ++i)
    {
        total += rows[i].tris;
        draws += rows[i].draws;
    }
    char line[600];
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: RT capture skipped (one frame): %u G-buffer draws, %uk triangles",
        draws, total / 1000);
    for (int k = 0; k < 4 && n > 0; ++k)
    {
        int best = -1;
        for (int i = 0; i < 16; ++i)
        {
            if (rows[i].draws > 0 && (best < 0 || rows[i].tris > rows[best].tris))
            {
                best = i;
            }
        }
        if (best < 0)
        {
            break;
        }
        int m = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " | VS %016llx: %u draws, %uk tris%s%s", (unsigned long long)rows[best].vs,
            rows[best].draws, rows[best].tris / 1000, rows[best].terrain ? " (terrain)" : "", rows[best].tess ? " (Fox tessellation)" : "");
        n = m > 0 ? n + m : -1;
        rows[best].draws = 0;
    }
    log_core(line);
}

// Called after Fox's own DrawIndexed(Instanced). Cheap early outs first; the rest only for meshes of the G-buffer pass.
static void vx_after_draw(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT start, INT base, UINT startInstance,
    void* issue, int instanced)
{
    ID3D11RenderTargetView* rtv[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
    ID3D11DepthStencilView* dsv = NULL;
    ID3D11Device* dev = NULL;
    ID3D11HullShader* hs = NULL;
    int nrt = 0;
    const int vxOn = g_vxLive && !g_vxFailed;
    const int rtTris = g_rtLive && !g_rtFailed;   // ADR-0044 B1: the ray triangles do not need the voxel world
    if (rtTris && g_rtSkipProbe && t_lastVsCtx == ctx && t_lastVs != NULL && !vx_is_static_vs(t_lastVs))
    {
        rt_skip_note(ctx, count, instances, instanced, 0);   // RT capture census (log only)
    }
    if (!(vxOn || rtTris) || issue == NULL || g_origPSSet == NULL || t_lastVsCtx != ctx || t_lastVs == NULL ||
        t_lastPsCtx != ctx || t_lastPs == NULL || !vx_is_static_vs(t_lastVs))
    {
        return;
    }
    ctx->OMGetRenderTargets(8, rtv, &dsv);
    for (int i = 0; i < 8; ++i)
    {
        nrt += rtv[i] != NULL;
    }
    if (nrt >= 3 && dsv != NULL)
    {
        ctx->GetDevice(&dev);
        ctx->HSGetShader(&hs, NULL, NULL);
        ID3D11Buffer* oldVsCb = NULL;
        ctx->VSGetConstantBuffers(2, 1, &oldVsCb);
        VxCam* cam = vxOn && dev != NULL && vx_prepare(dev) && vx_ensure(dev) ? vx_cam(ctx, oldVsCb) : NULL;
        if (cam == NULL && rtTris && hs == NULL && dev != NULL)
        {
            rt_only_draw(ctx, dev, oldVsCb, count, instances, start, base, startInstance, issue, instanced);
        }
        else if (rtTris && hs != NULL && g_rtSkipProbe)
        {
            rt_skip_note(ctx, count, instances, instanced, 1);   // RT capture census: Fox's own tessellated draws are not captured
        }
        ID3D11GeometryShader* gs = (cam != NULL && hs == NULL) ? vx_get_gs(dev, t_lastVs) : NULL;
        if (cam != NULL && hs == NULL && gs == NULL)
        {
            InterlockedIncrement(&g_vxNoGs);
        }
        if (cam != NULL && (hs != NULL || gs != NULL))
        {
            ID3D11Buffer* oldPsCb = NULL;
            ID3D11Buffer* oldPsCb11 = NULL;
            ID3D11Buffer* oldGsCb = NULL;
            // ADR-0064 am. 14 (probe GI on): a bone-shader draw of an object that has kept its place and pose for 3 frames is
            // world, not a character (Mother Base's props use Fox's bone-weight mesh shaders)
            const int dynamic = vx_vs_dynamic(t_lastVs) && !(hs == NULL && !instanced && pg_bricks_on() &&
                pg_static_draw(ctx, count, start, base));
            ID3D11UnorderedAccessView* layer = dynamic ? g_vxDynUav : g_vxUav;
            if (dynamic)
            {
                InterlockedIncrement(&g_vxDynDraws);
            }
            ID3D11Buffer* oldDsCb = NULL;
            ID3D11GeometryShader* oldGs = NULL;
            ID3D11DomainShader* ds = NULL;
            ID3D11RasterizerState* oldRs = NULL;
            ID3D11DepthStencilState* oldDss = NULL;
            UINT oldRef = 0;
            D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
            UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            ID3D11PixelShader* foxPs = t_lastPs;
            ctx->RSGetViewports(&nvp, oldVp);
            ctx->RSGetState(&oldRs);
            ctx->OMGetDepthStencilState(&oldDss, &oldRef);
            ctx->PSGetConstantBuffers(12, 1, &oldPsCb);
            ctx->PSGetConstantBuffers(11, 1, &oldPsCb11);
            ctx->GSGetShader(&oldGs, NULL, NULL);
            ctx->GSGetConstantBuffers(12, 1, &oldGsCb);
            ctx->DSGetShader(&ds, NULL, NULL);
            if (ds != NULL)
            {
                ctx->DSGetConstantBuffers(2, 1, &oldDsCb);
            }
            ctx->RSSetState(g_vxRs);
            ctx->OMSetDepthStencilState(g_vxDss, 0);
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 0, 1, &layer, NULL);
            ctx->PSSetConstantBuffers(11, 1, &cam->orgCb);
            if (hs == NULL)
            {
                // ADR-0064 P4-1: with the probe GI on, static draws also write the bricks (levels 0-1 at 4x: viewports 3..5)
                ID3D11GeometryShader* gsB = (layer == g_vxUav && pg_bricks_on() && pg_ensure(dev) && pg_brick_ps(dev) != NULL) ?
                    vx_get_gs_brick(dev, t_lastVs) : NULL;
                D3D11_VIEWPORT vp[6];
                for (int i = 0; i < 6; ++i)
                {
                    int axis = i % 3;
                    float k = i >= 3 ? 4.0f : 1.0f;
                    vp[i].TopLeftX = 0.0f;
                    vp[i].TopLeftY = 0.0f;
                    vp[i].Width = (axis == 0 ? 128.0f : 128.0f) * k;
                    vp[i].Height = (axis == 1 ? 128.0f : 64.0f) * k;
                    vp[i].MinDepth = 0.0f;
                    vp[i].MaxDepth = 1.0f;
                }
                if (gsB != NULL)
                {
                    ID3D11UnorderedAccessView* uavs[2] = { layer, g_pgBrickUav };
                    ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 0, 2, uavs, NULL);
                    InterlockedIncrement(&g_pgBrickDraws);
                }
                g_origPSSet(ctx, gsB != NULL ? g_pgBrickPs : g_vxPsGs, NULL, 0);
                ctx->GSSetShader(gsB != NULL ? gsB : gs, NULL, 0);
                ctx->GSSetConstantBuffers(12, 1, &cam->gsCb);
                ctx->VSSetConstantBuffers(2, 1, &cam->scene);
                ctx->RSSetViewports(gsB != NULL ? 6 : 3, vp);
                if (instanced)
                {
                    reinterpret_cast<DrawIndexedInstancedFn>(issue)(ctx, count, instances, start, base, startInstance);
                }
                else
                {
                    reinterpret_cast<DrawIndexedFn>(issue)(ctx, count, start, base);
                }
                {
                    // ADR-0042: sun-shadow casters are static and one-sided (two-sided = leaf / grass cards: no ray sun shadow)
                    D3D11_RASTERIZER_DESC rd = {};
                    rd.CullMode = D3D11_CULL_BACK;   // a NULL state is the default (back-face culling)
                    if (oldRs != NULL)
                    {
                        oldRs->GetDesc(&rd);
                    }
                    const int kind = vx_vs_dynamic(t_lastVs) ? (rd.CullMode == D3D11_CULL_NONE ? 5 : 3) :   // 5: two-sided skinned (2026-10-21); 4: Fox's terrain (flag 1.25: the relief lift's only lids, 2026-10-20)
        (ground_terrain_kind((ID3D11VertexShader*)t_lastVs) == 1 ? 4 : (rd.CullMode == D3D11_CULL_NONE ? 2 : 1));
                    rt_stream_draw(ctx, dev, cam->E, kind, issue, instanced, count, instances, start, base, startInstance);
                }
            }
            else
            {
                g_origPSSet(ctx, g_vxPsAxis, NULL, 0);
                for (int i = 0; i < 18; ++i)
                {
                    int axis = i % 3;
                    D3D11_VIEWPORT vp = {};
                    vp.Width = 128.0f;
                    vp.Height = axis == 1 ? 128.0f : 64.0f;
                    vp.MaxDepth = 1.0f;
                    ctx->VSSetConstantBuffers(2, 1, &cam->axis[i]);
                    if (ds != NULL)
                    {
                        ctx->DSSetConstantBuffers(2, 1, &cam->axis[i]);
                    }
                    ctx->PSSetConstantBuffers(12, 1, &g_vxAxisSettings[i]);
                    ctx->RSSetViewports(1, &vp);
                    if (instanced)
                    {
                        reinterpret_cast<DrawIndexedInstancedFn>(issue)(ctx, count, instances, start, base, startInstance);
                    }
                    else
                    {
                        reinterpret_cast<DrawIndexedFn>(issue)(ctx, count, start, base);
                    }
                }
                InterlockedIncrement(&g_vxTess);
            }
            ctx->VSSetConstantBuffers(2, 1, &oldVsCb);
            if (ds != NULL)
            {
                ctx->DSSetConstantBuffers(2, 1, &oldDsCb);
            }
            ctx->GSSetShader(oldGs, NULL, 0);
            ctx->GSSetConstantBuffers(12, 1, &oldGsCb);
            ctx->PSSetConstantBuffers(12, 1, &oldPsCb);
            ctx->PSSetConstantBuffers(11, 1, &oldPsCb11);
            g_origPSSet(ctx, foxPs, NULL, 0);
            ctx->RSSetState(oldRs);
            ctx->OMSetDepthStencilState(oldDss, oldRef);
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(8, rtv, dsv, 0, 0, NULL, NULL);
            ctx->RSSetViewports(nvp, oldVp);
            InterlockedIncrement(&g_vxDraws);
            if (instanced)
            {
                InterlockedIncrement(&g_vxInstanced);
            }
            gi_release((IUnknown**)&oldPsCb);
            gi_release((IUnknown**)&oldPsCb11);
            gi_release((IUnknown**)&oldGsCb);
            gi_release((IUnknown**)&oldDsCb);
            gi_release((IUnknown**)&oldGs);
            gi_release((IUnknown**)&ds);
            gi_release((IUnknown**)&oldRs);
            gi_release((IUnknown**)&oldDss);
        }
        gi_release((IUnknown**)&oldVsCb);
    }
    gi_release((IUnknown**)&hs);
    if (dev != NULL)
    {
        dev->Release();
    }
    for (int i = 0; i < 8; ++i)
    {
        gi_release((IUnknown**)&rtv[i]);
    }
    gi_release((IUnknown**)&dsv);
}

// Voxel AO on Fox's ambient light (ADR-0038 step 3). Fox writes its whole ambient (probes + sky) into both full-res light buffers in
// one draw (BilateralUpscale2x2, 21753ba508632260) before any lamp or the sun is added. Right after that draw: density volume from the
// occupancy grid, 16 rays per half-res pixel through it, edge-aware blur, then a multiply-blend fullscreen pass into the same two
// targets. Lamps and the sun are never touched; GI on or off does not matter. Per frame, no history.
static ID3D11PixelShader* g_ambUpPs = NULL;
static ID3D11VertexShader* g_ambVs = NULL;
static ID3D11PixelShader* g_ambPs = NULL;
static ID3D11BlendState* g_ambBlend = NULL;
static ID3D11DepthStencilState* g_ambDss = NULL;
static ID3D11RasterizerState* g_ambRs = NULL;
static ID3D11ComputeShader* g_aoDensCs = NULL;
static ID3D11ComputeShader* g_aoRayCs = NULL;
static ID3D11ComputeShader* g_aoBlurCs = NULL;
static ID3D11Texture3D* g_densTex = NULL;
static ID3D11UnorderedAccessView* g_densUav = NULL;
static ID3D11Texture2D* g_aoTex[2] = { NULL, NULL };
static ID3D11UnorderedAccessView* g_aoUav[2] = { NULL, NULL };
static ID3D11ShaderResourceView* g_aoSrv[2] = { NULL, NULL };
static ID3D11Buffer* g_aoSizeCb = NULL;
static ID3D11Buffer* g_aoParamCb = NULL;
static ID3D11Buffer* g_aoApplyCb = NULL;
static UINT g_aoFullW = 0;
static UINT g_aoFullH = 0;
static int g_ambPrepared = 0;
static int g_ambFailed = 0;
static int g_ambLoggedPath = 0;
static ID3D11Buffer* g_ambSceneRing[8] = {};
static float g_ambSceneKey[8][20];
static size_t g_ambSceneNext = 0;
static __declspec(thread) int t_inAmb = 0;
static ID3D11ComputeShader* g_nfCs = NULL;        // voxel_nf_cs.hlsl
static ID3D11ComputeShader* g_nfBlurCs = NULL;    // voxel_nf_blur_cs.hlsl
static ID3D11ComputeShader* g_rtFillBlurCs = NULL;   // voxel_nf_blur_cs.hlsl FILL_HOLES: the ray-traced GI on its own (ADR-0044 B1)
static ID3D11ComputeShader* g_rtFillPyrCs = NULL;    // + FILL_PYRAMID: holes from the nearest rays ([lighting] rt_fill_nearest)
static ID3D11ComputeShader* g_rtFillSurfCs = NULL;   // + FILL_SURFACE: from the same surface first ([lighting] rt_fill_surface)
static ID3D11ComputeShader* g_s6GuessCs = NULL;      // rt_resolve_cs.hlsl S6_GUESS: S6 without the rays ([lighting] cloud_shade_ss)
static ID3D11Buffer* g_s6GuessCb = NULL;            // its b12 (the resolve's 12 floats)
static ID3D11PixelShader* g_ambNfMulPs = NULL;    // voxel_ao_apply_ps.hlsl AMB_NF_MUL
static ID3D11PixelShader* g_ambNfAddPs = NULL;    // voxel_ao_apply_ps.hlsl AMB_NF_ADD
static ID3D11BlendState* g_ambAddBlend = NULL;
static ID3D11Texture2D* g_nfTex[4] = {};          // raw B, raw R, blurred B, blurred R (half res, RGBA16F)
static ID3D11UnorderedAccessView* g_nfUav[4] = {};
static ID3D11ShaderResourceView* g_nfSrv[4] = {};
static ID3D11Buffer* g_nfParamCb = NULL;          // voxel_nf_cs b12 (32 bytes)
static ID3D11Buffer* g_nfApplyCb = NULL;          // apply b12: g_cam + g_nfa + g_lift (48 bytes)
static UINT g_nfW = 0;
static UINT g_nfH = 0;
static int g_nfFailed = 0;
static int g_nfLogged = 0;

static void amb_on_created(ID3D11PixelShader* ps)
{
    if (g_ambUpPs == NULL && ps != NULL)
    {
        g_ambUpPs = ps;
        g_ambUpPs->AddRef();
        log_core("mgsvcs_core: voxel AO found Fox's ambient upsample shader");
    }
}

static ID3DBlob* amb_compile(ID3D11Device* dev, const char* target, const char* macro)
{
    D3D_SHADER_MACRO m[2];
    ID3DBlob* blob = NULL;
    m[0].Name = macro;
    m[0].Definition = "1";
    m[1].Name = NULL;
    m[1].Definition = NULL;
    if (!cs_compile(dev, "voxel_ao_apply_ps.hlsl", target, m, &blob))
    {
        return NULL;
    }
    return blob;
}

static int amb_prepare(ID3D11Device* dev)
{
    D3D_SHADER_MACRO none[1];
    ID3DBlob* vsb;
    ID3DBlob* psb;
    D3D11_BLEND_DESC bd = {};
    D3D11_DEPTH_STENCIL_DESC dd = {};
    D3D11_RASTERIZER_DESC rd = {};
    if (g_ambPrepared)
    {
        return !g_ambFailed;
    }
    g_ambPrepared = 1;
    none[0].Name = NULL;
    none[0].Definition = NULL;
    g_aoDensCs = gi_compile_cs(dev, "voxel_dens_cs.hlsl", none);
    g_aoRayCs = gi_compile_cs(dev, "voxel_ao_cs.hlsl", none);
    g_aoBlurCs = gi_compile_cs(dev, "voxel_ao_blur_cs.hlsl", none);
    g_inCreateMagenta = 1;
    vsb = amb_compile(dev, "vs_5_0", "AMB_VS");
    psb = amb_compile(dev, "ps_5_0", "AMB_PS");
    if (vsb != NULL)
    {
        dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), NULL, &g_ambVs);
    }
    if (psb != NULL && g_origCreatePs != NULL)
    {
        g_origCreatePs(dev, psb->GetBufferPointer(), psb->GetBufferSize(), NULL, &g_ambPs);
    }
    g_inCreateMagenta = 0;
    if (vsb != NULL)
    {
        vsb->Release();
    }
    if (psb != NULL)
    {
        psb->Release();
    }
    bd.IndependentBlendEnable = TRUE;
    for (int i = 0; i < 2; ++i)
    {
        bd.RenderTarget[i].BlendEnable = TRUE;
        bd.RenderTarget[i].SrcBlend = D3D11_BLEND_ZERO;
        bd.RenderTarget[i].DestBlend = D3D11_BLEND_SRC_COLOR;   // dest * src
        bd.RenderTarget[i].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[i].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[i].DestBlendAlpha = D3D11_BLEND_ONE;    // alpha untouched
        bd.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    }
    dd.DepthEnable = FALSE;
    dd.StencilEnable = FALSE;
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    if (g_aoDensCs == NULL || g_aoRayCs == NULL || g_aoBlurCs == NULL || g_ambVs == NULL || g_ambPs == NULL ||
        FAILED(dev->CreateBlendState(&bd, &g_ambBlend)) || FAILED(dev->CreateDepthStencilState(&dd, &g_ambDss)) ||
        FAILED(dev->CreateRasterizerState(&rd, &g_ambRs)))
    {
        g_ambFailed = 1;
        log_core("mgsvcs_core: voxel AO disabled (shader or state build failed)");
        return 0;
    }
    log_core("mgsvcs_core: voxel AO compiled");
    {
        ID3DBlob* mb = amb_compile(dev, "ps_5_0", "AMB_NF_MUL");
        ID3DBlob* ab = amb_compile(dev, "ps_5_0", "AMB_NF_ADD");
        D3D11_BLEND_DESC ad = {};
        g_nfCs = gi_compile_cs(dev, "voxel_nf_cs.hlsl", none);
        g_nfBlurCs = gi_compile_cs(dev, "voxel_nf_blur_cs.hlsl", none);
        {
            const D3D_SHADER_MACRO fill[2] = { { "FILL_HOLES", "1" }, { NULL, NULL } };
            g_rtFillBlurCs = gi_compile_cs(dev, "voxel_nf_blur_cs.hlsl", fill);
            const D3D_SHADER_MACRO fillPyr[3] = { { "FILL_HOLES", "1" }, { "FILL_PYRAMID", "1" }, { NULL, NULL } };
            g_rtFillPyrCs = gi_compile_cs(dev, "voxel_nf_blur_cs.hlsl", fillPyr);
            const D3D_SHADER_MACRO fillSurf[4] = { { "FILL_HOLES", "1" }, { "FILL_PYRAMID", "1" }, { "FILL_SURFACE", "1" }, { NULL, NULL } };
            g_rtFillSurfCs = gi_compile_cs(dev, "voxel_nf_blur_cs.hlsl", fillSurf);
            const D3D_SHADER_MACRO s6g[2] = { { "S6_GUESS", "1" }, { NULL, NULL } };
            g_s6GuessCs = gi_compile_cs(dev, "rt_resolve_cs.hlsl", s6g);
        }
        g_inCreateMagenta = 1;
        if (mb != NULL && g_origCreatePs != NULL)
        {
            g_origCreatePs(dev, mb->GetBufferPointer(), mb->GetBufferSize(), NULL, &g_ambNfMulPs);
        }
        if (ab != NULL && g_origCreatePs != NULL)
        {
            g_origCreatePs(dev, ab->GetBufferPointer(), ab->GetBufferSize(), NULL, &g_ambNfAddPs);
        }
        g_inCreateMagenta = 0;
        if (mb != NULL)
        {
            mb->Release();
        }
        if (ab != NULL)
        {
            ab->Release();
        }
        ad.IndependentBlendEnable = TRUE;
        for (int i = 0; i < 2; ++i)
        {
            ad.RenderTarget[i].BlendEnable = TRUE;
            ad.RenderTarget[i].SrcBlend = D3D11_BLEND_ONE;    // dest + src
            ad.RenderTarget[i].DestBlend = D3D11_BLEND_ONE;
            ad.RenderTarget[i].BlendOp = D3D11_BLEND_OP_ADD;
            ad.RenderTarget[i].SrcBlendAlpha = D3D11_BLEND_ZERO;
            ad.RenderTarget[i].DestBlendAlpha = D3D11_BLEND_ONE;
            ad.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            ad.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        }
        if (g_nfCs == NULL || g_nfBlurCs == NULL || g_ambNfMulPs == NULL || g_ambNfAddPs == NULL ||
            FAILED(dev->CreateBlendState(&ad, &g_ambAddBlend)))
        {
            g_nfFailed = 1;
            log_core("mgsvcs_core: near-field ambient disabled (shader build failed), the plain voxel AO stays");
        }
        else
        {
            log_core("mgsvcs_core: near-field ambient compiled");
        }
    }
    return 1;
}

static int nf_ensure(ID3D11Device* dev, UINT w, UINT h)
{
    int ok = 1;
    if (g_nfFailed)
    {
        return 0;
    }
    if (g_nfW == w && g_nfH == h && g_nfTex[0] != NULL)
    {
        return 1;
    }
    for (int i = 0; i < 4; ++i)
    {
        gi_release((IUnknown**)&g_nfSrv[i]);
        gi_release((IUnknown**)&g_nfUav[i]);
        gi_release((IUnknown**)&g_nfTex[i]);
    }
    for (int i = 0; i < 4 && ok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_nfTex[i])) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_nfTex[i], NULL, &g_nfUav[i])) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_nfTex[i], NULL, &g_nfSrv[i]));
    }
    if (ok && g_nfParamCb == NULL)
    {
        D3D11_BUFFER_DESC cb = {};
        cb.ByteWidth = 32;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BUFFER_DESC cbNf = cb;
        cbNf.ByteWidth = 48;   // + g_nf3 (model sky switch)
        // the apply buffer: g_cam + g_nfa + g_lift (ADR-0044 A2 step 3, the deliberate interior lift)
        ok = SUCCEEDED(dev->CreateBuffer(&cbNf, NULL, &g_nfParamCb)) && SUCCEEDED(dev->CreateBuffer(&cbNf, NULL, &g_nfApplyCb));
        D3D11_BUFFER_DESC cbS6 = cb;
        cbS6.ByteWidth = 64;   // the resolve's b12 (+ g_rtP3)
        if (ok && FAILED(dev->CreateBuffer(&cbS6, NULL, &g_s6GuessCb)))
        {
            g_s6GuessCb = NULL;   // S6 without the rays stays off; the band is fine
        }
    }
    if (!ok)
    {
        g_nfFailed = 1;
        log_core("mgsvcs_core: near-field ambient disabled (target creation failed)");
        return 0;
    }
    g_nfW = w;
    g_nfH = h;
    return 1;
}

static int amb_ensure_targets(ID3D11Device* dev, UINT fullW, UINT fullH)
{
    UINT w = (fullW + 1) / 2;
    UINT h = (fullH + 1) / 2;
    int ok = 1;
    if (g_aoFullW == fullW && g_aoFullH == fullH && g_aoTex[0] != NULL && g_densTex != NULL)
    {
        return 1;
    }
    for (int i = 0; i < 2; ++i)
    {
        gi_release((IUnknown**)&g_aoSrv[i]);
        gi_release((IUnknown**)&g_aoUav[i]);
        gi_release((IUnknown**)&g_aoTex[i]);
    }
    gi_release((IUnknown**)&g_aoSizeCb);
    for (int i = 0; i < 2 && ok; ++i)
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&td, NULL, &g_aoTex[i])) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_aoTex[i], NULL, &g_aoUav[i])) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_aoTex[i], NULL, &g_aoSrv[i]));
    }
    if (ok && g_densTex == NULL)
    {
        D3D11_TEXTURE3D_DESC td = {};
        D3D11_SAMPLER_DESC sd = {};
        td.Width = 128;
        td.Height = 64;
        td.Depth = 768;   // 6 levels stacked along z
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(dev->CreateTexture3D(&td, NULL, &g_densTex)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(g_densTex, NULL, &g_densUav)) &&
            SUCCEEDED(dev->CreateShaderResourceView(g_densTex, NULL, &g_densSrv)) &&
            SUCCEEDED(dev->CreateSamplerState(&sd, &g_aoSmp));
    }
    if (ok)
    {
        D3D11_BUFFER_DESC cb = {};
        D3D11_SUBRESOURCE_DATA init = {};
        float v[4] = { (float)w, (float)h, (float)fullW, (float)fullH };
        cb.ByteWidth = sizeof(v);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        init.pSysMem = v;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, &init, &g_aoSizeCb));
    }
    if (ok && g_aoParamCb == NULL)
    {
        D3D11_BUFFER_DESC cb = {};
        cb.ByteWidth = 16;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ok = SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_aoParamCb)) && SUCCEEDED(dev->CreateBuffer(&cb, NULL, &g_aoApplyCb));
    }
    if (!ok)
    {
        g_ambFailed = 1;
        log_core("mgsvcs_core: voxel AO disabled (target creation failed)");
        return 0;
    }
    g_aoFullW = fullW;
    g_aoFullH = fullH;
    return 1;
}

// The full-res depth among the pixel shader's SRVs (the upsample reads it): largest D32/D24-style texture.
static ID3D11ShaderResourceView* amb_find_depth(ID3D11DeviceContext* ctx, UINT* w, UINT* h)
{
    ID3D11ShaderResourceView* srvs[8] = {};
    ID3D11ShaderResourceView* best = NULL;
    UINT bestW = 0;
    ctx->PSGetShaderResources(0, 8, srvs);
    for (int i = 0; i < 8; ++i)
    {
        ID3D11Resource* res = NULL;
        if (srvs[i] == NULL)
        {
            continue;
        }
        srvs[i]->GetResource(&res);
        if (res != NULL)
        {
            ID3D11Texture2D* tex = NULL;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
            {
                D3D11_TEXTURE2D_DESC td = {};
                tex->GetDesc(&td);
                // decide by the VIEW format: Fox's depth is R32G8X24 (D32 + stencil), bound twice: depth view and stencil view
                D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
                srvs[i]->GetDesc(&vd);
                if ((vd.Format == DXGI_FORMAT_R32_FLOAT || vd.Format == DXGI_FORMAT_R24_UNORM_X8_TYPELESS ||
                        vd.Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS) &&
                    td.Width >= 1280 && td.Width > bestW)
                {
                    bestW = td.Width;
                    *w = td.Width;
                    *h = td.Height;
                    if (best != NULL)
                    {
                        best->Release();
                    }
                    best = srvs[i];
                    best->AddRef();
                }
                tex->Release();
            }
            res->Release();
        }
        srvs[i]->Release();
    }
    return best;
}

// Scene constants for the compute passes. The upsample's own PS b2 when it holds the INVERSE view (deferred style, like the
// combine): used as is, exactly this frame. Otherwise a copy with the view matrix inverted. Returns an AddRef'd buffer (or NULL)
// and the CPU copy of the constants.
static ID3D11Buffer* amb_scene(ID3D11DeviceContext* ctx, float* r)
{
    ID3D11Buffer* bound = NULL;
    ctx->PSGetConstantBuffers(2, 1, &bound);
    if (bound == NULL)
    {
        return NULL;
    }
    if (!is_scene_cb(bound) || (!load_scene_upload(ctx, bound, r) && !load_scene_upload_any(bound, r)))
    {
        bound->Release();
        return NULL;
    }
    float d = fabsf(r[35] - r[80]) + fabsf(r[39] - r[81]) + fabsf(r[43] - r[82]);
    if (d < 0.5f)
    {
        if (!g_ambLoggedPath)
        {
            g_ambLoggedPath = 1;
            log_core("mgsvcs_core: voxel AO uses the upsample pass's own scene constants (inverse view)");
        }
        return bound;   // deferred-style: rows 8..10 already hold camera -> world
    }
    bound->Release();
    {
        float key[20];
        double v[16];
        double vi[16];
        ID3D11Device* dev = NULL;
        ID3D11Buffer* out = NULL;
        float w[120];
        memcpy(key, r + 32, 16 * sizeof(float));
        memcpy(key + 16, r + 80, 4 * sizeof(float));
        for (size_t i = 0; i < 8; ++i)
        {
            if (g_ambSceneRing[i] != NULL && memcmp(g_ambSceneKey[i], key, sizeof(key)) == 0)
            {
                g_ambSceneRing[i]->AddRef();
                return g_ambSceneRing[i];
            }
        }
        for (int i = 0; i < 16; ++i)
        {
            v[i] = r[32 + i];
        }
        if (!vx_inverse4(v, vi))
        {
            return NULL;
        }
        memcpy(w, r, sizeof(w));
        for (int i = 0; i < 16; ++i)
        {
            w[32 + i] = (float)vi[i];
        }
        ctx->GetDevice(&dev);
        if (dev != NULL)
        {
            D3D11_BUFFER_DESC bd = {};
            D3D11_SUBRESOURCE_DATA init = {};
            bd.ByteWidth = kSceneCbBytes;
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            init.pSysMem = w;
            if (SUCCEEDED(dev->CreateBuffer(&bd, &init, &out)) && out != NULL)
            {
                size_t slot = g_ambSceneNext;
                g_ambSceneNext = (g_ambSceneNext + 1) % 8;
                if (g_ambSceneRing[slot] != NULL)
                {
                    g_ambSceneRing[slot]->Release();
                }
                g_ambSceneRing[slot] = out;
                memcpy(g_ambSceneKey[slot], key, sizeof(key));
                out->AddRef();
            }
            dev->Release();
        }
        if (!g_ambLoggedPath)
        {
            g_ambLoggedPath = 1;
            log_core("mgsvcs_core: voxel AO builds its own inverse view from the upsample pass's scene constants");
        }
        return out;
    }
}

static int g_ambLoggedMiss = 0;
static int g_ambLoggedSeen = 0;

// One-time explanation of why the ambient AO could not run (what the upsample pass really binds).
static void amb_log_miss(ID3D11DeviceContext* ctx, int haveDepth, int haveScene)
{
    char line[256];
    ID3D11ShaderResourceView* srvs[8] = {};
    ID3D11Buffer* b2 = NULL;
    D3D11_BUFFER_DESC bd = {};
    if (g_ambLoggedMiss)
    {
        return;
    }
    g_ambLoggedMiss = 1;
    sprintf_s(line, sizeof(line), "mgsvcs_core: voxel AO cannot run: depth found=%d scene constants found=%d", haveDepth, haveScene);
    log_core(line);
    ctx->PSGetShaderResources(0, 8, srvs);
    for (int i = 0; i < 8; ++i)
    {
        if (srvs[i] == NULL)
        {
            continue;
        }
        ID3D11Resource* res = NULL;
        srvs[i]->GetResource(&res);
        if (res != NULL)
        {
            ID3D11Texture2D* tex = NULL;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex != NULL)
            {
                D3D11_TEXTURE2D_DESC td = {};
                tex->GetDesc(&td);
                D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
                srvs[i]->GetDesc(&vd);
                sprintf_s(line, sizeof(line), "mgsvcs_core: voxel AO upsample pass t%d = %ux%u format %d view %d", i, td.Width, td.Height, (int)td.Format, (int)vd.Format);
                log_core(line);
                tex->Release();
            }
            res->Release();
        }
        srvs[i]->Release();
    }
    ctx->PSGetConstantBuffers(2, 1, &b2);
    if (b2 != NULL)
    {
        b2->GetDesc(&bd);
        sprintf_s(line, sizeof(line), "mgsvcs_core: voxel AO upsample pass b2 = %u bytes", bd.ByteWidth);
        log_core(line);
        b2->Release();
    }
    else
    {
        log_core("mgsvcs_core: voxel AO upsample pass has no b2");
    }
}

static void amb_after_draw(ID3D11DeviceContext* ctx)
{
    ID3D11ShaderResourceView* depth;
    ID3D11ShaderResourceView* normal = NULL;
    ID3D11Device* dev = NULL;
    ID3D11Buffer* scene;
    UINT fw = 0;
    UINT fh = 0;
    float r[120];
    if (g_ambUpPs != NULL && !t_inAmb && t_lastPsCtx == ctx && t_lastPs == g_ambUpPs)
    {
        menu_mode_marker(ctx);   // ADR-0040 U2: every frame, all modes (the voxel passes below may be off)
        snap_light_buffer(ctx, "UPSAMPLE");   // ADR-0040 U2b: Fox's ambient, before our passes
    }
    // the voxel passes, and / or the ray-traced GI on its own (ADR-0044 B1: no voxel band; rt_resolve stand-alone), and / or the
    // atmosphere's sky model, which the sky dome, clouds, fog and sunlight colour read (it is computed here, nowhere else)
    const int vxWork = g_vxLive && (g_vxAoLive || g_vxGiLive || (g_llsLive > 0 && g_llsVoxel > 0.0f)) && g_vxSrv != NULL;
    const int rtWork = g_rtLive && g_rtLight && !g_rtFailed;
    if (!(vxWork || rtWork || g_atmoSkyOn) || g_ambFailed || t_inAmb || g_ambUpPs == NULL || t_lastPsCtx != ctx ||
        t_lastPs != g_ambUpPs || g_origPSSet == NULL)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_giLock);
    normal = g_giNormalSrv;
    if (normal != NULL)
    {
        normal->AddRef();
    }
    ReleaseSRWLockExclusive(&g_giLock);
    t_inAmb = 1;
    if (g_lampUav != NULL)
    {
        const UINT zl[4] = { 0, 0, 0, 0 };
        ctx->ClearUnorderedAccessViewUint(g_lampUav, zl);   // new frame: no lamp yet
        InterlockedExchange(&g_lampNext[0], 0);
        InterlockedExchange(&g_lampNext[1], 0);
        InterlockedExchange(&g_lampNext[2], 0);
        InterlockedExchange(&g_lampNext[3], 0);
    }
    if (!g_ambLoggedSeen)
    {
        g_ambLoggedSeen = 1;
        log_core("mgsvcs_core: voxel AO saw Fox's ambient upsample draw");
    }
    depth = amb_find_depth(ctx, &fw, &fh);
    scene = depth != NULL ? amb_scene(ctx, r) : NULL;
    if (depth == NULL || scene == NULL)
    {
        amb_log_miss(ctx, depth != NULL, scene != NULL);
    }
    ctx->GetDevice(&dev);
    if (depth != NULL && scene != NULL && dev != NULL && amb_prepare(dev) && amb_ensure_targets(dev, fw, fh))
    {
        const int ao = vxWork && g_vxAoLive && normal != NULL;
        const int nf = ao && g_nfLive && !g_nfFailed && nf_ensure(dev, (fw + 1) / 2, (fh + 1) / 2);
        // ADR-0044 B1: without the voxel band the ray result goes through its own resolve + hole-filling blur into the band's
        // blurred targets, and the band's apply pass (mix 0: Fox's ambient x the ray ratio) puts it on the light buffer
        const int rtOnly = !nf && rtWork && normal != NULL && !g_nfFailed && g_rtFillBlurCs != NULL &&
            nf_ensure(dev, (fw + 1) / 2, (fh + 1) / 2);
        int rtApplied = 0;
        int s6Applied = 0;   // S6 without the rays: the band's targets hold Fox's ambient re-coloured, no ray light
        ProfQuery apq;
        int apr = prof_begin(ctx, PROF_VXAO, &apq);
        // --- compute: density volume, rays, blur ---
        ID3D11ComputeShader* oldCs = NULL;
        ID3D11ClassInstance* oldInst[16];
        UINT oldInstCount = 16;
        ID3D11Buffer* oldCb[3] = { NULL, NULL, NULL };   // b2, b12, b13
        ID3D11ShaderResourceView* oldSrv[6] = {};
        ID3D11SamplerState* oldSmp = NULL;
        ID3D11UnorderedAccessView* oldUav = NULL;
        ID3D11ShaderResourceView* nullSrv[6] = {};
        ID3D11UnorderedAccessView* nullUav = NULL;
        ID3D11ShaderResourceView* srv[6];
        float ap[4];
        float cam[4];
        const UINT hw = (fw + 1) / 2;
        const UINT hh = (fh + 1) / 2;
        ap[0] = g_vxAoStrength;
        ap[1] = g_vxAoRadius;
        ap[2] = g_vxAoPower;
        ap[3] = 3.0f;
        cam[0] = r[86];
        cam[1] = r[87];
        cam[2] = 0.7f;   // share of the darkening applied to ambient specular
        cam[3] = (g_vxGiLive && g_vxLightLive) ? g_vxAmbKeep : 0.0f;   // Fox probe ambient kept while RTGI runs
        ctx->UpdateSubresource(g_aoParamCb, 0, NULL, ap, 0, 0);
        ctx->UpdateSubresource(g_aoApplyCb, 0, NULL, cam, 0, 0);
        ctx->CSGetShader(&oldCs, oldInst, &oldInstCount);
        ctx->CSGetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSGetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSGetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSGetShaderResources(0, 6, oldSrv);
        ctx->CSGetSamplers(0, 1, &oldSmp);
        ctx->CSGetUnorderedAccessViews(0, 1, &oldUav);
        // density
        for (int i = 0; i < 6; ++i)
        {
            srv[i] = NULL;
        }
        if (vxWork)
        {
            srv[3] = g_vxDynSrv;
            srv[4] = g_vxSrv;
            ctx->CSSetShaderResources(0, 6, srv);
            ctx->CSSetConstantBuffers(2, 1, &scene);
            ctx->CSSetShader(g_aoDensCs, NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 1, &g_densUav, NULL);
            ctx->Dispatch(128 / 4, 64 / 4, 768 / 4);
            ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
            ctx->CSSetShaderResources(0, 6, nullSrv);
            g_densTick = GetTickCount();
        }
        // ADR-0030 extended stage 3: the model sky (Hillaire LUTs) matched to Fox's sky map, for the sky light below
        cloudlight_shadow_run(ctx, scene, r + 80);   // ADR-0044 B2: the clouds' shadow map, before the sun pass reads it
        const int atmoSky = atmo_sky_run(ctx, (g_skyMapSrv != NULL && g_skyObjCopy != NULL &&
            GetTickCount() - g_skyCapTick < 500) ? g_skyMapSrv : NULL, g_aoSmp) && atmo_sky_for_light();
        ctx->CSSetConstantBuffers(2, 1, &scene);
        rt_prep(ctx, depth, normal, fw, fh);   // ADR-0042 1b: ray test pixel inputs (b2 = scene bound above)
        // S6 without the rays (Lighting v1, [lighting] cloud_shade_ss): Global illumination not RAY TRACED, our clouds drawing
        const int s6g = !nf && !rtOnly && !ao && normal != NULL && g_cloudShade && g_cloudShadeSs && atmoSky &&
            clouds_drawing() && g_atmo.day > 0.0f && g_s6GuessCs != NULL && g_s6GuessCb != NULL && g_cloudAmbShared != NULL &&
            g_atmoStateSrv != NULL && g_skyMapSrv != NULL && g_skyObjCopy != NULL && GetTickCount() - g_skyCapTick < 500 &&
            nf_ensure(dev, hw, hh);
        if (nf)
        {
            // near-field traced ambient (voxel_nf_cs.hlsl) + its blur; replaces the AO rays
            ID3D11ShaderResourceView* oldHi[4] = { NULL, NULL, NULL, NULL };   // t6..t9
            ID3D11ShaderResourceView* nullHi[4] = { NULL, NULL, NULL, NULL };
            ID3D11ShaderResourceView* hi[4] = { NULL, NULL, NULL, NULL };
            ID3D11UnorderedAccessView* oldUav2 = NULL;
            ID3D11UnorderedAccessView* nullUav2[2] = { NULL, NULL };
            ID3D11Buffer* oldCb10 = NULL;
            DWORD now = GetTickCount();
            int skyOk = g_skyMapSrv != NULL && g_skyObjCopy != NULL && now - g_skyCapTick < 500;
            int litOk = g_vxLightLive && g_vlEyeValid && g_vl2Srv != NULL && now - g_vxLitTick < 500;
            float np[12] = { g_nfReach, 40.0f, 64.0f, skyOk ? 1.0f : 0.0f, g_vlEye[0], g_vlEye[1], g_vlEye[2], litOk ? 1.0f : 0.0f,
                atmoSky ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };   // [8]: the sky light reads the model sky (t11)
            ctx->UpdateSubresource(g_nfParamCb, 0, NULL, np, 0, 0);
            ctx->CSGetShaderResources(6, 4, oldHi);
            ctx->CSGetUnorderedAccessViews(1, 1, &oldUav2);
            ctx->CSGetConstantBuffers(10, 1, &oldCb10);
            ctx->CSSetConstantBuffers(2, 1, &scene);
            ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
            ctx->CSSetConstantBuffers(12, 1, &g_nfParamCb);
            ctx->CSSetConstantBuffers(13, 1, &g_aoSizeCb);
            srv[0] = depth;
            srv[1] = normal;
            srv[2] = NULL;
            srv[3] = NULL;
            srv[4] = NULL;
            srv[5] = g_densSrv;
            hi[0] = litOk ? g_vl2Srv : NULL;
            hi[3] = skyOk ? g_skyMapSrv : NULL;
            ctx->CSSetShaderResources(0, 6, srv);
            ctx->CSSetShaderResources(6, 4, hi);
            ctx->CSSetShaderResources(11, 1, &g_atmoStateSrv);
            ctx->CSSetSamplers(0, 1, &g_aoSmp);
            ctx->CSSetShader(g_nfCs, NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 2, &g_nfUav[0], NULL);
            ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
            {
                ID3D11ShaderResourceView* null1 = NULL;
                ctx->CSSetShaderResources(11, 1, &null1);
            }
            ctx->CSSetUnorderedAccessViews(0, 2, nullUav2, NULL);
            ctx->CSSetShaderResources(0, 6, nullSrv);
            ctx->CSSetShaderResources(6, 4, nullHi);
            // ADR-0042 1d-a: the hardware ray pass's sky visibility in place of the voxel band's sky part (where it is valid)
            ID3D11ShaderResourceView* const* nfIn = rt_resolve(ctx, depth, normal, g_nfSrv[0], g_nfSrv[1], skyOk ? g_skyMapSrv : NULL,
                hw, hh, atmoSky) ? g_rtResSrv : g_nfSrv;
            ctx->CSSetConstantBuffers(12, 1, &g_nfParamCb);
            srv[0] = depth;
            srv[1] = normal;
            srv[2] = nfIn[0];
            srv[3] = nfIn[1];
            srv[5] = NULL;
            ctx->CSSetShaderResources(0, 6, srv);
            ctx->CSSetShader(g_nfBlurCs, NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 2, &g_nfUav[2], NULL);
            ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
            ctx->CSSetUnorderedAccessViews(0, 2, nullUav2, NULL);
            snap_voxel_nf(ctx, scene, np);   // ADR-0040 U2c: voxel world + near-field outputs for the offline replay
            ctx->CSSetShaderResources(0, 6, nullSrv);
            ctx->CSSetShaderResources(6, 4, oldHi);
            ctx->CSSetUnorderedAccessViews(1, 1, &oldUav2, NULL);
            ctx->CSSetConstantBuffers(10, 1, &oldCb10);
            for (int i = 0; i < 4; ++i)
            {
                gi_release((IUnknown**)&oldHi[i]);
            }
            gi_release((IUnknown**)&oldUav2);
            gi_release((IUnknown**)&oldCb10);
            g_nfRanTick = now;
            if (!g_nfLogged)
            {
                g_nfLogged = 1;
                log_core("mgsvcs_core: near-field ambient ran (first)");
            }
        }
        else if (rtOnly)
        {
            // ADR-0044 B1: the ray-traced GI (sky + bounce) without the voxel band
            ID3D11Buffer* oldCb10 = NULL;
            ID3D11UnorderedAccessView* nullUav2[2] = { NULL, NULL };
            ID3D11ShaderResourceView* oldHi[4] = { NULL, NULL, NULL, NULL };   // t6..t9 (the resolve uses t6 and t9)
            ID3D11UnorderedAccessView* oldUav2 = NULL;                        // u1 (the caller saves u0 only)
            const int skyOk = g_skyMapSrv != NULL && g_skyObjCopy != NULL && GetTickCount() - g_skyCapTick < 500;
            ctx->CSGetConstantBuffers(10, 1, &oldCb10);
            ctx->CSGetShaderResources(6, 4, oldHi);
            ctx->CSGetUnorderedAccessViews(1, 1, &oldUav2);
            ctx->CSSetConstantBuffers(2, 1, &scene);
            ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
            ctx->CSSetConstantBuffers(13, 1, &g_aoSizeCb);
            ctx->CSSetSamplers(0, 1, &g_aoSmp);
            if (rt_resolve(ctx, depth, normal, NULL, NULL, skyOk ? g_skyMapSrv : NULL, hw, hh, atmoSky))
            {
                ID3D11ShaderResourceView* pyr = g_rtFillPyrCs != NULL ? rt_fill_pyramid(ctx) : NULL;   // S3 follow-up
                srv[0] = depth;
                srv[1] = normal;
                srv[2] = g_rtResSrv[0];
                srv[3] = g_rtResSrv[1];
                srv[4] = pyr;
                srv[5] = NULL;
                ctx->CSSetConstantBuffers(2, 1, &scene);
                ctx->CSSetConstantBuffers(13, 1, &g_aoSizeCb);
                ctx->CSSetShaderResources(0, 6, srv);
                ctx->CSSetSamplers(0, 1, &g_aoSmp);
                ID3D11ComputeShader* fillCs = pyr == NULL ? g_rtFillBlurCs :
                    (g_rtFillSurface && g_rtFillSurfCs != NULL ? g_rtFillSurfCs : g_rtFillPyrCs);   // RTGI v2 trail fix
                ctx->CSSetShader(fillCs, NULL, 0);
                ctx->CSSetUnorderedAccessViews(0, 2, &g_nfUav[2], NULL);
                ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
                ctx->CSSetUnorderedAccessViews(0, 2, nullUav2, NULL);
                ctx->CSSetShaderResources(0, 6, nullSrv);
                rtApplied = 1;
            }
            ctx->CSSetConstantBuffers(10, 1, &oldCb10);
            ctx->CSSetShaderResources(6, 4, oldHi);
            ctx->CSSetUnorderedAccessViews(1, 1, &oldUav2, NULL);
            gi_release((IUnknown**)&oldCb10);
            for (int i = 0; i < 4; ++i)
            {
                gi_release((IUnknown**)&oldHi[i]);
            }
            gi_release((IUnknown**)&oldUav2);
        }
        else if (s6g)
        {
            // S6 without the rays: Fox's ambient re-coloured to the sky under our clouds (rt_resolve_cs.hlsl S6_GUESS), written
            // straight into the band's blurred targets; the apply pass below multiplies Fox's ambient by it (mix 0)
            ID3D11Buffer* oldCb10 = NULL;
            ID3D11ShaderResourceView* oldT8[4] = { NULL, NULL, NULL, NULL };   // t8..t11
            ID3D11UnorderedAccessView* oldUav2 = NULL;                        // u1 (the caller saves u0 only)
            ID3D11UnorderedAccessView* nullUav2[2] = { NULL, NULL };
            ctx->CSGetConstantBuffers(10, 1, &oldCb10);
            ctx->CSGetShaderResources(8, 4, oldT8);
            ctx->CSGetUnorderedAccessViews(1, 1, &oldUav2);
            // b12 as the resolve's: P = (reach 0, sky map valid, model sky, takeover 0), P2 = (stand-alone, no hand-back, no
            // fill pyramid, S6)
            // (P3.x: Fox's day factor, S3 at night; this pass only runs by day)
            const float gc[16] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f,
                g_rtNightSky ? (g_atmo.day > 1.0f ? 1.0f : g_atmo.day) : 1.0f, g_cloudShadeLevel ? 1.0f : 0.0f, 0.0f, 0.0f };
            ctx->UpdateSubresource(g_s6GuessCb, 0, NULL, gc, 0, 0);
            ID3D11ShaderResourceView* t8[4] = { g_cloudAmbShared, g_skyMapSrv, NULL, g_atmoStateSrv };
            srv[0] = depth;
            srv[1] = normal;
            srv[2] = NULL;
            srv[3] = NULL;
            srv[4] = NULL;
            srv[5] = NULL;
            ctx->CSSetConstantBuffers(2, 1, &scene);
            ctx->CSSetConstantBuffers(10, 1, &g_skyObjCopy);
            ctx->CSSetConstantBuffers(12, 1, &g_s6GuessCb);
            ctx->CSSetConstantBuffers(13, 1, &g_aoSizeCb);
            ctx->CSSetShaderResources(0, 6, srv);
            ctx->CSSetShaderResources(8, 4, t8);
            ctx->CSSetSamplers(0, 1, &g_aoSmp);
            ctx->CSSetShader(g_s6GuessCs, NULL, 0);
            ctx->CSSetUnorderedAccessViews(0, 2, &g_nfUav[2], NULL);
            ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
            ctx->CSSetUnorderedAccessViews(0, 2, nullUav2, NULL);
            ctx->CSSetShaderResources(0, 6, nullSrv);
            ctx->CSSetShaderResources(8, 4, oldT8);
            ctx->CSSetUnorderedAccessViews(1, 1, &oldUav2, NULL);
            ctx->CSSetConstantBuffers(10, 1, &oldCb10);
            gi_release((IUnknown**)&oldCb10);
            for (int i = 0; i < 4; ++i)
            {
                gi_release((IUnknown**)&oldT8[i]);
            }
            gi_release((IUnknown**)&oldUav2);
            rtApplied = 1;
            s6Applied = 1;
            g_s6GuessTick = GetTickCount();
        }
        else if (ao)
        {
        // rays
        ctx->CSSetConstantBuffers(2, 1, &scene);
        ctx->CSSetConstantBuffers(12, 1, &g_aoParamCb);
        ctx->CSSetConstantBuffers(13, 1, &g_aoSizeCb);
        srv[0] = depth;
        srv[1] = normal;
        srv[2] = NULL;
        srv[3] = NULL;
        srv[4] = NULL;
        srv[5] = g_densSrv;
        ctx->CSSetShaderResources(0, 6, srv);
        ctx->CSSetSamplers(0, 1, &g_aoSmp);
        ctx->CSSetShader(g_aoRayCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_aoUav[0], NULL);
        ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 6, nullSrv);
        // blur
        srv[0] = depth;
        srv[1] = normal;
        srv[2] = g_aoSrv[0];
        srv[3] = NULL;
        srv[4] = NULL;
        srv[5] = NULL;
        ctx->CSSetShaderResources(0, 6, srv);
        ctx->CSSetShader(g_aoBlurCs, NULL, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, &g_aoUav[1], NULL);
        ctx->Dispatch((hw + 7) / 8, (hh + 7) / 8, 1);
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, NULL);
        ctx->CSSetShaderResources(0, 6, nullSrv);
        }
        ctx->CSSetShader(oldCs, oldInst, oldInstCount);
        ctx->CSSetConstantBuffers(2, 1, &oldCb[0]);
        ctx->CSSetConstantBuffers(12, 1, &oldCb[1]);
        ctx->CSSetConstantBuffers(13, 1, &oldCb[2]);
        ctx->CSSetShaderResources(0, 6, oldSrv);
        ctx->CSSetSamplers(0, 1, &oldSmp);
        ctx->CSSetUnorderedAccessViews(0, 1, &oldUav, NULL);
        if (oldCs != NULL)
        {
            oldCs->Release();
        }
        for (UINT i = 0; i < oldInstCount && i < 16; ++i)
        {
            if (oldInst[i] != NULL)
            {
                oldInst[i]->Release();
            }
        }
        for (int i = 0; i < 3; ++i)
        {
            gi_release((IUnknown**)&oldCb[i]);
        }
        for (int i = 0; i < 6; ++i)
        {
            gi_release((IUnknown**)&oldSrv[i]);
        }
        gi_release((IUnknown**)&oldSmp);
        gi_release((IUnknown**)&oldUav);

        // --- graphics: multiply the ambient in the two light buffers ---
        const int nfApply = nf || rtApplied;   // the band's blurred targets hold the light to apply
        if (ao || rtApplied)
        {
            ID3D11InputLayout* oldLayout = NULL;
            D3D_PRIMITIVE_TOPOLOGY oldTopo = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
            ID3D11VertexShader* oldVs = NULL;
            ID3D11BlendState* oldBlend = NULL;
            FLOAT oldFactor[4] = { 0, 0, 0, 0 };
            UINT oldMask = 0xffffffff;
            ID3D11DepthStencilState* oldDss = NULL;
            UINT oldRef = 0;
            ID3D11RasterizerState* oldRs = NULL;
            ID3D11ShaderResourceView* oldPsSrv[2] = { NULL, NULL };
            ID3D11Buffer* oldPsCb[2] = { NULL, NULL };   // b12, b13
            ID3D11ShaderResourceView* psSrv[2];
            ID3D11Buffer* newCb12 = g_aoApplyCb;
            ID3D11Buffer* newCb13 = g_aoSizeCb;
            DrawFn rawDraw = reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx));
            ID3D11PixelShader* foxPs = t_lastPs;
            ctx->IAGetInputLayout(&oldLayout);
            ctx->IAGetPrimitiveTopology(&oldTopo);
            ctx->VSGetShader(&oldVs, NULL, NULL);
            ctx->OMGetBlendState(&oldBlend, oldFactor, &oldMask);
            ctx->OMGetDepthStencilState(&oldDss, &oldRef);
            ctx->RSGetState(&oldRs);
            ctx->PSGetShaderResources(0, 2, oldPsSrv);
            ctx->PSGetConstantBuffers(12, 1, &oldPsCb[0]);
            ctx->PSGetConstantBuffers(13, 1, &oldPsCb[1]);
            psSrv[0] = nfApply ? g_nfSrv[2] : g_aoSrv[1];
            psSrv[1] = depth;
            ID3D11ShaderResourceView* oldPsSrv2 = NULL;
            ctx->PSGetShaderResources(2, 1, &oldPsSrv2);
            if (nfApply)
            {
                // the stand-alone ray result is a ratio on Fox's ambient (mix 0, full strength); ADR-0044 A2 step 3: the
                // deliberate interior lift only there (rays on their own), undone again for the bounce (rt_amb_cap phase 1)
                int lift = g_lmInteriorLift && !nf && !s6Applied && GetTickCount() - g_rtResolveTick < 500;
                g_lmLiftNow = lift;
                float na[12] = { r[86], r[87], 0.7f, 0.0f, nf ? g_nfMix : 0.0f, nf ? g_vxAoStrength : 1.0f, 0.0f, 0.0f,
                    lift ? g_lmLiftMax : 0.0f, g_lmLiftKnee, g_lmLiftPower, 0.0f };
                ctx->UpdateSubresource(g_nfApplyCb, 0, NULL, na, 0, 0);
                newCb12 = g_nfApplyCb;
            }
            if (nfApply && !s6Applied)
            {
                rt_amb_cap(ctx, 0);   // ADR-0044 B1: Fox's ambient before our change (the ray bounce reads the light without it)
            }
            ctx->IASetInputLayout(NULL);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_ambVs, NULL, 0);
            g_origPSSet(ctx, g_ambPs, NULL, 0);
            ctx->OMSetBlendState(g_ambBlend, NULL, 0xffffffff);
            ctx->OMSetDepthStencilState(g_ambDss, 0);
            ctx->RSSetState(g_ambRs);
            ctx->PSSetShaderResources(0, 2, psSrv);
            ctx->PSSetConstantBuffers(12, 1, &newCb12);
            ctx->PSSetConstantBuffers(13, 1, &newCb13);
            if (nfApply)
            {
                // ambient = Fox x lerp(R, T, mix) [multiply]  +  mix x H [add]
                ctx->PSSetShaderResources(2, 1, &g_nfSrv[3]);
                g_origPSSet(ctx, g_ambNfMulPs, NULL, 0);
                if (rawDraw != NULL)
                {
                    rawDraw(ctx, 3, 0);
                }
                if (nf && g_nfMix > 0.0f)
                {
                    ctx->OMSetBlendState(g_ambAddBlend, NULL, 0xffffffff);
                    g_origPSSet(ctx, g_ambNfAddPs, NULL, 0);
                    if (rawDraw != NULL)
                    {
                        rawDraw(ctx, 3, 0);
                    }
                }
                ctx->PSSetShaderResources(2, 1, &oldPsSrv2);
            }
            else if (rawDraw != NULL)
            {
                rawDraw(ctx, 3, 0);
            }
            gi_release((IUnknown**)&oldPsSrv2);
            if (nfApply)
            {
                rt_amb_cap(ctx, 1);   // ... and our change, now that it is drawn
            }
            ctx->PSSetConstantBuffers(12, 1, &oldPsCb[0]);
            ctx->PSSetConstantBuffers(13, 1, &oldPsCb[1]);
            ctx->PSSetShaderResources(0, 2, oldPsSrv);
            ctx->RSSetState(oldRs);
            ctx->OMSetDepthStencilState(oldDss, oldRef);
            ctx->OMSetBlendState(oldBlend, oldFactor, oldMask);
            g_origPSSet(ctx, foxPs, NULL, 0);
            ctx->VSSetShader(oldVs, NULL, 0);
            ctx->IASetPrimitiveTopology(oldTopo);
            ctx->IASetInputLayout(oldLayout);
            gi_release((IUnknown**)&oldLayout);
            gi_release((IUnknown**)&oldVs);
            gi_release((IUnknown**)&oldBlend);
            gi_release((IUnknown**)&oldDss);
            gi_release((IUnknown**)&oldRs);
            gi_release((IUnknown**)&oldPsSrv[0]);
            gi_release((IUnknown**)&oldPsSrv[1]);
            gi_release((IUnknown**)&oldPsCb[0]);
            gi_release((IUnknown**)&oldPsCb[1]);
            InterlockedIncrement(&g_ambRuns);
        }
        if (apr)
        {
            prof_end(ctx, &apq);
        }
        // ADR-0064: the probes' light over Fox's ambient, after our other ambient passes (its own profiler slot)
        pg_apply(ctx, dev, depth, normal, scene, r, fw, fh, g_aoSizeCb, g_ambVs, g_ambDss, g_ambRs,
            reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx)), t_lastPs);
        // ADR-0068 V2: voxel GI v2's ambient over Fox's (the same profiler slot as the probes' light)
        vg2_apply(ctx, dev, depth, normal, scene, fw, fh, g_aoSizeCb, g_ambVs, g_ambDss, g_ambRs,
            reinterpret_cast<DrawFn>(find_vtable_orig(g_drawOrig, ctx)), t_lastPs);
        ss2_amb_copy(ctx, dev);   // ADR-0066: the ambient alone, for screen-space GI v2's bounce at the combine
    }
    else
    {
        InterlockedIncrement(&g_ambMiss);
    }
    if (dev != NULL)
    {
        dev->Release();
    }
    gi_release((IUnknown**)&scene);
    gi_release((IUnknown**)&depth);
    gi_release((IUnknown**)&normal);
    lm_marker(ctx, L"mgsvcs:ambient");   // ADR-0040 U2: Fox's ambient upsample + our ambient passes are done
    snap_light_buffer(ctx, "AMB_OURS");   // ADR-0040 U2b: the light buffer after our ambient passes
    t_inAmb = 0;
}

#include "mgsvcs_snapshot.h"
#include "mgsvcs_rt.h"   // ADR-0042 step 1b: hardware ray tracing test (uses snap_so_gs)
#include "mgsvcs_rt4.h"  // ADR-0069 am. 1: ray-traced lighting v4, the adapter to the vendored Phantom FX core (uses rt_compile11)
#include "mgsvcs_autotest.h"   // ADR-0069 am. 4: the automatic in-game test run (photo mode, variants, PNG frames)

// ADR-0069 am. 16 step 2: their upscaler's events beyond draws (their ReShade glue's clear and descriptor events), installed
// only while it runs. Its own calls back into the context (clears on the output target) pass straight through.
typedef void(STDMETHODCALLTYPE* ClearRtvFn)(ID3D11DeviceContext* self, ID3D11RenderTargetView* view, const FLOAT color[4]);
typedef void(STDMETHODCALLTYPE* ClearDsvFn)(ID3D11DeviceContext* self, ID3D11DepthStencilView* view, UINT flags, FLOAT depth, UINT8 stencil);
typedef void(STDMETHODCALLTYPE* PSSetSamplersFn)(ID3D11DeviceContext* self, UINT start, UINT count, ID3D11SamplerState* const* samplers);
static const UINT kPSSetSamplersSlot = 10;
static const UINT kClearRenderTargetViewSlot = 50;
static const UINT kClearDepthStencilViewSlot = 53;
static VtableOrig g_clearRtvOrig[kMaxDrawVtables];
static VtableOrig g_clearDsvOrig[kMaxDrawVtables];
static VtableOrig g_psSamplersOrig[kMaxDrawVtables];
static __declspec(thread) int t_inUpHook = 0;

static void STDMETHODCALLTYPE HookClearRenderTargetView(ID3D11DeviceContext* self, ID3D11RenderTargetView* view, const FLOAT color[4])
{
    ClearRtvFn orig = reinterpret_cast<ClearRtvFn>(find_vtable_orig(g_clearRtvOrig, self));
    if (g_upOn && t_inUpHook == 0)
    {
        ++t_inUpHook;
        const int taken = pfxb::up_clear_target(self, view, color);   // the 2D pass's clear of the scene target, at the output size
        --t_inUpHook;
        if (taken)
        {
            return;
        }
    }
    if (orig != NULL)
    {
        orig(self, view, color);
    }
}

static void STDMETHODCALLTYPE HookClearDepthStencilView(ID3D11DeviceContext* self, ID3D11DepthStencilView* view, UINT flags, FLOAT depth,
    UINT8 stencil)
{
    ClearDsvFn orig = reinterpret_cast<ClearDsvFn>(find_vtable_orig(g_clearDsvOrig, self));
    if (g_upOn && t_inUpHook == 0)
    {
        ++t_inUpHook;
        pfxb::up_depth_cleared(self, view, flags, depth, stencil);   // the output-size depth-stencil cleared with the game's
        --t_inUpHook;
    }
    if (orig != NULL)
    {
        orig(self, view, flags, depth, stencil);
    }
}

static void STDMETHODCALLTYPE HookPSSetSamplers(ID3D11DeviceContext* self, UINT start, UINT count, ID3D11SamplerState* const* samplers)
{
    PSSetSamplersFn orig = reinterpret_cast<PSSetSamplersFn>(find_vtable_orig(g_psSamplersOrig, self));
    if (orig == NULL)
    {
        return;
    }
    if (g_upOn && t_inUpHook == 0 && count <= D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT)
    {
        ID3D11SamplerState* biased[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT];
        ++t_inUpHook;
        const int use = pfxb::up_bias_samplers(self, count, samplers, biased);   // the render size's texture LOD bias
        --t_inUpHook;
        if (use)
        {
            orig(self, start, count, biased);
            return;
        }
    }
    orig(self, start, count, samplers);
}

static void STDMETHODCALLTYPE HookDrawIndexedInstancedVx(ID3D11DeviceContext* self, UINT count, UINT instances, UINT start,
    INT base, UINT startInstance)
{
    DrawIndexedInstancedFn orig = reinterpret_cast<DrawIndexedInstancedFn>(find_vtable_orig(g_diiOrig, self));
    if (t_nestDraw > 0)
    {
        lm_note_nested("DrawIndexedInstanced");
        if (orig != NULL)
        {
            orig(self, count, instances, start, base, startInstance);
        }
        return;
    }
    NestScope nestDraw(&t_nestDraw);
    if (rt4_draw(self, count, instances, start, startInstance, base, 1))   // ADR-0069: instanced terrain and models
    {
        return;   // am. 15: a lamp draw their ray-traced lights drew themselves
    }
    if (orig != NULL)
    {
        JitterScope jitter(self);
        orig(self, count, instances, start, base, startInstance);
    }
    snap_geom(self, 2, count, instances, start, base, startInstance, reinterpret_cast<void*>(orig));
    w1_probe_draw(self, count, instances, start, base);   // ADR-0056 W1 probe (log only)
    vx_after_draw(self, count, instances, start, base, startInstance, reinterpret_cast<void*>(orig), 1);
}

static void STDMETHODCALLTYPE HookDrawIndexed(ID3D11DeviceContext* self, UINT count, UINT start, INT base)
{
    DrawIndexedFn orig = reinterpret_cast<DrawIndexedFn>(find_vtable_orig(g_drawIndexedOrig, self));
    if (t_nestDraw > 0)
    {
        lm_note_nested("DrawIndexed");
        if (orig != NULL)
        {
            orig(self, count, start, base);
        }
        return;
    }
    NestScope nestDraw(&t_nestDraw);
    if (rt4_draw(self, count, 1, start, 0, base, 1))   // ADR-0069: camera, terrain inputs, character bones
    {
        return;   // am. 15: a lamp draw their ray-traced lights drew themselves (stencil kept, light drawn again later)
    }
    snap_on_draw(self);
    dlaa_observe_draw(self, 1, count);
    if (g_waterDumpState == 2)
    {
        water_try_dump(self);
    }
    gi_note_sun_draw(self);
    diag_note_sun(self);   // diagnostics: the game's sun shadow set-up (cascades, field of view)
    ground_note_gbuffer(self);   // ADR-0043: Fox's G-buffer targets at its terrain draws
    grass_note_terrain(self);    // ADR-0065 G1: copies of Fox's terrain inputs for the ground field
    tblend_note_terrain(self);   // ADR-0072: Fox's terrain textures and constants for terrain blending
    WallReliefScope wallRelief(self);   // ADR-0062: walls' normal maps recognised (W1b), listed walls with the march (W4)
    bike_note_draw(self, count, start, base);   // motorcycle layer: the bike body draw latches the bike's world
    fps_note_draw(self, count);                 // ADR-0076 F0: a neck / head mesh of Snake -> his head joint (log only)
    if (water_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base, 1))
    {
        return;
    }
    lamp_capture(self);
    if (clouds_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        return;
    }
    if (backdrop_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        return;
    }
    if (sky_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        return;
    }
    if (lls_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        return;
    }
    if (cs_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base, 1))
    {
        return;
    }
    if (gi_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        diag_after_combine(self);             // diagnostics: the flicker meter (photo mode, camera still)
        lm_marker(self, L"mgsvcs:combine");   // ADR-0040 U2: the scene export finds our combine draw by this
        return;
    }
    if (tone_params_draw(self, cs_issue_draw_indexed, reinterpret_cast<void*>(orig), count, start, base))
    {
        diag_after_combine(self);             // diagnostics: the flicker meter (photo mode, camera still)
        lm_marker(self, L"mgsvcs:combine");   // ADR-0040 U2: the scene export finds our combine draw by this
        return;
    }
    tblend_before_draw();
    if (orig != NULL)
    {
        JitterScope jitter(self);
        HairEdgeScope hair(self);   // hair: soft edges t15, our hair shader's b12
        DofScope dof(self);   // ADR-0050: b12 for our cutscene bokeh sprite VS
        BikeIconScope bikeIcon(self, count);   // motorcycle: its own icon at the bike's prompt
        DogIconScope dogIcon(self, count);     // Ridgeback: its own icon at the "pet the dog" prompt
        if (!hair_groom_skip_draw(self, count) &&   // strand hair test, LINES ONLY: his cards left out while the lines show
            !ground_terrain_draw(self, reinterpret_cast<void*>(orig), 0, count, 1, start, base, 0))   // ADR-0043 real depth
        {
            orig(self, count, start, base);
        }
        hair_groom_after_draw(self, reinterpret_cast<void*>(orig), count, start, base);   // strand hair test: his cards
    }
    tblend_after_draw(self, reinterpret_cast<void*>(orig), 0, count, 1, start, base, 0);   // ADR-0072 terrain mask
    ground_decal_replay(self, reinterpret_cast<void*>(orig), 0, count, 1, start, base, 0);   // ADR-0043 road mask
    ground_under_replay(self, reinterpret_cast<void*>(orig), 0, count, 1, start, base, 0);   // ADR-0043 contact from below
    cl_after_velocity(self, reinterpret_cast<void*>(orig), 0, count, 1, start, base, 0);   // ADR-0075 character mask
    snap_geom(self, 1, count, 1, start, base, 0, reinterpret_cast<void*>(orig));
    w1_probe_draw(self, count, 1, start, base);   // ADR-0056 W1 probe (log only)
    vx_after_draw(self, count, 1, start, base, 0, reinterpret_cast<void*>(orig), 0);
    amb_after_draw(self);
    after_blit_all(self);
}

static void patch_context_draws(void* ctx)
{
    if (!dlaa_armed() && !smaa_armed() && !cs_armed() && !gi_armed() && !tone_armed() && !water_armed() &&
        !g_menuEnable && !sun_armed() && !lls_armed() && !vx_armed() && !g_cloudsEnable && !g_hmMarkerEnable && !hair_armed() &&
        !g_rt4On && !g_upOn && !g_pfxFogArmed)
    {
        return;
    }
    patch_slot_per_vtable(ctx, kDrawSlot, reinterpret_cast<void*>(&HookDraw), g_drawOrig, "Draw");
    patch_slot_per_vtable(ctx, kDrawIndexedSlot, reinterpret_cast<void*>(&HookDrawIndexed), g_drawIndexedOrig, "DrawIndexed");
    if ((g_dlaaEnable && g_dlaaJitter) || water_armed() || vx_armed() || g_rt4On || g_upOn || g_companion)
    {
        // Current VS per context: DLAA jitter, and 3D rivers (Fox's river VS marks river draws). Not tied to the
        // DLSS SDK build: without it, 3D rivers would silently never recognise a river draw.
        patch_slot_per_vtable(ctx, kVSSetShaderSlot, reinterpret_cast<void*>(&HookVSSetShader), g_vsSetOrig,
            "VSSetShader");
    }
#ifdef MGSVCS_DLAA
    if ((g_dlaaEnable && g_dlaaJitter) || (g_grMode != 0 && !vx_armed()) || g_rt4On || g_upOn || g_pfxFogArmed)   // ADR-0065 G1: grass draws are instanced; ADR-0069
    {
        patch_slot_per_vtable(ctx, kDrawIndexedInstancedSlot, reinterpret_cast<void*>(&HookDrawIndexedInstanced),
            g_diiOrig, "DrawIndexedInstanced");
        patch_slot_per_vtable(ctx, kDrawInstancedSlot, reinterpret_cast<void*>(&HookDrawInstanced), g_diOrig,
            "DrawInstanced");
        patch_slot_per_vtable(ctx, kDrawIndexedInstancedIndirectSlot,
            reinterpret_cast<void*>(&HookDrawIndexedInstancedIndirect), g_diiIndOrig, "DrawIndexedInstancedIndirect");
        patch_slot_per_vtable(ctx, kDrawInstancedIndirectSlot, reinterpret_cast<void*>(&HookDrawInstancedIndirect),
            g_diIndOrig, "DrawInstancedIndirect");
    }
    if (g_dlaaEnable || g_grMode != 0 || g_rt4On || g_upOn || g_pfxFogArmed || g_tbEnable)   // ADR-0065 G1: the plant pass runs between Fox's command lists; ADR-0069; ADR-0072 terrain over
    {
        patch_slot_per_vtable(ctx, kFinishCommandListSlot, reinterpret_cast<void*>(&HookFinishCommandList),
            g_finishOrig, "FinishCommandList");
        patch_slot_per_vtable(ctx, kExecuteCommandListSlot, reinterpret_cast<void*>(&HookExecuteCommandList),
            g_executeOrig, "ExecuteCommandList");
    }
    if (water_armed())
    {
        // Water dump (End key) is written right after Fox submits a command list on the immediate
        // context; plain lists pass straight through the bridge.
        patch_slot_per_vtable(ctx, kExecuteCommandListSlot, reinterpret_cast<void*>(&HookExecuteCommandList),
            g_executeOrig, "ExecuteCommandList");
    }
#endif
#ifdef MGSVCS_DLAA
    const int diPatched = (g_dlaaEnable && g_dlaaJitter) || (g_grMode != 0 && !vx_armed()) || g_rt4On || g_upOn || g_pfxFogArmed;
#else
    const int diPatched = 0;
#endif
    if (g_companion && !diPatched)
    {
        // ADR-0063 am. 3: with its GI the lighting add-on redraws the game's combine with DrawInstanced (eye adaptation, the
        // water's main depth); only this slot, the others stay the game's
        patch_slot_per_vtable(ctx, kDrawInstancedSlot, reinterpret_cast<void*>(&HookDrawInstanced), g_diOrig, "DrawInstanced");
    }
    if (vx_armed() && !(g_dlaaEnable && g_dlaaJitter) && !g_rt4On && !g_upOn && !g_pfxFogArmed)   // ADR-0069: as with DLAA, the plain DII hook above
    {
        // Still skipped with DLAA jitter on: installing it there (2026-10-11 20:07 build) gave a black screen at start in
        // both sessions; the voxel world then misses instanced draws. Fix properly before re-enabling.
        patch_slot_per_vtable(ctx, kDrawIndexedInstancedSlot, reinterpret_cast<void*>(&HookDrawIndexedInstancedVx), g_diiOrig,
            "DrawIndexedInstanced");
    }
    if (g_upOn)
    {
        patch_slot_per_vtable(ctx, kClearRenderTargetViewSlot, reinterpret_cast<void*>(&HookClearRenderTargetView), g_clearRtvOrig,
            "ClearRenderTargetView");
        patch_slot_per_vtable(ctx, kClearDepthStencilViewSlot, reinterpret_cast<void*>(&HookClearDepthStencilView), g_clearDsvOrig,
            "ClearDepthStencilView");
        patch_slot_per_vtable(ctx, kPSSetSamplersSlot, reinterpret_cast<void*>(&HookPSSetSamplers), g_psSamplersOrig, "PSSetSamplers");
    }
    if (scene_capture_armed())
    {
        patch_slot_per_vtable(ctx, kMapSlot, reinterpret_cast<void*>(&HookMap), g_mapOrig, "Map");
        patch_slot_per_vtable(ctx, kUnmapSlot, reinterpret_cast<void*>(&HookUnmap), g_unmapOrig, "Unmap");
        patch_slot_per_vtable(ctx, kUpdateSubresourceSlot, reinterpret_cast<void*>(&HookUpdateSubresource),
            g_updateOrig, "UpdateSubresource");
    }
}

static void patch_context(ID3D11DeviceContext* ctx)
{
    ID3D11DeviceContext1* ctx1 = NULL;
    ID3D11DeviceContext2* ctx2 = NULL;
    ID3D11DeviceContext3* ctx3 = NULL;
    ID3D11DeviceContext4* ctx4 = NULL;

    if (ctx == NULL || !replacements_armed())
    {
        return;
    }
    patch_slot(ctx, kPSSetShaderSlot, reinterpret_cast<void*>(&HookPSSetShader),
        reinterpret_cast<void**>(&g_origPSSet));
    patch_slot(ctx, kCSSetShaderSlot, reinterpret_cast<void*>(&HookCSSetShader),
        reinterpret_cast<void**>(&g_origCSSet));
    patch_context_draws(ctx);
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1))) && ctx1)
    {
        patch_slot(ctx1, kPSSetShaderSlot, reinterpret_cast<void*>(&HookPSSetShader),
            reinterpret_cast<void**>(&g_origPSSet));
        patch_slot(ctx1, kCSSetShaderSlot, reinterpret_cast<void*>(&HookCSSetShader),
            reinterpret_cast<void**>(&g_origCSSet));
        patch_context_draws(ctx1);
        ctx1->Release();
    }
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext2), reinterpret_cast<void**>(&ctx2))) && ctx2)
    {
        patch_slot(ctx2, kPSSetShaderSlot, reinterpret_cast<void*>(&HookPSSetShader),
            reinterpret_cast<void**>(&g_origPSSet));
        patch_slot(ctx2, kCSSetShaderSlot, reinterpret_cast<void*>(&HookCSSetShader),
            reinterpret_cast<void**>(&g_origCSSet));
        patch_context_draws(ctx2);
        ctx2->Release();
    }
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext3), reinterpret_cast<void**>(&ctx3))) && ctx3)
    {
        patch_slot(ctx3, kPSSetShaderSlot, reinterpret_cast<void*>(&HookPSSetShader),
            reinterpret_cast<void**>(&g_origPSSet));
        patch_slot(ctx3, kCSSetShaderSlot, reinterpret_cast<void*>(&HookCSSetShader),
            reinterpret_cast<void**>(&g_origCSSet));
        patch_context_draws(ctx3);
        ctx3->Release();
    }
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&ctx4))) && ctx4)
    {
        patch_slot(ctx4, kPSSetShaderSlot, reinterpret_cast<void*>(&HookPSSetShader),
            reinterpret_cast<void**>(&g_origPSSet));
        patch_slot(ctx4, kCSSetShaderSlot, reinterpret_cast<void*>(&HookCSSetShader),
            reinterpret_cast<void**>(&g_origCSSet));
        patch_context_draws(ctx4);
        ctx4->Release();
    }
}

static void patch_ao_device_slots(void* obj, int device1_plus)
{
    if (!replacements_armed())
    {
        return;
    }
    if (g_aoProbe || g_dumpAsm || g_logCombine)
    {
        patch_slot(obj, kCreateComputeShaderSlot, reinterpret_cast<void*>(&HookCreateComputeShader),
            reinterpret_cast<void**>(&g_origCreateCs));
    }
    patch_slot(obj, kCreateDeferredContextSlot, reinterpret_cast<void*>(&HookCreateDeferredContext),
        reinterpret_cast<void**>(&g_origCreateDef));
    patch_slot(obj, kGetImmediateContextSlot, reinterpret_cast<void*>(&HookGetImmediateContext),
        reinterpret_cast<void**>(&g_origGetImm));
    if (device1_plus)
    {
        patch_slot(obj, kGetImmediateContext1Slot, reinterpret_cast<void*>(&HookGetImmediateContext1),
            reinterpret_cast<void**>(&g_origGetImm1));
        patch_slot(obj, kCreateDeferredContext1Slot, reinterpret_cast<void*>(&HookCreateDeferredContext1),
            reinterpret_cast<void**>(&g_origCreateDef1));
    }
}

template <typename T>
static void patch_qi_device(ID3D11Device* device, int device1_plus)
{
    T* extra = NULL;
    if (SUCCEEDED(device->QueryInterface(__uuidof(T), reinterpret_cast<void**>(&extra))) && extra)
    {
        if (g_dumpEnabled || replacements_armed() || g_tintSimplePs)
        {
            patch_slot(extra, kCreatePixelShaderSlot, reinterpret_cast<void*>(&HookCreatePixelShader),
                reinterpret_cast<void**>(&g_origCreatePs));
        }
        if (g_dumpTextures || g_dlaaFloatVel || g_pfxFogArmed)
        {
            patch_slot(extra, kCreateTexture2DSlot, reinterpret_cast<void*>(&HookCreateTexture2D),
                reinterpret_cast<void**>(&g_origCreateTex2D));
        }
        if ((g_dlaaEnable && g_dlaaJitter) || water_armed() || vx_armed() || g_rt4On || g_upOn || g_companion)
        {
            patch_slot(extra, kCreateVertexShaderSlot, reinterpret_cast<void*>(&HookCreateVertexShader),
                reinterpret_cast<void**>(&g_origCreateVs));
        }
        if (g_dlaaFloatVel)
        {
            patch_slot(extra, kCreateShaderResourceViewSlot, reinterpret_cast<void*>(&HookCreateShaderResourceView),
                reinterpret_cast<void**>(&g_origCreateSrv));
        }
        if (g_dumpViews || g_dlaaFloatVel)
        {
            patch_slot(extra, kCreateRenderTargetViewSlot, reinterpret_cast<void*>(&HookCreateRenderTargetView),
                reinterpret_cast<void**>(&g_origCreateRtv));
            patch_slot(extra, kCreateDepthStencilViewSlot, reinterpret_cast<void*>(&HookCreateDepthStencilView),
                reinterpret_cast<void**>(&g_origCreateDsv));
            patch_slot(extra, kCreateUnorderedAccessViewSlot, reinterpret_cast<void*>(&HookCreateUnorderedAccessView),
                reinterpret_cast<void**>(&g_origCreateUav));
        }
        patch_ao_device_slots(extra, device1_plus);
        extra->Release();
    }
}

static void patch_device_family(ID3D11Device* device)
{
    if (g_dumpEnabled || replacements_armed() || g_tintSimplePs)
    {
        patch_slot(device, kCreatePixelShaderSlot, reinterpret_cast<void*>(&HookCreatePixelShader),
            reinterpret_cast<void**>(&g_origCreatePs));
    }
    if (g_dumpTextures || g_dlaaFloatVel || g_pfxFogArmed)
    {
        patch_slot(device, kCreateTexture2DSlot, reinterpret_cast<void*>(&HookCreateTexture2D),
            reinterpret_cast<void**>(&g_origCreateTex2D));
    }
    if ((g_dlaaEnable && g_dlaaJitter) || water_armed() || vx_armed() || g_rt4On || g_upOn || g_companion)
    {
        patch_slot(device, kCreateVertexShaderSlot, reinterpret_cast<void*>(&HookCreateVertexShader),
            reinterpret_cast<void**>(&g_origCreateVs));
    }
    if (g_dlaaFloatVel)
    {
        patch_slot(device, kCreateShaderResourceViewSlot, reinterpret_cast<void*>(&HookCreateShaderResourceView),
            reinterpret_cast<void**>(&g_origCreateSrv));
    }
    if (g_dumpViews || g_dlaaFloatVel)
    {
        patch_slot(device, kCreateRenderTargetViewSlot, reinterpret_cast<void*>(&HookCreateRenderTargetView),
            reinterpret_cast<void**>(&g_origCreateRtv));
        patch_slot(device, kCreateDepthStencilViewSlot, reinterpret_cast<void*>(&HookCreateDepthStencilView),
            reinterpret_cast<void**>(&g_origCreateDsv));
        patch_slot(device, kCreateUnorderedAccessViewSlot, reinterpret_cast<void*>(&HookCreateUnorderedAccessView),
            reinterpret_cast<void**>(&g_origCreateUav));
    }
    patch_ao_device_slots(device, 0);
    patch_qi_device<ID3D11Device1>(device, 1);
    patch_qi_device<ID3D11Device2>(device, 1);
    patch_qi_device<ID3D11Device3>(device, 1);
    patch_qi_device<ID3D11Device4>(device, 1);
    patch_qi_device<ID3D11Device5>(device, 1);
}

static void release_overlay(void)
{
    if (g_overlay.cb)
    {
        g_overlay.cb->Release();
    }
    if (g_overlay.raster)
    {
        g_overlay.raster->Release();
    }
    if (g_overlay.depth)
    {
        g_overlay.depth->Release();
    }
    if (g_overlay.blend)
    {
        g_overlay.blend->Release();
    }
    if (g_overlay.ps)
    {
        g_overlay.ps->Release();
    }
    if (g_overlay.vs)
    {
        g_overlay.vs->Release();
    }
    memset(&g_overlay, 0, sizeof(g_overlay));
}

static int compile_shader(ID3D11Device* device, const char* src, const char* target, ID3DBlob** blob)
{
    ID3DBlob* err = NULL;
    HRESULT hr = sc_D3DCompile(src, strlen(src), NULL, NULL, NULL, "main", target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &err);
    if (FAILED(hr))
    {
        log_core("mgsvcs_core: D3DCompile failed");
        if (err)
        {
            err->Release();
        }
        return 0;
    }
    if (err)
    {
        err->Release();
    }
    (void)device;
    return 1;
}

static int ensure_overlay(ID3D11Device* device)
{
    ID3DBlob* vs_blob = NULL;
    ID3DBlob* ps_blob = NULL;
    D3D11_BLEND_DESC blend = {};
    D3D11_DEPTH_STENCIL_DESC depth = {};
    D3D11_RASTERIZER_DESC raster = {};
    D3D11_BUFFER_DESC cb = {};
    HRESULT hr;

    if (g_overlay.device == device && g_overlay.ps != NULL && g_overlay.vs != NULL)
    {
        return 1;
    }
    release_overlay();

    if (!compile_shader(device, kVsSrc, "vs_5_0", &vs_blob))
    {
        return 0;
    }
    if (!compile_shader(device, kPsSrc, "ps_5_0", &ps_blob))
    {
        vs_blob->Release();
        return 0;
    }

    hr = device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), NULL, &g_overlay.vs);
    vs_blob->Release();
    if (FAILED(hr))
    {
        ps_blob->Release();
        log_core("mgsvcs_core: CreateVertexShader (tint) failed");
        return 0;
    }
    hr = device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), NULL, &g_overlay.ps);
    ps_blob->Release();
    if (FAILED(hr))
    {
        release_overlay();
        log_core("mgsvcs_core: CreatePixelShader (tint) failed");
        return 0;
    }

    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&blend, &g_overlay.blend)))
    {
        release_overlay();
        return 0;
    }

    depth.DepthEnable = FALSE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (FAILED(device->CreateDepthStencilState(&depth, &g_overlay.depth)))
    {
        release_overlay();
        return 0;
    }

    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&raster, &g_overlay.raster)))
    {
        release_overlay();
        return 0;
    }

    cb.ByteWidth = 16;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&cb, NULL, &g_overlay.cb)))
    {
        release_overlay();
        return 0;
    }

    g_overlay.device = device;
    if (!g_tintReadyLogged)
    {
        g_tintReadyLogged = 1;
        log_core("mgsvcs_core: tint overlay shaders ready");
    }
    return 1;
}

static void draw_tint(IDXGISwapChain* swap)
{
    ID3D11Device* device = NULL;
    ID3D11DeviceContext* ctx = NULL;
    ID3D11Texture2D* back = NULL;
    ID3D11RenderTargetView* rtv = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_VIEWPORT vp = {};
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    float tint[4];
    FLOAT factor[4] = { 0, 0, 0, 0 };

    ID3D11RenderTargetView* old_rtv = NULL;
    ID3D11DepthStencilView* old_dsv = NULL;
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT old_vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    ID3D11BlendState* old_blend = NULL;
    FLOAT old_factor[4];
    UINT old_mask = 0;
    ID3D11DepthStencilState* old_depth = NULL;
    UINT old_stencil = 0;
    ID3D11RasterizerState* old_rs = NULL;
    ID3D11VertexShader* old_vs = NULL;
    ID3D11PixelShader* old_ps = NULL;
    ID3D11InputLayout* old_layout = NULL;
    D3D11_PRIMITIVE_TOPOLOGY old_topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* old_cb = NULL;

    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || device == NULL)
    {
        return;
    }
    if (!ensure_overlay(device))
    {
        device->Release();
        return;
    }

    device->GetImmediateContext(&ctx);
    if (ctx == NULL)
    {
        device->Release();
        return;
    }

    if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || back == NULL)
    {
        ctx->Release();
        device->Release();
        return;
    }
    if (FAILED(device->CreateRenderTargetView(back, NULL, &rtv)) || rtv == NULL)
    {
        back->Release();
        ctx->Release();
        device->Release();
        return;
    }
    back->GetDesc(&td);

    tint[0] = 1.0f;
    tint[1] = 0.0f;
    tint[2] = 1.0f;
    tint[3] = g_tintAlpha;
    if (SUCCEEDED(ctx->Map(g_overlay.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) && mapped.pData)
    {
        memcpy(mapped.pData, tint, sizeof(tint));
        ctx->Unmap(g_overlay.cb, 0);
    }

    ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
    ctx->RSGetViewports(&nvp, old_vp);
    ctx->OMGetBlendState(&old_blend, old_factor, &old_mask);
    ctx->OMGetDepthStencilState(&old_depth, &old_stencil);
    ctx->RSGetState(&old_rs);
    ctx->VSGetShader(&old_vs, NULL, NULL);
    ctx->PSGetShader(&old_ps, NULL, NULL);
    ctx->IAGetInputLayout(&old_layout);
    ctx->IAGetPrimitiveTopology(&old_topo);
    ctx->PSGetConstantBuffers(0, 1, &old_cb);

    vp.Width = (float)td.Width;
    vp.Height = (float)td.Height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;

    ctx->OMSetRenderTargets(1, &rtv, NULL);
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetBlendState(g_overlay.blend, factor, 0xffffffff);
    ctx->OMSetDepthStencilState(g_overlay.depth, 0);
    ctx->RSSetState(g_overlay.raster);
    ctx->IASetInputLayout(NULL);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_overlay.vs, NULL, 0);
    ctx->PSSetShader(g_overlay.ps, NULL, 0);
    ctx->PSSetConstantBuffers(0, 1, &g_overlay.cb);
    ctx->Draw(3, 0);

    ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
    ctx->RSSetViewports(nvp, old_vp);
    ctx->OMSetBlendState(old_blend, old_factor, old_mask);
    ctx->OMSetDepthStencilState(old_depth, old_stencil);
    ctx->RSSetState(old_rs);
    ctx->IASetInputLayout(old_layout);
    ctx->IASetPrimitiveTopology(old_topo);
    ctx->VSSetShader(old_vs, NULL, 0);
    ctx->PSSetShader(old_ps, NULL, 0);
    ctx->PSSetConstantBuffers(0, 1, &old_cb);

    if (old_cb)
    {
        old_cb->Release();
    }
    if (old_layout)
    {
        old_layout->Release();
    }
    if (old_vs)
    {
        old_vs->Release();
    }
    if (old_ps)
    {
        old_ps->Release();
    }
    if (old_rs)
    {
        old_rs->Release();
    }
    if (old_depth)
    {
        old_depth->Release();
    }
    if (old_blend)
    {
        old_blend->Release();
    }
    if (old_dsv)
    {
        old_dsv->Release();
    }
    if (old_rtv)
    {
        old_rtv->Release();
    }
    rtv->Release();
    back->Release();
    ctx->Release();
    device->Release();
}

static HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* self, UINT sync_interval, UINT flags)
{
    if (g_origPresent == NULL)
    {
        return E_FAIL;
    }
    if ((flags & DXGI_PRESENT_TEST) == 0)
    {
        pg_frame_tick(self, g_profOn);   // ADR-0064 P4-1: whole frame on the GPU (menu, Performance)
    }
    if (g_tintEnabled && kTintOverlayAllowed && (flags & DXGI_PRESENT_TEST) == 0)
    {
        draw_tint(self);
    }
    else if (g_presentHookEnabled && !g_presentNoopLogged)
    {
        g_presentNoopLogged = 1;
        log_core("mgsvcs_core: Present no-op called");
    }
    return g_origPresent(self, sync_interval, flags);
}

static int parse_hotkey(const char* s)
{
    char buf[32];
    size_t n = 0;
    int f;

    while (*s == ' ' || *s == '\t')
    {
        s++;
    }
    while (*s != 0 && *s != ';' && *s != '\n' && *s != '\r' && n < sizeof(buf) - 1)
    {
        buf[n++] = *s++;
    }
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '\t'))
    {
        buf[--n] = 0;
    }
    if (_stricmp(buf, "None") == 0 || strcmp(buf, "0") == 0)
    {
        return 0;   // no key (2026-10-27: the river dump shared End with all effects off)
    }
    if (_stricmp(buf, "Insert") == 0)
    {
        return VK_INSERT;
    }
    if (_stricmp(buf, "Home") == 0)
    {
        return VK_HOME;
    }
    if (_stricmp(buf, "End") == 0)
    {
        return VK_END;
    }
    if (_stricmp(buf, "Delete") == 0)
    {
        return VK_DELETE;
    }
    if (_stricmp(buf, "PageUp") == 0)
    {
        return VK_PRIOR;
    }
    if (_stricmp(buf, "PageDown") == 0)
    {
        return VK_NEXT;
    }
    if ((buf[0] == 'F' || buf[0] == 'f') && buf[1] >= '1' && buf[1] <= '9')
    {
        f = atoi(buf + 1);
        if (f >= 1 && f <= 12)
        {
            return VK_F1 + (f - 1);
        }
    }
    return VK_F8;
}

// ADR-0070 (2026-10-27, human: "lets simplify things", then "do it"): companion mode. Phantom FX runs as its author ships it,
// a ReShade add-on that knows the game's passes by the shaders bound at each draw; our bind-time swaps on those passes would
// hide them from it (their DLSS ran only with our effects off, 2026-10-27). So while it is installed our built-in copy of
// their code stays off (both would hook the same game functions), and every live switch of ours is held off but the allowed
// ones: the water (their mod has none). Hit marker, photo mode, the motorcycle, Ridgeback and the menu are not on the list
// and keep working. Layers come back one at a time after an A/B with Phantom FX.
// am. 3: the clouds go into its physical sky. Am. 5 (2026-10-28, human: "All our efects (eye adaption, filters, 3d terrain/walls,
// footprints, motorcycle, dog, etc)"): the layers that do not overlap its lighting. Where one draws a game pass with a copy of
// the game's shader the add-on watches (the grade, the terrain and grass vertex shaders), the copy is registered with it
// (companion_alias); eye adaptation goes into the grade copy (mgsvcs_eye.h).
static volatile int* const kCompanionAllowed[] = { &g_waterLive, &g_cloudsOn,
    &g_expEnable, &g_expFixed, &g_expHuman,          // eye adaptation
    &g_filmOn, &g_e3On, &g_gradeLive, &g_bloomLive,  // filters, our grade and bloom
    &g_groundOn, &g_gRelief, &g_wrVisual };          // footprints, 3D ground, 3D walls

// ADR-0070 am. 5: `ours` draws a game pass in place of the game's `game`; the lighting add-on (our build's NbgoAliasShader)
// then knows that pass by ours too. Each pair is sent again every 3 s (am. 9: in case the add-on let them go; its table keeps
// the first pair for each of ours, so a resend changes nothing there otherwise).
static void* g_aliasSent[64];
static void* g_aliasGame[64];
static volatile DWORD g_aliasTick[64];
static volatile LONG g_aliasCount = 0;
static SRWLOCK g_aliasLock = SRWLOCK_INIT;

static void companion_alias(void* ours, void* game)
{
    if (!g_companion || ours == NULL || game == NULL || ours == game)
    {
        return;
    }
    const DWORD now = GetTickCount();
    const LONG n = g_aliasCount;
    for (LONG i = 0; i < n; ++i)
    {
        if (g_aliasSent[i] == ours && now - g_aliasTick[i] < 3000)
        {
            return;
        }
    }
    AcquireSRWLockExclusive(&g_aliasLock);
    LONG known = -1;
    for (LONG i = 0; i < g_aliasCount; ++i)
    {
        if (g_aliasSent[i] == ours)
        {
            known = i;
        }
    }
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    typedef void (*AliasFn)(IUnknown*, IUnknown*);
    AliasFn alias = addon != NULL ? reinterpret_cast<AliasFn>(GetProcAddress(addon, "NbgoAliasShader")) : NULL;
    if (alias != NULL && known >= 0)
    {
        alias(reinterpret_cast<IUnknown*>(ours), reinterpret_cast<IUnknown*>(g_aliasGame[known]));   // the resend
        g_aliasTick[known] = now;
    }
    else if (alias != NULL && g_aliasCount < 64)
    {
        alias(reinterpret_cast<IUnknown*>(ours), reinterpret_cast<IUnknown*>(game));
        g_aliasSent[g_aliasCount] = ours;
        g_aliasGame[g_aliasCount] = game;
        g_aliasTick[g_aliasCount] = now;
        InterlockedIncrement(&g_aliasCount);   // after the pair, for the readers above
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: lighting add-on told: our shader %p draws in place of the game's %p",
            ours, game);
        log_core(line);
    }
    ReleaseSRWLockExclusive(&g_aliasLock);
}

// ADR-0070: End turns the lighting add-on's enhancements off and on with ours (its NbgoSetEnhancements export; our build of
// it only, the original release has no such link). Found when called: ReShade loads it after our start.
static void companion_set_enhancements(int on)
{
    if (!g_companion)
    {
        return;
    }
    HMODULE addon = GetModuleHandleW(L"NBGO-Lighting.addon64");
    typedef void (*SetFn)(int);
    SetFn set = addon != NULL ? reinterpret_cast<SetFn>(GetProcAddress(addon, "NbgoSetEnhancements")) : NULL;
    if (set != NULL)
    {
        set(on);
    }
}

static void companion_start(void)
{
    int found = 0;
    if (g_companionMode != 0)
    {
        wchar_t dir[MAX_PATH] = L"";
        GetModuleFileNameW(NULL, dir, MAX_PATH);
        wchar_t* slash = wcsrchr(dir, L'\\');
        if (slash != NULL)
        {
            slash[1] = 0;
        }
        wchar_t pattern[MAX_PATH + 32];
        // ADR-0070: our build of the lighting add-on (NBGO-Lighting), or the original release it is built from
        const wchar_t* const names[] = { L"NBGO-Lighting.addon*", L"PhantomFX.addon*" };
        for (int i = 0; i < 2 && !found; ++i)
        {
            _snwprintf_s(pattern, MAX_PATH + 32, _TRUNCATE, L"%s%s", dir, names[i]);
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(pattern, &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                found = 1;
                FindClose(h);
            }
        }
    }
    g_companion = g_companionMode == 1 || (g_companionMode == -1 && found);
    if (!g_companion)
    {
        return;
    }
    // our built-in copy of their code (ADR-0069, archived) and its extras: their add-on does all of it
    g_rt4On = 0;
    g_rt4SmoothSun = 0;
    g_pfxFog = 0;
    g_upMode = 0;
    g_pfxFps = 0;
    g_pfxDrawDist = 0;
    // the automatic test stays: it ticks at companion_present (at_present, 2026-10-28); its ray variants skip themselves (rt4 = 0)
    g_dlaaEnable = 0;  // our DLAA would start NVIDIA's NGX on the device next to their DLSS
    nl_start();          // its settings (NBGO-Lighting.ini) into the menu's copy
    nl_install_pages();  // its rows in place of our old lighting's on the Light, Atmosphere and Image pages
    log_core(found ? "mgsvcs_core: companion mode (ADR-0070): the lighting add-on found: its lighting, fog, sky and "
        "anti-aliasing run; ours that overlap stay off (water, hit marker, photo mode, bike, dog stay)" :
        "mgsvcs_core: companion mode (ADR-0070): on by [phantom_fx] companion = 1");
}

static int companion_allowed(volatile int* sw)
{
    for (size_t i = 0; i < sizeof(kCompanionAllowed) / sizeof(kCompanionAllowed[0]); ++i)
    {
        if (kCompanionAllowed[i] == sw)
        {
            return 1;
        }
    }
    return 0;
}

// The feature thread, every 50 ms: a menu change, a preset or End bringing one back is put off again
static void companion_tick(void)
{
    if (!g_companion)
    {
        return;
    }
    nl_tick();   // a menu change sent to the lighting add-on
    atmo_update();   // am. 6: the game's weather for the clouds, here (CPU only), whatever the render hooks see
    const int n = (int)(sizeof(g_menuLiveSwitches) / sizeof(g_menuLiveSwitches[0]));
    for (int i = 0; i < n; ++i)
    {
        if (!companion_allowed(g_menuLiveSwitches[i]))
        {
            *g_menuLiveSwitches[i] = 0;
        }
    }
    g_ssfOn = 0;
    g_sunPcss = 0;
    g_atmoDome = 0.0f;
    g_atmoSun = 0.0f;
}

static DWORD WINAPI ao_toggle_thread(LPVOID param)
{
    int prev_ao = 0;
    int prev_bloom = 0;
    int prev_grade = 0;
    int prev_tone = 0;
    int prev_smaa = 0;
    int prev_cs = 0;
    int prev_gi = 0;
    int prev_dlaa = 0;
    int prev_dlaa_toggle = 0;
    int prev_menu = 0;
    int prev_water = 0;
    (void)param;
    for (;;)
    {
        int down;
        Sleep(50);
        menu_capture_cycle_tick();   // ADR-0040 U2: Fox / Legacy / Unified in turn while RenderDoc is attached
        snap_tick();                 // ADR-0040 U2b: snapshot hotkey / automatic snapshots
        water_hotkey(&prev_water);
        companion_tick();            // ADR-0070: our layers that overlap Phantom FX held off
        photo_hotkey_poll();         // ADR-0045 photo mode
        at_hotkey_poll();            // ADR-0069 am. 4: start an automatic test run now
        if (g_menuEnable)
        {
            down = (GetAsyncKeyState(g_menuHotkey) & 0x8000) != 0;
            if (down && !prev_menu)
            {
                menu_toggle();
            }
            prev_menu = down ? 1 : 0;
        }
        if (g_hangDumpHotkey != 0)
        {
            static int prev_dump = 0;
            down = (GetAsyncKeyState(g_hangDumpHotkey) & 0x8000) != 0;
            if (down && !prev_dump)
            {
                write_hang_dump();
            }
            prev_dump = down ? 1 : 0;
        }
        if (g_allOffHotkey != 0)
        {
            static int prev_all = 0;
            down = (GetAsyncKeyState(g_allOffHotkey) & 0x8000) != 0;
            if (down && !prev_all)
            {
                menu_set_all_off(g_menuAllOff ? 0 : 1);
                log_core(g_menuAllOff ? "mgsvcs_core: all effects off (hotkey)" : "mgsvcs_core: all effects back on (hotkey)");
                MessageBeep(g_menuAllOff ? MB_OK : MB_ICONASTERISK);
            }
            prev_all = down ? 1 : 0;
        }
        if (ao_armed())
        {
            down = (GetAsyncKeyState(g_aoHotkey) & 0x8000) != 0;
            if (down && !prev_ao)
            {
                char line[96];
                g_aoLive = g_aoLive ? 0 : 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: ao live=%d (hotkey)", g_aoLive);
                log_core(line);
                MessageBeep(g_aoLive ? MB_ICONASTERISK : MB_OK);
            }
            prev_ao = down ? 1 : 0;
        }
        if (bloom_armed())
        {
            down = (GetAsyncKeyState(g_bloomHotkey) & 0x8000) != 0;
            if (down && !prev_bloom)
            {
                char line[96];
                g_bloomLive = g_bloomLive ? 0 : 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: bloom live=%d (hotkey)", g_bloomLive);
                log_core(line);
                MessageBeep(g_bloomLive ? MB_ICONEXCLAMATION : MB_OK);
            }
            prev_bloom = down ? 1 : 0;
        }
        if (grade_armed())
        {
            down = (GetAsyncKeyState(g_gradeHotkey) & 0x8000) != 0;
            if (down && !prev_grade)
            {
                char line[96];
                g_gradeLive = g_gradeLive ? 0 : 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: grade live=%d (hotkey)", g_gradeLive);
                log_core(line);
                MessageBeep(g_gradeLive ? MB_ICONEXCLAMATION : MB_OK);
            }
            prev_grade = down ? 1 : 0;
        }
        if (gi_armed())
        {
            down = (GetAsyncKeyState(g_giHotkey) & 0x8000) != 0;
            if (down && !prev_gi)
            {
                char line[96];
                // on -> bounce view -> AO view -> normal check -> validate -> off -> on
                g_giLive = g_giLive == 0 ? 1 : (g_giLive >= 5 ? 0 : g_giLive + 1);
                sprintf_s(line, sizeof(line),
                    "mgsvcs_core: gi live=%d (hotkey; 0 off, 1 on, 2 bounce, 3 AO, 4 normal check, 5 validate)",
                    g_giLive);
                log_core(line);
                MessageBeep(g_giLive == 1 ? MB_ICONASTERISK : (g_giLive == 0 ? MB_OK : MB_ICONEXCLAMATION));
            }
            prev_gi = down ? 1 : 0;
        }
        if (cs_armed())
        {
            down = (GetAsyncKeyState(g_csHotkey) & 0x8000) != 0;
            if (down && !prev_cs)
            {
                char line[96];
                // ours -> raw mask view -> Fox -> ours
                g_csLive = g_csLive == 0 ? 1 : (g_csLive >= 2 ? 0 : 2);
                sprintf_s(line, sizeof(line), "mgsvcs_core: contact shadows live=%d (hotkey; 0 Fox, 1 ours, 2 mask)",
                    g_csLive);
                log_core(line);
                MessageBeep(g_csLive == 1 ? MB_ICONASTERISK : (g_csLive == 0 ? MB_OK : MB_ICONEXCLAMATION));
            }
            prev_cs = down ? 1 : 0;
        }
        if (smaa_armed())
        {
            down = (GetAsyncKeyState(g_smaaHotkey) & 0x8000) != 0;
            if (down && !prev_smaa)
            {
                char line[96];
                g_smaaLive = g_smaaLive ? 0 : 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: smaa live=%d (hotkey)", g_smaaLive);
                log_core(line);
                MessageBeep(g_smaaLive ? MB_ICONASTERISK : MB_OK);
            }
            prev_smaa = down ? 1 : 0;
        }
        if (tone_armed())
        {
            down = (GetAsyncKeyState(g_toneHotkey) & 0x8000) != 0;
            if (down && !prev_tone)
            {
                char line[96];
                // ours -> debug view -> Fox -> ours
                g_toneLive = g_toneLive == 1 ? 2 : (g_toneLive == 2 ? 0 : 1);
                sprintf_s(line, sizeof(line), "mgsvcs_core: tonemap live=%d (hotkey; 0 Fox, 1 ours, 2 debug)",
                    g_toneLive);
                log_core(line);
                MessageBeep(g_toneLive == 1 ? MB_ICONASTERISK : (g_toneLive == 2 ? MB_ICONEXCLAMATION : MB_OK));
            }
            prev_tone = down ? 1 : 0;
        }
        if (g_dlaaEnable)
        {
            down = (GetAsyncKeyState(g_dlaaToggleKey) & 0x8000) != 0;
            if (down && !prev_dlaa_toggle)
            {
                char line[96];
                g_dlaaLive = g_dlaaLive ? 0 : 1;
                g_dlaaResetNext = 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa live=%d (hotkey)", g_dlaaLive);
                log_core(line);
                MessageBeep(g_dlaaLive ? MB_ICONASTERISK : MB_OK);
            }
            prev_dlaa_toggle = down ? 1 : 0;
            // DLAA test cycle (2026-10-11): which part makes still objects move / parts blink?
            // 0 normal, 1 our lighting/water effects off (DLAA, tonemap, grade stay), 2 DLAA without jitter,
            // 3 Fox's fixed dither (no rotation). One key, live, no restart.
            static int prev_test = 0;
            static int test_mode = 0;
            static int saved_live[64];
            static int saved_jitter = 1, saved_dither = 1;
            const int n_live = (int)(sizeof(g_menuLiveSwitches) / sizeof(g_menuLiveSwitches[0]));
            down = (GetAsyncKeyState(VK_NEXT) & 0x8000) != 0;
            if (down && !prev_test && n_live <= 64)
            {
                static const char* const kNames[4] = { "normal", "our lighting/water effects off",
                    "DLAA jitter off", "dither rotation off" };
                char line[128];
                if (test_mode == 1)
                {
                    for (int i = 0; i < n_live; ++i)
                    {
                        *g_menuLiveSwitches[i] = saved_live[i];
                    }
                }
                else if (test_mode == 2)
                {
                    g_dlaaJitter = saved_jitter;
                }
                else if (test_mode == 3)
                {
                    g_dlaaDitherRotate = saved_dither;
                }
                test_mode = (test_mode + 1) % 4;
                if (test_mode == 1)
                {
                    for (int i = 0; i < n_live; ++i)
                    {
                        volatile int* sw = g_menuLiveSwitches[i];
                        saved_live[i] = *sw;
                        if (sw != &g_dlaaLive && sw != &g_smaaLive && sw != &g_toneLive && sw != &g_gradeLive)
                        {
                            *sw = 0;
                        }
                    }
                }
                else if (test_mode == 2)
                {
                    saved_jitter = g_dlaaJitter;
                    g_dlaaJitter = 0;
                }
                else if (test_mode == 3)
                {
                    saved_dither = g_dlaaDitherRotate;
                    g_dlaaDitherRotate = 0;
                }
                g_dlaaResetNext = 1;
                sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa test mode %d: %s (PageDown)", test_mode,
                    kNames[test_mode]);
                log_core(line);
                MessageBeep(test_mode == 0 ? MB_ICONASTERISK : MB_OK);
            }
            prev_test = down ? 1 : 0;
        }
        if (g_dlaaDebugView)
        {
            down = (GetAsyncKeyState(g_dlaaHotkey) & 0x8000) != 0;
            if (down && !prev_dlaa)
            {
                char line[96];
                g_dlaaDebugLive = (g_dlaaDebugLive + 1) % 3;
                sprintf_s(line, sizeof(line), "mgsvcs_core: dlaa velocity view=%d (hotkey)", g_dlaaDebugLive);
                log_core(line);
                MessageBeep(g_dlaaDebugLive ? MB_ICONEXCLAMATION : MB_OK);
            }
            prev_dlaa = down ? 1 : 0;
        }
    }
}

// INI keys of the voxel world, lamp shadows and radiance cache (own function: the main parser chain hit the compiler's nesting limit).
static int parse_voxel_keys(const char* section, const char* line, const char* eq)
{
    if (lm_parse_key(section, line, eq) || snap_parse_key(section, line, eq) || pg_parse_key(section, line, eq) ||
        ss2_parse_key(section, line, eq) || eye_parse_key(section, line, eq) || vg2_parse_key(section, line, eq))
    {
        return 1;
    }
    if (_stricmp(section, "exposure") == 0)
    {
        if (strstr(line, "enable"))
        {
            g_expEnable = atoi(eq + 1) != 0;
        }
        else if (strstr(line, "fixed_ev"))   // before "fixed" (its prefix)
        {
            g_expFixedEv = (float)atof(eq + 1);
            g_expFixedEv = g_expFixedEv < -8.0f ? -8.0f : (g_expFixedEv > 10.0f ? 10.0f : g_expFixedEv);
        }
        else if (strstr(line, "fixed"))
        {
            g_expFixed = atoi(eq + 1) != 0 ? 1 : 0;
        }
        else if (strstr(line, "strength") && !strstr(line, "night"))
        {
            g_expStrength = (float)atof(eq + 1);
            g_expStrength = g_expStrength < 0.0f ? 0.0f : (g_expStrength > 1.0f ? 1.0f : g_expStrength);
        }
        else if (strstr(line, "adapt_seconds"))
        {
            g_expSeconds = (float)atof(eq + 1);
            g_expSeconds = g_expSeconds < 1.0f ? 1.0f : (g_expSeconds > 600.0f ? 600.0f : g_expSeconds);
        }
        else if (strstr(line, "night_darkness"))
        {
            g_expNightDark = (float)atof(eq + 1);
            g_expNightDark = g_expNightDark < 0.0f ? 0.0f : (g_expNightDark > 8.0f ? 8.0f : g_expNightDark);
        }
        else if (strstr(line, "night_strength"))
        {
            g_expNight = (float)atof(eq + 1);
            g_expNight = g_expNight < 0.0f ? 0.0f : (g_expNight > 1.0f ? 1.0f : g_expNight);
        }
        else if (strstr(line, "night_allow"))
        {
            g_expNightAllow = (float)atof(eq + 1);
            g_expNightAllow = g_expNightAllow < 1.0f ? 1.0f : (g_expNightAllow > 50.0f ? 50.0f : g_expNightAllow);
        }
        else if (strstr(line, "day_exposure"))
        {
            g_expDay = (float)atof(eq + 1);
            g_expDayFixed = g_expDay > 0.0f;
            g_expDay = g_expDay > 0.0f ? g_expDay : 0.0f;
        }
        else if (strstr(line, "max_darken"))
        {
            g_expMinK = (float)atof(eq + 1);
            g_expMinK = g_expMinK < 0.02f ? 0.02f : (g_expMinK > 1.0f ? 1.0f : g_expMinK);
        }
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "contact_ao"))
    {
        g_vxAoContact = (float)atof(eq + 1);
        g_vxAoContact = g_vxAoContact < 0.0f ? 0.0f : (g_vxAoContact > 1.0f ? 1.0f : g_vxAoContact);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "ambient_keep"))
    {
        g_vxAmbKeep = (float)atof(eq + 1);
        g_vxAmbKeep = g_vxAmbKeep < 0.0f ? 0.0f : (g_vxAmbKeep > 1.0f ? 1.0f : g_vxAmbKeep);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "near_field_mix"))
    {
        g_nfMix = (float)atof(eq + 1);
        g_nfMix = g_nfMix < 0.0f ? 0.0f : (g_nfMix > 1.0f ? 1.0f : g_nfMix);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "near_field_reach"))
    {
        g_nfReach = (float)atof(eq + 1);
        g_nfReach = g_nfReach < 2.0f ? 2.0f : (g_nfReach > 32.0f ? 32.0f : g_nfReach);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "near_field"))
    {
        g_nfLive = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "pt_ambient"))
    {
        g_vxPtPixels = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "path_traced"))
    {
        g_vxPathTrace = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "pt_blend"))
    {
        g_vxPtBlend = (float)atof(eq + 1);
        g_vxPtBlend = g_vxPtBlend < 0.02f ? 0.02f : (g_vxPtBlend > 1.0f ? 1.0f : g_vxPtBlend);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "pt_reach"))
    {
        g_vxPtReach = (float)atof(eq + 1);
        g_vxPtReach = g_vxPtReach < 4.0f ? 4.0f : (g_vxPtReach > 120.0f ? 120.0f : g_vxPtReach);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "ambient_takeover"))
    {
        g_skyTakeover = (float)atof(eq + 1);
        g_skyTakeover = g_skyTakeover < 0.0f ? 0.0f : (g_skyTakeover > 1.0f ? 1.0f : g_skyTakeover);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "water_refl"))
    {
        g_vxWaterRefl = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "spot_lights"))
    {
        g_llsSpot = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "carve"))
    {
        g_vxCarve = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_gi_ss_share"))
    {
        g_vxSsShare = (float)atof(eq + 1);
        g_vxSsShare = g_vxSsShare < 0.0f ? 0.0f : (g_vxSsShare > 1.0f ? 1.0f : g_vxSsShare);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "enable"))
    {
        g_vxEnable = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "lamp_memory"))
    {
        g_lampMemSec = (float)atof(eq + 1);
        g_lampMemSec = g_lampMemSec < 0.0f ? 0.0f : (g_lampMemSec > 60.0f ? 60.0f : g_lampMemSec);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "multi_bounce"))
    {
        g_vxMultiBounce = (float)atof(eq + 1);
        g_vxMultiBounce = g_vxMultiBounce < 0.0f ? 0.0f : (g_vxMultiBounce > 1.0f ? 1.0f : g_vxMultiBounce);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_refl_strength"))
    {
        g_vxReflStrength = (float)atof(eq + 1);
        g_vxReflStrength = g_vxReflStrength < 0.0f ? 0.0f : (g_vxReflStrength > 2.0f ? 2.0f : g_vxReflStrength);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_refl_max_rough"))
    {
        g_vxReflMaxRough = (float)atof(eq + 1);
        g_vxReflMaxRough = g_vxReflMaxRough < 0.05f ? 0.05f : (g_vxReflMaxRough > 1.0f ? 1.0f : g_vxReflMaxRough);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_refl_cone"))
    {
        g_vxReflCone = (float)atof(eq + 1);
        g_vxReflCone = g_vxReflCone < 0.25f ? 0.25f : (g_vxReflCone > 3.0f ? 3.0f : g_vxReflCone);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_refl"))
    {
        g_vxReflLive = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_sun_scale"))
    {
        g_vxSunScale = (float)atof(eq + 1);
        g_vxSunScale = g_vxSunScale < 0.0f ? 0.0f : (g_vxSunScale > 4.0f ? 4.0f : g_vxSunScale);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_sky_scale"))
    {
        g_vxSkyScale = (float)atof(eq + 1);
        g_vxSkyScale = g_vxSkyScale < 0.0f ? 0.0f : (g_vxSkyScale > 4.0f ? 4.0f : g_vxSkyScale);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_lamp_scale"))
    {
        g_vxLampScale = (float)atof(eq + 1);
        g_vxLampScale = g_vxLampScale < 0.0f ? 0.0f : (g_vxLampScale > 4.0f ? 4.0f : g_vxLampScale);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_light"))
    {
        g_vxLightLive = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_ao_strength"))
    {
        g_vxAoStrength = (float)atof(eq + 1);
        g_vxAoStrength = g_vxAoStrength < 0.0f ? 0.0f : (g_vxAoStrength > 1.0f ? 1.0f : g_vxAoStrength);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_gi_intensity"))
    {
        g_vxGiIntensity = (float)atof(eq + 1);
        g_vxGiIntensity = g_vxGiIntensity < 0.0f ? 0.0f : (g_vxGiIntensity > 8.0f ? 8.0f : g_vxGiIntensity);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_gi_reach"))
    {
        g_vxGiReach = (float)atof(eq + 1);
        g_vxGiReach = g_vxGiReach < 2.0f ? 2.0f : (g_vxGiReach > 60.0f ? 60.0f : g_vxGiReach);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_gi"))
    {
        g_vxGiLive = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_ao_power"))
    {
        g_vxAoPower = (float)atof(eq + 1);
        g_vxAoPower = g_vxAoPower < 0.5f ? 0.5f : (g_vxAoPower > 4.0f ? 4.0f : g_vxAoPower);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_ao_radius"))
    {
        g_vxAoRadius = (float)atof(eq + 1);
        g_vxAoRadius = g_vxAoRadius < 1.0f ? 1.0f : (g_vxAoRadius > 60.0f ? 60.0f : g_vxAoRadius);
        return 1;
    }
    if (_stricmp(section, "voxel_gi") == 0 && strstr(line, "rt_ao"))
    {
        g_vxAoLive = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "radiance_cache") == 0 && strstr(line, "enable"))
    {
        g_rcEnable = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "radiance_cache") == 0 && strstr(line, "sky_occlusion"))
    {
        g_svEnable = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "radiance_cache") == 0 && strstr(line, "sky_strength"))
    {
        g_svStrength = (float)atof(eq + 1);
        g_svStrength = g_svStrength < 0.0f ? 0.0f : (g_svStrength > 1.0f ? 1.0f : g_svStrength);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "enable"))
    {
        g_llsEnable = atoi(eq + 1) != 0;
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "strength"))
    {
        g_llsStrength = (float)atof(eq + 1);
        g_llsStrength = g_llsStrength < 0.0f ? 0.0f : (g_llsStrength > 1.0f ? 1.0f : g_llsStrength);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "max_ray"))
    {
        g_llsRay = (float)atof(eq + 1);
        g_llsRay = g_llsRay < 0.5f ? 0.5f : (g_llsRay > 20.0f ? 20.0f : g_llsRay);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "thickness"))
    {
        g_llsThickness = (float)atof(eq + 1);
        g_llsThickness = g_llsThickness < 0.05f ? 0.05f : (g_llsThickness > 3.0f ? 3.0f : g_llsThickness);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "steps"))
    {
        g_llsSteps = atoi(eq + 1);
        g_llsSteps = g_llsSteps < 4 ? 4 : (g_llsSteps > 48 ? 48 : g_llsSteps);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "light_size"))
    {
        g_llsLightSize = (float)atof(eq + 1);
        g_llsLightSize = g_llsLightSize < 0.0f ? 0.0f : (g_llsLightSize > 1.0f ? 1.0f : g_llsLightSize);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "voxel_shadows"))
    {
        g_llsVoxel = (float)atof(eq + 1);
        g_llsVoxel = g_llsVoxel < 0.0f ? 0.0f : (g_llsVoxel > 1.0f ? 1.0f : g_llsVoxel);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "light_body"))
    {
        g_llsBody = (float)atof(eq + 1);
        g_llsBody = g_llsBody < 0.0f ? 0.0f : (g_llsBody > 2.0f ? 2.0f : g_llsBody);
        return 1;
    }
    if (_stricmp(section, "local_light_shadows") == 0 && strstr(line, "bias"))
    {
        g_llsBias = (float)atof(eq + 1);
        g_llsBias = g_llsBias < 0.005f ? 0.005f : (g_llsBias > 0.3f ? 0.3f : g_llsBias);
        return 1;
    }
    return 0;
}

static void read_ini(void)
{
    FILE* f = NULL;
    char line[256];
    g_dumpEnabled = 1;
    g_dumpTextures = 1;
    g_dumpViews = 1;
    g_tintEnabled = 0;
    g_presentHookEnabled = 0;
    g_tintSimplePs = 0;
    g_statusHud = 0;
    g_menuEnable = 1;
    g_menuHotkey = VK_INSERT;
    strcpy_s(g_menuGameFont, sizeof(g_menuGameFont), "mgsvcs_ui\\font_def_ltn.ffnt");
    g_menuGameFontSize = 17.0f;
    g_aoProbe = 0;
    g_aoEnable = 0;
    g_aoIntensity = 1.0f;
    g_aoRadius = 2.0f;
    g_aoLive = 0;
    g_aoHotkey = VK_F8;
    g_bloomProbe = 0;
    g_bloomEnable = 0;
    g_bloomIntensity = 1.0f;
    g_bloomThreshold = 0.12f;
    g_bloomLive = 0;
    g_bloomHotkey = VK_F9;
    g_gradeProbe = 0;
    g_gradeEnable = 0;
    g_gradeLive = 0;
    g_gradeHotkey = VK_F10;
    g_dlaaObserve = 0;
    g_dlaaDebugView = 0;
    g_dlaaCamera = 0;
    g_dlaaEnable = 0;
    g_dlaaLive = 0;
    g_dlaaToggleKey = VK_F6;
    g_dlaaInput = 1;
    g_dlaaMotionPrecise = 1;
    g_dlaaFloatVel = 0;
    g_dlaaJitter = 1;
    g_dlaaJitterObjFix = 1;
    g_dlaaProbe = 0;
    g_dlaaJitterOffset = 1;
    g_dlaaDitherRotate = 1;
    g_dlaaCutReset = 1;
    g_dlaaPreset = 0;
    g_dlaaDebugLive = 0;
    g_dlaaHotkey = VK_F7;
    g_tintAlpha = 0.28f;
    {
        static int captured = 0;
        if (!captured)
        {
            menu_capture_builtins();   // built-in setting values, the fallback of the menu's reset
            captured = 1;
        }
    }
    if (fopen_s(&f, "mgsvcs.ini", "r") != 0 || f == NULL)
    {
        return;
    }
    {
        char section[64] = "";
        while (fgets(line, sizeof(line), f))
        {
            char* eq;
            if (line[0] == ';' || line[0] == '#' )
            {
                continue;
            }
            if (line[0] == '[')
            {
                size_t n = 0;
                const char* start = line + 1;
                while (start[n] != 0 && start[n] != ']' && n < sizeof(section) - 1)
                {
                    section[n] = start[n];
                    n++;
                }
                section[n] = 0;
                continue;
            }
            eq = strchr(line, '=');
            if (eq == NULL)
            {
                continue;
            }
            if (_stricmp(section, "water") == 0)
            {
                water_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "ground") == 0)
            {
                ground_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "grass") == 0)
            {
                grass_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "wall_relief") == 0)
            {
                wall_relief_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "terrain_blend") == 0)
            {
                tblend_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "bike") == 0)
            {
                bike_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "ridgeback") == 0)
            {
                dog_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "clouds") == 0)
            {
                clouds_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "film") == 0)
            {
                film_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "hair") == 0)
            {
                hair_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "cutscene_lens") == 0)
            {
                dof_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "fps") == 0)   // ADR-0076 F0 (mgsvcs_fps.h; parsed before it is included: globals only)
            {
                fps_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "probe") == 0)
            {
                if (strstr(line, "enable"))
                {
                    g_probeEnable = atoi(eq + 1) != 0;
                }
                continue;
            }
            if (_stricmp(section, "autotest") == 0)   // ADR-0069 am. 4 (mgsvcs_autotest.h; parsed before it is included: globals only)
            {
                autotest_ini_line(line, eq + 1);
                continue;
            }
            if (_stricmp(section, "phantom_fx") == 0)   // ADR-0069 am. 16
            {
                if (strstr(line, "unlock_fps"))
                {
                    g_pfxFps = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "draw_distance"))
                {
                    const int v = atoi(eq + 1);
                    g_pfxDrawDist = v < 0 ? 0 : (v > 2 ? 2 : v);
                }
                else if (strstr(line, "upscale_mode"))
                {
                    const int v = atoi(eq + 1);
                    g_upMode = v < 0 ? 0 : (v > 6 ? 6 : v);
                }
                else if (strstr(line, "upscaler"))
                {
                    g_upFsr = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "dlss_preset"))
                {
                    g_upPreset = atoi(eq + 1);
                }
                else if (strstr(line, "sharpness"))
                {
                    g_upSharpness = (float)atof(eq + 1);
                }
                else if (strstr(line, "custom_scale"))
                {
                    g_upScale = (float)atof(eq + 1);
                }
                else if (strstr(line, "mip_bias_offset"))
                {
                    g_upMipBias = (float)atof(eq + 1);
                }
                else if (strstr(line, "volumetric_fog"))   // am. 16 step 3
                {
                    g_pfxFog = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "atmosphere_look"))
                {
                    g_pfxFogLook = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "atmosphere_haze"))
                {
                    const float v = (float)atof(eq + 1);
                    g_pfxFogHaze = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
                }
                else if (strstr(line, "local_air"))   // ADR-0070 am. 22
                {
                    g_localAir = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "companion"))   // ADR-0070
                {
                    g_companionMode = atoi(eq + 1);
                    g_companionMode = g_companionMode < -1 ? -1 : (g_companionMode > 1 ? 1 : g_companionMode);
                }
                continue;
            }
            if (_stricmp(section, "rt_world") == 0)   // ADR-0069
            {
                if (strstr(line, "scene_log"))
                {
                    g_rtwSceneLog = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_lights"))
                {
                    g_rt4Lights = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_smooth_sun"))
                {
                    g_rt4SmoothSun = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_pfx_look"))
                {
                    g_rt4PfxLook = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_sun_rays"))
                {
                    g_rt4Shadows = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_debug"))
                {
                    g_rt4Debug = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_gi_rays"))
                {
                    const int v = atoi(eq + 1);
                    g_rt4GiRays = v <= 1 ? 1 : (v >= 4 ? 4 : 2);
                }
                else if (strstr(line, "rt4_gi_strength"))
                {
                    const float v = (float)atof(eq + 1);
                    g_rt4GiStrength = v < 0.0f ? 0.0f : (v > 4.0f ? 4.0f : v);
                }
                else if (strstr(line, "rt4_gi"))
                {
                    g_rt4Gi = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "rt4_sun_apply"))
                {
                    const int v = atoi(eq + 1);
                    g_rt4SunApply = v < 0 ? 0 : (v > 2 ? 2 : v);
                }
                else if (strstr(line, "rt4_sun_size"))
                {
                    const float v = (float)atof(eq + 1);
                    g_rt4SunSize = v < 0.05f ? 0.05f : (v > 5.0f ? 5.0f : v);
                }
                else if (strstr(line, "rt4"))
                {
                    g_rt4On = atoi(eq + 1) != 0;
                }
                continue;
            }
            if (_stricmp(section, "photo") == 0)
            {
                if (strstr(line, "hotkey"))
                {
                    g_photoHotkey = parse_hotkey(eq + 1);
                }
                else if (strstr(line, "dof_v1"))
                {
                    g_pdV1 = atoi(eq + 1) != 0;   // ADR-0055: the archived single-pass lens blur
                }
                else if (strstr(line, "enable"))
                {
                    g_photoEnable = atoi(eq + 1) != 0;
                }
                continue;
            }
            if (_stricmp(section, "char_light") == 0)
            {
                if (strstr(line, "debug"))
                {
                    g_clDebug = atoi(eq + 1) != 0;   // ADR-0075: the mask alone, bright green
                }
                continue;
            }
            if (_stricmp(section, "hitmarker") == 0)
            {
                if (strstr(line, "sync_probe"))
                {
                    g_hlSyncProbe = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "lua_log"))
                {
                    g_hlLogLines = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "enable"))
                {
                    g_hmMarkerEnable = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "size"))
                {
                    g_hmSize = (float)atof(eq + 1);
                }
                else if (strstr(line, "opacity"))
                {
                    g_hmOpacity = (float)atof(eq + 1);
                }
                continue;
            }
            if (_stricmp(section, "menu") == 0)
            {
                if (strstr(line, "game_font_size"))
                {
                    g_menuGameFontSize = (float)atof(eq + 1);
                }
                else if (strstr(line, "game_font"))
                {
                    // value up to a ';' comment or line end, spaces trimmed
                    const char* v = eq + 1;
                    size_t n;
                    while (*v == ' ' || *v == '\t')
                    {
                        v++;
                    }
                    n = strcspn(v, ";\r\n");
                    while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t'))
                    {
                        n--;
                    }
                    if (n >= sizeof(g_menuGameFont))
                    {
                        n = sizeof(g_menuGameFont) - 1;
                    }
                    memcpy(g_menuGameFont, v, n);
                    g_menuGameFont[n] = 0;
                }
                else if (strstr(line, "enable"))
                {
                    g_menuEnable = atoi(eq + 1) != 0;
                }
                else if (strstr(line, "hotkey"))
                {
                    g_menuHotkey = parse_hotkey(eq + 1);
                }
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "source_log"))
            {
                g_toneSourceLog = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "rain_copy"))
            {
                g_rainCopy = atoi(eq + 1) != 0;   // S2
            }
            else if (strstr(line, "log_combine"))
            {
                g_logCombine = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "dump_asm"))
            {
                g_dumpAsm = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "dump_pixel_shaders"))
            {
                g_dumpEnabled = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "dump_textures"))
            {
                g_dumpTextures = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "dump_views"))
            {
                g_dumpViews = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "status_hud"))
            {
                g_statusHud = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "tint_simple_ps"))
            {
                g_tintSimplePs = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "present_noop"))
            {
                g_presentHookEnabled = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "tint_overlay"))
            {
                g_tintEnabled = atoi(eq + 1) != 0;
            }
            else if (strstr(line, "tint_alpha"))
            {
                g_tintAlpha = (float)atof(eq + 1);
                if (g_tintAlpha < 0.0f)
                {
                    g_tintAlpha = 0.0f;
                }
                if (g_tintAlpha > 1.0f)
                {
                    g_tintAlpha = 1.0f;
                }
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "observe"))
            {
                g_dlaaObserve = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "enable"))
            {
#ifdef MGSVCS_DLAA
                g_dlaaEnable = atoi(eq + 1) != 0;
                g_dlaaLive = g_dlaaEnable;
#else
                if (atoi(eq + 1) != 0)
                {
                    log_core("mgsvcs_core: dlaa enable=1 ignored: built without the DLSS SDK");
                }
#endif
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "probe"))
            {
                g_dlaaProbe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "dither_rotate"))
            {
                g_dlaaDitherRotate = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "cut_reset"))
            {
                g_dlaaCutReset = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "preset"))
            {
                char v = (char)tolower((unsigned char)*(eq + 1 + strspn(eq + 1, " \t")));
                g_dlaaPreset = v == 'k' ? 11u : v == 'l' ? 12u : v == 'm' ? 13u : 0u;
#ifdef MGSVCS_DLAA
                g_dlaaRuntime.SetPreset(g_dlaaPreset);
#endif
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "jitter_offset"))
            {
                g_dlaaJitterOffset = atoi(eq + 1);
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "jitter_object_fix"))
            {
                g_dlaaJitterObjFix = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "jitter"))
            {
                g_dlaaJitter = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "float_velocity"))
            {
                g_dlaaFloatVel = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "velocity_textures"))
            {
                long a = 0;
                long b = -1;
                if (sscanf_s(eq + 1, " %ld , %ld", &a, &b) >= 1)
                {
                    g_dlaaFloatVelNumbers[0] = a;
                    g_dlaaFloatVelNumbers[1] = b;
                }
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "object_bias"))
            {
#ifdef MGSVCS_DLAA
                g_dlaaRuntime.SetObjectBias((float)atof(eq + 1));
#endif
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "camera_motion"))
            {
                g_dlaaMotionPrecise = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "input"))
            {
                g_dlaaInput = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "motion_deadzone"))
            {
#ifdef MGSVCS_DLAA
                g_dlaaRuntime.SetMotionDeadzone(atoi(eq + 1) != 0);
#endif
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "toggle_key"))
            {
                g_dlaaToggleKey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "camera_log"))
            {
                g_dlaaCamera = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "debug_view"))
            {
                g_dlaaDebugView = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "dlaa") == 0 && strstr(line, "hotkey"))
            {
                g_dlaaHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "ao") == 0 && strstr(line, "hotkey"))
            {
                g_aoHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "ao") == 0 && strstr(line, "probe"))
            {
                g_aoProbe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "ao") == 0 && strstr(line, "enable"))
            {
                g_aoEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "ao") == 0 && strstr(line, "intensity"))
            {
                g_aoIntensity = (float)atof(eq + 1);
                if (g_aoIntensity < 0.0f)
                {
                    g_aoIntensity = 0.0f;
                }
                if (g_aoIntensity > 4.0f)
                {
                    g_aoIntensity = 4.0f;
                }
            }
            else if (_stricmp(section, "ao") == 0 && strstr(line, "radius"))
            {
                g_aoRadius = (float)atof(eq + 1);
                if (g_aoRadius < 0.25f)
                {
                    g_aoRadius = 0.25f;
                }
                if (g_aoRadius > 8.0f)
                {
                    g_aoRadius = 8.0f;
                }
            }
            else if (_stricmp(section, "bloom") == 0 && strstr(line, "intensity"))
            {
                g_bloomIntensity = (float)atof(eq + 1);
                if (g_bloomIntensity < 0.0f)
                {
                    g_bloomIntensity = 0.0f;
                }
                if (g_bloomIntensity > 4.0f)
                {
                    g_bloomIntensity = 4.0f;
                }
            }
            else if (_stricmp(section, "bloom") == 0 && strstr(line, "threshold"))
            {
                g_bloomThreshold = (float)atof(eq + 1);
                if (g_bloomThreshold < 0.02f)
                {
                    g_bloomThreshold = 0.02f;
                }
                if (g_bloomThreshold > 1.0f)
                {
                    g_bloomThreshold = 1.0f;
                }
            }
            else if (_stricmp(section, "bloom") == 0 && strstr(line, "hotkey"))
            {
                g_bloomHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "bloom") == 0 && strstr(line, "probe"))
            {
                g_bloomProbe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "bloom") == 0 && strstr(line, "enable"))
            {
                g_bloomEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "hotkey"))
            {
                g_gradeHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "probe"))
            {
                g_gradeProbe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "enable"))
            {
                g_gradeEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "contrast"))
            {
                g_gradeContrast = (float)atof(eq + 1);
                if (g_gradeContrast < 0.5f)
                {
                    g_gradeContrast = 0.5f;
                }
                if (g_gradeContrast > 1.5f)
                {
                    g_gradeContrast = 1.5f;
                }
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "saturation"))
            {
                g_gradeSaturation = (float)atof(eq + 1);
                if (g_gradeSaturation < 0.0f)
                {
                    g_gradeSaturation = 0.0f;
                }
                if (g_gradeSaturation > 2.0f)
                {
                    g_gradeSaturation = 2.0f;
                }
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "curve"))
            {
                g_toneCurve = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_max"))
            {
                g_gtMax = (float)atof(eq + 1);
                g_gtMax = g_gtMax < 0.5f ? 0.5f : (g_gtMax > 2.0f ? 2.0f : g_gtMax);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_contrast"))
            {
                g_gtContrast = (float)atof(eq + 1);
                g_gtContrast = g_gtContrast < 0.5f ? 0.5f : (g_gtContrast > 2.0f ? 2.0f : g_gtContrast);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_linear_start"))
            {
                g_gtLinStart = (float)atof(eq + 1);
                g_gtLinStart = g_gtLinStart < 0.05f ? 0.05f : (g_gtLinStart > 0.6f ? 0.6f : g_gtLinStart);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_linear_length"))
            {
                g_gtLinLength = (float)atof(eq + 1);
                g_gtLinLength = g_gtLinLength < 0.0f ? 0.0f : (g_gtLinLength > 0.9f ? 0.9f : g_gtLinLength);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_black"))
            {
                g_gtBlack = (float)atof(eq + 1);
                g_gtBlack = g_gtBlack < 1.0f ? 1.0f : (g_gtBlack > 3.0f ? 3.0f : g_gtBlack);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "gt_pedestal"))
            {
                g_gtPedestal = (float)atof(eq + 1);
                g_gtPedestal = g_gtPedestal < 0.0f ? 0.0f : (g_gtPedestal > 0.1f ? 0.1f : g_gtPedestal);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "hotkey"))
            {
                g_giHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "enable"))
            {
                g_giEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "intensity"))
            {
                g_giIntensity = (float)atof(eq + 1);
                g_giIntensity = g_giIntensity < 0.0f ? 0.0f : (g_giIntensity > 20.0f ? 20.0f : g_giIntensity);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "radius"))
            {
                g_giRadius = (float)atof(eq + 1);
                g_giRadius = g_giRadius < 0.5f ? 0.5f : (g_giRadius > 25.0f ? 25.0f : g_giRadius);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "steps"))
            {
                g_giSteps = atoi(eq + 1);
                g_giSteps = g_giSteps < 4 ? 4 : (g_giSteps > 32 ? 32 : g_giSteps);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "rotations"))
            {
                g_giRotations = atoi(eq + 1);
                g_giRotations = g_giRotations < 1 ? 1 : (g_giRotations > 8 ? 8 : g_giRotations);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "thickness"))
            {
                g_giThickness = (float)atof(eq + 1);
                g_giThickness = g_giThickness < 0.01f ? 0.01f : (g_giThickness > 10.0f ? 10.0f : g_giThickness);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "falloff"))
            {
                g_giExp = (float)atof(eq + 1);
                g_giExp = g_giExp < 1.0f ? 1.0f : (g_giExp > 3.0f ? 3.0f : g_giExp);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "ao_source"))
            {
                g_giAoSource = atoi(eq + 1);
                g_giAoSource = g_giAoSource < 0 ? 0 : (g_giAoSource > 2 ? 2 : g_giAoSource);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "ao_strength"))
            {
                g_giAoStrength = (float)atof(eq + 1);
                g_giAoStrength = g_giAoStrength < 0.0f ? 0.0f : (g_giAoStrength > 4.0f ? 4.0f : g_giAoStrength);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "ambient_level"))
            {
                g_giAmbient = (float)atof(eq + 1);
                g_giAmbient = g_giAmbient < 0.0f ? 0.0f : (g_giAmbient > 2.0f ? 2.0f : g_giAmbient);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "multibounce"))
            {
                g_giMultiBounce = (float)atof(eq + 1);
                g_giMultiBounce = g_giMultiBounce < 0.0f ? 0.0f : (g_giMultiBounce > 1.0f ? 1.0f : g_giMultiBounce);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "saturation"))
            {
                g_giSaturation = (float)atof(eq + 1);
                g_giSaturation = g_giSaturation < 0.0f ? 0.0f : (g_giSaturation > 4.0f ? 4.0f : g_giSaturation);
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "ao_indirect_only"))
            {
                g_giAoIndirect = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "gi") == 0 && strstr(line, "backface"))
            {
                g_giBackface = (float)atof(eq + 1);
                g_giBackface = g_giBackface < 0.0f ? 0.0f : (g_giBackface > 1.0f ? 1.0f : g_giBackface);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "hotkey"))
            {
                g_csHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "enable"))
            {
                g_csEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "samples"))
            {
                g_csSamples = atoi(eq + 1);
                g_csSamples = g_csSamples < 16 ? 16 : (g_csSamples > 120 ? 120 : g_csSamples);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "thickness"))
            {
                g_csThickness = (float)atof(eq + 1);
                g_csThickness = g_csThickness < 0.0005f ? 0.0005f : (g_csThickness > 0.2f ? 0.2f : g_csThickness);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "bilinear"))
            {
                g_csBilinear = (float)atof(eq + 1);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "contrast"))
            {
                g_csContrast = (float)atof(eq + 1);
                g_csContrast = g_csContrast < 1.0f ? 1.0f : g_csContrast;
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "light_axis"))
            {
                float ax = 1.0f;
                float ay = 1.0f;
                float az = 1.0f;
                if (sscanf_s(eq + 1, "%f %f %f", &ax, &ay, &az) == 3)
                {
                    g_csAxis[0] = ax < 0.0f ? -1.0f : 1.0f;
                    g_csAxis[1] = ay < 0.0f ? -1.0f : 1.0f;
                    g_csAxis[2] = az < 0.0f ? -1.0f : 1.0f;
                }
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "strength"))
            {
                g_csStrength = (float)atof(eq + 1);
                g_csStrength = g_csStrength < 0.0f ? 0.0f : (g_csStrength > 1.0f ? 1.0f : g_csStrength);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "fade_start"))
            {
                g_csFadeStart = (float)atof(eq + 1);
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "fade_range"))
            {
                g_csFadeRange = (float)atof(eq + 1);
                g_csFadeRange = g_csFadeRange < 0.1f ? 0.1f : g_csFadeRange;
            }
            else if (_stricmp(section, "contact_shadows") == 0 && strstr(line, "foliage"))
            {
                g_csFoliage = (float)atof(eq + 1);
                g_csFoliage = g_csFoliage < 0.0f ? 0.0f : (g_csFoliage > 1.0f ? 1.0f : g_csFoliage);
            }
            else if (_stricmp(section, "local_lights") == 0 && strstr(line, "static_max"))
            {
                g_llStatic = atoi(eq + 1) < 0 ? 0 : (atoi(eq + 1) > 256 ? 256 : atoi(eq + 1));
            }
            else if (_stricmp(section, "local_lights") == 0 && strstr(line, "dynamic_max"))
            {
                g_llDynamic = atoi(eq + 1) < 0 ? 0 : (atoi(eq + 1) > 256 ? 256 : atoi(eq + 1));
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "preset_log"))
            {
                g_spLog = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "range_mult"))
            {
                const float v = (float)atof(eq + 1);
                g_spRangeMul = v <= 0.0f ? 0.0f : (v < 1.0f ? 1.0f : (v > 4.0f ? 4.0f : v));
            }
            // ADR-0061 X1: screen-space far sun shadows (mgsvcs_ssfar.h), the longer keys first
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "screen_far_samples"))
            {
                const int v = atoi(eq + 1);
                g_ssfSamples = v < 30 ? 30 : (v > 256 ? 256 : v);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "screen_far_start"))
            {
                const float v = (float)atof(eq + 1);
                g_ssfStart = v < 0.0f ? 0.0f : (v > 1000.0f ? 1000.0f : v);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "screen_far_ramp"))
            {
                const float v = (float)atof(eq + 1);
                g_ssfRamp = v < 1.0f ? 1.0f : (v > 500.0f ? 500.0f : v);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "screen_far_strength"))
            {
                const float v = (float)atof(eq + 1);
                g_ssfStrength = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "screen_far"))
            {
                g_ssfOn = atoi(eq + 1) != 0 ? 1 : 0;
            }
            else if (_stricmp(section, "local_lights") == 0 && strstr(line, "log_budget"))
            {
                g_llLog = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "require_offline_exe"))
            {
                g_requireOfflineExe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "shader_cache"))
            {
                g_scEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "idle") && !strstr(line, "_idle"))
            {
                g_pluginIdle = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "disable_in_renderdoc"))
            {
                g_disableInRenderdoc = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "hang_dump_hotkey"))
            {
                g_hangDumpHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "core") == 0 && strstr(line, "all_effects_hotkey"))
            {
                g_allOffHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "enable"))
            {
                g_sunEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "softness"))
            {
                g_sunSoftness = (float)atof(eq + 1);
                g_sunSoftness = g_sunSoftness < 0.0f ? 0.0f : (g_sunSoftness > 3.0f ? 3.0f : g_sunSoftness);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "max_penumbra"))
            {
                g_sunMaxPen = (float)atof(eq + 1);
                g_sunMaxPen = g_sunMaxPen < 0.05f ? 0.05f : (g_sunMaxPen > 4.0f ? 4.0f : g_sunMaxPen);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "edge_contrast"))
            {
                g_sunContrast = (float)atof(eq + 1);
                g_sunContrast = g_sunContrast < 0.5f ? 0.5f : (g_sunContrast > 4.0f ? 4.0f : g_sunContrast);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "blocker_taps"))
            {
                g_sunBlockerTaps = atoi(eq + 1);
                g_sunBlockerTaps = g_sunBlockerTaps < 4 ? 4 : (g_sunBlockerTaps > 32 ? 32 : g_sunBlockerTaps);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "filter_taps"))
            {
                g_sunFilterTaps = atoi(eq + 1);
                g_sunFilterTaps = g_sunFilterTaps < 4 ? 4 : (g_sunFilterTaps > 48 ? 48 : g_sunFilterTaps);
            }
            else if (_stricmp(section, "sun_shadow") == 0 && strstr(line, "bias"))
            {
                g_sunBias = (float)atof(eq + 1);
                g_sunBias = g_sunBias < 0.0f ? 0.0f : (g_sunBias > 0.2f ? 0.2f : g_sunBias);
            }
            else if (parse_voxel_keys(section, line, eq))
            {
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "enable"))
            {
                g_shaftEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "intensity"))
            {
                g_shaftIntensity = (float)atof(eq + 1);
                g_shaftIntensity = g_shaftIntensity < 0.0f ? 0.0f : (g_shaftIntensity > 8.0f ? 8.0f : g_shaftIntensity);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "density"))
            {
                g_shaftDensity = (float)atof(eq + 1);
                g_shaftDensity = g_shaftDensity < 0.0001f ? 0.0001f : (g_shaftDensity > 0.03f ? 0.03f : g_shaftDensity);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "fog_scale"))
            {
                g_shaftFogScale = (float)atof(eq + 1);
                g_shaftFogScale = g_shaftFogScale < 0.0f ? 0.0f : (g_shaftFogScale > 4.0f ? 4.0f : g_shaftFogScale);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "night_boost"))
            {
                g_shaftNight = (float)atof(eq + 1);
                g_shaftNight = g_shaftNight < 0.0f ? 0.0f : (g_shaftNight > 1.0f ? 1.0f : g_shaftNight);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "anisotropy"))
            {
                g_shaftAniso = (float)atof(eq + 1);
                g_shaftAniso = g_shaftAniso < 0.0f ? 0.0f : (g_shaftAniso > 0.95f ? 0.95f : g_shaftAniso);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "max_distance"))
            {
                g_shaftDist = (float)atof(eq + 1);
                g_shaftDist = g_shaftDist < 10.0f ? 10.0f : (g_shaftDist > 300.0f ? 300.0f : g_shaftDist);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "steps"))
            {
                g_shaftSteps = atoi(eq + 1);
                g_shaftSteps = g_shaftSteps < 4 ? 4 : (g_shaftSteps > 64 ? 64 : g_shaftSteps);
            }
            else if (_stricmp(section, "shafts") == 0 && strstr(line, "extinction"))
            {
                g_shaftExtinction = (float)atof(eq + 1);
                g_shaftExtinction = g_shaftExtinction < 0.0f ? 0.0f : (g_shaftExtinction > 1.0f ? 1.0f : g_shaftExtinction);
            }
            else if (_stricmp(section, "smaa") == 0 && strstr(line, "hotkey"))
            {
                g_smaaHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "smaa") == 0 && strstr(line, "enable"))
            {
                g_smaaEnable = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "smaa") == 0 && strstr(line, "debug"))
            {
                g_smaaDebug = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "hotkey"))
            {
                g_toneHotkey = parse_hotkey(eq + 1);
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "probe"))
            {
                g_toneProbe = atoi(eq + 1) != 0;
            }
            else if (_stricmp(section, "tonemap") == 0 && strstr(line, "hue"))
            {
                g_toneHue = (float)atof(eq + 1);
                if (g_toneHue < 0.0f)
                {
                    g_toneHue = 0.0f;
                }
                if (g_toneHue > 1.0f)
                {
                    g_toneHue = 1.0f;
                }
            }
            else if (_stricmp(section, "grade") == 0 && strstr(line, "dither"))
            {
                g_gradeDither = atoi(eq + 1) != 0;
            }
        }
    }
    fclose(f);
    if (g_dlaaEnable && g_smaaEnable)
    {
        // Both replace Fox's FXAA draw; SMAA returns early, so DLAA would never run (2026-10-06 test).
        log_core("mgsvcs_core: [dlaa] enable=1 and [smaa] enable=1: DLAA wins, SMAA off");
        g_smaaEnable = 0;
    }
    g_aoLive = ao_armed();
    g_bloomLive = bloom_armed();
    g_gradeLive = 0;   // grade v1 (contrast / saturation) archived 2026-10-14 (human): developer tools / hotkey only; ADR-0047 film print replaces it
    g_toneLive = tone_armed();
    g_smaaLive = smaa_armed();
    g_csLive = cs_armed();
    g_giLive = gi_armed();
    g_sunLive = sun_armed() ? 1 : 0;
    g_llsLive = lls_armed() ? 1 : 0;
    g_shaftLive = (g_shaftEnable && tone_armed()) ? 1 : 0;
    g_rcLive = (g_rcEnable && g_giEnable && tone_armed()) ? 1 : 0;
    g_svLive = (g_svEnable && g_rcLive) ? 1 : 0;
    g_vxLive = (g_vxEnable && g_giEnable && tone_armed()) ? 1 : 0;
    g_vxAoLive = g_vxAoLive && g_vxLive ? 1 : 0;
    g_vxGiLive = g_vxGiLive && g_vxLive ? 1 : 0;
    g_vxLightLive = g_vxLightLive && g_vxGiLive ? 1 : 0;
    g_vxReflLive = g_vxReflLive && g_vxGiLive ? 1 : 0;
    ui_load_apply();   // ADR-0044: the end-user menu's saved choices ([ui]) over the sections above
}

// PageUp (any time): a small dump of every thread's stack to %LOCALAPPDATA%\CrashDumps\mgsvcs_hang_<tick>.dmp, for
// "stuck on a black screen / loading" reports; read with tools/hang_stacks.py (frames named via build/mgsvcs_core.map).
static void write_hang_dump(void)
{
    wchar_t dir[MAX_PATH] = {};
    wchar_t path[MAX_PATH] = {};
    char line[MAX_PATH + 64];
    HANDLE f;
    BOOL ok;
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH) == 0)
    {
        return;
    }
    swprintf_s(path, MAX_PATH, L"%s\\CrashDumps", dir);
    CreateDirectoryW(path, NULL);
    swprintf_s(path, MAX_PATH, L"%s\\CrashDumps\\mgsvcs_hang_%lu.dmp", dir, (unsigned long)GetTickCount());
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
    {
        log_core("mgsvcs_core: hang dump: cannot create the file");
        return;
    }
    ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
        (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo), NULL, NULL, NULL);
    CloseHandle(f);
    sprintf_s(line, sizeof(line), "mgsvcs_core: hang dump %s: %ls", ok ? "written" : "FAILED", path);
    log_core(line);
    MessageBeep(ok ? MB_ICONASTERISK : MB_ICONHAND);
}

static HWND create_dummy_window(HINSTANCE inst)
{
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"mgsvcs_dummy_swc";
    if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return NULL;
    }
    return CreateWindowExW(0, L"mgsvcs_dummy_swc", L"", WS_OVERLAPPED,
        0, 0, 8, 8, NULL, NULL, inst, NULL);
}

// ---------------------------------------------------------------------------
// Local-light shadow budget (ADR-0035 B1, route 1). The game reads its GrPluginLocalLight presets (max shadow-casting
// static / dynamic local lights, draw count, LOD) from a Lua array of tables in one function (exe 1.0.15.4, RVA
// 0x20bc00, FINDINGS "Where the local-shadow budget lives"). Step 1 (this build): a detour on that function that
// only LOGS the object it filled, so the shipped numbers and their address can be read. Offline, in memory only; the
// bytes are checked first and nothing is patched on a mismatch.
static const unsigned kLlRva = 0x20bc00;
static const unsigned char kLlPrologue[14] = { 0x48, 0x8b, 0xc4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57 };
typedef unsigned long long (*LlFn)(void* self, void* lua, void* a, void* b);
static LlFn g_llOrig = NULL;
static int g_llCalls = 0;

static int ll_readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (p == NULL || VirtualQuery(p, &mbi, sizeof(mbi)) == 0)
    {
        return 0;
    }
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0)
    {
        return 0;
    }
    return (const char*)p + n <= (const char*)mbi.BaseAddress + mbi.RegionSize;
}

static void ll_dump_floats(const char* tag, const void* p, int count)
{
    char line[1024];
    int n = 0;
    n += sprintf_s(line + n, sizeof(line) - n, "mgsvcs_core: local lights %s %p:", tag, p);
    for (int i = 0; i < count && n < (int)sizeof(line) - 40; ++i)
    {
        float f = ((const float*)p)[i];
        unsigned u = ((const unsigned*)p)[i];
        if (u == 0)
        {
            n += sprintf_s(line + n, sizeof(line) - n, " 0");
        }
        else if (f > 1e-6f && f < 1e7f)
        {
            n += sprintf_s(line + n, sizeof(line) - n, " %.4g", (double)f);
        }
        else
        {
            n += sprintf_s(line + n, sizeof(line) - n, " #%x", u);
        }
    }
    log_core(line);
}

static unsigned long long ll_detour(void* self, void* lua, void* a, void* b)
{
    unsigned long long r = g_llOrig(self, lua, a, b);
    if (g_llStatic > 0 || g_llDynamic > 0)
    {
        // preset list at this+0x38 (sentinel); every node holds ints { static max, dynamic max, draw count, ... } at +0x10
        const unsigned long long* head = (const unsigned long long*)((const char*)self + 0x38);
        unsigned long long node = ll_readable(head, 8) ? head[0] : 0;
        int changed = 0;
        for (int k = 0; k < 32 && node > 0x10000ull && node != (unsigned long long)(const void*)head && ll_readable((const void*)node, 0x30); ++k)
        {
            int* v = (int*)(node + 0x10);
            if (v[2] >= 16 && v[0] >= 0 && v[0] < 4096 && v[1] >= 0 && v[1] < 4096)   // draw count 16+: a preset, not a stray node
            {
                if (g_llStatic > 0)
                {
                    v[0] = g_llStatic;
                }
                if (g_llDynamic > 0)
                {
                    v[1] = g_llDynamic;
                }
                ++changed;
            }
            node = ((const unsigned long long*)node)[0];
        }
        {
            char line[160];
            sprintf_s(line, sizeof(line), "mgsvcs_core: local lights budget set on %d preset(s): static %d dynamic %d", changed, g_llStatic, g_llDynamic);
            log_core(line);
        }
    }
    if (g_llCalls < 6)
    {
        char line[200];
        ++g_llCalls;
        sprintf_s(line, sizeof(line), "mgsvcs_core: local lights parser call %d: this=%p result=%llx", g_llCalls, self, r);
        log_core(line);
        if (ll_readable(self, 0x200))
        {
            // the preset list: this+0x38 is a list head, each node starts with the next pointer (4 nodes seen on the
            // first run); dump 0x70 bytes of every node as int / float pairs
            {
                const unsigned long long* head = (const unsigned long long*)((const char*)self + 0x38);
                unsigned long long node = head[0];
                for (int k = 0; k < 12 && node > 0x10000ull && ll_readable((const void*)node, 0x70); ++k)
                {
                    char tag[64];
                    char text[1024];
                    int n = 0;
                    const unsigned* d = (const unsigned*)node;
                    sprintf_s(tag, sizeof(tag), "node %d", k);
                    n += sprintf_s(text + n, sizeof(text) - n, "mgsvcs_core: local lights %s %p:", tag, (const void*)node);
                    for (int i = 0; i < 28; ++i)
                    {
                        float f;
                        memcpy(&f, &d[i], 4);
                        n += sprintf_s(text + n, sizeof(text) - n, " %x/%g", d[i], (double)f);
                    }
                    log_core(text);
                    {
                        const char* nm = (const char*)((const unsigned long long*)node)[1];
                        if (ll_readable(nm, 32))
                        {
                            char name[33];
                            memcpy(name, nm, 32);
                            name[32] = 0;
                            sprintf_s(text, sizeof(text), "mgsvcs_core: local lights node %d name? '%.32s'", k, name);
                            log_core(text);
                        }
                    }
                    node = ((const unsigned long long*)node)[0];
                    if (node == (unsigned long long)(const void*)head)
                    {
                        break;
                    }
                }
            }
            ll_dump_floats("this+0", self, 64);
            // every pointer member that leads to readable memory: its first 24 floats (the preset entries)
            for (int i = 0; i < 64; ++i)
            {
                unsigned long long q = ((const unsigned long long*)self)[i];
                if (q > 0x10000ull && q < 0x7fffffffffffull && (q & 3) == 0 && ll_readable((const void*)q, 0x60))
                {
                    char tag[48];
                    sprintf_s(tag, sizeof(tag), "this[%d]->", i);
                    ll_dump_floats(tag, (const void*)q, 24);
                }
            }
        }
    }
    return r;
}

static DWORD WINAPI ll_install_thread(LPVOID param)
{
    unsigned char* base = (unsigned char*)GetModuleHandleW(NULL);
    unsigned char* target = base + kLlRva;
    (void)param;
    // the code section may still be unpacked later: wait up to a minute for the expected bytes
    for (int tries = 0; tries < 120; ++tries)
    {
        if (ll_readable(target, 14) && memcmp(target, kLlPrologue, 14) == 0)
        {
            unsigned char* tramp = (unsigned char*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            DWORD old = 0;
            unsigned char jmp[14] = { 0xff, 0x25, 0, 0, 0, 0 };
            unsigned long long dst = (unsigned long long)(void*)&ll_detour;
            unsigned long long back = (unsigned long long)(target + 14);
            if (tramp == NULL)
            {
                log_core("mgsvcs_core: local lights hook: no memory for the trampoline");
                return 0;
            }
            memcpy(tramp, kLlPrologue, 14);
            tramp[14] = 0xff;
            tramp[15] = 0x25;
            memset(tramp + 16, 0, 4);
            memcpy(tramp + 20, &back, 8);
            g_llOrig = (LlFn)(void*)tramp;
            memcpy(jmp + 6, &dst, 8);
            if (!VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old))
            {
                log_core("mgsvcs_core: local lights hook: VirtualProtect failed, not patched");
                return 0;
            }
            memcpy(target, jmp, 14);
            VirtualProtect(target, 14, old, &old);
            FlushInstructionCache(GetCurrentProcess(), target, 14);
            log_core("mgsvcs_core: local lights hook installed on the GrPluginLocalLight parser (log only)");
            return 0;
        }
        Sleep(500);
    }
    log_core("mgsvcs_core: local lights hook: expected bytes not found (other game version?), not patched");
    return 0;
}

#include "mgsvcs_sunpreset.h"
#include "mgsvcs_rtw_scene.h"   // ADR-0069 L1a: ray world census (log only)

// Our hooks go into the device's and context's vtables (shared by every object of their class), from any device of the
// game's kind: our own dummy one at start-up, or (ADR-0070, ReShade installed) the game's own, as it is created.
static void install_device_hooks(ID3D11Device* device, ID3D11DeviceContext* context, IDXGISwapChain* swap)
{
    InitializeCriticalSection(&g_logCs);
    g_csReady = 1;

    if (g_dumpEnabled || g_dumpTextures || g_dumpViews || replacements_armed() || g_tintSimplePs)
    {
        FILE* f = NULL;
        if (g_dumpEnabled)
        {
            if (fopen_s(&f, "mgsvcs_shaders.log", "w") == 0 && f != NULL)
            {
                fputs("# fnv1a64 of CreatePixelShader bytecode; exe 1.0.15.4\n", f);
                fclose(f);
            }
        }
        if (g_dumpTextures)
        {
            if (fopen_s(&f, "mgsvcs_textures.log", "w") == 0 && f != NULL)
            {
                fputs("# unique CreateTexture2D desc; exe 1.0.15.4\n", f);
                fclose(f);
            }
        }
        if (g_dumpViews)
        {
            if (fopen_s(&f, "mgsvcs_views.log", "w") == 0 && f != NULL)
            {
                fputs("# unique CreateRenderTargetView / CreateDepthStencilView / CreateUnorderedAccessView; exe 1.0.15.4\n", f);
                fclose(f);
            }
        }
        patch_device_family(device);
        if (replacements_armed() && context != NULL)
        {
            patch_context(context);
        }
        if (g_dumpEnabled || replacements_armed() || g_tintSimplePs)
        {
            if (g_origCreatePs)
            {
                log_core("mgsvcs_core: CreatePixelShader hook installed");
                if (g_statusHud)
                {
                    log_core("mgsvcs_core: status_hud=1 (blit corner AO/BLOOM/GRADE ON|OFF)");
                }
                if (g_tintSimplePs)
                {
                    log_core("mgsvcs_core: tint_simple_ps=1 (magenta replace on)");
                }
                if (ao_armed())
                {
                    if (g_aoProbe)
                    {
                        log_core("mgsvcs_core: ao probe=1 (bind-time zeros; F8 toggles live)");
                    }
                    if (g_aoEnable && !g_aoProbe)
                    {
                        log_core("mgsvcs_core: ao enable=1 (spatial GTAO generate; F8 toggles)");
                    }
                    if (g_origCreateCs)
                    {
                        log_core("mgsvcs_core: CreateComputeShader hook installed");
                    }
                    else if (g_aoProbe)
                    {
                        log_core("mgsvcs_core: CreateComputeShader original missing");
                    }
                }
                if (bloom_armed())
                {
                    if (g_bloomProbe)
                    {
                        log_core("mgsvcs_core: bloom probe=1 (F9: extract kill c852433179703ced)");
                    }
                    if (g_bloomEnable && !g_bloomProbe)
                    {
                        log_core("mgsvcs_core: bloom enable=1 (Fox extract + separable convolution; F9 toggles)");
                    }
                }
                if (grade_armed())
                {
                    if (g_gradeProbe)
                    {
                        log_core("mgsvcs_core: grade probe=1 (F10: LUT+bloom fidelity 47d41359f6b415ce)");
                    }
                }
                if (replacements_armed())
                {
                    if (g_origPSSet)
                    {
                        log_core("mgsvcs_core: PSSetShader hook installed");
                    }
                    else
                    {
                        log_core("mgsvcs_core: context shader original missing");
                    }
                    if (g_origCreateDef)
                    {
                        log_core("mgsvcs_core: CreateDeferredContext hook installed");
                    }
                    {
                        HANDLE toggle = CreateThread(NULL, 0, ao_toggle_thread, NULL, 0, NULL);
                        if (toggle == NULL)
                        {
                            log_core("mgsvcs_core: ao toggle thread failed");
                        }
                        else
                        {
                            CloseHandle(toggle);
                            log_core("mgsvcs_core: feature toggle thread started");
                        }
                    }
                }
            }
            else
            {
                log_core("mgsvcs_core: CreatePixelShader original missing");
            }
        }
        if (g_dumpTextures)
        {
            if (g_origCreateTex2D)
            {
                log_core("mgsvcs_core: CreateTexture2D hook installed");
            }
            else
            {
                log_core("mgsvcs_core: CreateTexture2D original missing");
            }
        }
        if (g_dumpViews)
        {
            if (g_origCreateRtv && g_origCreateDsv && g_origCreateUav)
            {
                log_core("mgsvcs_core: RTV+DSV+UAV view hooks installed");
            }
            else
            {
                log_core("mgsvcs_core: view original missing");
            }
        }
    }

    if ((g_tintEnabled || g_presentHookEnabled) && swap != NULL)
    {
        patch_slot(swap, kPresentSlot, reinterpret_cast<void*>(&HookPresent),
            reinterpret_cast<void**>(&g_origPresent));
        if (g_origPresent)
        {
            log_core(g_tintEnabled
                ? "mgsvcs_core: Present hook installed"
                : "mgsvcs_core: Present no-op hook installed");
        }
        else
        {
            log_core("mgsvcs_core: Present original missing");
        }
    }

}

// ADR-0070 (2026-10-28): with ReShade installed (its dxgi.dll in the game folder) our dummy device went through it, and
// ReShade loaded its add-ons on that device: Phantom FX attached to it ("Immediate context ..." on our start-up thread),
// and when we released it the NVIDIA driver crashed at start (nvwgf2umx.dll+0x421309, four starts). So under ReShade no
// dummy device: the game's own D3D11CreateDevice is hooked (over ReShade's own hook), and our hooks go into the device it
// returns, once, before the game makes its first shader or texture.
typedef HRESULT (WINAPI* D3D11CreateDeviceFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
static D3D11CreateDeviceFn g_origD3D11CreateDevice = NULL;
static volatile LONG g_gameDeviceHooked = 0;

static int reshade_present(void)
{
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    return dxgi != NULL && GetProcAddress(dxgi, "ReShadeRegisterAddon") != NULL;
}

static HRESULT WINAPI HookD3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* levels, UINT nLevels, UINT sdk, ID3D11Device** outDevice, D3D_FEATURE_LEVEL* outLevel,
    ID3D11DeviceContext** outContext)
{
    const HRESULT hr = g_origD3D11CreateDevice(adapter, type, software, flags, levels, nLevels, sdk, outDevice, outLevel, outContext);
    if (SUCCEEDED(hr) && outDevice != NULL && *outDevice != NULL && InterlockedCompareExchange(&g_gameDeviceHooked, 1, 0) == 0)
    {
        ID3D11DeviceContext* context = outContext != NULL ? *outContext : NULL;
        ID3D11DeviceContext* own = NULL;
        if (context == NULL)
        {
            (*outDevice)->GetImmediateContext(&own);
            context = own;
        }
        log_core("mgsvcs_core: ReShade present: our hooks go into the game's own device (no dummy device, ADR-0070)");
        install_device_hooks(*outDevice, context, NULL);
        if (own != NULL)
        {
            own->Release();
        }
    }
    return hr;
}

static int hook_game_device_creation(void)
{
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    if (d3d11 == NULL)
    {
        d3d11 = LoadLibraryW(L"d3d11.dll");
    }
    void* target = d3d11 != NULL ? reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice")) : NULL;
    if (target == NULL || !pfxb::hook_function(target, reinterpret_cast<void*>(&HookD3D11CreateDevice),
            reinterpret_cast<void**>(&g_origD3D11CreateDevice)))
    {
        return 0;
    }
    log_core("mgsvcs_core: ReShade present: waiting for the game's D3D11CreateDevice (ADR-0070)");
    return 1;
}

static DWORD WINAPI init_hooks_thread(LPVOID param)
{
    ID3D11Device* device = NULL;
    ID3D11DeviceContext* context = NULL;
    IDXGISwapChain* swap = NULL;
    HWND dummy_wnd = NULL;
    HRESULT hr = E_FAIL;
    HINSTANCE inst = GetModuleHandleW(NULL);
    (void)param;

    read_ini();
    if (g_requireOfflineExe)
    {
        wchar_t path[MAX_PATH] = L"";
        const wchar_t* name;
        GetModuleFileNameW(NULL, path, MAX_PATH);
        name = wcsrchr(path, L'\\');
        name = name != NULL ? name + 1 : path;
        if (_wcsicmp(name, L"mgsvtpp.exe") == 0)
        {
            // The Steam exe is the online-capable, unpatched one: hooks there make the game hang on load / go black
            // (2026-10-08) and must never touch online play. Start mgsvtpp_offline.exe.
            log_core("mgsvcs_core: running in mgsvtpp.exe (the Steam exe): plugin idle. Start mgsvtpp_offline.exe, or set [core] require_offline_exe = 0");
            return 0;
        }
    }
    if (g_pluginIdle)
    {
        // ADR-0070: e.g. to see Phantom FX alone (the baseline): nothing hooked, nothing drawn
        log_core("mgsvcs_core: [core] idle = 1: plugin idle this session (set 0 to bring it back)");
        return 0;
    }
    companion_start();   // ADR-0070: Phantom FX installed: our overlapping parts stay off
    if (g_disableInRenderdoc && GetModuleHandleW(L"renderdoc.dll") != NULL)
    {
        // Hooks on RenderDoc's wrapped device, runtime shader compiles and our extra passes make captures slow, black
        // or different from Fox's frame; analysis needs the vanilla frame.
        log_core("mgsvcs_core: RenderDoc detected: plugin idle (set [core] disable_in_renderdoc = 0 to hook anyway)");
        return 0;
    }
    if (g_llLog || g_llStatic > 0 || g_llDynamic > 0)
    {
        CreateThread(NULL, 0, ll_install_thread, NULL, 0, NULL);
    }
    if (g_spLog || g_spRangeMul > 0.0f)
    {
        CreateThread(NULL, 0, sp_install_thread, NULL, 0, NULL);   // ADR-0041: log / set the sun shadow presets
    }
    if (g_rt4On)
    {
        rt4_start();   // ADR-0069 am. 1: MinHook + the engine scene's hooks (the census below hooks the same tests: one or the other)
    }
    else if (g_rtwSceneLog)
    {
        // ADR-0069 L1a census: ARCHIVED 2026-10-26 (amendment 8). It never ran while rt4 was on; its first start (rt4 = 0,
        // scene_log = 1) stopped the game at start-up: its installer suspends every other thread and then allocates (a thread
        // held while owning the heap lock = a deadlock). rt4's status line holds the same counts. The code stays (keep old work).
        log_core("mgsvcs_core: ray world census is archived (ADR-0069 am. 8): [rt_world] scene_log ignored; rt4's status has the counts");
    }
    pfx_extras_start();   // ADR-0069 am. 16: their frame rate + draw distance hooks, when either is on; their upscaler
    photo_start();
    hitlua_start();
    dog_start();   // Ridgeback side project: log-only probe on the buddy pack-path function
    if (g_tintEnabled && !kTintOverlayAllowed)
    {
        g_tintEnabled = 0;
        log_core("mgsvcs_core: tint draw disabled (Present overlay crashed)");
    }
    if (g_presentHookEnabled && !kPresentHookAllowed)
    {
        g_presentHookEnabled = 0;
        log_core("mgsvcs_core: Present hook disabled (no-op also crashed)");
    }
    if (!g_dumpEnabled && !g_dumpTextures && !g_dumpViews && !g_tintEnabled &&
        !g_presentHookEnabled && !replacements_armed() && !g_tintSimplePs)
    {
        log_core("mgsvcs_core: dump and Present hooks off");
        return 0;
    }

    if (reshade_present())
    {
        // ADR-0070: no dummy device under ReShade (it would carry the add-ons): the game's own device instead
        g_tintEnabled = 0;
        g_presentHookEnabled = 0;
        if (hook_game_device_creation())
        {
            g_reshadeDraw = reshade_glue_register(g_selfModule, &companion_present);
            log_core(g_reshadeDraw ? "mgsvcs_core: registered with ReShade: menu, photo mode and hit marker drawn at its present (ADR-0070)" :
                "mgsvcs_core: ReShade did not take our add-on registration: menu and photo mode stay at the game's last 2D pass");
            return 0;
        }
        log_core("mgsvcs_core: ReShade present but D3D11CreateDevice could not be hooked: plugin idle (no dummy device)");
        return 0;
    }
    if (g_tintEnabled || g_presentHookEnabled)
    {
        DXGI_SWAP_CHAIN_DESC sd = {};
        dummy_wnd = create_dummy_window(inst);
        if (dummy_wnd == NULL)
        {
            log_core("mgsvcs_core: dummy window failed");
            return 0;
        }
        sd.BufferCount = 1;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = dummy_wnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        hr = D3D11CreateDeviceAndSwapChain(
            NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
            &sd, &swap, &device, NULL, &context);
        if (FAILED(hr))
        {
            hr = D3D11CreateDeviceAndSwapChain(
                NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                &sd, &swap, &device, NULL, &context);
        }
    }
    else
    {
        const D3D_DRIVER_TYPE drivers[2] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
        int i;
        for (i = 0; i < 2; ++i)
        {
            hr = D3D11CreateDevice(NULL, drivers[i], NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                &device, NULL, &context);
            if (SUCCEEDED(hr) && device != NULL)
            {
                break;
            }
            device = NULL;
            context = NULL;
        }
    }

    if (FAILED(hr) || device == NULL)
    {
        log_core("mgsvcs_core: dummy D3D11 device failed");
        if (dummy_wnd)
        {
            DestroyWindow(dummy_wnd);
        }
        return 0;
    }

    install_device_hooks(device, context, swap);

    if (context)
    {
        context->Release();
    }
    if (swap)
    {
        swap->Release();
    }
    device->Release();
    if (dummy_wnd)
    {
        DestroyWindow(dummy_wnd);
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        g_selfModule = module;
        log_core("mgsvcs_core: loaded");
        HANDLE thread = CreateThread(NULL, 0, init_hooks_thread, NULL, 0, NULL);
        if (thread == NULL)
        {
            log_core("mgsvcs_core: CreateThread failed");
        }
        else
        {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
