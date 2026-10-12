@echo off
REM Build and run the river v3 wave-field test (ADR-0037 R2): a synthetic body walks across the real solver dump, the wave field
REM must stay finite and bounded, make waves while the body moves and settle after it stops.
REM Usage: tests\run_wave_test.bat   (from the repo root; needs MSVC; run tests\run_river_test.bat first for the dump)
setlocal
set "ROOT=%~dp0.."
set "DUMP=%TEMP%\mgsvcs_river_test"
set "OUT=%TEMP%\mgsvcs_wave_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\river_wave_test.cpp" /Fe:"%OUT%\river_wave_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
REM the wader starts 3 m in front of the capture camera and walks 7.5 m away from it (-z) over 5 s
"%OUT%\river_wave_test.exe" "%DUMP%" "captures\emu\river_africa_walking_river\cb_14773_VS_2.bin" "%OUT%" 2687.0 -1846.0 0.0 -1.0
set ERR=%ERRORLEVEL%
REM waterfall plunge (ADR-0037 amendment 13): a 3 m weir 4 m from the camera, no wader: the foot must churn, the rest stay calm
set WAVE_STEP=8,3
"%OUT%\river_wave_test.exe" "%DUMP%" "captures\emu\river_africa_walking_river\cb_14773_VS_2.bin" "%OUT%"
if errorlevel 1 set ERR=1
set WAVE_STEP=
popd
exit /b %ERR%
