#pragma once
// The bridge between our plugin (mgsvcs_core.cpp, C++14) and the vendored Phantom FX ray-tracing core (src/plugin/pfx,
// C++20, built into pfx_core.lib by tools/build_pfx_core.bat). ADR-0069 amendment 1: their core is copied unchanged; our
// D3D11 hooks feed it here the events their ReShade add-on fed it. Plain types only in this header.
#include <d3d11.h>
#include <cstddef>

namespace pfxb
{
typedef void (*LogSink)(const char* line);
// The context's own PSSetShader (not our hook): the bridge binds Fox's pixel shader for their code to recognise a pass, past
// our bind-time swaps, and puts ours back.
typedef void(STDMETHODCALLTYPE* RawPsSet)(ID3D11DeviceContext* context, ID3D11PixelShader* shader, ID3D11ClassInstance* const* instances,
    UINT count);
void set_raw_ps_set(RawPsSet set);

struct Options
{
    int shadows;          // L2: the sun's ray-traced shadows
    int light;            // L4: the light (needs NRD; off until then)
    int withShadowMap;    // the game's shadow map keeps cut-out geometry without its texture near the camera
    float sunSize;        // the sun's angular diameter, degrees (Phantom FX default 0.53)
    int lightPixelRays;   // the light's rays a light pixel: 1, 2 or 4
    int debugShadows;     // the shadow debug view and the centre-pixel probe
    int shadowStarts;     // the debug view shows where the shadow rays leave
    int localLights;      // am. 15 (L3): the game's lamps and flashlights shadowed by rays (their local_lights.cpp)
    float flashlightBrightness;   // their default 1
};

// Setup (any thread, before attach): where their log lines go.
void set_log(LogSink sink);
void emit(const char* line);
// MinHook + the engine scene's hooks on Fox's visibility tests and object brush (exe 1.0.15.4 only, bytes checked).
// Returns the line for the log.
const char* hook_scene();
// ADR-0070: a MinHook detour on any function (the core has no MinHook headers). 1 = hooked and enabled.
int hook_function(void* target, void* detour, void** original);
// Diagnosis (ADR-0069 am. 9): lift (0) or put back (1) every MinHook patch at runtime (MinHook freezes the threads itself).
void set_hooks_enabled(int on);
// am. 15: their sun movement patch (the sun and moon light follow the sky every frame, not in ~1 s steps); exe 1.0.15.4
// only, bytes checked first. Once, at start-up. Returns the line for the log.
const char* smooth_sun();
// am. 16: their game hooks beyond the ray tracing (each starts MinHook if the ray tracing did not). Exe 1.0.15.4 only,
// bytes checked first; each returns the line for the log.
// Uncapped frame rate: a hook on the engine's frame wait setter; on = the main loop runs as with "Variable".
const char* hook_frame_rate();
void set_fps_unlocked(int on);
// Draw distance: hooks on the stream controller's creation and the main loop's frame start. mode 0 the game's, 1 Extended
// (7 x 7 x 7 blocks, more detail), 2 Far (7 x 9 x 9); the windows apply when a location loads, the detail at once.
const char* hook_draw_distance();
void set_draw_distance(int mode);
// "" while all can apply; otherwise why not.
void draw_distance_problem(char* out, size_t size);

// am. 16 step 2: their upscaler (DLSS / DLAA, FSR), in place of the game's FXAA, before its grading. While it runs it
// configures their GI, lamps, frame rate and draw distance from the same settings as configure() / set_*() give.
struct UpOptions
{
    int mode;             // 0 off, 1 DLAA (native), 2 Quality, 3 Balanced, 4 Performance, 5 Ultra Performance, 6 Custom
    int fsr;              // 0 DLSS, 1 FSR (AMD's DLLs beside it)
    int preset;           // DLSS preset: 0 the DLL's default, 10 J, 11 K, 12 L, 13 M
    float sharpness;      // RCAS on the output, 0 to 1 (their default 0.33)
    float customScale;    // render / output width in Custom, 0.33 to 1
    float mipBiasOffset;  // added to the automatic texture LOD bias
};
// At start-up (MinHook): their motion blur, FXAA and render scale hooks, their settings from `directory` (PhantomFX.ini there;
// nvngx_dlss.dll and the FSR DLLs beside it), then `options`. Returns the line for the log.
const char* up_start(const wchar_t* directory, const UpOptions& options);
void up_attach(ID3D11Device* device, ID3D11DeviceContext* immediate);
void up_options(const UpOptions& options);   // live
// ClearRenderTargetView (no rects): 1 = made on the output target instead, skip the game's.
int up_clear_target(ID3D11DeviceContext* context, ID3D11RenderTargetView* view, const float color[4]);
void up_depth_cleared(ID3D11DeviceContext* context, ID3D11DepthStencilView* view, UINT flags, float depth, UINT8 stencil);
// PSSetSamplers: 1 = bind `biased` (their cached copies with the render size's LOD bias) in place of `samplers`.
int up_bias_samplers(ID3D11DeviceContext* context, unsigned count, ID3D11SamplerState* const* samplers, ID3D11SamplerState** biased);
void up_status(char* out, size_t size);
// After the immediate context ran `list`: the list holding GammaControl ends the frame for the upscaler.
void after_executing(ID3D11DeviceContext* context, ID3D11CommandList* list);

// am. 16 step 3: their volumetric fog with light shafts, and the physical sky (atmosphere.cpp). The game's 512 x 256 fog
// texture is made larger at its creation, so it is armed at start-up only (atmo_start, before the game makes it); after
// that the fog switches live. look: 0 the game's sky and fog colours, 1 Hillaire's physical sky and air (it also draws the
// sky). haze: the physical look's share of the game's haze, 0 to 1.
const char* atmo_start(int on, int look, float haze);
void atmo_options(int on, int look, float haze);   // live
void atmo_attach(ID3D11Device* device, ID3D11DeviceContext* immediate);
// CreateTexture2D: 1 = the game's fog texture: create it at *width x *height with unordered access added; atmo_created
// follows on the same thread with what was made.
int atmo_creating(UINT* width, UINT* height, DXGI_FORMAT format, int renderTarget);
void atmo_created(ID3D11Resource* texture);
// "" while it runs or is off; otherwise what it waits for.
void atmo_problem(char* out, size_t size);

// The game's device and immediate context (native, not wrapped).
void attach(ID3D11Device* device, ID3D11DeviceContext* immediate);
void configure(const Options& options);

// Recording, on the game's threads.
void pixel_shader_created(const void* code, size_t size, IUnknown* shader);
void vertex_shader_created(const void* code, size_t size, IUnknown* shader);
void vertex_shader_bound(ID3D11DeviceContext* context, IUnknown* shader);
void buffer_mapped(ID3D11Resource* buffer, void* data);
void buffer_unmapped(ID3D11Resource* buffer);
// Before a draw; never takes it. `foxPs` is the pixel shader Fox bound (our plugin may have bound a replacement in its
// place). A fullscreen draw of one of Fox's passes the ray tracing needs is noted here, as Phantom FX's indirect_light.cpp
// notes it: the sky light (G-buffer normals, t0), the probe upscale (the kick: depth, t2), the sun pass (in or out of
// the shadow map range; its t1 specular target holds the material), the sky's specular indoors, the resolve (albedo, t8).
// Returns the Fox pass the draw is (kRole* below), or -1. am. 15: kTaken = one of the game's lamp draws that their ray-traced
// lights drew themselves (its stencil work, without its light: drawn again later with the rays' shadow), so the caller
// must not draw it; kTakenOther likewise for the upscaler's and the atmosphere's draws.
int draw(ID3D11DeviceContext* context, IUnknown* foxPs, unsigned count, unsigned instances, unsigned first, unsigned firstInstance,
    int vertexOffset, int indexed);
// kTakenOther: their upscaler or atmosphere made the draw (the fog pass at its larger size, the physical sky): not drawn
// either, not a lamp.
enum { kRoleSkyLight = 0, kRoleUpscale = 1, kRoleSun = 2, kRoleSunShadowMap = 3, kRoleSkySpecular = 4, kRoleResolve = 5, kTaken = 100,
    kTakenOther = 101 };
// How many of each pass the bridge noted since the last call: sky light, upscale, sun, sun in the map range, sky
// specular, resolve.
void take_note_counts(unsigned counts[6]);

// Command lists: FinishCommandList, a list's release, and the immediate context's ExecuteCommandList (before it runs; the
// ray-traced lamps draw the frame's lights again there, at the first list holding a sun pass, sky specular or resolve).
void recorded(ID3D11CommandList* list, ID3D11DeviceContext* context);
// am. 17: a command list executed INTO a deferred context (the game bundles its lists): what the list recorded now belongs
// to that context, and so to the list it finishes next (their glue's execute_secondary_command_list on a deferred context).
void nested(ID3D11DeviceContext* context, ID3D11CommandList* list);
void forget(ID3D11CommandList* list);
void executing(ID3D11DeviceContext* context, ID3D11CommandList* list);
// Once a frame, after its last list (our frame end): applies the options for the next frame.
void present();

// The sun's ray-traced shadow at the render size (R16_FLOAT, 1 = sunlit), or null until D3D12 traced one at that size.
ID3D11ShaderResourceView* sun_shadow(UINT width, UINT height);
// L4: the ray-traced GI is lighting frames (on, not failed, traced within 1 s), and its light at the render size
// (R16G16B16A16_FLOAT, the game's diffuse light units), or null.
int gi_running();
ID3D11ShaderResourceView* gi_light(UINT width, UINT height);
// Diagnostics: the shadow debug view (RGBA8, blend by alpha) or null.
ID3D11ShaderResourceView* shadow_debug(UINT width, UINT height);
// The status text (scene, textures, renderer), why it is not running ("" when it is), the centre-pixel probe.
void status(char* out, size_t size);
void problem(char* out, size_t size);
void probe(char* out, size_t size);
// am. 15: why the ray-traced lamps are not running ("" when they are or are off).
void lights_problem(char* out, size_t size);
}
