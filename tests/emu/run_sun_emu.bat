@echo off
REM Build and run the sun-light emulator (ADR-0032): Fox's sun PS vs our copy on an exported RenderDoc draw.
REM Usage: tests\emu\run_sun_emu.bat [capture name]   (from the repo root; needs MSVC)
REM Env: EMU_SUN_MODE=0|1 EMU_SUN_SOFT EMU_SUN_MAXPEN EMU_SUN_CONTRAST EMU_SUN_NB EMU_SUN_NF EMU_SUN_BIAS EMU_SUN_ES
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=water_ocean_mb_combine"
set "OUT=%TEMP%\mgsvcs_sun_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\sun_emu.cpp" /Fe:"%OUT%\sun_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\sun_emu.exe" %CAP% "%OUT%"
popd
