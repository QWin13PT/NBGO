"""Fox pixel shaders by hash (ADR-0062 W3: the Blinn families to port): for each hash in MGSVCS_PS_HASHES, the first
draws using it, its binding table, and (scratch only, game code) its DXBC, disassembly and embedded debug source.

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\4wd_night.rdc
  set MGSVCS_PS_HASHES=216ecb4da0982682,3e68e4739c410e76
  set MGSVCS_OUT=<scratch folder>
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dump_family_shaders.py

Writes analysis/frames/rdc_family_<capture>.txt (EIDs, names, registers, cbuffer layouts; no code) and, under
MGSVCS_OUT: ps_<hash>.dxbc / .asm, vs_<hash>.dxbc (tools/dxbc_source.py pulls the HLSL text out).
"""

from __future__ import annotations

import os
import re
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_family_%s.txt" % NAME)
SCR = os.environ.get("MGSVCS_OUT", "")
WANT = [int(x, 16) for x in os.environ.get("MGSVCS_PS_HASHES", "").split(",") if x.strip()]
NAME_RE = re.compile(rb"[A-Za-z0-9_]{3,80}_(?:ps|vs)(?:\.hlsl)?(?![A-Za-z0-9_])")
EIDS_PER = 6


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


def shader_name(raw):
    names = NAME_RE.findall(raw)
    files = [n for n in names if n.endswith(b".hlsl")]
    pick = files or names
    return min(pick, key=len).decode("ascii", "replace") if pick else ""


def table(refl, fh, tag):
    for cb in refl.constantBlocks:
        fh.write("  %s cb%s %s %d bytes:" % (tag, getattr(cb, "fixedBindNumber", "?"), cb.name, cb.byteSize))
        for v in cb.variables:
            fh.write(" %s@%d" % (v.name, v.byteOffset))
        fh.write("\n")
    for r in refl.readOnlyResources:
        fh.write("  %s t%s %s\n" % (tag, getattr(r, "fixedBindNumber", "?"), r.name))
    for s in refl.samplers:
        fh.write("  %s s%s %s\n" % (tag, getattr(s, "fixedBindNumber", "?"), s.name))
    for p in refl.inputSignature:
        fh.write("  %s in %s%d reg %d comps %d\n" % (tag, p.semanticName, p.semanticIndex, p.regIndex, p.compCount))
    for p in refl.outputSignature:
        fh.write("  %s out %s%d reg %d comps %d\n" % (tag, p.semanticName, p.semanticIndex, p.regIndex, p.compCount))


def dump(c, pipe, stage, refl, tag, h):
    import renderdoc as rd
    if not SCR:
        return
    os.makedirs(SCR, exist_ok=True)
    raw = bytes(refl.rawBytes)
    open(os.path.join(SCR, "%s_%016x.dxbc" % (tag, h)), "wb").write(raw)
    if tag != "ps":
        return   # RenderDoc's disassembly of Fox's VS took qrenderdoc down (2026-10-23): tools/dxbc_source.py reads the bytes
    try:
        targets = c.GetDisassemblyTargets(True)
        asm = c.DisassembleShader(pipe.GetGraphicsPipelineObject(), refl, targets[0])
        open(os.path.join(SCR, "%s_%016x.asm" % (tag, h)), "w", encoding="utf-8").write(asm)
    except Exception as e:
        open(os.path.join(SCR, "%s_%016x.asm" % (tag, h)), "w").write("disassembly failed: %s\n" % e)
    # the HLSL text: tools/dxbc_source.py on the .dxbc (Fox's comments are Shift-JIS; RenderDoc's decode fails on them)


def scan(c):
    import renderdoc as rd
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    fh.write("rdc_dump_family_shaders capture=%s\n" % RDC)
    acts = []
    flatten(c.GetRootActions(), acts)
    draws = [a for a in sorted(acts, key=lambda a: a.eventId) if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    found = {h: [] for h in WANT}
    done = set()
    cache = {}
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        key = int(pipe.GetShader(rd.ShaderStage.Pixel))
        if key not in cache:
            refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
            cache[key] = fnv1a64(bytes(refl.rawBytes)) if refl is not None else 0
        h = cache[key]
        if h not in found or len(found[h]) >= EIDS_PER:
            continue
        found[h].append(a.eventId)
        if h in done:
            continue
        done.add(h)
        prefl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        vrefl = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
        vh = fnv1a64(bytes(vrefl.rawBytes))
        fh.write("PS %016x %s (first EID %d) with VS %016x %s; debug source files: %d\n" % (
            h, shader_name(bytes(prefl.rawBytes)), a.eventId, vh, shader_name(bytes(vrefl.rawBytes)),
            len(getattr(getattr(prefl, "debugInfo", None), "files", []) or [])))
        table(prefl, fh, "PS")
        table(vrefl, fh, "VS")
        fh.write("  (dumping ps)\n")
        fh.flush()
        dump(c, pipe, rd.ShaderStage.Pixel, prefl, "ps", h)
        fh.write("  (dumping vs)\n")
        fh.flush()
        dump(c, pipe, rd.ShaderStage.Vertex, vrefl, "vs", vh)
        fh.write("  (dumped)\n")
        fh.flush()
    for h in WANT:
        fh.write("EIDS %016x %s\n" % (h, ",".join(str(e) for e in found[h]) or "none"))
    fh.write("DONE_FAMILY\n")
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
