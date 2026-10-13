@echo off
REM Stage 1 prototype (ADR-0042): hardware ray-traced sky light on a plugin snapshot. From the repo root:
REM   tests\rt\run_rt.bat <ref folder name, e.g. snap_20261011_214946_unified> [rays per pixel] [repeats]
REM Needs the snapshot's reference input (python tools\ref_run.py <name>, or tools\ref_prepare.py).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rt"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
dxc -nologo -T cs_6_5 -E main -O3 "tests\rt\rt_sky_cs.hlsl" -Fo "%OUT%\rt_sky_cs.cso"
if errorlevel 1 (
  popd
  exit /b 1
)
cl /nologo /O2 /EHsc /W3 /std:c++17 "tests\rt\rt_proto.cpp" /Fe:"%OUT%\rt_proto.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\rt_proto.exe" "captures\emu\ref_%~1" "%OUT%\rt_sky_cs.cso" %2 %3
popd
