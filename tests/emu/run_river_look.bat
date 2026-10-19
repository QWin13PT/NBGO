@echo off
REM Our river look (ADR-0037 amendment 28, MGSVCS_R3_LOOK) against Fox's look in the frame emulator, on the river-model capture
REM (captures\emu\africa_water: the one river capture left; its scene copy has sky and banks in view). A fine-ripple field from the
REM ripple test (raindrop rings over most of the field) is laid on the water (MGSVCS_R3_FORCE_WATER: the capture has no solver data of its own), so both looks
REM are judged on the same rings. look_check.py: the look changes only the water, stays finite, and shows the rings far more than
REM Fox's look; PNGs (side by side, close crop, debug views) go to captures\results.
REM Usage: tests\emu\run_river_look.bat   (from the repo root; needs MSVC + numpy + Pillow; run tests\run_ripple_test.bat once first)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=africa_water"
set "OUT=%TEMP%\mgsvcs_river_look"
set "RIP=%TEMP%\mgsvcs_ripple_test\ripple_rain_c0.f32"
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%RIP%" (
  echo missing %RIP%: run tests\run_ripple_test.bat first
  exit /b 1
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\water_emu.cpp" /Fe:"%OUT%\water_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
set EMU_PS_FILE=src/shaders/custom/river3_surface_ps.hlsl
set EMU_PS_HASH=f108564bdf3ece9c
set EMU_TESS=0.12
set EMU_RIVER3=%TEMP%\mgsvcs_river_test
set EMU_FLOW=0
set EMU_TIME=10
set EMU_R3_DISP=0
set EMU_R3_RIPGAIN=6
set EMU_R3_REGION=0.25,0.35,0.60,1,0.20,0.15,0.08,0.80
set EMU_R3_R16=0,1,1
set "FOX=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1;MGSVCS_RIVER_MODEL=1;MGSVCS_R3_FORCE_WATER=1"
set "LOOK=%FOX%;MGSVCS_R3_CHAIN=1;MGSVCS_R3_LOOK=1"
REM Fox's look with and without the rings (region look on, as the Africa default would be with it)
set EMU_PS_DEFS=%FOX%
set EMU_R3_RIP=%RIP%
set EMU_TAG=_foxrip
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_R3_RIP=
set EMU_TAG=_fox0
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
REM our look with and without the rings, sky map from the draw's own scene copy
set EMU_PS_DEFS=%LOOK%
set EMU_R3_PANO=1
set EMU_R3_R17=0.06,1,1,0
set EMU_R3_RIP=%RIP%
set EMU_TAG=_lookrip
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_R3_RIP=
set EMU_TAG=_look0
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
REM debug views of our look (with the rings): 1 Fresnel, 2 reflection, 3 the water below, 4 sun highlight
set EMU_R3_RIP=%RIP%
for %%v in (1 2 3 4) do (
  set EMU_R3_R17=0.06,1,1,%%v
  set EMU_TAG=_lookdbg%%v
  "%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
)
set EMU_R3_R17=0.06,1,1,0
REM travelling foam rafts (amendment 33) on the water, our look and Fox's
set EMU_R3_RAFTS=6000
set EMU_TAG=_lookfoam
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_PS_DEFS=%FOX%
set EMU_R3_PANO=
set EMU_TAG=_foxfoam
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_R3_RAFTS=
REM mud stirred up from the bed (amendment 34), Fox's look and ours
set EMU_R3_MUD=1
set EMU_TAG=_foxmud
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_PS_DEFS=%LOOK%
set EMU_R3_PANO=1
set EMU_TAG=_lookmud
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_R3_MUD=
python tests\emu\look_check.py "%OUT%" %CAP% 960 540 captures\results
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
