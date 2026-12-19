"""Character light recon (2026-10-29): what Fox's stencil bit 0 marks at the lighting combine.

Fox's G-buffer draws write stencil 0 (ref 0, write mask 1); its object velocity pass (GBufferVelocity, GBufferMaskedVelocity)
writes 1 there for the moving and skinned meshes it redraws; no later pass writes bit 0. This dumps, at the combine
(the draw that reads inLightDiffuse), the depth-stencil target and the combine's albedo, so the bit can be laid over the frame.

  set MGSVCS_RDC=captures\\inbox\\africa_water_shooting.rdc
  set MGSVCS_OUT=<scratch folder>
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_char_stencil.py

Writes <out>/<capture>_ds.bin (8 bytes a pixel: float depth, stencil byte, 3 pad), _albedo.u8 (RGBA8) and _info.txt.
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.environ.get("MGSVCS_OUT", "")


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    fh = open(os.path.join(OUT, "%s_info.txt" % NAME), "w")
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    # the last draw that writes stencil reference 1 (the object velocity pass): the stencil right after it
    last_ref1 = None
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        refl = c.GetPipelineState().GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is not None and "inLightDiffuse" in [r.name for r in refl.readOnlyResources]:
            break   # the combine: the velocity pass is before it
        om = c.GetD3D11PipelineState().outputMerger.depthStencilState
        if om.stencilEnable and om.frontFace.reference == 1 and (om.frontFace.writeMask & 1):
            last_ref1 = a
    vel_rid = None
    if last_ref1 is not None:
        c.SetFrameEvent(last_ref1.eventId, True)
        dsv = c.GetPipelineState().GetDepthTarget()
        rid = dsv.resource if hasattr(dsv, "resource") else dsv.resourceId
        vel_rid = rid
        s = rd.TextureSave()
        s.resourceId = rid
        s.destType = rd.FileType.PNG
        s.channelExtract = 1
        s.comp.blackPoint = 0.0
        s.comp.whitePoint = 1.0 / 255.0 * 8
        fh.write("after velocity EID %d ds %d save %s\n" % (last_ref1.eventId, int(rid),
            c.SaveTexture(s, os.path.join(OUT, "%s_stencil_velocity.png" % NAME))))
        # the G-buffer's third target (roughness, spec map, material index, translucency): of the first draw with three
        for a in draws:
            outs = [o for o in a.outputs if int(o)]
            if len(outs) >= 3 and a.eventId < last_ref1.eventId:
                for k in range(3):
                    open(os.path.join(OUT, "%s_gbuf%d.u8" % (NAME, k)), "wb").write(
                        bytes(c.GetTextureData(outs[k], rd.Subresource(0, 0, 0))))
                fh.write("gbuffer targets %s (from EID %d)\n" % ([int(o) for o in outs[:3]], a.eventId))
                break
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        if refl is None:
            continue
        names = [r.name for r in refl.readOnlyResources]
        if "inLightDiffuse" not in names:
            continue
        ds = pipe.GetDepthTarget().resource if hasattr(pipe.GetDepthTarget(), "resource") else pipe.GetDepthTarget().resourceId
        # the combine's inputs by slot (D3D11 state): t9 diffuse light, t10 specular light, t11 depth; cPSScene at b2
        d3d = c.GetD3D11PipelineState()
        for slot, tag in ((9, "diffuse"), (10, "specular"), (11, "depth")):
            try:
                v = d3d.pixelShader.srvs[slot]
                rid = v.resourceResourceId if hasattr(v, "resourceResourceId") else v.resource
                open(os.path.join(OUT, "%s_%s.bin" % (NAME, tag)), "wb").write(bytes(c.GetTextureData(rid, rd.Subresource(0, 0, 0))))
                fh.write("t%d %s %d\n" % (slot, tag, int(rid)))
            except Exception as e:
                fh.write("t%d %s failed: %s\n" % (slot, tag, e))
        try:
            cb = d3d.pixelShader.constantBuffers[2]
            bid = cb.resourceId if hasattr(cb, "resourceId") else cb.resource
            off = cb.vecOffset * 16 if hasattr(cb, "vecOffset") else getattr(cb, "byteOffset", 0)
            open(os.path.join(OUT, "%s_scene.bin" % NAME), "wb").write(bytes(c.GetBufferData(bid, off, 480)))
            fh.write("cPSScene %d +%d\n" % (int(bid), off))
        except Exception as e:
            fh.write("cPSScene failed: %s\n" % e)
        bound = {}
        for d in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
            try:
                bound[d.access.index] = d.descriptor.resource
            except Exception:
                pass
        albedo_slot = refl.readOnlyResources[names.index("inAlbedo")].fixedBindNumber
        alb = bound.get(albedo_slot)
        depth_slot = refl.readOnlyResources[names.index("inDepth")].fixedBindNumber
        dep = bound.get(depth_slot)
        fh.write("combine EID %d ds %s albedo %s inDepth %s\n" % (a.eventId, int(ds), int(alb) if alb else 0, int(dep) if dep else 0))
        target = vel_rid if vel_rid is not None else (dep if dep and int(dep) else ds)   # the velocity pass's depth-stencil
        tex = {int(t.resourceId): t for t in c.GetTextures()}
        t = tex[int(target)]
        fh.write("size %dx%d format %s\n" % (t.width, t.height, t.format.Name()))
        # RenderDoc shows a depth-stencil's stencil as its green channel: save it alone, 0..255 as stored
        c.SetFrameEvent(a.eventId, False)
        save = rd.TextureSave()
        save.resourceId = target
        save.destType = rd.FileType.PNG
        save.channelExtract = 1
        save.comp.blackPoint = 0.0
        save.comp.whitePoint = 1.0 / 255.0 * 8   # stencil arrives as value / 255: bits 0-2 spread over the range
        fh.write("stencil save %s\n" % c.SaveTexture(save, os.path.join(OUT, "%s_stencil.png" % NAME)))
        save.channelExtract = 0
        save.comp.blackPoint = 0.0
        save.comp.whitePoint = 1.0
        fh.write("depth save %s\n" % c.SaveTexture(save, os.path.join(OUT, "%s_depth.png" % NAME)))
        # the frame after the combine, for reference
        c.SetFrameEvent(a.eventId, True)
        outs = [o for o in a.outputs if int(o)]
        if outs:
            col = rd.TextureSave()
            col.resourceId = outs[0]
            col.destType = rd.FileType.PNG
            col.alpha = rd.AlphaMapping.Discard
            fh.write("colour save %s\n" % c.SaveTexture(col, os.path.join(OUT, "%s_colour.png" % NAME)))
        break
    fh.write("DONE\n")
    fh.close()


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)

    def _ui(c):
        try:
            run(c)
        except Exception:
            with open(os.path.join(OUT, "%s_info.txt" % NAME), "a") as f:
                traceback.print_exc(file=f)
    pyrenderdoc.Replay().BlockInvoke(_ui)
    os._exit(0)
