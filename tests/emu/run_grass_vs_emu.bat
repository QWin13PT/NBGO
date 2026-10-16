@echo off
REM Build and run the grass vertex-shader emulator (ADR-0051): Fox grass VS vs our port and the bend
REM (src\shaders\custom\ground_grass_vs.hlsl) on exported instanced grass draws, every output compared.
REM Usage: tests\emu\run_grass_vs_emu.bat [capture folder under captures\emu]   (from the repo root; needs MSVC)
REM Export first: MGSVCS_EIDS=6013,6068,6221,6245 MGSVCS_EMU_TAG=_grass tools\rdc_export_draws.py on materials-frame3483
dc_export_draws.py on materials-frame3483
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=materials-frame3483_grass"
set "OUT=%TEMP%\mgsvcs_grass_vs_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\grass_vs_emu.cpp" /Fe:"%OUT%\grass_vs_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\grass_vs_emu.exe" %CAP%
popd
