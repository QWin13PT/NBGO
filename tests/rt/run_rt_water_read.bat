@echo off
REM Water rays (ADR-0037 amendment 35): offline test of water_reflect.hlsli's WRtWaterRead / WRtWaterWrite on a synthetic traced
REM frame (tests\rt\rt_water_read_test.cpp, tests\rt\rt_water_read_cs.hlsl). From the repo root:  tests\rt\run_rt_water_read.bat
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rt"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\rt\rt_water_read_test.cpp" /Fe:"%OUT%\rt_water_read_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\rt_water_read_test.exe"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
