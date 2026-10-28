@echo off
REM Build the vendored Phantom FX ray-tracing core (ADR-0069) -> build\pfx\pfx_core.lib, which build_plugin.bat links.
REM src\plugin\pfx = their files unchanged (tools\vendor_pfx.py), src\plugin\pfx_shim = our stand-ins + the bridge.
REM Requires Visual Studio 2022 Build Tools (Desktop C++ x64) and the Windows SDK's dxc (kernels: tools\build_pfx_kernels.py).

setlocal
set "ROOT=%~dp0.."
set "PFX=%ROOT%\src\plugin\pfx"
set "SHIM=%ROOT%\src\plugin\pfx_shim"
set "OUT=%ROOT%\build\pfx"
REM NVIDIA NRD's headers (the GI denoiser, ADR-0069 L4): tools\build_nrd.bat builds it into build\nrd_src
set "NRDINC=%ROOT%\build\nrd_src\Include"
if not exist "%NRDINC%\NRD.h" (
  echo NRD not found: run tools\build_nrd.bat first
  exit /b 1
)
REM ADR-0069 am. 16 step 2 (their upscaler): NVIDIA's DLSS SDK headers (tools\fetch_dlss_sdk.py) and AMD's FidelityFX SDK
REM headers (third_party\fidelityfx-sdk, downloaded 2026-10-26, hashes as Phantom FX pins them)
set "NGXINC=%ROOT%\third_party\dlss-sdk\include"
set "FFXINC=%ROOT%\third_party\fidelityfx-sdk"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

python -I "%ROOT%\tools\build_pfx_kernels.py"
if errorlevel 1 exit /b 1

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo No MSVC x64 toolset. In the Visual Studio Installer, tick "Desktop development with C++".
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

if not exist "%OUT%" mkdir "%OUT%"
pushd "%OUT%"
del /q *.obj 2>nul
set "MH=%PFX%\third_party\minhook"
cl /nologo /c /O2 /W3 /MD "%MH%\src\buffer.c" "%MH%\src\hook.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde64.c"
if errorlevel 1 goto :fail
REM Their files first (the shims are found only for names they do not have), then the kernels' headers.
cl /nologo /c /O2 /W3 /EHsc /MD /std:c++20 /permissive- /DNOMINMAX /DWIN32_LEAN_AND_MEAN ^
  /I"%SHIM%" /I"%PFX%" /I"%ROOT%\build\pfx_kernels" /I"%MH%\include" /I"%NRDINC%" /I"%NGXINC%" /I"%FFXINC%" ^
  "%PFX%\engine_scene.cpp" "%PFX%\engine_brush.cpp" "%PFX%\gi_scene.cpp" "%PFX%\gi_textures.cpp" "%PFX%\gi_renderer.cpp" ^
  "%PFX%\gi_inputs.cpp" "%PFX%\gi_light.cpp" "%PFX%\gi_lighting.cpp" "%PFX%\gi_shadow.cpp" "%PFX%\global_illumination.cpp" ^
  "%PFX%\camera.cpp" "%PFX%\shader_bytecode.cpp" "%PFX%\device_check.cpp" "%PFX%\sun_movement.cpp" "%PFX%\frame_rate.cpp" "%PFX%\draw_distance.cpp" ^
  "%PFX%\upscaler.cpp" "%PFX%\upscaler_settings.cpp" "%PFX%\fsr_upscaler.cpp" "%PFX%\fidelityfx.cpp" "%PFX%\render_scale.cpp" ^
  "%PFX%\motion_blur.cpp" "%PFX%\fxaa.cpp" "%PFX%\ui_redirect.cpp" "%PFX%\focus.cpp" "%PFX%\atmosphere.cpp" "%SHIM%\pfx_stubs.cpp" ^
  "%PFX%\gi_denoiser.cpp" "%SHIM%\log.cpp" "%SHIM%\game_loop.cpp" "%SHIM%\pfx_bridge.cpp"
if errorlevel 1 goto :fail
REM Their lamps (ADR-0069 am. 15) with their diagnostic log: every 10 s, how many lights got their ray-traced shadow, went
REM without, or were lost (the flashing lamps of the first test). Only this file: their other diagnostics stay off.
cl /nologo /c /O2 /W3 /EHsc /MD /std:c++20 /permissive- /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DPHANTOM_FX_DIAGNOSTIC_LOG=1 ^
  /I"%SHIM%" /I"%PFX%" /I"%ROOT%\build\pfx_kernels" /I"%MH%\include" /I"%NRDINC%" "%PFX%\local_lights.cpp"
if errorlevel 1 goto :fail
REM ADR-0070: companion mode's ReShade link, with ReShade's own headers only (third_party\reshade, v6.8.0)
cl /nologo /c /O2 /W3 /EHsc /MD /std:c++20 /permissive- /DNOMINMAX /DWIN32_LEAN_AND_MEAN ^
  /I"%ROOT%\third_party\reshade\include" "%SHIM%\reshade_glue.cpp"
if errorlevel 1 goto :fail
lib /nologo /out:pfx_core.lib *.obj
if errorlevel 1 goto :fail
popd
echo Built %OUT%\pfx_core.lib
exit /b 0

:fail
popd
echo pfx_core build FAILED
exit /b 1
