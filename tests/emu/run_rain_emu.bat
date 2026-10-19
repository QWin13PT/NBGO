@echo off
REM Build and run the rain combine emulator (S2): Fox's DR_TonemapRainFilter_ps (DXBC dumped from rain_africa.rdc) vs our copy
REM on synthetic inputs. Usage: tests\emu\run_rain_emu.bat   (from the repo root; needs MSVC). Exit code 0 = all cases pass.
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rain_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\rain_emu.cpp" /Fe:"%OUT%\rain_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
REM gate: smooth inputs (the maths); then white noise (stress: every 1/256 filter step at full contrast, report only)
set EMU_RAIN_SMOOTH=1
"%OUT%\rain_emu.exe"
set ERR=%ERRORLEVEL%
set EMU_RAIN_SMOOTH=0
"%OUT%\rain_emu.exe"
popd
exit /b %ERR%
