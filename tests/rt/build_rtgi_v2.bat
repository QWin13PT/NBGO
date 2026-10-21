@echo off
REM RTGI v2 offline: compile the passes (dxc cs_6_5) and build tests\rt\rtgi_v2.cpp into %TEMP%\mgsvcs_rtgi (used by
REM tests\rt\run_rtgi_v2.bat; on its own for parameter sweeps that call rtgi_v2.exe directly).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rtgi"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
for %%e in (PpTrace PpWhere Atrous ProbePlace ProbeCover ProbeTrace ProbeFilter ProbeInterp CacheClear CacheWritePixels CacheResolve CacheRelight CacheStats ContactTrace ContactFilter) do (
    dxc -nologo -T cs_6_5 -E %%e -O3 "tests\rt\rtgi_passes_cs.hlsl" -Fo "%OUT%\%%e.cso"
    if errorlevel 1 goto fail
)
cl /nologo /O2 /EHsc /W3 /std:c++17 "tests\rt\rtgi_v2.cpp" /Fe:"%OUT%\rtgi_v2.exe" /Fo:"%OUT%\\" >nul
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
