@echo off
REM Rock / cliff tessellation, offline (ADR-0062 amendment 8): Fox's rock and cliff vertex shaders rebuilt from their own
REM source, then the tessellation stages of src\shaders\custom\rock_tess.hlsli (tests\emu\rock_tess_emu.cpp).
REM Export first (game data, captures\emu is gitignored):
REM   MGSVCS_EIDS=2118,2364,2161,2726 MGSVCS_EMU_TAG=_rock tools\rdc_export_draws.py on 4wd_night
REM   MGSVCS_EIDS=2211,4184,2641,1232 MGSVCS_EMU_TAG=_rock tools\rdc_export_draws.py on phase2a_field_exhigh
REM Usage: tests\emu\run_rock_tess_emu.bat [capture folder under captures\emu]   (repo root; MSVC)
REM Images: %TEMP%\mgsvcs_rock_tess_emu\rt_*.png (Fox left, tessellated right).
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=phase2a_field_exhigh_rock"
set "OUT=%TEMP%\mgsvcs_rock_tess_emu"
if not exist "%OUT%" mkdir "%OUT%"
del /q "%OUT%\rt_*.png" 2>nul
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\rock_tess_emu.cpp" /Fe:"%OUT%\rock_tess_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\rock_tess_emu.exe" %CAP% "%OUT%"
set "RC=%errorlevel%"
python -I tests\emu\wall_pom_images.py "%OUT%"
popd
exit /b %RC%
