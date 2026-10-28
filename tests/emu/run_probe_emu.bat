@echo off
REM ADR-0064 P4-0: build tests\emu\probe_emu.cpp and run it on an export of tests\ref\ref_trace.cpp (REF_PROBE_EXPORT).
REM Usage (repo root): tests\emu\run_probe_emu.bat <export dir> [probes per dispatch]
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
set "OUT=%TEMP%\mgsvcs_probe_emu"
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%~dp0..\.."
cl /nologo /O2 /EHsc /W3 "tests\emu\probe_emu.cpp" /Fe:"%OUT%\probe_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  exit /b 1
)
"%OUT%\probe_emu.exe" %*
