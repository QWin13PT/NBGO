"""Which command list (ExecuteCommandList) each draw of a frame belongs to, for chosen vertex / pixel shaders.

ADR-0065 G1 recon: the plugin draws its grass plants once per frame after Fox's last grass draw, at the first terrain
colour draw. That is only safe when both are recorded on the same deferred context (one command list), in that order.
Lists the parent ExecuteCommandList of every draw, then for each list the EID range and how many grass / terrain
colour draws it holds.

  set MGSVCS_RDC=captures\\inbox\\africa_water.rdc
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_cmdlist_map.py
Writes analysis/frames/rdc_cmdlists_<capture>.txt.
"""

from __future__ import annotations

import os
import traceback
from collections import defaultdict

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_cmdlists_%s.txt" % NAME)
WATCH = {
    0x1bd79dceb3e4db32: "grass VS",
    0x63e7f14d2ee6a980: "terrain colour VS",
    0x71a334cc21c89253: "terrain colour near VS",
    0xd5c49820e663fd0e: "terrain depth VS",
}


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def run(c):
    import renderdoc as rd
    sf = c.GetStructuredFile()
    fh = open(OUT, "w", encoding="utf-8")
    fh.write("capture %s\n" % RDC)
    parent_of = {}
    lists = []

    def walk(actions, parent):
        for a in actions:
            name = a.GetName(sf)
            p = parent
            if "ExecuteCommandList" in name:
                lists.append(a.eventId)
                p = a.eventId
            parent_of[a.eventId] = p
            walk(a.children, p)

    walk(c.GetRootActions(), 0)
    acts = []

    def flat(actions):
        for a in actions:
            acts.append(a)
            flat(a.children)

    flat(c.GetRootActions())
    cache = {}
    per = defaultdict(lambda: defaultdict(list))
    for a in acts:
        if not (int(a.flags) & int(rd.ActionFlags.Drawcall)):
            continue
        c.SetFrameEvent(a.eventId, False)
        refl = c.GetPipelineState().GetShaderReflection(rd.ShaderStage.Vertex)
        if refl is None:
            continue
        k = int(refl.resourceId)
        if k not in cache:
            cache[k] = fnv1a64(bytes(refl.rawBytes))
        tag = WATCH.get(cache[k])
        # RenderDoc lists a command list's draws flat after its ExecuteCommandList: the nearest earlier one owns the draw
        owner = max([e for e in lists if e < a.eventId], default=0)
        per[owner]["all"].append(a.eventId)
        if tag:
            per[owner][tag].append(a.eventId)
    fh.write("ExecuteCommandList events: %d\n" % len(lists))
    for p in sorted(per):
        d = per[p]
        allv = d["all"]
        fh.write("list at EID %6d: draws %5d, EID %d..%d" % (p, len(allv), min(allv), max(allv)))
        for tag in WATCH.values():
            if d.get(tag):
                fh.write("; %s %d (EID %d..%d)" % (tag, len(d[tag]), min(d[tag]), max(d[tag])))
        fh.write("\n")
    fh.close()
    print("DONE_CMDLISTS")


def _entry(c):
    try:
        run(c)
    except Exception:
        with open(OUT, "a", encoding="utf-8") as f:
            traceback.print_exc(file=f)


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_entry)
    os._exit(0)
