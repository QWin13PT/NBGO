"""Copy Phantom FX's ray-tracing core (MIT) and its small dependencies into src/plugin/pfx/ (ADR-0069 amendment 1).

The files are copied unchanged, so a newer Phantom FX commit can be taken by running this again and diffing. What their
ReShade glue provided is replaced by our shims in src/plugin/pfx_shim/ (never copied over).

Inputs are local clones (this script downloads nothing):
  --pfx      clone of github.com/teemupynnonen/mgsv-phantom-fx       (pinned: PFX_COMMIT)
  --nrd      checkout of github.com/NVIDIA-RTX/NRD with Shaders/NRD.hlsli + LICENSE.txt (pinned: NRD_COMMIT, v4.18.0)
  --minhook  clone of github.com/TsudaKageyu/minhook                  (pinned: v1.3.4)

Usage: python -I tools/vendor_pfx.py --pfx <dir> --nrd <dir> --minhook <dir>
"""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
OUT = REPO / "src" / "plugin" / "pfx"
PFX_COMMIT = "e4af1ef"
NRD_COMMIT = "e06852bd545973cb224eb28820b891205cfc1624"
MINHOOK_TAG = "v1.3.4"

# The ray-tracing core: the engine scene, the D3D12 renderer and its kernels, the GI orchestrator and its inputs.
# Not taken (replaced by src/plugin/pfx_shim/): performance.*, indirect_light.cpp, frame_log.hpp, resource_dump.*, log.cpp,
# game_loop.cpp. gi_denoiser.cpp needs NRD's library (tools/build_nrd.bat, ADR-0069 L4).
PFX_FILES = [
    "engine_scene.cpp", "engine_scene.hpp", "engine_brush.cpp", "engine_brush.hpp",
    "gi_scene.cpp", "gi_scene.hpp", "gi_textures.cpp", "gi_textures.hpp",
    "gi_renderer.cpp", "gi_renderer.hpp", "gi_inputs.cpp", "gi_inputs.hpp",
    "gi_light.cpp", "gi_light.hpp", "gi_lighting.cpp", "gi_lighting.hpp", "gi_shadow.cpp", "gi_shadow.hpp",
    "gi_denoiser.hpp", "gi_denoiser.cpp", "gi_d3d12.hpp",
    "global_illumination.cpp", "global_illumination.hpp",
    "camera.cpp", "camera.hpp", "clock.hpp", "d3d11_helpers.hpp", "d3d12_helpers.hpp", "hresult.hpp", "range_allocator.hpp",
    "shader_bytecode.cpp", "shader_bytecode.hpp", "game_code.hpp", "game_memory.hpp", "game_loop.hpp",
    "device_check.cpp", "device_check.hpp", "log.hpp",
    # am. 15 (2026-10-26, human: "now the rest of the effects"): their ray-traced lamps and the smooth sun
    "local_lights.cpp", "local_lights.hpp", "game_lights.hpp", "sun_movement.cpp", "sun_movement.hpp",
    # am. 16 (human: "Add 1., 4, 5, 6, 7 and 8"): uncapped frame rate, draw distance
    "frame_rate.cpp", "frame_rate.hpp", "draw_distance.cpp", "draw_distance.hpp",
    # am. 16 step 2: DLSS / FSR upscaling, render scale, character velocity, FXAA kept, the HUD at output size, autofocus
    "upscaler.cpp", "upscaler.hpp", "upscaler_settings.cpp", "upscaler_settings.hpp", "upscaler_shaders.hpp",
    "fsr_upscaler.cpp", "fsr_upscaler.hpp", "fidelityfx.cpp", "fidelityfx.hpp", "render_scale.cpp", "render_scale.hpp",
    "motion_blur.cpp", "motion_blur.hpp", "fxaa.cpp", "fxaa.hpp", "ui_redirect.cpp", "ui_redirect.hpp", "focus.cpp", "focus.hpp",
    # am. 16 step 3 (human: "Go on with Phantom FX's volumetric fog, light shafts and physical sky"): the atmosphere
    "atmosphere.cpp", "atmosphere.hpp", "atmosphere_shaders.hpp",
    # their headers only, for the upscaler's calls: the modules behind them are ours or later steps (pfx_shim/pfx_stubs.cpp)
    "frame_generation.hpp", "hdr.hpp", "hdr_shaders.hpp", "shadows.hpp", "indirect_light.hpp", "photo_mode.hpp",
    "shaders/gi_common.hlsli", "shaders/gi_light.hlsl", "shaders/gi_scene.hlsl", "shaders/gi_shadow.hlsl",
    "shaders/gi_shadow.hlsli", "shaders/gi_shadow_filter.hlsl", "shaders/gi_shared.h",
]
PFX_TREES = ["third_party/ffx_denoiser_shadows"]
PFX_LICENSES = ["LICENSE", "licenses/AMD-FidelityFX-LICENSE.txt"]


def git_head(path: Path) -> str:
    try:
        return subprocess.run(["git", "-C", str(path), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "?"


def copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--pfx", type=Path, required=True)
    ap.add_argument("--nrd", type=Path, required=True)
    ap.add_argument("--minhook", type=Path, required=True)
    a = ap.parse_args()

    head = git_head(a.pfx)
    if not head.startswith(PFX_COMMIT):
        print(f"Phantom FX clone is at {head}, pinned {PFX_COMMIT}: update PFX_COMMIT after reviewing the diff", file=sys.stderr)
        return 1
    for name in PFX_FILES:
        copy(a.pfx / "src" / name, OUT / name)
    for tree in PFX_TREES:
        shutil.copytree(a.pfx / tree, OUT / tree, dirs_exist_ok=True)
    for name in PFX_LICENSES:
        copy(a.pfx / name, OUT / "licenses" / ("PhantomFX-LICENSE.txt" if name == "LICENSE" else Path(name).name))

    nrd = OUT / "third_party" / "nrd"
    copy(a.nrd / "Shaders" / "NRD.hlsli", nrd / "NRD.hlsli")
    copy(a.nrd / "LICENSE.txt", OUT / "licenses" / "NVIDIA-NRD-LICENSE.txt")
    # NRD's CMake generates this; Phantom FX builds NRD with these encodings (its CMakeLists.txt)
    (nrd / "NRDConfig.hlsli").write_text(
        "// Generated as NRD v4.18.0's CMake does, with Phantom FX's settings (tools/vendor_pfx.py)\n"
        "#define NRD_NORMAL_ENCODING 2\n#define NRD_ROUGHNESS_ENCODING 1\n", encoding="utf-8")

    mh = OUT / "third_party" / "minhook"
    shutil.copytree(a.minhook / "src", mh / "src", dirs_exist_ok=True)
    shutil.copytree(a.minhook / "include", mh / "include", dirs_exist_ok=True)
    copy(a.minhook / "LICENSE.txt", OUT / "licenses" / "MinHook-LICENSE.txt")

    (OUT / "VENDORED.md").write_text(
        "# Vendored code (do not edit here; shims live in ../pfx_shim)\n\n"
        f"- Phantom FX (Nexus 2672), MIT: github.com/teemupynnonen/mgsv-phantom-fx @ {head}\n"
        f"- NVIDIA NRD v4.18.0 shader header (NVIDIA RTX SDKs licence): github.com/NVIDIA-RTX/NRD @ {NRD_COMMIT}\n"
        f"- MinHook {MINHOOK_TAG}, BSD-2: github.com/TsudaKageyu/minhook @ {git_head(a.minhook)}\n"
        "- AMD FidelityFX Shadow Denoiser 1.0, MIT (inside Phantom FX's third_party)\n\n"
        "Copied by tools/vendor_pfx.py (ADR-0069 amendment 1). Licences: licenses/.\n", encoding="utf-8")
    print(f"vendored {len(PFX_FILES)} Phantom FX files + ffx_denoiser_shadows + NRD.hlsli + MinHook into {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
