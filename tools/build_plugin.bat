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
cl /nologo /LD /O2 /W3 /WX /EHsc /MD %DLAA_FLAGS% "%SRC%" /Fe:"mgsvcs_core.asi" /link /DLL d3d11.lib
set ERR=%ERRORLEVEL%
del /q mgsvcs_core.obj mgsvcs_core.lib mgsvcs_core.exp 2>nul
popd
if not "%ERR%"=="0" exit /b %ERR%
copy /Y "%ROOT%\src\ini\mgsvcs.ini" "%ROOT%\dist\mgsvcs.ini" >nul
if not exist "%ROOT%\dist\mgsvcs_shaders" mkdir "%ROOT%\dist\mgsvcs_shaders"
copy /Y "%ROOT%\src\shaders\replacements\5d24a5d512d7ed88-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\4ec0a8a72d2b4f2c-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\c852433179703ced-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bloom_separable_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\47d41359f6b415ce-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\replacements\b94d5406d4afc98b-ps_replace.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\smaa_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\SMAA.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\contact_shadows_ps.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bend_setup_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\custom\bend_sss_cs.hlsl" "%ROOT%\dist\mgsvcs_shaders\" >nul
copy /Y "%ROOT%\src\shaders\common\bend_sss_gpu.hlsli" "%ROOT%\dist\mgsvcs_shaders\" >nul
if exist "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" (
  if not exist "%ROOT%\dist\mgsvcs_dlss" mkdir "%ROOT%\dist\mgsvcs_dlss"
  copy /Y "%ROOT%\third_party\dlss-runtime\nvngx_dlss.dll" "%ROOT%\dist\mgsvcs_dlss\" >nul
)
echo Built %OUTDIR%\mgsvcs_core.asi
endlocal
