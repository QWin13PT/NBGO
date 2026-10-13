@echo off
REM Offline preview of the end-user menu (src\plugin\mgsvcs_ui.h, ADR-0044) with the game's font: one PNG per page.
REM Usage: tests\emu\run_ui_emu.bat   (from the repo root; MSVC, python + Pillow, the font staged by tools\stage_ui_font.py)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_ui_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
set "IMGUI=third_party\imgui"
cl /nologo /O2 /EHsc /W3 /WX /I"%IMGUI%" "tests\emu\ui_emu.cpp" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" /Fe:"%OUT%\ui_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\ui_emu.exe" "dist\mgsvcs_ui\font_def_ltn.ffnt" "%OUT%" || (popd & exit /b 1)
python tests\emu\ui_png.py "%OUT%" captures\results
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
