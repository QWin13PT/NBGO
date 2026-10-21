@echo off
REM RT stage R1 offline test: the reflection ray (src\shaders\custom\rt_refl.hlsli, as the game's rt_vis_cs.hlsl uses it) on a
REM synthetic scene. From the repo root:  tests\rt\run_rt_refl.bat [rays per pixel 1]
REM Writes captures\results\rt\rt_refl_<rays>.png (left to right: roughness 0, 0.1, 0.2, 0.35, 0.5).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rt"
if not exist "%OUT%" mkdir "%OUT%"
set "RAYS=%~1"
if "%RAYS%"=="" set "RAYS=1"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
python tests\rt\rt_refl_scene.py "%OUT%\refl_scene"
if errorlevel 1 goto fail
dxc -nologo -T cs_6_5 -E main -O3 "tests\rt\rt_refl_test_cs.hlsl" -Fo "%OUT%\rt_refl_test_cs.cso"
if errorlevel 1 goto fail
cl /nologo /O2 /EHsc /W3 /std:c++17 "tests\rt\rt_proto.cpp" /Fe:"%OUT%\rt_proto.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 goto fail
"%OUT%\rt_proto.exe" "%OUT%\refl_scene" "%OUT%\rt_refl_test_cs.cso" %RAYS% 5
if errorlevel 1 goto fail
python -c "import numpy as np, os; from PIL import Image; a=np.fromfile(r'%OUT%\refl_scene\rt_sky.bin',dtype=np.float32).reshape(360,640,4); os.makedirs(r'captures\results\rt',exist_ok=True); Image.fromarray((np.clip(a[...,:3],0,1)**(1/2.2)*255).astype(np.uint8)).save(r'captures\results\rt\rt_refl_%RAYS%.png'); print('wrote captures/results/rt/rt_refl_%RAYS%.png')"
popd
exit /b 0
:fail
popd
exit /b 1
