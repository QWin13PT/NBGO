@echo off
REM GPU cost of in-game strand hair on this machine (tests\emu\hair_strand_bench.cpp). Needs the strand prototype's export:
REM   python tests\hair_strands.py ... --export captures\emu\hair_materials-frame2406_fox\strands_bench.bin
REM Usage (repo root, needs MSVC): tests\emu\run_hair_strand_bench.bat
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_hair_bench"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\hair_strand_bench.cpp" /Fe:"%OUT%\hair_strand_bench.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\hair_strand_bench.exe" "captures\emu\hair_materials-frame2406_fox\strands_bench.bin" "captures\emu\hair_materials-frame2406_bald\combine_t11.bin"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
