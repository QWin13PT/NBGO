@echo off
REM River mud (ADR-0037 amendment 34) on the synthetic channel of tests\river_swirl_ref.py: swirl and mud every frame for 40 s with two
REM walkers (tests\river_mud_test.cpp: one in calm water behind the groyne, one across the current), images from above at 20 s and
REM 40 s, then tests\river_mud_png.py (PNGs in captures\results; checks: a cloud in calm water, a plume downstream, stays local).
REM Optional env: MUD_AMOUNT, MUD_SETTLE, MUD_STRENGTH.
REM Usage: tests\run_mud_test.bat   (from the repo root; needs MSVC + numpy + Pillow)
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_mud_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I tests\river_swirl_ref.py prepare "%OUT%"
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 "tests\river_mud_test.cpp" /Fe:"%OUT%\river_mud_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  goto fail
)
"%OUT%\river_mud_test.exe" "%OUT%"
if errorlevel 1 goto fail
python -I tests\river_mud_png.py "%OUT%" captures\results
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
:fail
popd
exit /b 1
