"""Which geometry pixel shaders cut out alpha (discard)? For the reference renderer (ADR-0040 R1b).

Reads captures/emu/ref_<capture>/scene.txt (tools/rdc_export_scene.py), visits one draw per unique pixel shader of the
GEOM lines, parses the shader's DXBC (SHEX / SHDR instruction stream) and writes ps_flags.txt:
    PS <hash> <discard 0|1> <eid>
Leaf cards, grass and fences use discard; the reference treats their triangles as partly see-through instead of solid.

Headless, same as rdc_export_scene.py (~1-2 min per capture):
  set MGSVCS_RDC=captures\\inbox\\sky_sun_low_day.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_ps_alpha_flags.py
"""

from __future__ import annotations

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
DIR = os.path.join(ROOT, "captures", "emu", "ref_" + NAME)

OP_DISCARD = 13      # D3D10_SB_OPCODE_DISCARD
OP_CUSTOMDATA = 53   # D3D10_SB_OPCODE_CUSTOMDATA (length in the next dword)


def has_discard(dxbc: bytes) -> int:
    if dxbc[:4] != b"DXBC":
        return -1
    count = struct.unpack_from("<I", dxbc, 28)[0]
    for i in range(count):
        off = struct.unpack_from("<I", dxbc, 32 + 4 * i)[0]
        tag = dxbc[off:off + 4]
        if tag not in (b"SHEX", b"SHDR"):
            continue
        size = struct.unpack_from("<I", dxbc, off + 4)[0]
        data = dxbc[off + 8: off + 8 + size]
        n = len(data) // 4
        toks = struct.unpack_from("<%dI" % n, data)
        p = 2  # version + length tokens
        while p < n:
            tok = toks[p]
            op = tok & 0x7FF
            if op == OP_CUSTOMDATA:
                ln = toks[p + 1] if p + 1 < n else 1
            else:
                ln = (tok >> 24) & 0x7F
            if op == OP_DISCARD:
                return 1
            p += max(ln, 1)
        return 0
    return -1


def fnv(b):
    h = 14695981039346656037
    for x in b:
        h ^= x
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def run(c):
    import renderdoc as rd
    out = open(os.path.join(DIR, "ps_flags.txt"), "w")
    try:
        first = {}
        for line in open(os.path.join(DIR, "scene.txt")):
            f = line.split()
            if f and f[0] == "GEOM":
                first.setdefault(f[15], int(f[1]))
        for ps, eid in sorted(first.items(), key=lambda kv: kv[1]):
            c.SetFrameEvent(eid, False)
            refl = c.GetPipelineState().GetShaderReflection(rd.ShaderStage.Pixel)
            if refl is None:
                out.write("PS %s -1 %d\n" % (ps, eid))  # depth-only draw (shadow casters without a PS)
                continue
            raw = bytes(refl.rawBytes)
            out.write("PS %016x %d %d\n" % (fnv(raw), has_discard(raw), eid))
    except Exception:
        traceback.print_exc(file=out)
    out.write("DONE_PS_FLAGS\n")
    out.close()
    print("DONE_PS_FLAGS")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
