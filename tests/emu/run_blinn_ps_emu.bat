@echo off
REM Blinn-family pixel shader emulator (ADR-0062 W3): Fox's own wall shaders vs their source recompiled from the
REM bytecode (tests\emu\blinn_ps_emu.cpp). Export first (game data, captures\emu is gitignored):
REM   MGSVCS_EIDS=2177,2183,4993,2296,2139,3272,7228,7239,7256 MGSVCS_EMU_TAG=_blinn tools\rdc_export_draws.py on 4wd_night
REM   MGSVCS_EIDS=303,497,139,3969 MGSVCS_EMU_TAG=_blinn tools\rdc_export_draws.py on mb_water-frame10247
REM Usage: tests\emu\run_blinn_ps_emu.bat [capture folder under captures\emu]   (repo root; MSVC)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=4wd_night_blinn"
set "OUT=%TEMP%\mgsvcs_blinn_ps_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\blinn_ps_emu.cpp" /Fe:"%OUT%\blinn_ps_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\blinn_ps_emu.exe" %CAP%
set "RC=%errorlevel%"
popd
exit /b %RC%
