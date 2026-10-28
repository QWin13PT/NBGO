@echo off
REM Build the ADR-0066 S0 harness: tests\emu\ssgi_v2_emu.cpp -> %TEMP%\mgsvcs_ssgi_v2\ssgi_v2_emu.exe (from the repo root; needs
REM MSVC). With no arguments it only builds; tools\ssgi_v2_s0.py runs the built exe itself (it compiles tests\emu\ssgi_v2_cs.hlsl
REM at run time, so the exe must run from the repo root).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_ssgi_v2"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\ssgi_v2_emu.cpp" /Fe:"%OUT%\ssgi_v2_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  popd
  exit /b 1
)
REM ADR-0066 S1 check: the plugin's own passes (src\shaders\custom\ssgi2_cs.hlsl)
cl /nologo /O2 /EHsc /W3 "tests\emu\ssgi2_emu.cpp" /Fe:"%OUT%\ssgi2_emu.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  popd
  exit /b 1
)
if not "%~1"=="" "%OUT%\ssgi_v2_emu.exe" %*
popd
