@echo off
REM Offline GPU check of soft hair edges (src\plugin\mgsvcs_hair.h): the plugin's code makes and binds the hair texture,
REM a pixel shader repeats Fox's hair cut-out, 64 frames are averaged (what DLAA converges to).
REM Usage (repo root, needs MSVC): tests\emu\run_hair_emu.bat   -> captures\results\hair_soft_edges.png
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_hair_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W4 /WX "tests\emu\hair_emu.cpp" /Fe:"%OUT%\hair_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\hair_emu.exe" "%OUT%"
set ERR=%ERRORLEVEL%
python -I tests\emu\hair_png.py "%OUT%" captures\results
popd
exit /b %ERR%
