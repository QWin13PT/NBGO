@echo off
REM Offline test of the Ridgeback icon matcher on the real ActionIcon sheets (from your own unpacked game files in
REM game_dumps\ui_icons, extracted read-only from texture0.dat). Usage: tests\emu\run_dog_icon_emu.bat (repo root; MSVC + Python)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_dog_icon_emu"
if not exist "%OUT%" mkdir "%OUT%"
pushd "%ROOT%"
python -c "import sys; sys.path.insert(0,'tools'); from ftex_tool import read_mip_bytes; import os; D='game_dumps/ui_icons/Assets/tpp/ui/texture/ActionIcon'; [open(os.path.join(sys.argv[1], 'icon_%%02d_%%d.bc3' %% (k, w)), 'wb').write(read_mip_bytes(os.path.join(D, 'hud_acticon_icon_%%02d_alp.ftex' %% k), m)[0]) for k in range(1, 15) for m, w in ((0, 256), (1, 128))]" "%OUT%" || (popd & exit /b 1)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /O2 /EHsc /W3 "tests\emu\dog_icon_emu.cpp" /Fe:"%OUT%\dog_icon_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\dog_icon_emu.exe" "%OUT%"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
