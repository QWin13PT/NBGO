@echo off
REM Terrain blending, offline (ADR-0072 B1): src\shaders\custom\terrain_blend_ps.hlsl on a capture's finished G-buffer
REM (tests\emu\terrain_blend_emu.cpp). Export first (game data, captures\emu is gitignored; close other qrenderdoc):
REM   B0:  MGSVCS_RDC=captures\inbox\<capture>.rdc  qrenderdoc --py tools\rdc_terrain_blend_b0.py
REM   tex: MGSVCS_RDC=... MGSVCS_EID_RANGE=<first terrain colour draw>-<+60> MGSVCS_EMU_TAG=_tblend_tex
REM        qrenderdoc --py tools\rdc_export_draws.py   (the EID is in captures\emu\<capture>_tblend\info.txt)
REM Usage: tests\emu\run_terrain_blend_emu.bat [capture]   (repo root; MSVC)
REM Images: %TEMP%\mgsvcs_terrain_blend_emu\tb_*.png (Fox left, blended right).
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=phase2a_field_exhigh"
set "OUT=%TEMP%\mgsvcs_terrain_blend_emu"
if not exist "%OUT%" mkdir "%OUT%"
del /q "%OUT%\tb_%CAP%_*.png" 2>nul
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\terrain_blend_emu.cpp" /Fe:"%OUT%\terrain_blend_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\terrain_blend_emu.exe" %CAP% "%OUT%"
set "RC=%errorlevel%"
python -I tests\emu\wall_pom_images.py "%OUT%"
popd
exit /b %RC%
