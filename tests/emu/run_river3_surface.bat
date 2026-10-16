@echo off
REM River v3 surface shader (ADR-0037) in the frame emulator, Fox's captured river draws (captures\emu\river_africa_walking_river):
REM   1) port checks: our ports of Fox's river pixel shader (river3_surface_ps.hlsl, v3 off) and of its whitewater layer
REM      (river3_whitewater_ps.hlsl) must reproduce the frame Fox's own shaders draw
REM      draws (max channel difference 1). This is what makes "Fox's water + our changes" trustworthy.
REM   2) v3 frame: flow-following ripples, deformation (slope gain 3) and foam on the real solver dump (run tests\run_river_test.bat first).
REM Usage: tests\emu\run_river3_surface.bat   (from the repo root; needs MSVC + numpy + Pillow)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=river_africa_walking_river"
set "DUMP=%TEMP%\mgsvcs_river_test"
set "OUT=%TEMP%\mgsvcs_river3_emu"
if not exist "%OUT%" mkdir "%OUT%"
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
REM EMU_RT1: also the soft-blend second target (SV_Target1) of the river draws, compared below for every port
set EMU_RT1=1
set EMU_TAG=_plain
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
set EMU_PS_FILE=src/shaders/custom/river3_surface_ps.hlsl
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=0
set EMU_TAG=_port
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
python tests\emu\port_check.py "%OUT%\emu_%CAP%_ours_plain.bgra" "%OUT%\emu_%CAP%_ours_port.bgra"
set ERR=%ERRORLEVEL%
python tests\emu\port_check.py "%OUT%\emu_%CAP%_ours_plain_rt1.bgra" "%OUT%\emu_%CAP%_ours_port_rt1.bgra"
if errorlevel 1 set ERR=1
REM the same check on the Afghanistan capture (waterfall pool, 2560 x 1440)
set "CAP2=water_river_afegan"
set EMU_PS_FILE=
set EMU_PS_DEFS=
set EMU_TAG=_plain
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
set EMU_PS_FILE=src/shaders/custom/river3_surface_ps.hlsl
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=0
set EMU_TAG=_port
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
python tests\emu\port_check.py "%OUT%\emu_%CAP2%_ours_plain.bgra" "%OUT%\emu_%CAP2%_ours_port.bgra"
if errorlevel 1 set ERR=1
python tests\emu\port_check.py "%OUT%\emu_%CAP2%_ours_plain_rt1.bgra" "%OUT%\emu_%CAP2%_ours_port_rt1.bgra"
if errorlevel 1 set ERR=1
REM Fox's whitewater layer (e6fc, the waterfall sheets): our port river3_whitewater_ps.hlsl, kept for the waterfall step
set EMU_PS_FILE=src/shaders/custom/river3_whitewater_ps.hlsl
set EMU_PS_DEFS=MGSVCS_RIVER_V3=0
set EMU_PS_HASH=e6fc5fe20701a7cc
set EMU_TAG=_wwport
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
python tests\emu\port_check.py "%OUT%\emu_%CAP2%_ours_plain.bgra" "%OUT%\emu_%CAP2%_ours_wwport.bgra"
if errorlevel 1 set ERR=1
REM river MODELS (ADR-0037 amendment 19): our port with MGSVCS_RIVER_MODEL against Fox's Prim_TppRiverModelShHnmRpl (f108) on the
REM africa_water capture (export: tools\rdc_export_draws.py, EIDs 14580-14878), both outputs (EMU_RT1: the soft-blend second target)
set "CAP3=africa_water"
set EMU_PS_FILE=
set EMU_PS_DEFS=
set EMU_PS_HASH=
set EMU_RT1=1
set EMU_TAG=_plain
"%OUT%\water_emu.exe" %CAP3% "%OUT%" >nul
set EMU_PS_FILE=src/shaders/custom/river3_surface_ps.hlsl
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=0;MGSVCS_RIVER_MODEL=1
set EMU_PS_HASH=f108564bdf3ece9c
set EMU_TAG=_modelport
"%OUT%\water_emu.exe" %CAP3% "%OUT%" >nul
python tests\emu\port_check.py "%OUT%\emu_%CAP3%_ours_plain.bgra" "%OUT%\emu_%CAP3%_ours_modelport.bgra"
if errorlevel 1 set ERR=1
python tests\emu\port_check.py "%OUT%\emu_%CAP3%_ours_plain_rt1.bgra" "%OUT%\emu_%CAP3%_ours_modelport_rt1.bgra"
if errorlevel 1 set ERR=1
set EMU_RT1=
set EMU_PS_HASH=
REM back to the river surface shader (the whitewater check above left its own file set: the v3 frame was black)
set EMU_PS_FILE=src/shaders/custom/river3_surface_ps.hlsl
REM 3) shadow on the water (ADR-0037 amendments 10, 17): the sun shadow term alone, grey, with (a) Fox's one tap (no settings bound),
REM    (b) Fox's 4-tap filter (Sun shadows "Fox"), (c) the soft contact-hardening filter with the [sun_shadow] defaults: the
REM    Afghanistan pool has the cliff's shadow across the water. shadow_diff.py reports how much (b) and (c) change against (a).
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1;MGSVCS_R3_SHADOW_DEBUG=1
set EMU_SUN=
set EMU_TAG=_shadow1tap
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
set EMU_SUN=0,0.12,0.5,2,12,16,0.01
set EMU_TAG=_shadowfox
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
set EMU_SUN=1,0.12,0.5,2,12,16,0.01
set EMU_TAG=_shadowsoft
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
python tests\emu\shadow_diff.py "%OUT%" %CAP2% 2560 1440 captures/results
if errorlevel 1 set ERR=1
REM the whole frame with the soft filter on, for the eye (captures/results/emu_%CAP2%_ours_softshadow.png)
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1
set EMU_TAG=_softshadow
"%OUT%\water_emu.exe" %CAP2% "%OUT%" >nul
python tests\emu\emu_png.py "%OUT%" %CAP2% 2560 1440 captures/results
set EMU_SUN=
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1
set EMU_TESS=0.12
set EMU_RIVER3=%DUMP%
set EMU_FLOW=0
set EMU_TIME=10
set EMU_R3_DISP=0
set EMU_R3_OVERLAY=1
set EMU_TAG=_v3
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
python tests\emu\emu_png.py "%OUT%" %CAP% 960 540 captures/results
REM 4) the reflection chain (ADR-0037 amendment 24, water_reflect.hlsli) on the river-model capture, whose scene copy has the sky in
REM    view: the chain off (the approved river), on (sky map from the draw's own scene copy: EMU_R3_PANO) and its debug view;
REM    chain_check.py: the real sky and the screen space must both answer, nothing outside the water may change
set EMU_R3_OVERLAY=
set EMU_PS_HASH=f108564bdf3ece9c
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1;MGSVCS_RIVER_MODEL=1
set EMU_TAG=_chainoff
"%OUT%\water_emu.exe" %CAP3% "%OUT%" >nul
set EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1;MGSVCS_RIVER_MODEL=1;MGSVCS_R3_CHAIN=1
set EMU_R3_PANO=1
set EMU_R3_R16=0,1,1
set EMU_TAG=_chain
"%OUT%\water_emu.exe" %CAP3% "%OUT%" >nul
set EMU_R3_R16=1,1,1
set EMU_TAG=_chaindbg
"%OUT%\water_emu.exe" %CAP3% "%OUT%" >nul
python tests\emu\chain_check.py "%OUT%" %CAP3% 960 540 captures/results
if errorlevel 1 set ERR=1
set EMU_R3_PANO=
set EMU_R3_R16=
set EMU_PS_HASH=
popd
exit /b %ERR%
