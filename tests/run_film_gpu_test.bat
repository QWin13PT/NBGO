@echo off
REM Offline GPU test of the film print (ADR-0047): the game's film shader + meter on dumped grade inputs, compared with
REM the Python reference. Needs MSVC, numpy, Pillow and the dumps of tools\rdc_find_post.py in analysis\raw.
REM Usage (repo root): tests\run_film_gpu_test.bat [capture ...]   (default: the four post-chain captures)
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_film_gpu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\film_gpu_test.cpp" /Fe:"%OUT%\film_gpu_test.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
set "CAPS=%*"
if "%CAPS%"=="" set "CAPS=sky_sun_clear_day sky_sun_low_day sky_twilight_africa light_campfire_night"
set ERR=0
for %%c in (%CAPS%) do (
  "%OUT%\film_gpu_test.exe" analysis\raw %%c "%OUT%" || set ERR=1
  python -I tests\film_gpu_check.py "%OUT%" %%c || set ERR=1
)
popd
exit /b %ERR%
