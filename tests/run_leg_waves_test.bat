@echo off
REM Build and run the leg waves C0 gates (ADR-0077): tests\leg_waves_gpu_test.cpp. Needs MSVC and a D3D11 GPU.
REM Usage: tests\run_leg_waves_test.bat   (from anywhere; runs from the repository root). Exit code 0 = all gates passed.
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_leg_waves_test"
if not exist "%OUT%" mkdir "%OUT%"
where cl >nul 2>nul || call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\leg_waves_gpu_test.cpp" /Fe:"%OUT%\leg_waves_gpu_test.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\leg_waves_gpu_test.exe"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
