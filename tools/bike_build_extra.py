"""Motorcycle side project, spawn step S3: the bike as an EXTRA vehicle pack (nothing of the game replaced).

Takes the T9 test build (tools/bike_build_test.py: the bike on the 4WD carrier, written over the 4WD's own paths) and
makes two packs whose bike-specific files live under NEW paths, so the stock 4WD keeps its own files:
  /Assets/tpp/pack/vehicle/mgsvcs_bike_afgh.fpk / .fpkd   body type 1 (western 4WD): Afghanistan loads no western 4WD
  /Assets/tpp/pack/vehicle/mgsvcs_bike_mafr.fpk / .fpkd   body type 2 (Soviet 4WD): Africa loads no Soviet vehicle
(analysis/motorcycle_recon.md "Extra vehicle: spawn recon": each free-roam map uses 2 of its 4 body types).
Both keep proxyVehicleTypeIndex 1 / bodyImplTypeIndex 1 (the western 4WD's riding and physics behaviour, which the
plugin's bike layer is tuned on) and bodyInstanceCount 1. The plugin adds the map's pack to free roam through the game's
Lua and spawns it from the menu (src/plugin/mgsvcs_bikespawn.h).

Renamed (content differs from the stock 4WD): model, windshield, connection points, parts, physics, wheels, body data.
Every other file keeps its stock path (identical content: skeletons, sound, effects, target, bounds).
Fox2 strings / paths are u64 hashes (GzsTool HashFileNameLegacy) into each file's string table; a rename swaps the hash
everywhere it is used (8-byte aligned values of every property, StringMap keys included) and adds the new string.

Inputs (local, gitignored): game_dumps/bike_build/T9 (run tools/bike_build_test.py first).
Output: game_dumps/bike_build/X1/... and X1_mod/ (MakeBite folder: local test build with modified game assets).
Usage: python tools/bike_build_extra.py
"""
from __future__ import annotations

import os
import shutil
import struct
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from bike_build_test import GZS, legacy_hash, run  # noqa: E402
from fox2_edit import Fox2  # noqa: E402

TAG = "X5"   # X1: first verified extra pack (2026-10-16); X2: silent 4WD engine bank; X3: Africa proxy 2 (sound test,
             # never installed); X4: X2 + the cutscene's headlamp flare (tested 2026-10-18: a lens-flare ghost by the rear
             # wheel, lamp still dark - off); X5: from T10 (lamp glow always on, beam on the steering head), no flare
SRC_TAG = "T10"
SRC = os.path.join(ROOT, "game_dumps", "bike_build", SRC_TAG, "Assets", "tpp", "pack", "vehicle")
OUT = os.path.join(ROOT, "game_dumps", "bike_build", TAG)
MOD = os.path.join(ROOT, "game_dumps", "bike_build", TAG + "_mod")
PACK_DIR = "Assets/tpp/pack/vehicle"
# (map, vehicleTypeIndex, proxyVehicleTypeIndex). X2 in Africa still played the 4WD engine although the bike's pack loads
# no bank: Africa's own 4WDs load vehicle_100_plv_media, and the engine sound is probably chosen by the proxy type (1 =
# western 4WD). X3 test: Africa's bike gets proxy 2 (Soviet 4WD, whose bank Africa never loads); Afghanistan unchanged.
VARIANTS_X3 = (("afgh", 1, 1), ("mafr", 2, 2))   # kept: the on-hold Africa sound test
VARIANTS = (("afgh", 1, 1), ("mafr", 2, 1))      # X2 / X4 (installed X2)

# X4 headlamp (human 2026-10-18: "at night ... the lamp model doesn't transmit light, it's dark, even though in the
# cutscene it shows"): the 4WD's two headlights both sit on the bike's one lamp (bike_build_test CNP_WORLD), each
# playing the beam fx_tpp_lgthedamb01. HeadLightL keeps the beam; HeadLightR plays the cutscene's own bike headlight
# effect instead (p61_000030 "The Truth" / s10280_d11: fx_tpp_lgthedbik01 = a lens flare on the lamp, no light of its
# own; its two textures are resident, not in the demo pack). Loaded from our fpkd by file pointer, like the 4WD's
# LightProbe effect.
HEAD_FLARE = False   # X4 only: lens-flare ghosts along the screen axis (fine head-on in the cutscene, wrong in play)
HEAD_FLARE_PART = "HeadLightR"
HEAD_FLARE_VFX = "/Assets/tpp/effect/vfx_data/light/fx_tpp_lgthedbik01_m1MG.vfx"
HEAD_FLARE_SRC = os.path.join(ROOT, "game_dumps", "bike_cutscene", "Assets", "tpp", "pack", "mission2", "story", "s10280",
                              "s10280_d11_fpkd", *HEAD_FLARE_VFX.strip("/").split("/"))

RENAME = {
    "/Assets/tpp/mecha/plv/Scenes/plv0_main0_def.fmdl": "/Assets/tpp/mecha/mgsvcs_bike/Scenes/mgb0_main0_def.fmdl",
    "/Assets/tpp/mecha/plv/Scenes/plv0_glas0_def.fmdl": "/Assets/tpp/mecha/mgsvcs_bike/Scenes/mgb0_glas0_def.fmdl",
    "/Assets/tpp/mecha/plv/Scenes/plv0_main0_def.fcnp": "/Assets/tpp/mecha/mgsvcs_bike/Scenes/mgb0_main0_def.fcnp",
    "/Assets/tpp/parts/mecha/plv/plv.ph": "/Assets/tpp/parts/mecha/mgsvcs_bike/mgb.ph",
    "/Assets/tpp/parts/mecha/plv/plv.veh": "/Assets/tpp/parts/mecha/mgsvcs_bike/mgb.veh",
    "/Assets/tpp/parts/mecha/plv/plv0_main0_def.parts": "/Assets/tpp/parts/mecha/mgsvcs_bike/mgb0_main0_def.parts",
}
BODY_SRC = "/Assets/tpp/level_asset/vehicle/veh_rl_west_lv.fox2"
# the 4WD's sound package loads the bank vehicle_100_plv_media (its engine); the bike gets a package that loads no bank,
# so the 4WD engine has nothing to play where only our pack would load it (impacts come from plv.phsd, untouched). The
# plugin plays the bike's own engine (src/plugin/mgsvcs_bike_engine.h).
SOUND_SRC = "/Assets/tpp/sound/package/vehicle_plv_media.sdf"
SOUND_SILENT = "/Assets/tpp/sound/package/mgsvcs_bike_silent.sdf"


def body_path(v: str) -> str:
    return "/Assets/tpp/level_asset/vehicle/mgsvcs_bike_%s.fox2" % v


def body_names(v: str) -> dict[str, str]:
    # entity names of the body data file (the sortie 4WD pack uses the stock ones: no clash when both are loaded)
    return {"veh_bd_west_lv|veh_bd_west_lv": "mgsvcs_bike_%s|veh_bd_mgsvcs_bike" % v,
            "veh_bd_west_lv|SoundPackage": "mgsvcs_bike_%s|SoundPackage" % v}


def rename_strings(f: Fox2, pairs: dict[str, str]) -> int:
    """swap each old string's hash for the new one's in every property value; returns the number of swaps"""
    hashes = legacy_hash(*pairs.keys(), *pairs.values())
    swaps = 0
    for old, new in pairs.items():
        ho, hn = hashes[old], hashes[new]
        if ho not in f.names:
            continue
        assert f.names[ho] == old, (old, f.names[ho])   # the file's hash really is HashFileNameLegacy(text)
        f.add_string(new, hn)
        bo, bn = struct.pack("<Q", ho), struct.pack("<Q", hn)
        for e in f.entities:
            for p in e.props:
                v = bytearray(p.values)
                for k in range(0, len(v) - 7, 8):
                    if v[k:k + 8] == bo:
                        v[k:k + 8] = bn
                        swaps += 1
                p.values = bytes(v)
    return swaps


def set_u8(f: Fox2, cls: str, prop: str, value: int) -> None:
    p = f.prop(f.find(cls), prop)
    assert p.type == 1 and p.count == 1, (prop, p.type, p.count)
    p.values = bytes([value]) + p.values[1:]


def head_flare(f: Fox2) -> bool:
    """HEAD_FLARE_PART's effect: from the vfx loader by name -> the file HEAD_FLARE_VFX by pointer (as LightProbe)"""
    try:
        e = f.find_by("EffectDescription", "partName", HEAD_FLARE_PART)
    except KeyError:
        return False   # not the vehicle's parts file
    probe = f.find_by("EffectDescription", "partName", "LightProbe")
    loader_empty = f.prop(probe, "effectFileFromVfxFileLoader").values[:8]   # the empty-string hash
    h = legacy_hash(HEAD_FLARE_VFX)[HEAD_FLARE_VFX]
    f.add_string(HEAD_FLARE_VFX, h)
    pl = f.prop(e, "effectFileFromVfxFileLoader")
    pl.values = loader_empty + pl.values[8:]
    pp = f.prop(e, "effectFileFromFilePtr")
    pp.values = struct.pack("<Q", h) + pp.values[8:]
    return True


def local(base: str, path: str) -> str:
    return os.path.join(base, *path.strip("/").split("/"))


def write_xml(path: str, name: str, kind: str, entries: list[str]) -> None:
    lines = ['<?xml version="1.0"?>',
             '<ArchiveFile xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" '
             'xmlns:xsd="http://www.w3.org/2001/XMLSchema" xsi:type="FpkFile" Name="%s" FpkType="%s">' % (name, kind),
             "  <Entries>"]
    lines += ['    <Entry FilePath="%s" />' % e for e in entries]
    lines += ["  </Entries>", "  <References />", "</ArchiveFile>"]
    open(path, "w", encoding="utf-8", newline="\r\n").write("\n".join(lines) + "\n")


def entries_of(xml: str) -> list[str]:
    import re
    return re.findall(r'<Entry FilePath="([^"]+)"', open(xml, encoding="utf-8").read())


def build(v: str, vtype: int, proxy: int) -> list[str]:
    name = "mgsvcs_bike_" + v
    pack = os.path.join(OUT, *PACK_DIR.split("/"))
    made = []
    for ext, kind in (("fpk", "Fpk"), ("fpkd", "Fpkd")):
        src_dir = os.path.join(SRC, "veh_rl_west_lv_" + ext)
        dst_dir = os.path.join(pack, name + "_" + ext)
        out_entries = []
        for e in entries_of(os.path.join(SRC, "veh_rl_west_lv." + ext + ".xml")):
            if e == BODY_SRC:
                ne = body_path(v)
            elif e == SOUND_SRC:
                ne = SOUND_SILENT
            else:
                ne = RENAME.get(e, e)
            src = local(src_dir, e)
            dst = local(dst_dir, ne)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy(src, dst)
            out_entries.append(ne)
            if e.endswith(".parts"):
                f = Fox2(dst)
                n = rename_strings(f, RENAME)
                flare = HEAD_FLARE and head_flare(f)
                f.save(dst)
                print("  %s: %d path references renamed%s" % (os.path.basename(ne), n,
                      ", %s plays the cutscene headlamp flare" % HEAD_FLARE_PART if flare else ""))
            elif e == SOUND_SRC:
                f = Fox2(dst)
                f.set_array(f.find("SoundDataFileInfo"), "loadBanks", [])
                f.save(dst)
                print("  %s: loads no sound bank (silent 4WD engine)" % os.path.basename(ne))
            elif e == BODY_SRC:
                f = Fox2(dst)
                n = rename_strings(f, {**RENAME, **body_names(v), SOUND_SRC: SOUND_SILENT})
                set_u8(f, "TppVehicle2BodyData", "vehicleTypeIndex", vtype)
                set_u8(f, "TppVehicle2BodyData", "proxyVehicleTypeIndex", proxy)
                f.save(dst)
                print("  %s: %d references renamed, vehicleTypeIndex %d, proxy %d" % (os.path.basename(ne), n, vtype, proxy))
        if ext == "fpkd" and HEAD_FLARE:
            dst = local(dst_dir, HEAD_FLARE_VFX)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy(HEAD_FLARE_SRC, dst)
            out_entries.append(HEAD_FLARE_VFX)
        xml = os.path.join(pack, "%s.%s.xml" % (name, ext))
        write_xml(xml, "%s.%s" % (name, ext), kind, out_entries)
        run([GZS, xml])
        made.append(os.path.join(pack, "%s.%s" % (name, ext)))
        # round trip: unpack the built archive into a scratch dir and compare every file
        check = os.path.join(OUT, "_check")
        if os.path.isdir(check):
            shutil.rmtree(check)
        os.makedirs(check)
        shutil.copy(made[-1], check)
        run([GZS, os.path.join(check, os.path.basename(made[-1]))])
        for e in out_entries:
            a = open(local(dst_dir, e), "rb").read()
            b = open(local(os.path.join(check, "%s_%s" % (name, ext)), e), "rb").read()
            assert a == b, "repack mismatch " + e
        shutil.rmtree(check)
    return made


def verify(v: str, vtype: int, proxy: int) -> None:
    """re-read the built files: no reference to a renamed stock path is left, the body points at our parts"""
    from fox2_dump import strings
    base = os.path.join(OUT, *PACK_DIR.split("/"), "mgsvcs_bike_%s_fpkd" % v)
    for path in (body_path(v), RENAME["/Assets/tpp/parts/mecha/plv/plv0_main0_def.parts"]):
        d = open(local(base, path), "rb").read()
        f = Fox2(local(base, path))
        used = set()
        for e in f.entities:
            for p in e.props:
                for k in range(0, len(p.values) - 7, 8):
                    used.add(struct.unpack_from("<Q", p.values, k)[0])
        names = strings(d)
        stale = [names[h] for h in used if h in names and (names[h] in RENAME or names[h] in body_names(v))]
        assert not stale, (path, stale)
    body = Fox2(local(base, body_path(v)))
    bd = body.find("TppVehicle2BodyData")
    parts = struct.unpack_from("<Q", body.prop(bd, "partsFile").values, 0)[0]
    assert body.names[parts] == RENAME["/Assets/tpp/parts/mecha/plv/plv0_main0_def.parts"], body.names[parts]
    assert body.prop(bd, "vehicleTypeIndex").values[0] == vtype
    assert body.prop(bd, "proxyVehicleTypeIndex").values[0] == proxy
    sp = body.find("SoundPackage")
    snd = struct.unpack_from("<Q", body.prop(sp, "soundDataFile").values, 0)[0]
    assert body.names[snd] == SOUND_SILENT, body.names[snd]
    sdf = Fox2(local(base, SOUND_SILENT))
    assert sdf.prop(sdf.find("SoundDataFileInfo"), "loadBanks").count == 0
    print("  verified: no stale references, partsFile ->", body.names[parts])


def main() -> None:
    if not os.path.isdir(SRC):
        raise SystemExit("run tools/bike_build_test.py first (needs game_dumps/bike_build/%s)" % SRC_TAG)
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    if os.path.isdir(MOD):
        shutil.rmtree(MOD)
    os.makedirs(os.path.join(MOD, *PACK_DIR.split("/")))
    for v, t, px in VARIANTS:
        print("mgsvcs_bike_%s (vehicleTypeIndex %d, proxy %d)" % (v, t, px))
        for p in build(v, t, px):
            shutil.copy(p, os.path.join(MOD, *PACK_DIR.split("/")))
            print("  %s %d bytes" % (os.path.relpath(p, ROOT), os.path.getsize(p)))
        verify(v, t, px)
    open(os.path.join(MOD, "readme.txt"), "w").write(
        "Motorcycle extra vehicle %s (local test build, not for distribution - contains modified game assets).\n"
        "Adds two NEW packs (nothing replaced): mgsvcs_bike_afgh / mgsvcs_bike_mafr. The MGSV CS plugin loads the map's\n"
        "pack in free roam and spawns the bike from its menu. X2: the 4WD engine sound is off (the plugin plays its own).\n"
        "X5: the headlamp glows day and night; the beam turns with the handlebars.\n" % TAG)
    print("MakeBite folder:", os.path.relpath(MOD, ROOT))


if __name__ == "__main__":
    main()
