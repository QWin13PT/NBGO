@echo off
REM Build and run the menu font check: src\plugin\mgsvcs_ffnt.h in a real ImGui context, no game needed.
REM Usage: tests\emu\run_ffnt_emu.bat [size_px]   (from the repo root; needs MSVC and python tools\stage_ui_font.py)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_ffnt_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
set "IMGUI=third_party\imgui"
cl /nologo /O2 /EHsc /W3 /WX /I"%IMGUI%" "tests\emu\ffnt_emu.cpp" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" /Fe:"%OUT%\ffnt_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
"%OUT%\ffnt_emu.exe" "dist\mgsvcs_ui\font_def_ltn.ffnt" "%OUT%\ffnt_emu.pgm" %1
set "RC=%ERRORLEVEL%"
echo output: %OUT%\ffnt_emu.pgm
popd
exit /b %RC%
