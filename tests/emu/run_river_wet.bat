@echo off
REM River wet banks (ADR-0037 amendment 11) in the frame emulator: the Africa walking capture's sun pass, lighting combine and river
REM draws (captures\emu\river_africa_walking_combine), our combine copy with river_wet_cs run on the river solver dump of the SAME
REM capture (run tests\run_river_test.bat first). Renders wet 0 (must equal our combine without the effect) and wet 1, with and
REM without the water drawn over, and writes PNGs + a change report (tests\emu\wet_report.py).
REM Usage: tests\emu\run_river_wet.bat   (from the repo root; needs MSVC + numpy + Pillow)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=river_africa_walking_combine"
set "DUMP=%TEMP%\mgsvcs_river_test"
set "OUT=%TEMP%\mgsvcs_river_wet_emu"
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
set EMU_COMBINE=1
set EMU_TESS=0
set EMU_FLOW=0
set EMU_TIME=10
set EMU_RIVER3=%DUMP%
set EMU_R3_DISP=0
REM the foam (steady state on the dump) and the river surface map run only with the overlay switch
set EMU_R3_OVERLAY=1
set EMU_R3_WET=0
set EMU_TAG=_wet0
"%OUT%\water_emu.exe" %CAP% "%OUT%"
set EMU_R3_WET=1
set EMU_WET_DUMP=1
set EMU_TAG=_wet1
"%OUT%\water_emu.exe" %CAP% "%OUT%"
set EMU_WET_DUMP=
set EMU_SKIP_WATER=1
set EMU_R3_WET=0
set EMU_TAG=_wet0dry
"%OUT%\water_emu.exe" %CAP% "%OUT%"
set EMU_R3_WET=1
set EMU_TAG=_wet1dry
"%OUT%\water_emu.exe" %CAP% "%OUT%"
python tests\emu\wet_report.py "%OUT%" %CAP% captures/results
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
