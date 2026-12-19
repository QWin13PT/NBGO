@echo off
REM Wall relief W2 test (ADR-0062): the relief build's texture mode on real wall normal maps, GPU vs numpy
REM (tests\emu\wall_height_emu.cpp + tools\relief_reference.py --texture, cases in tests\emu\wall_height_cases.py):
REM a 1024 texture held whole (sampled mip 1), at half size (mip 0) and at a quarter (256: upsampled); a 512 x 1024
REM one (aspect 2); a 512 one.
REM Usage: tests\emu\run_wall_height_emu.bat <folder of textures unpacked with tools\qar_pick.ps1 -Textures>   (repo root)
setlocal
set "ROOT=%~dp0..\.."
set "TEX=%~1"
set "OUT=%TEMP%\mgsvcs_wall_height_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I tools\tex_mips.py "%TEX%" "%OUT%" cm_afgh_wall071_nrm cm_afgh_wall023_a2_nrm mafr_tnwl003_ir_nrm cm_afgh_rock001_dc_nrm cm_afgh_wall036_d1_nrm mafr_mudd001_nrm
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 "tests\emu\wall_height_emu.cpp" /Fe:"%OUT%\wall_height_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 goto fail
python -I tests\emu\wall_height_cases.py "%OUT%"
set "RC=%errorlevel%"
popd
exit /b %RC%
:fail
popd
exit /b 1
