@echo off
REM Offline check of the photo-mode code stubs (ADR-0042). Usage: tests\emu\run_photo_stub_emu.bat  (repo root; MSVC, capstone)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_photo_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
for /f "usebackq tokens=* delims=" %%g in (`python -c "import json;print(json.load(open('config.local.json'))['game_dir'])"`) do set "GAME=%%g"
set "IMGUI=third_party\imgui"
cl /nologo /O2 /EHsc /W3 /WX /I"%IMGUI%" "tests\emu\photo_stub_emu.cpp" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" /Fe:"%OUT%\photo_stub_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\photo_stub_emu.exe" "%GAME%\mgsvtpp.exe" "%OUT%\stubs.bin" || (popd & exit /b 1)
python tests\emu\photo_stub_check.py "%OUT%\stubs.bin" "%GAME%\mgsvtpp.exe"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
