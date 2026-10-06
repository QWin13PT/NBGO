@echo off
REM Build and run the full ocean preview (ADR-0031): FFT + grid VS + ocean PS.
REM Usage: tests\run_water_preview.bat   (from the repo root; needs MSVC + numpy)
REM NOTE: the FFT compute shaders compile from src\, but the grid VS and ocean PS compile from dist\mgsvcs_shaders
REM (as in the game folder): run tools\build_plugin.bat first after editing water_ocean.hlsli, or the preview
REM mixes a new FFT with an old ocean shader.
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_water_preview"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\water_preview.cpp" /Fe:"%OUT%\water_preview.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\water_preview.exe" "%OUT%" 6.5 0
"%OUT%\water_preview.exe" "%OUT%" 6.5 1
"%OUT%\water_preview.exe" "%OUT%" 6.5 2
"%OUT%\water_preview.exe" "%OUT%" 12 0
python tests\water_preview.py "%OUT%" captures/results
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
