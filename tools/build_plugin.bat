@echo off
REM Build src\plugin\mgsvcs_core.cpp -> dist\plugins\mgsvcs_core.asi
REM Requires Visual Studio 2022 Build Tools (Desktop C++ x64).

setlocal
set "ROOT=%~dp0.."
set "SRC=%ROOT%\src\plugin\mgsvcs_core.cpp"
set "OUTDIR=%ROOT%\dist\plugins"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

if not exist "%VSWHERE%" (
  echo vswhere.exe not found. Install "Visual Studio Build Tools" with the C++ x64 workload.
  echo Search: Visual Studio Build Tools microsoft
  exit /b 1
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo No MSVC x64 toolset. In the Visual Studio Installer, tick "Desktop development with C++".
  exit /b 1
)

call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

if not exist "%OUTDIR%" mkdir "%OUTDIR%"
if not exist "%ROOT%\build" mkdir "%ROOT%\build"
pushd "%OUTDIR%"
REM DLAA (ADR-0024) is compiled in only when the NVIDIA SDK was fetched (python tools\fetch_dlss_sdk.py).
set "SDK=%ROOT%\third_party\dlss-sdk"
set "DLAA_FLAGS="
if exist "%SDK%\lib\Windows_x86_64\x64\nvsdk_ngx_d.lib" (
  set "DLAA_FLAGS=/DMGSVCS_DLAA /I"%SDK%\include""
  set "LIB=%SDK%\lib\Windows_x86_64\x64;%LIB%"
  echo DLSS SDK found: building with DLAA.
) else (
  echo DLSS SDK not found: building without DLAA.
)
REM Dear ImGui (ADR-0028, MIT): python tools\fetch_imgui.py. Vendored code: no /WX.
set "IMGUI=%ROOT%\third_party\imgui"
if not exist "%IMGUI%\imgui.cpp" (
  echo ImGui not found. Run: python tools\fetch_imgui.py
  popd
  exit /b 1
)
cl /nologo /c /O2 /W3 /EHsc /MD /I"%IMGUI%" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" "%IMGUI%\backends\imgui_impl_win32.cpp" "%ROOT%\src\plugin\mgsvcs_imgui_dx11.cpp"
if errorlevel 1 (
  popd
  exit /b 1
)
REM ADR-0069: the vendored Phantom FX ray-tracing core (C++20, its own build) is linked in; it stays idle unless [rt_world] rt4 = 1.
call "%ROOT%\tools\build_pfx_core.bat"
if errorlevel 1 (
  popd
  exit /b 1
)
cl /nologo /LD /O2 /W3 /WX /EHsc /MD %DLAA_FLAGS% /I"%IMGUI%" "%SRC%" imgui.obj imgui_draw.obj imgui_tables.obj imgui_widgets.obj imgui_impl_win32.obj mgsvcs_imgui_dx11.obj "%ROOT%\build\pfx\pfx_core.lib" "%ROOT%\build\nrd_src\_Bin\NRD.lib" "%ROOT%\build\nrd_build\_deps\shadermake-build\ShaderMakeBlob.lib" /Fe:"mgsvcs_core.asi" /link /DLL d3d11.lib d3d12.lib dxgi.lib windowscodecs.lib ole32.lib /MAP:"%ROOT%\build\mgsvcs_core.map"
set ERR=%ERRORLEVEL%
del /q mgsvcs_core.obj mgsvcs_core.lib mgsvcs_core.exp imgui*.obj mgsvcs_imgui_dx11.obj 2>nul
popd
if not "%ERR%"=="0" exit /b %ERR%
copy /Y "%ROOT%\src\ini\mgsvcs.ini" "%ROOT%\dist\mgsvcs.ini" >nul
copy /Y "%ROOT%\src\ini\mgsvcs.ini" "%ROOT%\dist\mgsvcs_defaults.ini" >nul
copy /Y "%ROOT%\src\ini\mgsvcs_wall_relief.txt" "%ROOT%\dist\mgsvcs_wall_relief.txt" >nul
if not exist "%ROOT%\dist\mgsvcs_shaders" mkdir "%ROOT%\dist\mgsvcs_shaders"
copy /Y "%ROOT%\src\shaders\replacements\5d24a5d512d7ed88-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\4ec0a8a72d2b4f2c-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\c852433179703ced-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bloom_separable_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt4_overlay.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt4_gi_add_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\photo_focus.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\photo_filter.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\photo_dof.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\photo_cdof.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_prints.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_terrain_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_grass_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_grass_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_field_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\grass_blades.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\grass_place.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_relief_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ground_terrain_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\wall_relief_march.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\terrain_blend_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\terrain_material.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\47d41359f6b415ce-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0073: the filter system's look tables (tools/filter_system.py bake)
if not exist "%ROOT%\dist\mgsvcs_shaders\filters" mkdir "%ROOT%\dist\mgsvcs_shaders\filters"
copy /Y "%ROOT%\src\shaders\filters\*.lut" "%ROOT%\dist\mgsvcs_shaders\filters\" >nul
copy /Y "%ROOT%\src\shaders\replacements\b94d5406d4afc98b-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM S2: the rain combine wrappers (the plugin inlines the normal copy above into them before compiling)
copy /Y "%ROOT%\src\shaders\replacements\d7138b85de8a18b7-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\ecc2ed5838132f1a-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\d5e8cbe4ed6207cf-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\971f77fd83bf5c66-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\786feb31ca8af0d0-vs_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\hair_groom.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\hair_strands.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\smaa_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\SMAA.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\contact_shadows_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\sun_light_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\sun_shadow_soft.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\pfx_pcss.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\sun_brdf.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\sun_shafts_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\local_light_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\radiance_cache_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\sky_vis_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_occ_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_debug_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_carve_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0064 probe GI light (mgsvcs_probe_light.h): blocks, update, apply (compiled in game when the light is on)
copy /Y "%ROOT%\src\shaders\common\probe_gi.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\probe_blocks_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\probe_update_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\probe_apply_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\probe_apply_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\sky_light_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_nf_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_nf_blur_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_ao_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_dens_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_ao_blur_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_ao_apply_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\voxel_gi.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\voxel_trace.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\voxel_water.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_vox_gs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\snap_so_gs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0042 1b hardware ray tracing test: D3D11 helpers compiled in game; the DXR ray pass (cs_6_5) only by dxc, here.
copy /Y "%ROOT%\src\shaders\custom\rt_prep_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_pack_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_view.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_resolve_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_fill_pyr_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\cloud_alpha.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_so_gs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_rad_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM RT stage R1 (ray-traced reflections): the resolve (compiled in game) and the include rt_vis_cs.hlsl shares with the offline test
copy /Y "%ROOT%\src\shaders\custom\rt_refl_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM terrain heightfield for the rays (2026-10-21, mgsvcs_rt_terrain.h): the bake (compiled in game)
copy /Y "%ROOT%\src\shaders\custom\rt_terrain_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0056 T1 terrain sun visibility (mgsvcs_sunvis.h): heights + shadow tops (compiled in game)
copy /Y "%ROOT%\src\shaders\custom\sunvis_terrain_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\rt_refl.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\atmo_sky_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\atmo_view.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\hitmarker_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\hitmarker.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\sky_dome_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\atmo_fog_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\atmo_sky.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\cloud_common.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\cloud_noise_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\cloud_march_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0044 B2: the volumetric clouds' shadow map for the sun pass (mgsvcs_cloudlight.h)
copy /Y "%ROOT%\src\shaders\custom\atmo_cloudshadow_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0047 film print: the print timing meter (mgsvcs_film.h); the film path lives in 47d41359f6b415ce-ps_replace.hlsl
copy /Y "%ROOT%\src\shaders\custom\film_meter_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\film_hal_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\film_grain_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\char_light_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_vis_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_vis_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_vis_cs.cso not built (the ray tracing test reports it missing)
REM relief lift (2026-10-20): ray origins above Fox's flat ground under 3D ground relief (mgsvcs_rt_lift.h)
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_lift_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_lift_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_lift_cs.cso not built (the relief lift reports it missing)
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_denoise_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_denoise_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_denoise_cs.cso not built (the ray results stay raw)
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_sunhist_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_sunhist_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_sunhist_cs.cso not built (the far sun shadows stay per frame)
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_s1_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_s1_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_s1_cs.cso not built (ADR-0056 S1: the far shadows stay the per-pixel rays)
dxc -nologo -T cs_6_5 -E main -O3 "%ROOT%\src\shaders\custom\rt_world_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rt_world_cs.cso" >nul
if errorlevel 1 echo dxc failed: rt_world_cs.cso not built (rays see this frame's triangles only)
REM RTGI v2 (ADR-0042 RT stage, mgsvcs_rtgi2.h): one .cso per pass of rtgi_v2_cs.hlsl (includes rtgi_cache.hlsli, rtgi_probe.hlsli)
for %%e in (RtgiClear RtgiCacheWrite RtgiCacheResolve RtgiProbePlace RtgiProbeCover RtgiProbeTrace RtgiProbeFilter RtgiNear RtgiNearFilter RtgiInterp RtgiRelight) do (
    dxc -nologo -T cs_6_5 -E %%e -O3 "%ROOT%\src\shaders\custom\rtgi_v2_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rtgi2_%%e.cso" >nul
    if errorlevel 1 echo dxc failed: rtgi2_%%e.cso not built (RTGI v2 unavailable: v1 runs)
)
REM RTGI v3 in game (ADR-0058 V3-2, mgsvcs_rtgi3.h): one .cso per round-3 pass of rtgi3_cs.hlsl (includes rtgi3_volume.hlsli from
REM src\shaders\common, rtgi3_surface.hlsli, rtgi_probe.hlsli, rtgi3_sprobe.hlsli)
for %%e in (Rtgi3Clear Rtgi3SurfWrite Rtgi3SurfResolve Rtgi3ProbeTrace Rtgi3ProbeBlend Rtgi3PTouch Rtgi3PNorm Rtgi3PTrace Rtgi3PFilter Rtgi3PBlend Rtgi3ContactW Rtgi3NearFilter Rtgi3Resolve3) do (
    dxc -nologo -T cs_6_5 -E %%e -O3 -I "%ROOT%\src\shaders\common" -I "%ROOT%\src\shaders\custom" "%ROOT%\src\shaders\custom\rtgi3_cs.hlsl" -Fo "%ROOT%\dist\mgsvcs_shaders\rtgi3_%%e.cso" >nul
    if errorlevel 1 echo dxc failed: rtgi3_%%e.cso not built (RTGI v3 unavailable: v2 runs)
)
copy /Y "%ROOT%\src\shaders\custom\voxel_rad_inject_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_gi_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_gi_blur_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_light_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_refl_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_lamps_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\voxel_bounce_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\voxel_rad.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\radiance_cache.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bend_setup_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bend_sss_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\bend_sss_gpu.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ssilvb_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ssilvb_blur_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0066 screen-space GI v2 (mgsvcs_ssgi2.h): gather, history, filter (compiled in game when it is on)
copy /Y "%ROOT%\src\shaders\custom\ssgi2_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\eye_meter_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\eye_curve_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\vgi2_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_common.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_shadow.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0056: the one sun-visibility lookup every consumer includes (sun_light_ps.hlsl, river3_surface_ps.hlsl)
copy /Y "%ROOT%\src\shaders\common\sunvis.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM diagnostics build 2026-10-22: the photo-mode flicker meter (mgsvcs_diag.h)
copy /Y "%ROOT%\src\shaders\custom\diag_flicker_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ADR-0056 S1: the cached far sun map's lookup (sun_light_ps.hlsl)
copy /Y "%ROOT%\src\shaders\common\sunvis_s1.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_reflect.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_ocean.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_river.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\a0f7776719426909-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\30a362a39da5b301-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\ac5ca67fc05aac36-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\b1c7dd688928e3c6-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\14fce022f2506642-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\f6eec3b1d0aefa41-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_fft_init_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_fft_spectrum_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_fft_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_fft_assemble_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_ocean_grid_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
REM ocean v2: the GodotOceanWaves port (mgsvcs_ocean2.h)
copy /Y "%ROOT%\src\shaders\custom\ocean2_waves_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ocean2_grid_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\ocean2_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\ocean2_surface.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\ocean2_game.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_field_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_swe_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_river_tess.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_river_tess_hs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_river_tess_ds.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_river_flow_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_river_flow_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_river_obstacle_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_constants.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_terrain.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_common.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_ripple_common.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_tess3.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_sim_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river3_tess_ds.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river3_overlay_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_scroll_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_foam_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_foamraft_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_foamraft.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_mud_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_mud.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_wave_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_surf_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_stand_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_wake_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_hits_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_hit_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_underwater_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_stand.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_wet_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_swirl_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_spray_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_ripple_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_ripple_fft_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river_scroll_rec_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\river3_surface_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\river_lace.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_surface_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_skypano_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_spray.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_spray_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_spray_emit_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_spray_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_spray_fox_vs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\water_spray_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\water_caustics.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
if exist "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" (
  if not exist "%ROOT%\dist\mgsvcs_dlss" mkdir "%ROOT%\dist\mgsvcs_dlss"
  copy /Y "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" "%ROOT%\dist\mgsvcs_dlss\" >nul
)
REM ADR-0069 am. 16 step 2: Phantom FX's upscaler's data folder: the DLSS model DLL and AMD's signed FSR DLLs (FidelityFX SDK
REM v2.3.0, third_party\fidelityfx-sdk) with their licence. Their code also writes its PhantomFX.ini there.
if not exist "%ROOT%\dist\mgsvcs_pfx" mkdir "%ROOT%\dist\mgsvcs_pfx"
if exist "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" copy /Y "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" "%ROOT%\dist\mgsvcs_pfx\" >nul
if exist "%ROOT%\third_party\fidelityfx-sdk\bin\amd_fidelityfx_loader_dx12.dll" (
  copy /Y "%ROOT%\third_party\fidelityfx-sdk\bin\amd_fidelityfx_loader_dx12.dll" "%ROOT%\dist\mgsvcs_pfx\" >nul
  copy /Y "%ROOT%\third_party\fidelityfx-sdk\bin\amd_fidelityfx_upscaler_dx12.dll" "%ROOT%\dist\mgsvcs_pfx\" >nul
  copy /Y "%ROOT%\third_party\fidelityfx-sdk\bin\amd_fidelityfx_framegeneration_dx12.dll" "%ROOT%\dist\mgsvcs_pfx\" >nul
  copy /Y "%ROOT%\third_party\fidelityfx-sdk\license.md" "%ROOT%\dist\mgsvcs_pfx\AMD-FidelityFX-license.md" >nul
)
echo Built %OUTDIR%\mgsvcs_core.asi
endlocal
