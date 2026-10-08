@echo off
REM River v3 (ADR-0037) in the frame emulator: Fox's captured river draws (captures\emu\river_africa_walking_river) through the
REM v3 domain shader on the real solver output of tests\run_river_test.bat (bed / geom / flow dump).
REM   zero  = displacement scale 0: must reproduce Fox's frame (pass-through correctness)
REM   full  = Bernoulli + rapids chop at the default settings
REM   debug views 1 depth, 2 speed, 3 Froude, 4 cell kinds
REM Usage: tests\emu\run_river3_emu.bat   (from the repo root; needs MSVC + numpy + Pillow; run tests\run_river_test.bat first)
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
set EMU_TESS=0.12
set EMU_RIVER3=%DUMP%
set EMU_FLOW=0
set EMU_TIME=10
set EMU_R3_DISP=0
set EMU_TAG=_r3zero
"%OUT%\water_emu.exe" %CAP% "%OUT%"
python tests\emu\emu_png.py "%OUT%" %CAP% 960 540 captures/results
set EMU_R3_DISP=1
set EMU_TAG=_r3
"%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
python tests\emu\emu_png.py "%OUT%" %CAP% 960 540 captures/results
for %%d in (1 2 3 4) do (
  set EMU_R3_DEBUG=%%d
  set EMU_TAG=_r3dbg%%d
  "%OUT%\water_emu.exe" %CAP% "%OUT%" >nul
  python tests\emu\emu_png.py "%OUT%" %CAP% 960 540 captures/results >nul
)
popd
exit /b 0
