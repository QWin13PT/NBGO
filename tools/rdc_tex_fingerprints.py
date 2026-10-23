"""Fingerprints of the block-compressed textures in a capture: the raw bytes of the mip 16 texels wide (or the first
narrower one), hashed with FNV-1a 64. tools/tex_fingerprints.py hashes the same mip of unpacked .ftex files; equal
values mean the game uploads the file's blocks unchanged, so the plugin can recognise a texture by this mip alone.

Headless (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\4wd_night.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_tex_fingerprints.py

Writes analysis/frames/rdc_texfp_<capture>.txt (resource id, size, mips, format, fingerprint; no pixels).
"""

from __future__ import annotations

import os
import sys
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "4wd_night.rdc")
)
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_texfp_%s.txt" % NAME)
FP_W = 16


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def scan(c):
    import renderdoc as rd
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fh = open(OUT, "w", encoding="utf-8")
    fh.write("rdc_tex_fingerprints capture=%s fp_width=%d\n" % (RDC, FP_W))
    n = 0
    for t in c.GetTextures():
        fmt = t.format.Name()
        if not fmt.startswith("BC") or t.width < 64 or t.mips < 2:
            continue
        mip = 0
        while mip + 1 < t.mips and (t.width >> mip) > FP_W:
            mip += 1
        try:
            data = bytes(c.GetTextureData(t.resourceId, rd.Subresource(mip, 0, 0)))
        except Exception as e:
            fh.write("%d %dx%d mips %d %s ERR %s\n" % (int(t.resourceId), t.width, t.height, t.mips, fmt, str(e)[:60]))
            continue
        fh.write("%d %dx%d mips %d %s mip %d bytes %d fp %016x\n" % (
            int(t.resourceId), t.width, t.height, t.mips, fmt, mip, len(data), fnv1a64(data)))
        n += 1
    fh.write("textures %d\nDONE_TEXFP\n" % n)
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
