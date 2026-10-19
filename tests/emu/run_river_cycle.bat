@echo off
REM The flow-following ripples' cycle (ADR-0037 amendment 32; human 2026-10-19: "the water is going back and forth at some places,
REM mostly noticeable in reflections"). Our river look in the frame emulator on the river-model capture (captures\emu\africa_water,
REM the solver flow of tests\run_river_test.bat, water forced on), rendered at several times with the pattern jump off (r18.x = 0,
REM as before) and on. cycle_check.py: with the jump off the frame 2 s later is the same frame (the pattern loops), with it on the
REM frame 2 s later differs; and a 0.04 s step across a copy's restart changes the image no more than the same step mid-cycle
REM (the jump is never seen).
REM Usage: tests\emu\run_river_cycle.bat   (from the repo root; needs MSVC + numpy; run tests\run_river_test.bat once first)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=africa_water"
set "OUT=%TEMP%\mgsvcs_river_cycle"
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%TEMP%\mgsvcs_river_test\flow.f32" (
  echo missing %TEMP%\mgsvcs_river_test\flow.f32: run tests\run_river_test.bat first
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
set EMU_R3_DISP=0
set EMU_R3_R16=0,1,1
set EMU_R3_PANO=1
set EMU_R3_R17=0.06,1,1,0
set "EMU_PS_DEFS=MGSVCS_RIVER_RIPPLE=1;MGSVCS_RIVER_V3=1;MGSVCS_RIVER_MODEL=1;MGSVCS_R3_FORCE_WATER=1;MGSVCS_R3_CHAIN=1;MGSVCS_R3_LOOK=1"
for %%j in (0 1) do (
  for %%t in (10.30 12.30 10.48 10.52 10.98 11.02 11.98 12.02) do (
    set EMU_R3_JUMP=%%j
    set EMU_TIME=%%t
    set EMU_TAG=_cyc%%j_%%t
    "%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
  )
)
python tests\emu\cycle_check.py "%OUT%" %CAP% 960 540
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
