@echo off
REM Build and run the offline cloud preview (atmosphere stage 5, C1): atmosphere LUTs + cloud noise + march + preview composite.
REM Usage: tests\run_cloud_preview.bat [shot name filter]   (from the repo root; needs MSVC + numpy + Pillow)
REM Shaders compile from src\ directly. PNGs land in captures\results\clouds\.
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_cloud_preview"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\cloud_preview.cpp" /Fe:"%OUT%\cloud_preview.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\cloud_preview.exe" "%OUT%" %1
if errorlevel 1 (
  popd
  exit /b 1
)
python tests\cloud_preview.py "%OUT%" captures\results\clouds
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
