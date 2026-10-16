@echo off
REM Build and run the offline hitmarker preview (side project, analysis/hitmarker_recon.md).
REM Usage: tests\run_hitmarker_preview.bat <screenshot.jpg> [more.jpg ...]   (from the repo root; needs MSVC + numpy + Pillow)
REM Shader compiles from src\ directly. Sheets + GIFs land in captures\results\hitmarker\ (gitignored).
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_hitmarker_preview"
if "%~1"=="" (
  echo usage: tests\run_hitmarker_preview.bat ^<screenshot.jpg^> [more.jpg ...]
  exit /b 1
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python tests\hitmarker_preview.py prep "%OUT%" %*
if errorlevel 1 goto fail
del /q "%OUT%\hm_*.rgba" 2>nul
cl /nologo /O2 /EHsc /W3 "tests\hitmarker_preview.cpp" /Fe:"%OUT%\hitmarker_preview.exe" /Fo:"%OUT%\\"
if errorlevel 1 (
  echo build failed
  goto fail
)
"%OUT%\hitmarker_preview.exe" "%OUT%"
if errorlevel 1 goto fail
python tests\hitmarker_preview.py build "%OUT%" captures\results\hitmarker
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
:fail
popd
exit /b 1
