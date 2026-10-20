@echo off
REM Build and run the ground relief build emulator (ADR-0054): the plugin's build chain on Fox's exported terrain normal
REM atlas, then the numpy reference on the same decoded numbers (tools\relief_reference.py). RESULT PASS / FAIL.
REM Usage: tests\emu\run_relief_emu.bat [capture folder under captures\emu]   (from the repo root; needs MSVC + numpy)
REM Export first: MGSVCS_EIDS=127,131,5864,6243,6247 MGSVCS_EMU_TAG=_terrain tools\rdc_export_draws.py on phase2a_field_exhigh
setlocal
set "ROOT=%~dp0..\.."
set "CAP=%~1"
if "%CAP%"=="" set "CAP=phase2a_field_exhigh_terrain"
set "OUT=%TEMP%\mgsvcs_relief_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
cl /nologo /O2 /EHsc /W3 "tests\emu\relief_emu.cpp" /Fe:"%OUT%\relief_emu.exe" /Fo:"%OUT%\\" d3d11.lib d3dcompiler.lib
if errorlevel 1 (
  popd
  exit /b 1
)
"%OUT%\relief_emu.exe" %CAP% "%OUT%" > "%OUT%\emu.txt"
set "EMU=%errorlevel%"
type "%OUT%\emu.txt"
for /f "tokens=2,4" %%a in ('findstr /b "DECIM" "%OUT%\emu.txt"') do (
  set "DECIM=%%a"
  set "PERIOD=%%b"
)
python -I tools\relief_reference.py --decoded "%OUT%\decoded.bin" %PERIOD% --decim %DECIM% --compare "%OUT%\relief_gpu.bin"
set "REF=%errorlevel%"
popd
if not "%EMU%"=="0" exit /b 1
exit /b %REF%
