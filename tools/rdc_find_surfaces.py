"""Surface recon for relief on models (ADR-0054 follow-up, 2026-10-23): which G-buffer draws are buildings, walls and
rocks, which Fox pixel shaders draw them, how much of the frame each shader family owns, and their normal maps.

Per capture: every draw of the main G-buffer pass (three full-size colour targets + depth), grouped by pixel shader
(name from the DXBC, as rdc_find_ground.py). Coverage: the albedo target (RT0) is read before the first G-buffer draw
and after each run of consecutive draws of one family; a pixel belongs to the last opaque run that changed it (blended
families are counted as "touched" on top). Read at half resolution, in memory only.
For the largest model families: their texture slots by the shader's own names, the unique normal maps (saved as PNG at
a mip <= 512 wide, alpha kept: Fox packs normals in A/G), the albedo next to them, and the UV range of a few draws
(post-VS TEXCOORD0: beyond 0..1 = a tiling texture).

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\mb_water-frame10247.rdc
  set MGSVCS_SURF_OUT=<scratch folder>      (PNG + owner map: game data, never the repo)
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_find_surfaces.py

Writes analysis/frames/rdc_surfaces_<capture>.txt (hashes, names, counts, sizes only; no pixels).
"""

from __future__ import annotations

import array
import os
import re
import struct
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "mb_water-frame10247.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_surfaces_%s.txt" % NAME)
SURF = os.environ.get("MGSVCS_SURF_OUT", "")

COMBINE_PS = {0xB94D5406D4AFC98B, 0xD7138B85DE8A18B7, 0xECC2ED5838132F1A}
NAME_RE = re.compile(rb"[A-Za-z0-9_]{3,80}_(?:ps|vs)(?:\.hlsl)?(?![A-Za-z0-9_])")
STEP = 2              # coverage read every STEP-th pixel and row
TOP_FAMILIES = 10     # model families whose textures are saved
MAX_MAPS = 8          # normal maps saved per family
UV_DRAWS = 3          # draws per family whose UV range is read
SAVE_W = 512          # saved mip: the first one at most this wide


def log(line, fh):
    fh.write(line + "\n")
    fh.flush()
    print(line)


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def rid_int(rid):
    try:
        v = int(rid)
    except Exception:
        return None
    return v or None


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


_SHADER_CACHE = {}


def shader(pipe, stage):
    try:
        key = (int(stage), int(pipe.GetShader(stage)))
    except Exception:
        key = None
    if key is not None and key in _SHADER_CACHE:
        return _SHADER_CACHE[key]
    out = (None, "", None)
    try:
        refl = pipe.GetShaderReflection(stage)
    except Exception:
        refl = None
    if refl is not None:
        raw = bytes(getattr(refl, "rawBytes", b"") or b"")
        if raw:
            names = NAME_RE.findall(raw)
            files = [n for n in names if n.endswith(b".hlsl")]
            pick = files or names
            nm = min(pick, key=len).decode("ascii", "replace") if pick else ""
            out = (fnv1a64(raw), nm, refl)
    if key is not None:
        _SHADER_CACHE[key] = out
    return out


def is_normal_slot(name, fmt):
    n = name.lower()
    return "norm" in n or "nrm" in n or n.endswith("_nm") or "bump" in n


def scan(c):
    import renderdoc as rd

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    log("rdc_find_surfaces capture=%s" % RDC, fh)
    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    draw_flag = int(rd.ActionFlags.Drawcall)
    draws = [a for a in acts if int(a.flags) & draw_flag]
    full_w = 0
    for a in draws:
        for o in a.outputs:
            r = rid_int(o)
            if r in textures:
                full_w = max(full_w, textures[r].width)

    # 1. the G-buffer draws (three full-size colour targets + depth), up to the lighting combine
    gb = []          # (eid, family, blend, numIndices, ps refl, slots {name: rid}, vs hash)
    gb_targets = None
    for a in draws:
        outs = [rid_int(o) for o in a.outputs if rid_int(o)]
        if len(outs) != 3 or not all(o in textures and textures[o].width == full_w for o in outs):
            c.SetFrameEvent(a.eventId, False)
            ps_h = shader(c.GetPipelineState(), rd.ShaderStage.Pixel)[0]
            if ps_h in COMBINE_PS:
                break
            continue
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        vs_h, vs_name, _ = shader(pipe, rd.ShaderStage.Vertex)
        ps_h, ps_name, refl = shader(pipe, rd.ShaderStage.Pixel)
        blend = False
        try:
            blend = any(b.enabled for b in pipe.GetColorBlends()[:3])
        except Exception:
            pass
        names = [r.name for r in (refl.readOnlyResources if refl else [])]
        slots = {}
        for u in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
            idx = getattr(getattr(u, "access", None), "index", None)
            res = rid_int(u.descriptor.resource)
            if idx is not None and res and idx < len(names):
                slots[names[idx]] = res
        fam = ps_name or ("ps_%016x" % (ps_h or 0))
        gb.append((a.eventId, fam, blend, getattr(a, "numIndices", 0), slots, vs_name or ("vs_%016x" % (vs_h or 0)), ps_h))
        if gb_targets is None:
            gb_targets = outs
    if not gb:
        log("no G-buffer draws", fh)
        fh.close()
        return
    rt0 = gb_targets[0]
    W, H = textures[rt0].width, textures[rt0].height
    log("G-buffer draws=%d targets=%s size=%dx%d" % (len(gb), gb_targets, W, H), fh)

    # 2. coverage: RT0 before the first G-buffer draw and after each family run
    runs = []
    for i, g in enumerate(gb):
        if runs and runs[-1][0] == g[1] and runs[-1][1] == g[2]:
            runs[-1][3] = i
        else:
            runs.append([g[1], g[2], i, i])
    log("runs=%d" % len(runs), fh)
    sub = rd.Subresource(0, 0, 0)
    first_eid = gb[0][0]
    prev_eids = [a.eventId for a in draws if a.eventId < first_eid]
    c.SetFrameEvent(prev_eids[-1] if prev_eids else first_eid, True)
    prev = bytes(c.GetTextureData(textures[rt0].resourceId, sub))
    row = W * 4
    sw, sh = (W + STEP - 1) // STEP, (H + STEP - 1) // STEP
    owner = array.array("H", [0xFFFF]) * (sw * sh)
    fam_ids = {}
    touched = {}
    for r in runs:
        fam, blend, i0, i1 = r
        fid = fam_ids.setdefault(fam, len(fam_ids))
        c.SetFrameEvent(gb[i1][0], True)
        cur = bytes(c.GetTextureData(textures[rt0].resourceId, sub))
        n = 0
        for y in range(0, H, STEP):
            o = y * row
            if cur[o:o + row] == prev[o:o + row]:
                continue
            base = (y // STEP) * sw
            for x in range(0, W, STEP):
                p = o + x * 4
                if cur[p:p + 4] != prev[p:p + 4]:
                    n += 1
                    if not blend:
                        owner[base + x // STEP] = fid
        touched[(fam, blend)] = touched.get((fam, blend), 0) + n
        prev = cur
    total = sw * sh
    owned = {}
    for v in owner:
        if v != 0xFFFF:
            owned[v] = owned.get(v, 0) + 1
    inv = {v: k for k, v in fam_ids.items()}
    if SURF:
        os.makedirs(SURF, exist_ok=True)
        with open(os.path.join(SURF, "owner_%s.u16" % NAME), "wb") as f:
            f.write(struct.pack("<II", sw, sh))
            owner.tofile(f)
        with open(os.path.join(SURF, "owner_%s.txt" % NAME), "w", encoding="utf-8") as f:
            for k, v in sorted(fam_ids.items(), key=lambda kv: kv[1]):
                f.write("%d %s\n" % (v, k))
        with open(os.path.join(SURF, "rt0_%s.rgba" % NAME), "wb") as f:
            f.write(struct.pack("<II", W, H))
            f.write(prev)

    # 3. families: draws, indices, coverage
    fams = {}
    for g in gb:
        s = fams.setdefault((g[1], g[2]), dict(n=0, idx=0, eids=[], slots={}, vs=set(), maps=set(), alb=set()))
        s["n"] += 1
        s["idx"] += g[3]
        s["eids"].append(g[0])
        s["vs"].add(g[5])
        for k, v in g[4].items():
            s["slots"].setdefault(k, set()).add(v)
            if is_normal_slot(k, None):
                s["maps"].add(v)
            elif "base" in k.lower() or "albedo" in k.lower() or "diffuse" in k.lower() or "color" in k.lower():
                s["alb"].add(v)
    log("", fh)
    log("=== FAMILIES (pixel shader), by the share of the frame they own (opaque) / touch (blended) ===", fh)
    order = sorted(fams.items(), key=lambda kv: -(owned.get(fam_ids.get(kv[0][0], -1), 0) if not kv[0][1] else 0))
    for (fam, blend), s in order:
        own = owned.get(fam_ids.get(fam, -1), 0) if not blend else 0
        tch = touched.get((fam, blend), 0)
        log("%-44s %s draws=%5d idx=%8d owns=%5.1f%% touched=%5.1f%%  VS=%s" % (
            fam[:44], "BLEND" if blend else "opaq ", s["n"], s["idx"], 100.0 * own / total, 100.0 * tch / total,
            ",".join(sorted(s["vs"]))[:80]), fh)
        for k in sorted(s["slots"]):
            ids = sorted(s["slots"][k])
            t = textures.get(ids[0])
            log("      %-34s %3d textures, e.g. %s" % (k[:34], len(ids), (
                "%dx%d mips %d %s" % (t.width, t.height, t.mips, t.format.Name())) if t else "?"), fh)

    # 4. the largest opaque model families: normal maps + albedo saved, UV ranges read
    picked = [kv for kv in order if not kv[0][1] and "terrain" not in kv[0][0].lower()][:TOP_FAMILIES]
    log("", fh)
    log("=== NORMAL MAPS AND UV RANGES of the %d largest opaque model families ===" % len(picked), fh)

    def save(rid, path):
        t = textures[rid]
        mip = 0
        while mip + 1 < t.mips and (t.width >> mip) > SAVE_W:
            mip += 1
        ts = rd.TextureSave()
        ts.resourceId = t.resourceId
        ts.mip = mip
        ts.destType = rd.FileType.PNG
        ts.alpha = rd.AlphaMapping.Preserve
        c.SaveTexture(ts, path)
        return mip

    for fi, ((fam, blend), s) in enumerate(picked):
        log("%s: %d normal maps, %d albedo maps" % (fam, len(s["maps"]), len(s["alb"])), fh)
        if SURF:
            for k, rid in enumerate(sorted(s["maps"])[:MAX_MAPS]):
                t = textures[rid]
                mip = save(rid, os.path.join(SURF, "%s_f%02d_n%d.png" % (NAME, fi, k)))
                log("   n%d res %d %dx%d %s saved mip %d" % (k, rid, t.width, t.height, t.format.Name(), mip), fh)
            # the albedo of the same draws (the first albedo slot of the draw that used each map)
            for k, rid in enumerate(sorted(s["alb"])[:MAX_MAPS]):
                save(rid, os.path.join(SURF, "%s_f%02d_a%d.png" % (NAME, fi, k)))
        # UV range of a few draws: post-VS TEXCOORD0
        for eid in s["eids"][:UV_DRAWS]:
            try:
                c.SetFrameEvent(eid, True)
                pipe = c.GetPipelineState()
                vrefl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
                sig = list(vrefl.outputSignature)
                off = 0
                uv_off = None
                for p in sig:
                    if p.semanticName.upper() == "TEXCOORD" and p.semanticIndex == 0 and uv_off is None:
                        uv_off = off
                    off += 4 * p.compCount
                mesh = c.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
                stride = mesh.vertexByteStride
                cnt = min(max(mesh.numIndices, 1), 4096)
                raw = bytes(c.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, stride * cnt))
                if uv_off is None or stride <= 0:
                    log("   EID %d: no TEXCOORD0 (stride %d)" % (eid, stride), fh)
                    continue
                us, vs_ = [], []
                for k in range(cnt):
                    if (k + 1) * stride > len(raw):
                        break
                    u, v = struct.unpack_from("<2f", raw, k * stride + uv_off)
                    us.append(u)
                    vs_.append(v)
                log("   EID %d: %d verts, stride %d (signature %d), TEXCOORD0 u %.2f..%.2f v %.2f..%.2f" % (
                    eid, len(us), stride, off, min(us), max(us), min(vs_), max(vs_)), fh)
            except Exception as e:
                log("   EID %d: UV read failed %s" % (eid, str(e)[:80]), fh)
    log("DONE_FIND_SURFACES", fh)
    fh.close()


def run_headless():
    import renderdoc as rd
    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        sys.exit(1)
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    if result != rd.ResultCode.Succeeded:
        sys.exit(1)
    scan(controller)
    controller.Shutdown()
    cap.Shutdown()
    rd.ShutdownReplay()


def _ui_entry(controller):
    try:
        scan(controller)
    except Exception:
        with open(OUT, "a", encoding="utf-8") as fh:
            traceback.print_exc(file=fh)


def _trace(msg):
    # start-up trace next to the report (a failed load leaves nothing else behind)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT + ".trace", "a", encoding="utf-8") as f:
        f.write(msg + "\n")


if "pyrenderdoc" in globals():
    _trace("start rdc=%s exists=%s loaded=%s" % (RDC, os.path.exists(RDC), pyrenderdoc.IsCaptureLoaded()))
    try:
        if not pyrenderdoc.IsCaptureLoaded():
            import renderdoc as rd
            pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
        _trace("loaded=%s" % pyrenderdoc.IsCaptureLoaded())
        pyrenderdoc.Replay().BlockInvoke(_ui_entry)
        _trace("scan returned")
    except Exception:
        _trace(traceback.format_exc())
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
else:
    run_headless()
