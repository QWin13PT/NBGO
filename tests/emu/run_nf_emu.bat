@echo off
REM Offline replay of voxel_nf_cs.hlsl on a plugin snapshot (ADR-0040 U2c). From the repo root:
REM   tests\emu\run_nf_emu.bat <snapshot folder name, e.g. snap_20261011_214946_unified> [shader file]
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_nf_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
if not exist "%OUT%\nf_emu.exe" (
  cl /nologo /O2 /EHsc /W3 /std:c++17 "tests\emu\nf_emu.cpp" /Fe:"%OUT%\nf_emu.exe" /Fo:"%OUT%\\"
  if errorlevel 1 (
    popd
    exit /b 1
  )
)
set "SH=%~2"
if "%SH%"=="" set "SH=src\shaders\custom\voxel_nf_cs.hlsl"
"%OUT%\nf_emu.exe" "captures\emu\ref_%~1" "%SH%"
popd
