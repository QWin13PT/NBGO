@echo off
rem ADR-0070 am. 6 check: our grade copy's HDR form with the E3 filter on and off (grade_hdr_emu.cpp)
setlocal
set "ROOT=%~dp0..\.."
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist "%ROOT%\build\emu" mkdir "%ROOT%\build\emu"
pushd "%ROOT%\build\emu"
cl /nologo /O2 /EHsc /std:c++17 "%ROOT%\tests\emu\grade_hdr_emu.cpp" /Fe:grade_hdr_emu.exe >nul
if errorlevel 1 (
  popd
  echo build failed
  exit /b 1
)
popd
"%ROOT%\build\emu\grade_hdr_emu.exe" "%ROOT%\src\shaders\replacements\47d41359f6b415ce-ps_replace.hlsl" %1
