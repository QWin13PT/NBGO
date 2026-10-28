@echo off
REM Build NVIDIA NRD v4.18.0 (the ray-traced GI's denoiser, ADR-0069 L4) -> build\nrd_build\...\NRD.lib, static, /MD, DXIL embedded,
REM with Phantom FX's settings (normal encoding 2 = R10G10B10A2, roughness encoding 1 = linear). NRD's own CMake fetches MathLib
REM and ShaderMake and compiles its shaders with the Windows SDK's DXC.
REM Needs: the NRD source at build\nrd_src (git clone --recursive --branch v4.18.0 https://github.com/NVIDIA-RTX/NRD.git
REM build\nrd_src), CMake (python -m pip install --user cmake), Visual Studio 2022 Build Tools (C++ x64).
setlocal
set "ROOT=%~dp0.."
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo No MSVC x64 toolset found.
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
for /f "usebackq tokens=*" %%c in (`python -c "import cmake, os; print(os.path.join(os.path.dirname(cmake.__file__), 'data', 'bin', 'cmake.exe'))"`) do set "CMAKE=%%c"
if not exist "%CMAKE%" (
  echo CMake not found: python -m pip install --user cmake
  exit /b 1
)
"%CMAKE%" -S "%ROOT%\build\nrd_src" -B "%ROOT%\build\nrd_build" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release ^
  -DNRD_STATIC_LIBRARY=ON -DNRD_EMBEDS_DXIL_SHADERS=ON -DNRD_EMBEDS_DXBC_SHADERS=OFF -DNRD_EMBEDS_SPIRV_SHADERS=OFF ^
  -DNRD_NORMAL_ENCODING=2 -DNRD_ROUGHNESS_ENCODING=1 -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL
if errorlevel 1 exit /b 1
"%CMAKE%" --build "%ROOT%\build\nrd_build" --target NRD
if errorlevel 1 exit /b 1
echo NRD built.
