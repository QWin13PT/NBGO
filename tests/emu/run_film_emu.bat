@echo off
REM Offline check: the plugin's C++ film model (mgsvcs_film_model.h) vs the Python reference (tools\film_model.py).
REM Usage (repo root, needs MSVC): tests\emu\run_film_emu.bat
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_film_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W4 /WX "tests\emu\film_emu.cpp" /Fe:"%OUT%\film_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\film_emu.exe" "%OUT%" || (popd & exit /b 1)
python -I tests\emu\film_check.py "%OUT%"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
