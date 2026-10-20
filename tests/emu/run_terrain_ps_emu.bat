@echo off
REM Build and run the terrain pixel shader emulator (ADR-0054 amendment 1): our port of Fox's terrain PS vs Fox's on the
REM exported colour draws (three G-buffer targets), then the parallax variant (albedo images into the output folder).
REM Usage: tests\emu\run_terrain_ps_emu.bat [capture folder under captures\emu] [parallax steps]   (repo root; MSVC)
REM Export first (every terrain draw): MGSVCS_EMU_TAG=_terrainall tools\rdc_export_draws.py on phase2a_field_exhigh
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=phase2a_field_exhigh_terrainall"
set "OUT=%TEMP%\mgsvcs_terrain_ps_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\terrain_ps_emu.cpp" /Fe:"%OUT%\terrain_ps_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\terrain_ps_emu.exe" %CAP% "%OUT%" %2
set "RC=%errorlevel%"
popd
exit /b %RC%
