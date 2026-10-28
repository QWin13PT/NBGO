@echo off
REM Build the screen-space shadow emulator (ADR-0061 X0): tests\emu\sss_emu.cpp -> %TEMP%\mgsvcs_sss_emu\sss_emu.exe.
REM Usage: tests\emu\run_sss_emu.bat [snapshot _fox folder] [out mask] [sss_emu arguments...]   (from the repo root; needs MSVC)
REM With no folder it only builds. tools\sss_score.py runs the built exe itself.
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_sss_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
REM "call" keeps cmd from stripping the quotes round a path with spaces and brackets inside for /f
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\sss_emu.cpp" /Fe:"%OUT%\sss_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  popd
  exit /b 1
)
if not "%~1"=="" "%OUT%\sss_emu.exe" %*
popd
