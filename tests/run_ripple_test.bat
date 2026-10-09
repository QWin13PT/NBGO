@echo off
REM Build and run the river v3 fine-ripple test (ADR-0037 round 6): synthetic legs wade through still water, then one stands in a
REM 1 m/s current; the 4 cm ripple field must stay bounded, make rings while walking, settle, and form a steady downstream pattern.
REM Usage: tests\run_ripple_test.bat [speed damping source]   (from the repo root; needs MSVC + numpy + Pillow for the PNG)
setlocal
set "ROOT=%~dp0.."
set "OUT=%TEMP%\mgsvcs_ripple_test"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\river_ripple_test.cpp" /Fe:"%OUT%\river_ripple_test.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 (
  echo build failed
  popd
  exit /b 1
)
"%OUT%\river_ripple_test.exe" "%OUT%" %1 %2 %3
set ERR=%ERRORLEVEL%
python tests\river_ripple_png.py "%OUT%" captures\results\ripple_test.png
popd
exit /b %ERR%
