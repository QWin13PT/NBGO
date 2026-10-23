"""Which draws bind given textures, and how the capture says textures were created (ADR-0062 wall relief recon).

1. Every draw whose pixel shader reads one of the resource ids in MGSVCS_RIDS (comma-separated, e.g. from
   tools/rdc_tex_fingerprints.py): EID, PS / VS name (from the DXBC) and FNV-1a 64 hash (the plugin's shader hash),
   the slot name the texture sits in, and the PS's texture slot names.
2. The capture's creation records (structured file): of the block-compressed textures created with
   ID3D11Device::CreateTexture2D, how many came with initial data, and how the ones in MGSVCS_RIDS were created.

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\4wd_night.rdc
  set MGSVCS_RIDS=111013,111019
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_draws_using.py

Writes analysis/frames/rdc_using_<capture>.txt (ids, names, hashes, counts only; no pixels).
"""

from __future__ import annotations

import os
import re
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "4wd_night.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_using_%s.txt" % NAME)
RIDS = {int(x) for x in os.environ.get("MGSVCS_RIDS", "").split(",") if x.strip()}
NAME_RE = re.compile(rb"[A-Za-z0-9_]{3,80}_(?:ps|vs)(?:\.hlsl)?(?![A-Za-z0-9_])")


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


_CACHE = {}


def shader(pipe, stage):
    key = (int(stage), int(pipe.GetShader(stage)))
    if key in _CACHE:
        return _CACHE[key]
    refl = pipe.GetShaderReflection(stage)
    out = (0, "", None)
    if refl is not None:
        raw = bytes(getattr(refl, "rawBytes", b"") or b"")
        names = NAME_RE.findall(raw)
        files = [n for n in names if n.endswith(b".hlsl")]
        pick = files or names
        out = (fnv1a64(raw) if raw else 0, min(pick, key=len).decode("ascii", "replace") if pick else "", refl)
    _CACHE[key] = out
    return out


def walk(obj, depth=0):
    """(name, value) pairs of a structured object, flattened (RenderDoc SDObject)"""
    yield obj.name, obj
    if depth < 6:
        for i in range(obj.NumChildren()):
            yield from walk(obj.GetChild(i), depth + 1)


def scan(c):
    import renderdoc as rd
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    fh.write("rdc_draws_using capture=%s rids=%s\n" % (RDC, sorted(RIDS)))
    acts = []
    flatten(c.GetRootActions(), acts)
    draws = [a for a in sorted(acts, key=lambda a: a.eventId) if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    seen = {}
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        hit = []
        names = None
        for u in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
            rid = int(u.descriptor.resource)
            if rid in RIDS:
                if names is None:
                    refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
                    names = [r.name for r in refl.readOnlyResources] if refl else []
                idx = getattr(getattr(u, "access", None), "index", -1)
                hit.append("%d in %s" % (rid, names[idx] if 0 <= idx < len(names) else "slot?"))
        if not hit:
            continue
        ps_h, ps_n, refl = shader(pipe, rd.ShaderStage.Pixel)
        vs_h, vs_n, _ = shader(pipe, rd.ShaderStage.Vertex)
        key = (ps_h, vs_h)
        seen[key] = seen.get(key, 0) + 1
        if seen[key] <= 3:
            slots = ", ".join(r.name for r in refl.readOnlyResources) if refl else ""
            fh.write("EID %d PS %016x %s VS %016x %s | %s | PS slots: %s\n" % (a.eventId, ps_h, ps_n, vs_h, vs_n, "; ".join(hit), slots))
    fh.write("draws by shader pair: %s\n" % ", ".join("%016x/%016x x%d" % (k[0], k[1], v) for k, v in seen.items()))
    # creation records
    sf = c.GetStructuredFile()
    bc_with = bc_without = 0
    ex = []
    for ch in sf.chunks:
        if "CreateTexture2D" not in ch.name:
            continue
        fmt = usage = ""
        init = None
        tex = None
        for n, o in walk(ch):
            if n == "Format" and not fmt:
                fmt = o.AsString() if hasattr(o, "AsString") else str(o.data.str)
            elif n == "Usage" and not usage:
                usage = o.AsString() if hasattr(o, "AsString") else ""
            elif n == "pInitialData" and init is None:
                init = o.NumChildren() > 0 or (hasattr(o.type, "flags") and not o.IsNULL() if hasattr(o, "IsNULL") else False)
            elif n == "pTexture" and tex is None:
                try:
                    tex = int(o.AsResourceId())
                except Exception:
                    tex = None
        if not fmt.startswith("DXGI_FORMAT_BC") and not fmt.startswith("BC"):
            continue
        if init:
            bc_with += 1
        else:
            bc_without += 1
        if tex in RIDS or len(ex) < 3:
            ex.append("%s: %s usage %s initial data %s (texture %s)" % (ch.name, fmt, usage, bool(init), tex))
    fh.write("BC textures created with initial data %d, without %d\n" % (bc_with, bc_without))
    for e in ex:
        fh.write("  " + e + "\n")
    fh.write("DONE_USING\n")
    fh.close()


def _ui_entry(controller):
    try:
        scan(controller)
    except Exception:
        with open(OUT, "a", encoding="utf-8") as fh:
            traceback.print_exc(file=fh)


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_ui_entry)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
