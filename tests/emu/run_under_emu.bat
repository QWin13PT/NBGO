@echo off
REM Build and run the contact-from-below emulator (ADR-0043 amendment 6): Fox's object-velocity draws replayed
REM from below (orthographic, Fox's own skinning); reports the cells in contact with the ground.
REM Usage: tests\emu\run_under_emu.bat [velocity export folder under captures\emu] [ground y]   (repo root; needs MSVC)
REM Export first: MGSVCS_EIDS=10518-11490 MGSVCS_EMU_TAG=_vel tools\rdc_export_draws.py on materials-frame3483
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=materials-frame3483_vel"
set "OUT=%TEMP%\mgsvcs_under_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\under_emu.cpp" /Fe:"%OUT%\under_emu.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\under_emu.exe" %CAP% %2
popd
