@echo off
REM Offline GPU test of the photo-mode lens blur v2 (ADR-0055 am. 1) on the campfire capture.
REM Usage: tests\emu\run_photo_cdof_emu.bat [focus_m focal_mm fnum lens squeeze blades quality]  (repo root; MSVC; build_plugin first)
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_cdof_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
set "IMGUI=third_party\imgui"
cl /nologo /O2 /EHsc /W3 /WX /I"%IMGUI%" "tests\emu\photo_cdof_emu.cpp" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" /Fe:"%OUT%\photo_cdof_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  popd
  exit /b 1
)
set "R=analysis\raw\dof_light_campfire_night_eid14380_DepthOfFieldBlurRatio_ps"
python tests\emu\photo_cdof_prep.py prep "%R%_rgb.png" "%R%_a.png" "%OUT%" --hdr 16
pushd dist
"%OUT%\photo_cdof_emu.exe" "%OUT%\in.rgba" "%OUT%\in.depth" 1920 1080 "%OUT%\out.rgba" %*
set "RC=%ERRORLEVEL%"
popd
python tests\emu\photo_cdof_prep.py view "%OUT%\in.rgba" "%OUT%\out.rgba" 1920 1080 "game_dumps\photo_cdof_emu.png"
popd
exit /b %RC%
