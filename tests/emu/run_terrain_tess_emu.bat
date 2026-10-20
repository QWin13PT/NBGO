@echo off
REM Build and run the terrain tessellation emulator (ADR-0043 amendment 4, step T1; ADR-0054 ground relief): Fox depth
REM vs ours, holes check (src\shaders\custom\ground_terrain_vs.hlsl) on exported terrain draws, every output compared.
REM Usage: tests\emu\run_terrain_tess_emu.bat [capture folder under captures\emu] [full]   (from the repo root; needs MSVC)
REM Export first: MGSVCS_EIDS=127,131,5864,6243,6247 MGSVCS_EMU_TAG=_terrain tools\rdc_export_draws.py on phase2a_field_exhigh
REM full: test D, the whole frame; export every terrain pre-pass and colour draw first (MGSVCS_EMU_TAG=_terrainall)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=phase2a_field_exhigh_terrain"
set "OUT=%TEMP%\mgsvcs_terrain_tess_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\terrain_tess_emu.cpp" /Fe:"%OUT%\terrain_tess_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\terrain_tess_emu.exe" %CAP% %2
set "RC=%errorlevel%"
popd
exit /b %RC%
