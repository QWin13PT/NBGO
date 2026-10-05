@echo off
REM Build and run the water frame emulator (ADR-0031 river v2), then compare with RenderDoc's frame.
REM Usage: tests\emu\run_water_emu.bat [capture name]   (from the repo root; needs MSVC + numpy + Pillow)
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=water_river_afegan"
set "OUT=%TEMP%\mgsvcs_water_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\water_emu.cpp" /Fe:"%OUT%\water_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\water_emu.exe" %CAP% "%OUT%"
python tests\emu\emu_png.py "%OUT%" %CAP% 2560 1440 captures/results
popd
