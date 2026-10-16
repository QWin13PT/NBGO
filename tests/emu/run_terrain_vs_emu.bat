@echo off
REM Build and run the terrain vertex-shader emulator (ADR-0043 amendment 4, step T0): Fox's terrain VS vs our port
REM (src\shaders\custom\ground_terrain_vs.hlsl) on exported terrain draws, every output compared.
REM Usage: tests\emu\run_terrain_vs_emu.bat [capture folder under captures\emu]   (from the repo root; needs MSVC)
REM Export first: MGSVCS_EIDS=127,7530,7569,12997 MGSVCS_EMU_TAG=_terrain tools\rdc_export_draws.py on materials-frame3483
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=materials-frame3483_terrain"
set "OUT=%TEMP%\mgsvcs_terrain_vs_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\terrain_vs_emu.cpp" /Fe:"%OUT%\terrain_vs_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\terrain_vs_emu.exe" %CAP%
popd
