@echo off
REM Travelling foam (ADR-0037 amendment 33) on the synthetic channel of tests\river_swirl_ref.py: swirl, foam, rafts every frame for
REM 45 s (tests\river_foam_test.cpp), images from above at 20 s and 45 s, then tests\river_foam_png.py (PNGs in captures\results,
REM checks: travels, stays thin, no blob). Optional env: FOAM_AMOUNT, FOAM_LIFE, FOAM_SIZE (the r18 settings).
REM Usage: tests\run_foam_test.bat   (from the repo root; needs MSVC + numpy + Pillow)
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_foam_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I tests\river_swirl_ref.py prepare "%OUT%"
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 "tests\river_foam_test.cpp" /Fe:"%OUT%\river_foam_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  goto fail
)
"%OUT%\river_foam_test.exe" "%OUT%"
if errorlevel 1 goto fail
python -I tests\river_foam_png.py "%OUT%" captures\results
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
:fail
popd
exit /b 1
