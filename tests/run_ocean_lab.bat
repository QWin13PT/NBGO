@echo off
rem Ocean lab: the game's sea (FFT + grid + sea shader) in a window with every setting as a slider (tests\ocean_lab.cpp).
rem Builds into build\ocean_lab\ (ImGui once, the lab every run: a few seconds), then runs from the repository root
rem (the shaders are compiled from src\shaders at start, so shader edits show up on the next run).
rem Optional: run_ocean_lab.bat 1920 1080   (window size)
setlocal
cd /d "%~dp0.."
set OUT=build\ocean_lab
set IMGUI=third_party\imgui
if not exist "%OUT%" mkdir "%OUT%"
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist "%OUT%\imgui.lib" (
    echo Building ImGui once...
    cl /nologo /c /O2 /EHsc /MP /I "%IMGUI%" "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" "%IMGUI%\backends\imgui_impl_win32.cpp" "%IMGUI%\backends\imgui_impl_dx11.cpp" /Fo:"%OUT%\\" >"%OUT%\build.log" || goto :fail
    lib /nologo /OUT:"%OUT%\imgui.lib" "%OUT%\imgui*.obj" >>"%OUT%\build.log" || goto :fail
)
rem ocean v2 (the GodotOceanWaves port) uses the demo's sky panorama: Poly Haven "Evening Road 01 (Pure Sky)", CC0, ~6 MB
if not exist "%OUT%\godot\skybox.png" (
    echo Fetching the GodotOceanWaves sky panorama ^(CC0, 6 MB^)...
    if not exist "%OUT%\godot" mkdir "%OUT%\godot"
    curl -sL -o "%OUT%\godot\skybox.png" https://raw.githubusercontent.com/2Retr0/GodotOceanWaves/main/assets/skybox.png
)
cl /nologo /O2 /EHsc /W3 /wd4996 /I "%IMGUI%" tests\ocean_lab.cpp "%OUT%\imgui.lib" /Fe:"%OUT%\ocean_lab.exe" /Fo:"%OUT%\\" >"%OUT%\build.log" || goto :fail
"%OUT%\ocean_lab.exe" %*
exit /b 0
:fail
type "%OUT%\build.log"
echo Build failed.
pause
exit /b 1
