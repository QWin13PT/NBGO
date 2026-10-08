@echo off
REM Build and run the river v3 steady-flow GPU test (ADR-0037) on the real capture inputs, then compare with numpy.
REM Usage: tests\run_river_test.bat [sweeps]   (from the repo root; needs MSVC + numpy + Pillow)
REM One-time: python tests\river_flow_ref.py prepare   (needs captures\emu\river_africa_walking_{terrain,river})
setlocal
set "ROOT=%~dp0.."
set "SWEEPS=%~1"
if "%SWEEPS%"=="" set "SWEEPS=400"
set "OUT=%TEMP%\mgsvcs_river_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\river_gpu_test.cpp" /Fe:"%OUT%\river_gpu_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\river_gpu_test.exe" "%OUT%" %SWEEPS%
if errorlevel 1 (
  popd
  exit /b 1
)
python tests\river_flow_ref.py check "%OUT%" --iters %SWEEPS%
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
