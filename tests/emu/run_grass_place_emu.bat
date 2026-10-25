@echo off
REM Build and run the grass placement emulator (grass placement recon, route A): the whole exported G-buffer pass of
REM africa_water replayed with Fox's shaders (F), our grass ports (P, must match F) and GRASS_PLACE (Q).
REM Usage: tests\emu\run_grass_place_emu.bat [capture folder under captures\emu] [k=v ...]   (from the repo root; needs MSVC)
REM Export first: MGSVCS_EID_RANGE=222-8740 MGSVCS_EMU_TAG=_gbuf tools\rdc_export_draws.py on africa_water
REM Images (game data, temp only): %TEMP%\mgsvcs_grass_place_emu\grass_fox.ppm / grass_place.ppm / grass_mask.ppm
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=africa_water_gbuf"
set "OUT=%TEMP%\mgsvcs_grass_place_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\grass_place_emu.cpp" /Fe:"%OUT%\grass_place_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\grass_place_emu.exe" %CAP% "%OUT%" %2 %3 %4 %5 %6 %7 %8 %9
set "RC=%errorlevel%"
popd
exit /b %RC%
