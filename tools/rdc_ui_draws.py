"""List the HUD / UI draws at the end of a captured frame and export what they draw with (motorcycle icon recon).

For the last MGSVCS_LAST draws (default 600) of the frame: EID, index / vertex count, render target, the pixel shader's
texture SRVs (t0-t7) and the screen rectangle the draw covers (post-VS positions -> pixels). Every distinct texture
(up to 2048 x 2048) is saved as PNG with its alpha, plus the final image, so the 4WD icon can be found by eye.

Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\car_icon.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_ui_draws.py
Writes analysis/frames/rdc_ui_draws_<capture>.txt (text only) and game_dumps/ui_capture/<capture>/*.png (pixels of
game textures: local only, gitignored).
"""

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
LAST = int(os.environ.get("MGSVCS_LAST", "600"))
OUT = os.path.join(ROOT, "analysis", "frames", "rdc_ui_draws_%s.txt" % NAME)
IMG = os.path.join(ROOT, "game_dumps", "ui_capture", NAME)


def flatten(actions, out):
    for a in actions:
        if a.children:
            flatten(a.children, out)
        else:
            out.append(a)


def main():
    import renderdoc as rd

    os.makedirs(IMG, exist_ok=True)
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot open " + RDC)
    status, c = cap.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("cannot replay")
    textures = {int(t.resourceId): t for t in c.GetTextures()}
    acts = []
    flatten(c.GetRootActions(), acts)
    draws = [a for a in acts if a.flags & rd.ActionFlags.Drawcall]
    out = open(OUT, "w", encoding="utf-8")
    out.write("%s: %d actions, %d draws; listing the last %d draws\n" % (NAME, len(acts), len(draws), LAST))
    saved = set()

    def save(rid, label):
        if rid in saved or rid not in textures:
            return
        t = textures[rid]
        if t.width > 2048 or t.height > 2048 or t.width < 4:
            return
        ts = rd.TextureSave()
        ts.resourceId = t.resourceId
        ts.destType = rd.FileType.PNG
        ts.mip = 0
        ts.alpha = rd.AlphaMapping.Preserve
        path = os.path.join(IMG, "%s_%d_%dx%d.png" % (label, rid, t.width, t.height))
        c.SaveTexture(ts, path)
        saved.add(rid)

    for a in draws[-LAST:]:
        c.SetFrameEvent(a.eventId, True)
        d = c.GetD3D11PipelineState()
        rts = [int(o.resource) for o in d.outputMerger.renderTargets if int(o.resource) != 0]
        rt = rts[0] if rts else 0
        rtTex = textures.get(rt)
        r = rd.DescriptorRange()
        r.offset = 0
        r.count = d.descriptorCount
        r.descriptorSize = d.descriptorByteSize
        locs = c.GetDescriptorLocations(d.descriptorStore, [r])
        descs = c.GetDescriptors(d.descriptorStore, [r])
        srvs = []
        for lo, de in zip(locs, descs):
            if not (int(lo.stageMask) & int(rd.ShaderStageMask.Pixel)) or not lo.logicalBindName.startswith("t"):
                continue
            rid = int(de.resource)
            if rid == 0 or rid not in textures:
                continue
            t = textures[rid]
            srvs.append("%s=%d(%dx%d %s)" % (lo.logicalBindName, rid, t.width, t.height, t.format.Name()))
            save(rid, "tex")
        # screen rectangle from the post-VS positions
        rect = ""
        try:
            mesh = c.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
            n = min(a.numIndices, 64)
            if mesh.vertexResourceId != rd.ResourceId.Null() and n > 0 and rtTex is not None:
                raw = bytes(c.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, mesh.vertexByteStride * n))
                xs, ys = [], []
                for k in range(n):
                    x, y, z, w = struct.unpack_from("<4f", raw, k * mesh.vertexByteStride)
                    if abs(w) > 1e-6:
                        xs.append((x / w * 0.5 + 0.5) * rtTex.width)
                        ys.append((0.5 - y / w * 0.5) * rtTex.height)
                if xs:
                    rect = " screen x %.0f-%.0f y %.0f-%.0f" % (min(xs), max(xs), min(ys), max(ys))
        except Exception as e:  # noqa: BLE001
            rect = " (no post-VS: %s)" % e
        out.write("EID %d idx %d rt %d%s %s%s\n" % (a.eventId, a.numIndices, rt,
                                                   " (%dx%d %s)" % (rtTex.width, rtTex.height, rtTex.format.Name()) if rtTex else "",
                                                   " ".join(srvs), rect))
    # the final image: the last draw's render target
    c.SetFrameEvent(draws[-1].eventId, True)
    d = c.GetD3D11PipelineState()
    for o in d.outputMerger.renderTargets:
        if int(o.resource) != 0:
            ts = rd.TextureSave()
            ts.resourceId = o.resource
            ts.destType = rd.FileType.PNG
            ts.alpha = rd.AlphaMapping.Discard
            c.SaveTexture(ts, os.path.join(IMG, "final_rt_%d.png" % int(o.resource)))
            break
    out.write("saved %d textures to %s\nDONE\n" % (len(saved), IMG))
    out.close()
    c.Shutdown()
    cap.Shutdown()


try:
    main()
except Exception:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, "a", encoding="utf-8").write("ERROR\n" + traceback.format_exc())
if os.environ.get("MGSVCS_RDC_QUIT"):
    os._exit(0)
