@echo off
REM Wall relief W1 test (ADR-0062): the plugin's recognition code on real texture data (tests\emu\wall_relief_emu.cpp).
REM Usage: tests\emu\run_wall_relief_emu.bat <folder of textures unpacked with tools\qar_pick.ps1 -Textures>   (repo root)
REM Writes the mips of three picked textures and one other into %TEMP%\mgsvcs_wall_relief_emu (game data: temp only).
setlocal
set "ROOT=%~dp0..\.."
set "TEX=%~1"
set "OUT=%TEMP%\mgsvcs_wall_relief_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I tools\tex_mips.py "%TEX%" "%OUT%" cm_afgh_wall071_nrm cm_afgh_wall023_a2_nrm mafr_tnwl003_ir_nrm cm_afgh_rock001_nrm
if errorlevel 1 (
  popd
  exit /b 1
)
cl /nologo /O2 /EHsc /W3 "tests\emu\wall_relief_emu.cpp" /Fe:"%OUT%\wall_relief_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
copy /Y "src\ini\mgsvcs_wall_relief.txt" "%OUT%\mgsvcs_wall_relief.txt" >nul
pushd "%OUT%"
"%OUT%\wall_relief_emu.exe" "%OUT%" cm_afgh_wall071_nrm cm_afgh_wall023_a2_nrm mafr_tnwl003_ir_nrm -- cm_afgh_rock001_nrm
set "RC=%errorlevel%"
popd
popd
exit /b %RC%
