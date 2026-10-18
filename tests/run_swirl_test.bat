@echo off
REM Build and run the river v3 swirling-flow GPU test (ADR-0037 amendment 27) on the synthetic channel of
REM tests\river_swirl_ref.py, then compare frame N with the numpy reference.
REM Usage: tests\run_swirl_test.bat [frame] [long_frames]   (from the repo root; needs MSVC + numpy)
setlocal
set "ROOT=%~dp0.."
set "FRAME=%~1"
if "%FRAME%"=="" set "FRAME=60"
set "LONG=%~2"
if "%LONG%"=="" set "LONG=1500"
set "OUT=%TEMP%\mgsvcs_swirl_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I tests\river_swirl_ref.py prepare "%OUT%"
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 "tests\river_swirl_test.cpp" /Fe:"%OUT%\river_swirl_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  goto fail
)
"%OUT%\river_swirl_test.exe" "%OUT%" %FRAME% %LONG%
if errorlevel 1 goto fail
python -I tests\river_swirl_ref.py check "%OUT%" --frames %FRAME%
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
:fail
popd
exit /b 1
