@echo off
REM RTGI v3 offline (ADR-0058): compile the passes of src\shaders\custom\rtgi3_cs.hlsl (dxc cs_6_5) and build
REM tests\rt\rtgi3_offline.cpp into %TEMP%\mgsvcs_rtgi3 (tools\rtgi3_compare.py runs them). Also checks that the shared lookup
REM (src\shaders\common\rtgi3_volume.hlsli) still builds for the game's D3D11 side (fxc cs_5_0 /WX).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rtgi3"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
REM "call" keeps cmd from stripping the quotes round a path with spaces and brackets inside for /f
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
for %%e in (Rtgi3Clear Rtgi3SurfWrite Rtgi3SurfResolve Rtgi3ProbeTrace Rtgi3ProbeBlend Rtgi3Near Rtgi3NearFilter Rtgi3Resolve Rtgi3FrontTest Rtgi3SpClear Rtgi3SpPlace Rtgi3SpCover Rtgi3SpTrace Rtgi3SpFilter Rtgi3Resolve2 Rtgi3SurfGI Rtgi3SurfGIResolve Rtgi3PTouch Rtgi3PNorm Rtgi3PTrace Rtgi3PFilter Rtgi3PBlend Rtgi3Contact Rtgi3Resolve3 Rtgi3DbgDepth Rtgi3ContactW Rtgi3CMean) do (
    dxc -nologo -T cs_6_5 -E %%e -O3 -I "src\shaders\common" -I "src\shaders\custom" "src\shaders\custom\rtgi3_cs.hlsl" -Fo "%OUT%\rtgi3_%%e.cso"
    if errorlevel 1 goto fail
)
fxc /nologo /T cs_5_0 /E main /O3 /WX /I "src\shaders\common" "tests\rt\rtgi3_fxc_check_cs.hlsl" /Fo "%OUT%\rtgi3_fxc_check.cso" >nul
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 /std:c++17 "tests\rt\rtgi3_offline.cpp" /Fe:"%OUT%\rtgi3_offline.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
