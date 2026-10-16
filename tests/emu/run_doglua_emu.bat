@echo off
REM Offline test of the Ridgeback Lua module (src\plugin\mgsvcs_dog.h) on stock Lua 5.1.5.
REM Usage: tests\emu\run_doglua_emu.bat <path to lua-5.1.5\src>   (from the repo root; needs MSVC and Python)
REM Lua source: lua.org/ftp/lua-5.1.5.tar.gz (MIT), unpacked anywhere outside the repo.
setlocal
set "ROOT=%~dp0..\.."
set "LUA=%~1"
if "%LUA%"=="" (
  echo usage: tests\emu\run_doglua_emu.bat ^<lua-5.1.5\src^>
  exit /b 1
)
set "OUT=%TEMP%\mgsvcs_doglua_emu"
if not exist "%OUT%" mkdir "%OUT%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%ROOT%"
set "SRCS="
for %%f in ("%LUA%\*.c") do (
  if /i not "%%~nf"=="lua" if /i not "%%~nf"=="luac" call set "SRCS=%%SRCS%% "%%f""
)
cl /nologo /O2 /W3 "tests\emu\lua_run.c" %SRCS% /Fe:"%OUT%\lua_run.exe" /Fo:"%OUT%\\" >"%OUT%\build.log"
if errorlevel 1 (
  type "%OUT%\build.log"
  echo build failed
  popd
  exit /b 1
)
python tests\emu\extract_c_string.py src\plugin\mgsvcs_dog.h kDogLuaChunk "%OUT%\chunk.lua" || (popd & exit /b 1)
"%OUT%\lua_run.exe" tests\emu\doglua_emu.lua "%OUT%\chunk.lua"
set ERR=%ERRORLEVEL%
popd
exit /b %ERR%
