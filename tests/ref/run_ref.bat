@echo off
REM Offline reference renderer (ADR-0040 R2). From the repo root:
REM   tests\ref\run_ref.bat <capture name> [spp] [bounces] [seed] [out folder]
REM Needs captures\emu\ref_<capture>\ref_in (tools\rdc_export_scene.py -> tools\ref_scene_build.py -> tools\ref_prepare.py)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=sky_sun_clear_day"
set "OUT=%TEMP%\mgsvcs_ref"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /fp:fast /EHsc /W3 /std:c++17 "tests\ref\ref_trace.cpp" /Fe:"%OUT%\ref_trace.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\ref_trace.exe" "captures\emu\ref_%CAP%" %2 %3 %4 %5
popd
