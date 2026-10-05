@echo off
REM Build and run the water interaction field GPU test (ADR-0031 W6).
REM Usage: tests\run_water_fft_test.bat   (from the repo root; needs MSVC + numpy)
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_field_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\water_field_gpu_test.cpp" /Fe:"%OUT%\water_field_gpu_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\water_field_gpu_test.exe" "%OUT%"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
