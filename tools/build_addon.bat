@echo off
REM ADR-0070: our build of the lighting add-on (third_party\phantom_fx_addon, branch nbgo, from their MIT source v1.9.0).
REM Their own CMake build: it downloads its pinned dependencies once, checked by SHA-256, into the build folder.
REM Output: third_party\phantom_fx_addon\build\release\NBGO-Lighting.addon64 and its runtime DLLs.
REM Requires Visual Studio Build Tools (C++ x64) with its CMake and Ninja.
setlocal
set "ROOT=%~dp0.."
set "SRC=%ROOT%\third_party\phantom_fx_addon"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo No MSVC x64 toolset found.
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
pushd "%SRC%"
cmake --preset release
if errorlevel 1 goto :fail
cmake --build --preset release
if errorlevel 1 goto :fail
popd
REM Into the deploy payload: the add-on, and every licence it ships with (MIT for the add-on's own code: keep it with it).
REM The runtime DLLs (DLSS, Streamline, FSR) are the same pinned files the game folder already has.
copy /y "%SRC%\build\release\NBGO-Lighting.addon64" "%ROOT%\dist\" >nul
if errorlevel 1 goto :fail
REM ADR-0070 am. 21 (their 2.0): DLSS Ray Reconstruction, and the Agility SDK runtime for opacity micromaps
copy /y "%SRC%\build\release\nvngx_dlssd.dll" "%ROOT%\dist\" >nul
if errorlevel 1 goto :fail
if not exist "%ROOT%\dist\NBGO-Lighting\D3D12" mkdir "%ROOT%\dist\NBGO-Lighting\D3D12"
copy /y "%SRC%\build\release\NBGO-Lighting\D3D12\D3D12Core.dll" "%ROOT%\dist\NBGO-Lighting\D3D12\" >nul
if errorlevel 1 goto :fail
copy /y "%SRC%\build\release\_deps\agility-sdk-1.620.1\LICENSE.txt" "%ROOT%\dist\NBGO-Lighting\Microsoft-Agility-SDK-LICENSE.txt" >nul
if errorlevel 1 goto :fail
if not exist "%ROOT%\dist\NBGO-Lighting" mkdir "%ROOT%\dist\NBGO-Lighting"
copy /y "%SRC%\LICENSE" "%ROOT%\dist\NBGO-Lighting\LICENSE.txt" >nul
copy /y "%ROOT%\src\addon\licenses\*.txt" "%ROOT%\dist\NBGO-Lighting\" >nul
copy /y "%ROOT%\src\addon\README.md" "%ROOT%\dist\NBGO-Lighting\README.md" >nul
echo Built %SRC%\build\release\NBGO-Lighting.addon64 (copied into dist)
exit /b 0

:fail
popd
echo add-on build FAILED
exit /b 1
