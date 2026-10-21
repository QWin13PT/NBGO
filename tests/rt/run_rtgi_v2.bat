@echo off
REM RTGI v2 offline (G0 / G1 / G2): build (tests\rt\build_rtgi_v2.bat), prepare the bundle and run the baseline (RTGI v1 gather)
REM and G2 (screen probes) fed three ways: the game's light today (tag game), the true light (reflight: the reference's light at
REM the hits, the ceiling) and G1 (g1: our light memory v2, built over G1FRAMES frames standing still). Each runs twice (seed and
REM seed + 1, tags <light> and <light>_b): the difference is the frame-to-frame flicker. From the repo root:
REM   tests\rt\run_rtgi_v2.bat <snapshot folder under captures\emu, e.g. ref_snap_20261019_230110_ours> [G1 frames 16]
REM G2 setting (chosen 2026-10-20 on the shed and the river canyon): 256 rays per base probe, share radius 2, soft facing cos^2
REM with shading normals, 64-ray adaptive probes, no placement jitter. Then: python tools\rtgi_score.py <same folder>.
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\mgsvcs_rtgi"
set "SNAP=%~1"
if "%SNAP%"=="" (
    echo usage: run_rtgi_v2.bat ^<snapshot folder^> [G1 frames 16]
    exit /b 1
)
set "G1F=%~2"
if "%G1F%"=="" set "G1F=16"
call "%~dp0build_rtgi_v2.bat"
if errorlevel 1 exit /b 1
pushd "%ROOT%"
python tests\rt\rtgi_prep.py "captures\emu\%SNAP%"
if errorlevel 1 goto fail
set "EXE=%OUT%\rtgi_v2.exe"
set "D=captures\emu\%SNAP%"
"%EXE%" "%D%" "%OUT%" gi_rad.bin game hit=0 seed=1
if errorlevel 1 goto fail
"%EXE%" "%D%" "%OUT%" gi_rad.bin game_b hit=0 seed=2
if errorlevel 1 goto fail
if exist "%D%\ref_in\gi_rad_ref.bin" (
    "%EXE%" "%D%" "%OUT%" gi_rad_ref.bin reflight hit=1 seed=1
    if errorlevel 1 goto fail
    "%EXE%" "%D%" "%OUT%" gi_rad_ref.bin reflight_b hit=1 seed=2
    if errorlevel 1 goto fail
)
"%EXE%" "%D%" "%OUT%" gi_rad.bin g1 hit=3 g1=%G1F% seed=1
if errorlevel 1 goto fail
"%EXE%" "%D%" "%OUT%" gi_rad.bin g1_b hit=3 g1=%G1F% seed=2
if errorlevel 1 goto fail
"%EXE%" "%D%" "%OUT%" gi_rad.bin g3 hit=3 g1=%G1F% seed=1 g2only=1 g3=2 crad=100
if errorlevel 1 goto fail
"%EXE%" "%D%" "%OUT%" gi_rad.bin g3_b hit=3 g1=%G1F% seed=2 g2only=1 g3=2 crad=100
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
