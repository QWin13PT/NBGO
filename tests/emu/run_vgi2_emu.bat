@echo off
REM Build the ADR-0068 V2 check: tests\emu\vgi2_emu.cpp -> %TEMP%\mgsvcs_vgi2\vgi2_emu.exe (from the repo root; needs MSVC).
REM tools\vgi2_check.py prepares a snapshot's inputs and runs the exe (it compiles src\shaders\custom\vgi2_cs.hlsl at run time,
REM so the exe must run from the repo root).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_vgi2"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\vgi2_emu.cpp" /Fe:"%OUT%\vgi2_emu.exe" /Fo:"%OUT%\\" >nul
set E=%errorlevel%
popd
exit /b %E%
