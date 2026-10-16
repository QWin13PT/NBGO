@echo off
REM Offline preview of the motorcycle's synthesized engine (src/plugin/mgsvcs_bike_engine.h).
REM Usage: tests\emu\run_bike_engine_emu.bat  (repo root; MSVC) -> game_dumps\bike_build\engine_preview.wav / .csv / .png
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_bike_engine_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 /WX "tests\emu\bike_engine_emu.cpp" /Fe:"%OUT%\bike_engine_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
if not exist "game_dumps\bike_build" mkdir "game_dumps\bike_build"
"%OUT%\bike_engine_emu.exe" "game_dumps\bike_build\engine_preview.wav" "game_dumps\bike_build\engine_preview.csv" || (popd & exit /b 1)
python tests\emu\bike_engine_png.py "game_dumps\bike_build\engine_preview.csv" "game_dumps\bike_build\engine_preview.png"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
