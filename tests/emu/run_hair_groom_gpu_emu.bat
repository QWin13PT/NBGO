@echo off
REM Offline GPU check of the strand hair test's shaders (tests\emu\hair_groom_gpu_emu.cpp) on the strand lab's capture
REM export (tools\rdc_export_hair.py -> captures\emu\hair_materials-frame2406_fox). Usage (repo root, needs MSVC + Python).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_hair_gpu_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python -I -c "import numpy as np; from PIL import Image; a=np.asarray(Image.open(r'captures\emu\hair_materials-frame2406_fox\tex_t0.png').convert('RGBA'))[...,3]; a.astype(np.uint8).tofile(r'%OUT%\alpha.r8'); print(a.shape[1], a.shape[0])" > "%OUT%\wh.txt"
set /p WH=<"%OUT%\wh.txt"
cl /nologo /O2 /EHsc /W4 /WX "tests\emu\hair_groom_gpu_emu.cpp" /Fe:"%OUT%\hair_groom_gpu_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\hair_groom_gpu_emu.exe" "captures\emu\hair_materials-frame2406_fox" "%OUT%\alpha.r8" %WH%
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
