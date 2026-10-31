@echo off
REM Offline test of the HUD icon searches' checked mark and "the game let go" check (src\plugin\mgsvcs_icon_seen.h) on a
REM WARP D3D11 device. Usage: tests\emu\run_icon_seen_emu.bat (repo root; MSVC)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_icon_seen_emu"
if not exist "%OUT%" mkdir "%OUT%"
pushd "%ROOT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /O2 /EHsc /W3 "tests\emu\icon_seen_emu.cpp" d3d11.lib /Fe:"%OUT%\icon_seen_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\icon_seen_emu.exe"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
