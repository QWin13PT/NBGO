@echo off
REM Offline test of the photo mode pause module (ADR-0045) on stock Lua 5.1.5.
REM Usage: tests\emu\run_photolua_emu.bat <path to lua-5.1.5\src>   (from the repo root; needs MSVC)
REM Lua source: lua.org/ftp/lua-5.1.5.tar.gz (MIT), unpacked anywhere outside the repo.
setlocal
set "ROOT=%~dp0..\.."
set "LUA=%~1"
if "%LUA%"=="" (
  echo usage: tests\emu\run_photolua_emu.bat ^<lua-5.1.5\src^>
  exit /b 1
)
set "OUT=%TEMP%\mgsvcs_photolua_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
set "SRCS="
for %%f in ("%LUA%\*.c") do (
  if /i not "%%~nf"=="lua" if /i not "%%~nf"=="luac" call set "SRCS=%%SRCS%% "%%f""
)
cl /nologo /O2 /EHsc /W3 /I"%LUA%" "tests\emu\photolua_emu.cpp" %SRCS% /Fe:"%OUT%\photolua_emu.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
"%OUT%\photolua_emu.exe"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
