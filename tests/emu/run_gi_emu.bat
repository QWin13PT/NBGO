@echo off
REM Build the screen-space GI emulator (ADR-0029 resolution check): tests\emu\gi_emu.cpp -> %TEMP%\mgsvcs_gi_emu\gi_emu.exe.
REM Usage: tests\emu\run_gi_emu.bat [gi_emu arguments...]   (from the repo root; needs MSVC)
REM With no arguments it only builds. tools\gi_res_check.py runs the built exe itself.
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_gi_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
REM "call" keeps cmd from stripping the quotes round a path with spaces and brackets inside for /f
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\gi_emu.cpp" /Fe:"%OUT%\gi_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  popd
  exit /b 1
)
if not "%~1"=="" "%OUT%\gi_emu.exe" %*
popd
