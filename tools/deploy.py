"""Copy the MGSV-CS payload (dist/) into the game folder, with backup and rollback.

Never copies mgsvtpp.exe or anything under master/. Game path comes from
--game-dir, env MGSVCS_GAME_DIR, or gitignored config.local.json.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

EXE_NAME = "mgsvtpp.exe"
BACKUP_DIR_NAME = "_mgsvcs_backup"
MANIFEST_NAME = "manifest.json"
CONFIG_NAME = "config.local.json"
TEST_FILE_NAME = "mgsvcs_phase0_test.txt"
FORBIDDEN_FILE_NAMES = {EXE_NAME.lower()}
FORBIDDEN_DIR_PREFIXES = ("master",)

# Files that are part of this repo's dist/ bookkeeping, not a game payload.
DIST_SKIP_NAMES = {".gitkeep", "readme.md"}


class DeployError(Exception):
    pass


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def dist_dir(root: Path | None = None) -> Path:
    return (root or repo_root()) / "dist"


def config_path(root: Path | None = None) -> Path:
    return (root or repo_root()) / CONFIG_NAME


def load_config(root: Path | None = None) -> dict[str, Any]:
    path = config_path(root)
    if not path.is_file():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise DeployError(f"Could not parse {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise DeployError(f"{path} must contain a JSON object")
    return data


def resolve_game_dir(
    cli_game_dir: str | None,
    root: Path | None = None,
) -> Path:
    if cli_game_dir:
        return Path(cli_game_dir).expanduser().resolve()
    env = os.environ.get("MGSVCS_GAME_DIR")
    if env:
        return Path(env).expanduser().resolve()
    cfg = load_config(root)
    raw = cfg.get("game_dir")
    if isinstance(raw, str) and raw.strip():
        return Path(raw).expanduser().resolve()
    example = (root or repo_root()) / "config.local.json.example"
    raise DeployError(
        "No game folder set. Pass --game-dir, set MGSVCS_GAME_DIR, or copy "
        f"{example.name} to {CONFIG_NAME} and edit game_dir."
    )


def require_game_exe(game_dir: Path) -> Path:
    exe = game_dir / EXE_NAME
    if not exe.is_file():
        raise DeployError(
            f"Did not find {EXE_NAME} in {game_dir}. "
            "Point game_dir at the folder that contains the game executable "
            "(usually ...\\steamapps\\common\\MGS_TPP)."
        )
    return exe


def backup_dir(game_dir: Path) -> Path:
    return game_dir / BACKUP_DIR_NAME


def manifest_path(game_dir: Path) -> Path:
    return backup_dir(game_dir) / MANIFEST_NAME


def read_manifest(game_dir: Path) -> dict[str, Any] | None:
    path = manifest_path(game_dir)
    if not path.is_file():
        return None
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise DeployError(f"Corrupt manifest at {path}")
    return data


def write_manifest(game_dir: Path, data: dict[str, Any], dry_run: bool) -> None:
    path = manifest_path(game_dir)
    if dry_run:
        print(f"[dry-run] would write {path}")
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def rel_posix(path: Path) -> str:
    return path.as_posix()


def is_forbidden_relative(rel: Path) -> str | None:
    """Return a reason if this relative payload path must not be copied."""
    parts = [p.lower() for p in rel.parts]
    if not parts:
        return "empty path"
    if parts[0] in FORBIDDEN_DIR_PREFIXES:
        return f"refuses to touch game archives ({rel.as_posix()})"
    if parts[-1] in FORBIDDEN_FILE_NAMES:
        return f"refuses to copy {parts[-1]}"
    if parts[0] == BACKUP_DIR_NAME.lower():
        return "refuses to write into the backup folder"
    return None


def iter_payload_files(payload: Path) -> list[Path]:
    if not payload.is_dir():
        raise DeployError(f"Payload folder does not exist: {payload}")
    files: list[Path] = []
    for path in sorted(payload.rglob("*")):
        if not path.is_file():
            continue
        if path.name.lower() in DIST_SKIP_NAMES:
            continue
        files.append(path)
    return files


def payload_relative(payload: Path, file_path: Path) -> Path:
    return file_path.relative_to(payload)


def prepare_test(payload: Path, dry_run: bool) -> Path:
    payload.mkdir(parents=True, exist_ok=True)
    dest = payload / TEST_FILE_NAME
    body = (
        "MGSV-CS Phase 0 safety test file.\n"
        "Harmless. Safe to delete. Created by tools/deploy.py --prepare-test.\n"
        f"created_utc={datetime.now(timezone.utc).isoformat()}\n"
    )
    if dry_run:
        print(f"[dry-run] would write {dest}")
        return dest
    dest.write_text(body, encoding="utf-8")
    print(f"Wrote test payload {dest}")
    return dest


def init_config(game_dir: Path, root: Path, dry_run: bool) -> Path:
    path = config_path(root)
    data = {"game_dir": str(game_dir)}
    if dry_run:
        print(f"[dry-run] would write {path}: {data}")
        return path
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {path}")
    return path


def plan_deploy(payload: Path, game_dir: Path) -> dict[str, Any]:
    require_game_exe(game_dir)
    existing = read_manifest(game_dir) or {
        "version": 1,
        "game_dir": str(game_dir),
        "added": [],
        "replaced": [],
    }
    added = set(existing.get("added") or [])
    replaced = {entry["rel"]: entry for entry in existing.get("replaced") or []}

    files = iter_payload_files(payload)
    if not files:
        raise DeployError(
            f"{payload} has no payload files. Run: python tools/deploy.py --prepare-test"
        )

    actions: list[dict[str, str]] = []
    new_added = set(added)
    new_replaced = dict(replaced)

    for src in files:
        rel = payload_relative(payload, src)
        reason = is_forbidden_relative(rel)
        if reason:
            raise DeployError(f"Blocked payload file {rel.as_posix()}: {reason}")
        dest = game_dir / rel
        rel_s = rel_posix(rel)
        if dest.exists():
            if rel_s in new_added:
                actions.append({"op": "overwrite_ours", "rel": rel_s})
            elif rel_s in new_replaced:
                actions.append({"op": "overwrite_replaced", "rel": rel_s})
            else:
                actions.append({"op": "replace", "rel": rel_s})
                new_replaced[rel_s] = {
                    "rel": rel_s,
                    "backup": rel_posix(Path(BACKUP_DIR_NAME) / "files" / rel),
                }
        else:
            actions.append({"op": "add", "rel": rel_s})
            new_added.add(rel_s)

    return {
        "actions": actions,
        "manifest": {
            "version": 1,
            "game_dir": str(game_dir),
            "updated_utc": datetime.now(timezone.utc).isoformat(),
            "added": sorted(new_added),
            "replaced": sorted(new_replaced.values(), key=lambda e: e["rel"]),
        },
    }


def copy_with_parents(src: Path, dest: Path, dry_run: bool) -> None:
    if dry_run:
        print(f"[dry-run] copy {src} -> {dest}")
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dest)


# Keys the in-game menu writes (src/plugin/mgsvcs_menu.h menu_save). On redeploy the player's
# saved values win over the repo defaults; every other key, comment and new section comes from dist.
MENU_SAVED_KEYS = {
    # ADR-0044: the end-user menu's choices (src/plugin/mgsvcs_ui.h), saved as they are made
    *{("ui", k) for k in (
        "sun_shadows", "contact_shadows", "distant_shadows", "ambient_occlusion", "bounce_light", "lamp_shadows", "surface_highlights",
        "eye_adaptation", "shadow_softness", "occlusion_strength", "bounce_strength", "lamp_shadow_darkness",
        "adaptation_strength", "night_darkness", "night_stops", "weather_light", "sky", "sunlight_colour", "fog_and_sunbeams", "clouds",
        "sky_colour", "fog_strength", "clear_air_haze", "game_fog_kept", "cloud_amount", "cloud_brightness", "water",
        "tone_curve", "anti_aliasing", "colour_grade", "status_text",
        # ADR-0047 film print
        "film_print", "filter_intensity", "print_timing", "film_strength", "film_exposure", "film_flash", "film_saturation", "print_contrast",
        "printer_red", "printer_green", "printer_blue", "game_contrast_kept", "halation", "film_grain", "halation_strength",
        "grain_amount",
        # ADR-0046 hitmarker (GAMEPLAY page)
        "hitmarker", "hitmarker_size", "hitmarker_opacity",
        # ADR-0075 character light: archived 2026-10-30 (developer tools only, not saved)
        # Ridgeback side project (GAMEPLAY page, BUDDY section)
        "buddy_dog",
        # ADR-0069 am. 19: Phantom FX in the player menu (Light > Lamp Lighting, Atmosphere > Advanced > Physical fog haze)
        "lamp_lighting", "atmosphere_haze", "cloud_light",
        # ADR-0048 / 0049 / 0052 hair: archived 2026-10-17 (out of the end-user menu, so no saved keys)
    )},
    ("core", "status_hud"),
    # ADR-0070: companion mode and the idle switch (the baseline session), set for the human
    ("core", "idle"),
    ("phantom_fx", "companion"),
    ("phantom_fx", "local_air"),      # ADR-0070 am. 22: Sky & Fog > Local Air
    ("clouds", "weather_exposure"),   # ADR-0070 am. 8: SKY & WEATHER > Clouds Darken the Land
    # ADR-0064 P4-1 (2026-10-25): probe GI's switch (Developer tools > NOW TESTING), saved by the menu
    ("probe_gi", "enable"),
    ("probe_gi", "light"),
    ("probe_gi", "quality"),
    ("probe_gi", "strength"),
    ("ssgi2", "enable"),
    ("vgi2", "enable"),
    # motorcycle side project: the bike menu saves to [bike] as it changes (src/plugin/mgsvcs_bike.h bike_check / bike_slider)
    *{("bike", k) for k in (
        "lean", "lean_gain", "lean_max", "lean_smooth", "lean_passengers", "legs", "rev_pose", "spin", "grip", "grip_side", "slip_time",
        "turn_lat_g", "turn_low", "brake", "assist", "assist_low", "assist_g", "rev_max", "rev_plugin", "accel", "slide",
        "dev_tests", "engine_sound", "engine_volume", "icon",
        "light_probe", "native_lean", "native_rider", "native_mode", "native_pose_all", "lights_follow", "idroid_bike",   # INI-only recon switch (mgsvcs_bike_lights.h): kept so other sessions' deploys do not reset it
    )},
    ("lighting", "model"),
    ("lighting", "contact_radius"),
    ("ao", "intensity"),
    ("ao", "radius"),
    ("contact_shadows", "samples"),
    ("contact_shadows", "strength"),
    ("sun_shadow", "softness"),
    ("sun_shadow", "max_penumbra"),
    ("sun_shadow", "edge_contrast"),
    ("sun_shadow", "blocker_taps"),
    ("sun_shadow", "filter_taps"),
    ("sun_shadow", "bias"),
    # INI-only, set by the player (2026-10-23): the game's own shadow range (ADR-0056 N1) and the screen-space far shadows
    # (ADR-0061 X1) survive redeploys
    ("sun_shadow", "range_mult"),
    ("rt_world", "rt4"),
    ("rt_world", "rt4_sun_rays"),
    ("rt_world", "rt4_sun_apply"),
    ("rt_world", "rt4_gi"),
    ("rt_world", "rt4_gi_strength"),
    ("rt_world", "rt4_gi_rays"),
    ("rt_world", "rt4_debug"),
    ("rt_world", "rt4_sun_size"),
    ("rt_world", "rt4_pfx_look"),
    ("rt_world", "rt4_lights"),
    ("rt_world", "rt4_smooth_sun"),
    ("phantom_fx", "unlock_fps"),
    ("fps", "camera"),  # ADR-0076 F1 first-person camera (the F0 probe / nudge test keys dropped 2026-10-31)
    ("fps", "focal_mm"),  # ADR-0076 F1.1 first-person focal length (Ctrl+Shift+O / P in game)
    ("fps", "alpha_distance"),  # ADR-0076 F2 near fade (Ctrl+Shift+K / L in game)
    ("fps", "aim_probe"),  # ADR-0076 F2 aim probe TEST key; drop once read
    ("phantom_fx", "draw_distance"),
    ("phantom_fx", "upscale_mode"),
    ("phantom_fx", "upscaler"),
    ("phantom_fx", "dlss_preset"),
    ("phantom_fx", "sharpness"),
    ("phantom_fx", "custom_scale"),
    ("phantom_fx", "mip_bias_offset"),
    ("phantom_fx", "volumetric_fog"),
    ("phantom_fx", "atmosphere_look"),
    ("phantom_fx", "atmosphere_haze"),
    ("autotest", "enable"),
    ("autotest", "variants"),
    ("autotest", "hotkey"),
    ("autotest", "max_runs"),
    ("autotest", "frames"),
    ("autotest", "settle_ms"),
    *{("sun_shadow", k) for k in ("screen_far", "screen_far_samples", "screen_far_start", "screen_far_ramp", "screen_far_strength")},
    ("shafts", "intensity"),
    ("voxel_gi", "rt_ao_strength"),
    ("voxel_gi", "rt_ao_radius"),
    ("voxel_gi", "rt_ao_power"),
    ("voxel_gi", "rt_gi_intensity"),
    ("voxel_gi", "rt_gi_reach"),
    ("voxel_gi", "rt_sun_scale"),
    ("voxel_gi", "lamp_memory"),
    ("voxel_gi", "contact_ao"),
    ("voxel_gi", "ambient_keep"),
    ("exposure", "strength"),
    ("exposure", "adapt_seconds"),
    ("exposure", "max_darken"),
    ("exposure", "night_strength"),
    ("exposure", "night_allow"),
    ("exposure", "night_darkness"),
    ("voxel_gi", "rt_gi_ss_share"),
    ("voxel_gi", "multi_bounce"),
    ("voxel_gi", "rt_refl_strength"),
    ("voxel_gi", "rt_refl_max_rough"),
    ("voxel_gi", "rt_refl_cone"),
    ("voxel_gi", "rt_sky_scale"),
    ("voxel_gi", "rt_lamp_scale"),
    ("local_light_shadows", "light_size"),
    ("local_light_shadows", "strength"),
    ("local_light_shadows", "voxel_shadows"),
    ("local_light_shadows", "max_ray"),
    ("local_light_shadows", "thickness"),
    ("local_light_shadows", "light_body"),
    ("local_light_shadows", "bias"),
    ("local_light_shadows", "steps"),
    # ("shafts", "density") not kept: meaning changed 2026-10-08 (now clear-air haze on top of Fox's fog)
    ("shafts", "fog_scale"),
    ("shafts", "night_boost"),
    ("shafts", "anisotropy"),
    ("shafts", "max_distance"),
    ("shafts", "steps"),
    ("shafts", "extinction"),
    ("gi", "intensity"),
    ("gi", "radius"),
    ("gi", "thickness"),
    ("gi", "falloff"),
    ("gi", "backface"),
    ("gi", "steps"),
    ("gi", "rotations"),
    ("gi", "ao_indirect_only"),
    ("gi", "saturation"),
    ("gi", "ao_source"),
    ("gi", "ao_strength"),
    ("gi", "multibounce"),
    ("gi", "ambient_level"),
    ("tonemap", "hue"),
    ("tonemap", "curve"),
    ("tonemap", "gt_max"),
    ("tonemap", "gt_contrast"),
    ("tonemap", "gt_linear_start"),
    ("tonemap", "gt_linear_length"),
    ("tonemap", "gt_black"),
    ("tonemap", "gt_pedestal"),
    ("grade", "contrast"),
    ("grade", "saturation"),
    ("water", "waves_3d"),
    ("water", "wave_height"),
    ("water", "ocean_model"),
    ("water", "ocean2_wave_height"),
    ("water", "ocean2_waves_to"),
    ("water", "ocean2_sun"),
    ("water", "ocean2_sky"),
    ("water", "ocean2_reflections"),
    ("water", "ocean2_contact_foam"),
    ("water", "ocean2_debug_view"),
    ("water", "ocean2_wave_size"),
    ("water", "ocean2_tiling_breakup"),
    ("water", "ocean2_sun_from_sky"),
    ("water", "ocean2_sun_glint"),
    ("water", "ocean2_translucency"),
    ("water", "ocean2_translucency_r"),
    ("water", "ocean2_translucency_g"),
    ("water", "ocean2_translucency_b"),
    ("water", "ocean2_weather"),
    ("water", "ocean2_follow_game_wind"),
    ("water", "ocean2_physical_light"),
    ("water", "ocean2_scattering"),
    ("water", "ocean2_body_brightness"),
    ("water", "choppiness"),
    ("water", "wind_speed"),
    ("water", "wind_dir"),
    ("water", "follow_game_wind"),
    ("water", "fetch"),
    ("water", "spread"),
    # ("water", "swell") not kept: meaning changed 2026-10-06 (now real swell height, default 0.3)
    ("water", "fade_end"),
    ("water", "detail"),
    ("water", "intensity"),
    ("water", "ssr"),
    ("water", "refraction"),
    ("water", "clarity"),
    ("water", "depth_scale"),
    ("water", "subsurface"),
    ("water", "specular"),
    ("water", "glitter"),
    ("water", "foam"),
    ("water", "whitecap_threshold"),   # was foam_bias (meaning changed 2026-10-06: not kept)
    ("water", "foam_decay"),
    ("water", "shore_width"),
    # ("water", "river") not kept: default changed to Fox (2026-10-05)
    ("water", "river_flow"),
    ("water", "river_foam"),
    ("water", "river_clarity"),
    ("water", "ripples"),
    ("water", "river_wave_height"),
    ("water", "river_wave_scale"),
    ("water", "river_flow_speed"),
    ("water", "river_tess_px"),
    ("water", "river_interact_height"),
    ("water", "caustics_under"),
    ("water", "caustics_reflect"),
    ("water", "caustics_river_sync"),
    ("water", "caustics_river_waves"),
    ("water", "caustics_reflect_sync"),
    ("water", "caustics_reflect_boost"),
    ("water", "rain_ripples"),
    ("water", "ocean_type"),
    ("water", "body_brightness"),
    ("water", "impact_foam"),
    ("water", "waterline_weathering"),
    ("water", "caustics"),
    ("water", "interaction"),
    # ("water", "simulation") not kept: experimental, forced off by the shipped INI (2026-10-05)
    ("water", "sim_flowmap"),
    ("water", "sim_waves"),
    ("water", "sim_foam"),
    # River v3 (ADR-0037): the menu saves these, and until 2026-10-12 every deploy reset them to the shipped defaults.
    # ("water", "river3_eddies") not kept: default changed to 0 (2026-10-12: may hide the water piling up at rocks).
    # ("water", "river3_debug") not kept: a debug view should not survive a deploy.
    ("water", "river3_enable"),
    ("water", "river3_surface"),
    ("water", "river3_flow_follow"),
    ("water", "river3_slope"),
    ("water", "river3_ripples"),
    ("water", "river3_fine_ripples"),
    ("water", "river3_fine_source"),
    ("water", "river3_standing_waves"),
    ("water", "river3_soft_shadow"),
    ("water", "river3_model_rivers"),
    ("water", "river3_soft_plants"),
    ("water", "river3_plant_foam"),
    ("water", "river3_bullet_hits"),
    ("water", "river3_rain_ripples"),
    ("water", "river3_region_look"),
    ("water", "river3_region_afghanistan"),
    ("water", "river3_region_africa"),
    ("water", "river3_reflect_chain"),
    ("water", "river3_ray_reflections"),
    ("water", "river3_real_sky"),
    ("water", "river3_reflect_occlusion"),
    ("water", "river3_splash_drops"),
    ("water", "river3_swirl"),
    ("water", "river3_foam_rafts"),
    ("water", "river3_foam_life"),
    ("water", "river3_foam_size"),
    ("water", "river3_mud"),
    ("water", "river3_mud_settle"),
    ("water", "river3_swirl_dip"),
    ("water", "river3_swirl_friction"),
    ("water", "river3_wet"),
    ("water", "river3_look"),
    ("water", "underwater_photo"),
    ("water", "rt_reflections"),
    ("water", "river3_flow_jump"),
    ("water", "river3_look_roughness"),
    ("water", "river3_look_ripple_reflect"),
    ("water", "river3_look_fox_waves"),
    ("water", "river3_v_wakes"),
    ("water", "river3_v_wake_speed"),
    ("water", "river3_flow_stretch"),
    ("water", "river3_flow_phase"),
    ("water", "river3_wave_source"),
    ("water", "river3_wave_damp"),
    ("water", "river3_foam"),
    ("water", "river3_foam_decay"),
    ("water", "river3_foam_source"),
    ("water", "river3_foam_shore"),
    ("water", "river3_streaks"),
    ("water", "river3_whitewater"),
    ("water", "river3_reflections"),
    ("water", "river3_reflect_sky"),
    ("water", "river3_spray"),
    ("water", "river3_hide_fox_spray"),
    ("water", "river3_spray_fox_look"),
    ("water", "river3_iterations"),
    ("water", "river3_flow_smooth"),
    ("water", "river3_flow_speed"),
    ("water", "river3_flow_layer"),
    ("water", "river3_scroll"),
    ("water", "river3_wake"),
    ("water", "river3_bank_taper"),
    ("water", "river3_speed_cap"),
    ("water", "river3_min_depth"),
    ("water", "river3_obstacle_min"),
    ("water", "river3_obstacle_top"),
    ("water", "river3_bernoulli"),
    ("water", "river3_chop"),
    ("water", "river3_displacement"),
    ("water", "sky_reflection"),
    ("water", "preset"),
    ("ground", "relief"),   # ADR-0054: the WORLD menu's Ground detail switch
    ("ground", "relief_tech"),   # ADR-0054 amendment 2: its Technique (kept while Ground detail is off)
    ("wall_relief", "visual"),   # ADR-0062 W5: the WORLD menu's 3D Walls (WIP) switch
    ("wall_relief", "strength"),   # ... and its Intensity
    ("wall_relief", "rock_visual"),   # ADR-0062 am. 5: the WORLD menu's 3D Rocks (WIP) switch
    ("wall_relief", "rock_strength"),   # ... and its Intensity
}


def _ini_key(line: str) -> str | None:
    if "=" not in line or line.lstrip().startswith(";"):
        return None
    return line.split("=", 1)[0].strip().lower()


def merge_menu_values(new_text: str, old_text: str) -> tuple[str, list[str]]:
    """Return new_text with MENU_SAVED_KEYS values taken from old_text, plus what was kept."""
    saved: dict[tuple[str, str], str] = {}
    section = ""
    for line in old_text.splitlines():
        t = line.strip()
        if t.startswith("["):
            section = t.strip("[]").lower()
            continue
        key = _ini_key(line)
        if key is not None and (section, key) in MENU_SAVED_KEYS:
            saved[(section, key)] = line.split("=", 1)[1].split(";", 1)[0].strip()
    out = []
    kept = []
    section = ""
    for line in new_text.splitlines(keepends=True):
        t = line.strip()
        if t.startswith("["):
            section = t.strip("[]").lower()
        else:
            key = _ini_key(line)
            if key is not None and (section, key) in saved:
                ending = line[len(line.rstrip("\r\n")):]
                value = saved[(section, key)]
                if line.split("=", 1)[1].split(";", 1)[0].strip() != value:
                    kept.append(f"[{section}] {key} = {value}")
                line = f"{key} = {value}{ending}"
        out.append(line)
    return "".join(out), kept


def execute_deploy(
    payload: Path,
    game_dir: Path,
    plan: dict[str, Any],
    dry_run: bool,
) -> None:
    bdir = backup_dir(game_dir)
    files_backup = bdir / "files"
    for action in plan["actions"]:
        rel = Path(action["rel"])
        src = payload / rel
        dest = game_dir / rel
        op = action["op"]
        if op == "replace":
            backup_dest = files_backup / rel
            copy_with_parents(dest, backup_dest, dry_run)
            copy_with_parents(src, dest, dry_run)
            print(f"replace {rel.as_posix()} (original backed up)")
        elif op == "overwrite_ours" and rel.as_posix() == "mgsvcs.ini" and dest.exists():
            merged, kept = merge_menu_values(src.read_text(encoding="utf-8"), dest.read_text(encoding="utf-8"))
            if dry_run:
                print(f"[dry-run] merge {src} -> {dest} keeping {kept}")
            else:
                dest.write_bytes(merged.encode("utf-8"))
            print(f"{op} {rel.as_posix()} (kept menu-saved values: {', '.join(kept) or 'none differ'})")
        elif op in {"add", "overwrite_ours", "overwrite_replaced"}:
            copy_with_parents(src, dest, dry_run)
            print(f"{op} {rel.as_posix()}")
        else:
            raise DeployError(f"Unknown op {op}")
    write_manifest(game_dir, plan["manifest"], dry_run)
    print("Deploy finished." if not dry_run else "[dry-run] deploy not applied.")


def execute_rollback(game_dir: Path, dry_run: bool) -> None:
    require_game_exe(game_dir)
    manifest = read_manifest(game_dir)
    if manifest is None:
        raise DeployError(
            f"No manifest at {manifest_path(game_dir)}. Nothing to roll back."
        )

    bdir = backup_dir(game_dir)
    files_backup = bdir / "files"

    for rel_s in manifest.get("added") or []:
        dest = game_dir / rel_s
        if dry_run:
            print(f"[dry-run] delete added {dest}")
        elif dest.is_file():
            dest.unlink()
            print(f"deleted added {rel_s}")
            _remove_empty_parents(dest.parent, game_dir)
        else:
            print(f"already gone: {rel_s}")

    for entry in manifest.get("replaced") or []:
        rel_s = entry["rel"]
        dest = game_dir / rel_s
        backup = game_dir / entry["backup"]
        if not backup.is_file() and not dry_run:
            raise DeployError(
                f"Backup missing for {rel_s} (expected {backup}). "
                "Stop and use Steam 'Verify integrity of game files'."
            )
        copy_with_parents(backup, dest, dry_run)
        print(f"restored {rel_s}")

    if dry_run:
        print(f"[dry-run] would remove backup tree {bdir}")
        print("[dry-run] rollback not applied.")
        return

    if bdir.is_dir():
        shutil.rmtree(bdir)
    print("Rollback finished. Backup folder removed.")


def _remove_empty_parents(start: Path, stop: Path) -> None:
    current = start.resolve()
    stop = stop.resolve()
    while current != stop:
        try:
            current.rmdir()
        except OSError:
            break
        current = current.parent


def print_status(game_dir: Path | None, root: Path) -> None:
    print(f"repo: {root}")
    print(f"dist: {dist_dir(root)}")
    cfg = config_path(root)
    print(f"config: {cfg} ({'present' if cfg.is_file() else 'missing'})")
    if game_dir is None:
        try:
            game_dir = resolve_game_dir(None, root)
        except DeployError as exc:
            print(f"game_dir: not set ({exc})")
            return
    print(f"game_dir: {game_dir}")
    exe = game_dir / EXE_NAME
    print(f"{EXE_NAME}: {'found' if exe.is_file() else 'NOT FOUND'}")
    man = manifest_path(game_dir)
    print(f"manifest: {man} ({'present' if man.is_file() else 'none'})")
    payload_files = []
    payload = dist_dir(root)
    if payload.is_dir():
        payload_files = [
            payload_relative(payload, p).as_posix() for p in iter_payload_files(payload)
        ]
    print(f"payload files: {payload_files or '(empty)'}")


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Deploy MGSV-CS payload into the game folder (with backup/rollback)."
    )
    p.add_argument(
        "--game-dir",
        help=f"Folder that contains {EXE_NAME}. Overrides config.local.json.",
    )
    p.add_argument(
        "--dry-run",
        action="store_true",
        help="Print actions without writing anything.",
    )
    p.add_argument(
        "--rollback",
        action="store_true",
        help="Restore backed-up files and delete files we added.",
    )
    p.add_argument(
        "--prepare-test",
        action="store_true",
        help=f"Write a harmless {TEST_FILE_NAME} into dist/ (Phase 0 safety test).",
    )
    p.add_argument(
        "--init-config",
        action="store_true",
        help="Write config.local.json from --game-dir.",
    )
    p.add_argument(
        "--status",
        action="store_true",
        help="Print config / exe / payload status.",
    )
    p.add_argument("--repo-root", default=None, help=argparse.SUPPRESS)
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    root = Path(args.repo_root).resolve() if args.repo_root else repo_root()
    payload = dist_dir(root)

    try:
        if args.status:
            game_dir = None
            try:
                game_dir = resolve_game_dir(args.game_dir, root)
            except DeployError:
                game_dir = Path(args.game_dir).expanduser().resolve() if args.game_dir else None
            print_status(game_dir, root)
            return 0

        if args.init_config:
            if not args.game_dir:
                raise DeployError("--init-config requires --game-dir")
            init_config(resolve_game_dir(args.game_dir, root), root, args.dry_run)
            if not args.prepare_test and not args.rollback:
                return 0

        if args.prepare_test:
            prepare_test(payload, args.dry_run)
            if not args.rollback:
                return 0

        game_dir = resolve_game_dir(args.game_dir, root)

        if args.rollback:
            execute_rollback(game_dir, args.dry_run)
            return 0

        plan = plan_deploy(payload, game_dir)
        for action in plan["actions"]:
            print(f"{action['op']:20} {action['rel']}")
        execute_deploy(payload, game_dir, plan, args.dry_run)
        return 0
    except DeployError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
