@echo off
REM Offline check of the motorcycle icon swap's atlas recognition (src/plugin/mgsvcs_bike_icon_match.h).
REM Needs game_dumps\ui_capture\car_icon\tex_7175_mip0.bc3 (raw BC3 mip 0 of the vehicle icon atlas from car_icon.rdc).
REM Usage: tests\emu\run_bike_icon_emu.bat  (repo root; MSVC)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_bike_icon_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 /WX "tests\emu\bike_icon_emu.cpp" /Fe:"%OUT%\bike_icon_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\bike_icon_emu.exe" "game_dumps\ui_capture\car_icon\tex_7175_mip0.bc3"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
