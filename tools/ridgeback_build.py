"""Ridgeback side project - packs (analysis/ridgeback_recon.md). New pack paths only: nothing stock is replaced.

  B1 (2026-10-14, default): the Ridgeback as a second D-Dog. A copy of D-Dog's bare-dog pack (buddy_dog2_00) at
     /Assets/tpp/pack/buddy/dog/buddy_rdg2_00.fpk/.fpkd with the Ground Zeroes dog model (converted to FMDL 2.04 by
     tools/fmdl_gz2tpp.py; same skeleton and rig as D-Dog, so D-Dog's animations, attach points and AI fit), plus the
     GZ dog textures as loose files. The plugin (src/plugin/mgsvcs_dog.h) points the game's D-Dog pack table at this
     pack when the menu says RIDGEBACK. Ears have no physics yet: D-Dog's "hair" sim drives fur bones the GZ model
     does not have, so that entry is left out.
  B2 (2026-10-16, archived, --ear-physics): B1 + ear physics (tools/ridgeback_ears.py); in game the ears flopped.
  B3 (2026-10-17): the ears as modelled, rigid with the head (ear vertices rebound to SKL_006_HEAD); in game they stood
     out sideways like wings (the GZ rest pose; GZ's cutscene folded them).
  B4 (2026-10-18, default): B3 + the ears hung down beside the head first (tools/ridgeback_ears_pose.py), like the
     drop ears in Nexus mod 472's screenshots.
  T0 (2026-10-14, archived, --t0): the stock Mother Base puppy in its own pack (route A test, never run in game;
     the human chose a second D-Dog instead).

Inputs (local, gitignored): game_dumps/dog (D-Dog + puppy packs unpacked with GzsTool, read-only from the game's
.dat), game_dumps/ridgeback/gz (GZ dog model + textures from the human's Ground Zeroes install).
Output: game_dumps/ridgeback_build/<TAG>/ (pack + xml) and <TAG>_mod/ for MakeBite.

Usage: python tools/ridgeback_build.py [--t0]
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from fmdl_gz2tpp import convert, gzs_hashes  # noqa: E402
from fmdl_tool import Fmdl, apply_edits, render  # noqa: E402
from fox2_edit import Fox2  # noqa: E402
from ridgeback_ears import build as build_ear_sim  # noqa: E402
from ridgeback_ears_pose import hang_ears  # noqa: E402

GZS = os.path.join(ROOT, "game_dumps", "tools", "GzsTool", "GzsTool.exe")
DUMPS = os.path.join(ROOT, "game_dumps")
BUILD = os.path.join(DUMPS, "ridgeback_build")

# B1 -------------------------------------------------------------------------------------------------------------
DDOG = os.path.join(DUMPS, "dog", "Assets", "tpp", "pack", "buddy", "dog")
GZDOG = os.path.join(DUMPS, "ridgeback", "gz", "Assets", "tpp", "chara", "dog")
B1_DIR = "Assets/tpp/pack/buddy/dog"
B1_NAME = "buddy_rdg2_00"   # hash 0x522ab1d69b7945d6 (HashFileNameWithExtension), the value mgsvcs_dog.h writes
DOG_SCENES = "Assets/tpp/chara/dog/Scenes"
DDG_SCENES = "Assets/tpp/chara/ddg/Scenes"
DDG_PARTS = "/Assets/tpp/parts/chara/ddg/ddg0_main0_def_v00.parts"
RDG_PARTS = "/Assets/tpp/parts/chara/dog/dog0_main0_def_v00.parts"
DDG_FOX2 = "/Assets/tpp/level_asset/chara/buddy/dog/buddy_dog2_00.fox2"
RDG_FOX2 = "/Assets/tpp/level_asset/chara/buddy/dog/buddy_rdg2_00.fox2"
MODEL = "/Assets/tpp/chara/dog/Scenes/dog0_main0_def.fmdl"
CNP = "/Assets/tpp/chara/dog/Scenes/dog0_main0_def.fcnp"     # D-Dog's attach points: same bone names
FRDV = "/Assets/tpp/chara/dog/Scenes/dog0_main0_def.frdv"    # byte-identical to D-Dog's
EAR_SIM = "/Assets/tpp/chara/dog/Fox_files/dog0_main0_def_s00.sim"
EARS = "--ear-physics" in sys.argv   # B2 ear physics (archived: the ears flopped, human 2026-10-17)
# B3 (default): the ears as modelled. In the GZ model the ear vertices hang on SKL_610/611/620/621 (+ SKL_630_BREATH
# under the throat), bones only GZ's cutscene animated; D-Dog's animations never move them. Rebound to the bones they
# hang from (head / throat), the ears keep their modelled shape and turn rigidly with the head.
RIGID_EARS = {"64": 6, "65": 6, "66": 6, "67": 6, "68": 5}   # bone index -> SKL_006_HEAD / SKL_005_THROAT

# T0 (archived) -----------------------------------------------------------------------------------------------------
QUEST = os.path.join(DUMPS, "dog", "Assets", "tpp", "pack", "mission2", "quest", "mtbs", "Command")
T0_DIR = "Assets/tpp/pack/mgsvcs/ridgeback"
T0_NAME = "rdg_t0"
T0_FOX2 = "/Assets/tpp/level/mgsvcs/ridgeback/rdg_t0.fox2"
QUEST_FOX2 = "Assets/tpp/level/mission2/quest/mtbs/Command/quest_child_dog.fox2"
QUEST_LUA = "Assets/tpp/level/mission2/quest/mtbs/Command/quest_child_dog.lua"


def run(cmd: list[str]) -> str:
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f"failed: {cmd}\n{r.stdout}\n{r.stderr}")
    return r.stdout


def drop_entity(f: Fox2, class_name: str, part_name: str | None = None) -> None:
    """Remove one entity and its entry in the DataSet's dataList (StringMap of {u64 key hash, u64 address})."""
    victim = f.find(class_name) if part_name is None else f.find_by(class_name, "partName", part_name)
    addr = struct.unpack_from("<I", victim.head, 0x0A)[0]
    p = f.prop(f.find("DataSet"), "dataList")
    elems = [p.values[i * 16:(i + 1) * 16] for i in range(p.count)]
    keep = [e for e in elems if struct.unpack_from("<Q", e, 8)[0] != addr]
    if len(keep) != len(elems) - 1:
        raise SystemExit(f"{class_name}: not exactly one dataList entry at address {addr}")
    p.count, p.values = len(keep), b"".join(keep)   # fox2_edit.set_array refuses StringMaps; pairs pack the same
    f.entities.remove(victim)


def set_path(f: Fox2, entity, prop: str, path: str) -> None:
    """FilePtr = 16 bytes {u64 HashFileNameLegacy(path), 0}; the path string goes into the string table."""
    h = gzs_hashes([path], with_ext=False)[0]
    f.add_string(path, h)
    p = f.prop(entity, prop)
    if p.count != 1 or p.elem_size() != 16:
        raise SystemExit(f"{prop}: unexpected layout")
    p.values = struct.pack("<QQ", h, 0)


def write_xml(path: str, name: str, kind: str, entries: list[str]) -> None:
    lines = ['<?xml version="1.0"?>',
             '<ArchiveFile xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" '
             'xmlns:xsd="http://www.w3.org/2001/XMLSchema" xsi:type="FpkFile" '
             f'Name="{name}" FpkType="{kind}">', "  <Entries>"]
    lines += [f'    <Entry FilePath="{e}" />' for e in entries]
    lines += ["  </Entries>", "  <References />", "</ArchiveFile>"]
    open(path, "w", encoding="utf-8").write("\n".join(lines) + "\n")


def files_under(d: str) -> list[str]:
    out = []
    for base, _, fs in os.walk(d):
        for f in fs:
            out.append("/" + os.path.relpath(os.path.join(base, f), d).replace(os.sep, "/"))
    return sorted(out)


def prune_empty(d: str, stop: str) -> None:
    while d != stop and os.path.isdir(d) and not os.listdir(d):
        os.rmdir(d)
        d = os.path.dirname(d)


def repack(pack: str, name: str, fpk: str, fpkd: str, out: str) -> None:
    """GzsTool repack from our xml, then unpack into a scratch dir and compare every file."""
    for x, d, kind in ((name + ".fpk", fpk, "Fpk"), (name + ".fpkd", fpkd, "Fpkd")):
        write_xml(os.path.join(pack, x + ".xml"), x, kind, files_under(d))
        run([GZS, os.path.join(pack, x + ".xml")])
    chk = os.path.join(out, "_check")
    os.makedirs(chk)
    bad = 0
    for x, d in ((name + ".fpk", fpk), (name + ".fpkd", fpkd)):
        shutil.copy(os.path.join(pack, x), chk)
        run([GZS, os.path.join(chk, x)])
        for rel in files_under(d):
            got = os.path.join(chk, x.replace(".", "_"), rel.lstrip("/"))
            if not os.path.exists(got) or open(os.path.join(d, rel.lstrip("/")), "rb").read() != open(got, "rb").read():
                print("MISMATCH", rel)
                bad += 1
    shutil.rmtree(chk)
    if bad:
        raise SystemExit("repack check failed")
    print("repack check: all files round-trip")


def build_pftxs(pack: str, name: str, out: str) -> None:
    """Texture pack = the stock buddy_dog2_00.pftxs entries (D-Dog's effects use some of them) + the GZ dog's textures,
    each as {.ftex, .1.ftexs} like the stock entries; the bigger mips ship as loose files (MakeBite folder)."""
    import re
    stock_xml = open(os.path.join(DDOG, "buddy_dog2_00.pftxs.xml"), encoding="utf-8").read()
    groups = re.findall(r"<Entry>\s*<Entries xmlns=\"Pftxs\">(.*?)</Entries>\s*</Entry>", stock_xml, re.S)
    entries = [re.findall(r'FilePath="([^"]+)"', g) for g in groups]
    d = os.path.join(pack, name + "_pftxs")
    shutil.copytree(os.path.join(DDOG, "buddy_dog2_00_pftxs"), d)
    pics = os.path.join(GZDOG, "Pictures")
    dst = os.path.join(d, "Assets/tpp/chara/dog/Pictures")
    os.makedirs(dst)
    for f in sorted(os.listdir(pics)):
        if f.endswith(".ftex"):
            stem = f[:-5]
            group = ["/Assets/tpp/chara/dog/Pictures/" + f]
            shutil.copy(os.path.join(pics, f), dst)
            if os.path.exists(os.path.join(pics, stem + ".1.ftexs")):
                shutil.copy(os.path.join(pics, stem + ".1.ftexs"), dst)
                group.append("/Assets/tpp/chara/dog/Pictures/" + stem + ".1.ftexs")
            entries.append(group)
    lines = ['<?xml version="1.0"?>',
             '<ArchiveFile xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" '
             'xmlns:xsd="http://www.w3.org/2001/XMLSchema" xsi:type="PftxsFile" '
             f'Name="{name}.pftxs">', "  <Entries>"]
    for g in entries:
        lines += ["    <Entry>", '      <Entries xmlns="Pftxs">']
        lines += [f'        <EntryData FilePath="{e}" />' for e in g]
        lines += ["      </Entries>", "    </Entry>"]
    lines += ["  </Entries>", "</ArchiveFile>"]
    open(os.path.join(pack, name + ".pftxs.xml"), "w", encoding="utf-8").write("\n".join(lines) + "\n")
    run([GZS, os.path.join(pack, name + ".pftxs.xml")])
    chk = os.path.join(out, "_check_pftxs")
    os.makedirs(chk)
    shutil.copy(os.path.join(pack, name + ".pftxs"), chk)
    run([GZS, os.path.join(chk, name + ".pftxs")])
    bad = [g for grp in entries for g in grp
           if open(os.path.join(d, g.lstrip("/")), "rb").read()
           != open(os.path.join(chk, name + "_pftxs", g.lstrip("/")), "rb").read()]
    shutil.rmtree(chk)
    if bad:
        raise SystemExit(f"pftxs check failed: {bad[:5]}")
    print(f"pftxs: {len(entries)} textures ({len(entries) - len(groups)} GZ dog), all round-trip")


def build_b1() -> None:
    tag = "B2" if EARS else "B4"
    out = os.path.join(BUILD, tag)
    if os.path.isdir(out):
        shutil.rmtree(out)
    pack = os.path.join(out, B1_DIR)
    fpk, fpkd = os.path.join(pack, B1_NAME + "_fpk"), os.path.join(pack, B1_NAME + "_fpkd")
    shutil.copytree(os.path.join(DDOG, "buddy_dog2_00_fpk"), fpk)
    shutil.copytree(os.path.join(DDOG, "buddy_dog2_00_fpkd"), fpkd)

    # 1. model files: GZ model (2.03 -> 2.04), GZ frdv (= D-Dog's), D-Dog's attach points under the dog's name
    os.makedirs(os.path.join(fpk, DOG_SCENES))
    gz_model = os.path.join(GZDOG, "Scenes", "dog0_main0_def.fmdl")
    open(os.path.join(fpk, MODEL.lstrip("/")), "wb").write(convert(open(gz_model, "rb").read()))
    if not EARS:
        m = Fmdl(os.path.join(fpk, MODEL.lstrip("/")))
        print("ears hung down:", hang_ears(m), "vertices (tools/ridgeback_ears_pose.py)")
        apply_edits(m, {"rebind": RIGID_EARS}, lambda name: 0)
        m.save(os.path.join(fpk, MODEL.lstrip("/")))
    shutil.copy(os.path.join(GZDOG, "Scenes", "dog0_main0_def.frdv"), os.path.join(fpk, FRDV.lstrip("/")))
    shutil.move(os.path.join(fpk, DDG_SCENES, "ddg0_main0_def.fcnp"), os.path.join(fpk, CNP.lstrip("/")))
    for f in ("ddg0_main0_def.fmdl", "ddg0_main0_def.frdv"):
        os.remove(os.path.join(fpk, DDG_SCENES, f))
    prune_empty(os.path.join(fpk, DDG_SCENES), fpk)
    if open(os.path.join(fpk, FRDV.lstrip("/")), "rb").read() != open(
            os.path.join(DDOG, "buddy_dog2_00_fpk", DDG_SCENES, "ddg0_main0_def.frdv"), "rb").read():
        raise SystemExit("GZ frdv differs from D-Dog's; check before using D-Dog's rig")

    # 2. parts: our model paths; the "hair" sim slot gets our ear physics (tools/ridgeback_ears.py: D-Dog's fur sim
    #    cut down to the head + its four head pieces, relinked as two-link ears on the GZ ear bones)
    src = os.path.join(fpkd, DDG_PARTS.lstrip("/"))
    pf = Fox2(src)
    md = pf.find("ModelDescription")
    set_path(pf, md, "modelFile", MODEL)
    set_path(pf, md, "connectPointFile", CNP)
    set_path(pf, md, "helpBoneFile", FRDV)
    ddg_sim = os.path.join(fpkd, "Assets/tpp/chara/ddg/Fox_files/ddg0_main0_def_s00.sim")
    if EARS:
        set_path(pf, pf.find_by("SimDescription", "partName", "hair"), "simFile", EAR_SIM)
        os.makedirs(os.path.join(fpkd, os.path.dirname(EAR_SIM.lstrip("/"))))
        build_ear_sim(ddg_sim, os.path.join(GZDOG, "Scenes", "dog0_main0_def.fmdl"),
                      os.path.join(fpkd, EAR_SIM.lstrip("/")))
    else:
        drop_entity(pf, "SimDescription", "hair")
    dst = os.path.join(fpkd, RDG_PARTS.lstrip("/"))
    os.makedirs(os.path.dirname(dst))
    pf.save(dst)
    os.remove(src)
    os.remove(ddg_sim)
    prune_empty(os.path.dirname(src), fpkd)
    prune_empty(os.path.join(fpkd, "Assets/tpp/chara/ddg/Fox_files"), fpkd)

    # 3. buddy dataset: same game object, our parts
    src = os.path.join(fpkd, DDG_FOX2.lstrip("/"))
    bf = Fox2(src)
    set_path(bf, bf.find("TppBuddyDog2Parameter"), "partsFile", RDG_PARTS)
    bf.save(os.path.join(fpkd, RDG_FOX2.lstrip("/")))
    os.remove(src)
    for p in (RDG_PARTS, RDG_FOX2):
        f = Fox2(os.path.join(fpkd, p.lstrip("/")))
        assert f.pack() == open(os.path.join(fpkd, p.lstrip("/")), "rb").read(), p
    print("parts:", RDG_PARTS, "entities", len(Fox2(dst).entities), "(ear sim)" if EARS else "(no sim)")

    # 4. check the model against what the parts promise
    m = Fmdl(os.path.join(fpk, MODEL.lstrip("/")))
    print("model: FMDL %.2f, %d bones, %d meshes" % (m.version, len(m.bones()), len(m.meshes())))
    render(m, os.path.join(out, f"{tag}_side.png"), "side", show_bones=False)
    repack(pack, B1_NAME, fpk, fpkd, out)
    build_pftxs(pack, B1_NAME, out)

    # 5. MakeBite folder: the pack + the GZ textures as loose files
    mod = os.path.join(BUILD, tag + "_mod")
    if os.path.isdir(mod):
        shutil.rmtree(mod)
    os.makedirs(os.path.join(mod, B1_DIR))
    for x in (B1_NAME + ".fpk", B1_NAME + ".fpkd", B1_NAME + ".pftxs"):
        shutil.copy(os.path.join(pack, x), os.path.join(mod, B1_DIR, x))
        print(B1_DIR + "/" + x, os.path.getsize(os.path.join(pack, x)), "bytes")
    shutil.copytree(os.path.join(GZDOG, "Pictures"), os.path.join(mod, "Assets/tpp/chara/dog/Pictures"))
    print("textures:", len(os.listdir(os.path.join(mod, "Assets/tpp/chara/dog/Pictures"))), "files")
    open(os.path.join(mod, "readme.txt"), "w").write(
        f"Ridgeback {tag} (local test build, not for distribution - contains game assets from MGSV GZ and TPP).\n"
        "Adds new files only (nothing replaced): the Ground Zeroes guard dog as a second D-Dog. Chosen in the MGS V\n"
        "Enhanced menu (Insert > GAMEPLAY > Buddy dog). Without that choice this pack is never loaded.\n")
    print("MakeBite folder:", os.path.relpath(mod, ROOT))


def build_t0() -> None:
    tag = "T0"
    out = os.path.join(BUILD, tag)
    if os.path.isdir(out):
        shutil.rmtree(out)
    pack = os.path.join(out, T0_DIR)
    fpk, fpkd = os.path.join(pack, T0_NAME + "_fpk"), os.path.join(pack, T0_NAME + "_fpkd")
    shutil.copytree(os.path.join(QUEST, "quest_child_dog_fpk"), fpk)
    shutil.copytree(os.path.join(QUEST, "quest_child_dog_fpkd"), fpkd)
    shutil.copy(os.path.join(QUEST, "quest_child_dog.pftxs"), os.path.join(pack, T0_NAME + ".pftxs"))
    src = os.path.join(fpkd, QUEST_FOX2)
    f = Fox2(src)
    drop_entity(f, "ScriptBlockScript")
    dst = os.path.join(fpkd, T0_FOX2.lstrip("/"))
    os.makedirs(os.path.dirname(dst))
    f.save(dst)
    os.remove(src)
    os.remove(os.path.join(fpkd, QUEST_LUA))
    prune_empty(os.path.dirname(src), fpkd)
    repack(pack, T0_NAME, fpk, fpkd, out)
    mod = os.path.join(BUILD, tag + "_mod")
    if os.path.isdir(mod):
        shutil.rmtree(mod)
    os.makedirs(os.path.join(mod, T0_DIR))
    for x in (T0_NAME + ".fpk", T0_NAME + ".fpkd", T0_NAME + ".pftxs"):
        shutil.copy(os.path.join(pack, x), os.path.join(mod, T0_DIR, x))
    print("MakeBite folder:", os.path.relpath(mod, ROOT))


if __name__ == "__main__":
    build_t0() if "--t0" in sys.argv else build_b1()
