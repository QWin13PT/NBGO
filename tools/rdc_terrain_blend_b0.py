"""ADR-0072 B0 (terrain blending recon): one capture's finished G-buffer, its terrain-only depth and the terrain
heightmap inputs, for tools/terrain_blend_b0.py.

Fox's G-buffer pass (FINDINGS "Ground recon"): the terrain's depth pre-pass (VS NewTerrain_Depth d5c49820e663fd0e),
then the models, then the terrain's colour (PS NewTerrain_PackedMaterial[_Near] 4ee9adc038d68116 / b712a123bdfffa62,
depth EQUAL against the pre-pass), the decals, the object-velocity pass (stencil), then the camera-velocity draw
(PS MotionBlurCameraVelocity 6c3754e98c3381c0), where the footprints (and terrain blending) edit the G-buffer.

Writes captures/emu/<capture>_tblend/ (gitignored: game data, never commit):
  info.txt        EIDs and the targets (ids, sizes, formats)
  gb0..gb2.bin    the three G-buffer targets just before the camera-velocity draw
  ds_final.bin    the depth-stencil there; ds_terrain.bin: after the last terrain depth draw (before the first model)
  scene.txt, tex_<id>_m0_s0.bin, cb_<eid>_VS_<slot>.bin   the first terrain depth draw's VS inputs (tools/terrain_height.py)
  cb_<eid>_<stage>_<slot>.bin   every cbuffer of the camera-velocity draw, the first terrain colour draw and the first model
Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\phase2a_field_exhigh.rdc
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_terrain_blend_b0.py
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
OUT = os.path.join(ROOT, "captures", "emu", NAME + "_tblend")

TERRAIN_DEPTH_VS = 0xD5C49820E663FD0E
TERRAIN_PS = {0x4EE9ADC038D68116, 0xB712A123BDFFFA62}
CAMVEL_PS = 0x6C3754E98C3381C0


def fnv(b):
    h = 14695981039346656037
    for x in b:
        h ^= x
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def flat(a, o):
    for x in a:
        o.append(x)
        flat(x.children, o)


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    log = open(os.path.join(OUT, "info.txt"), "w")
    try:
        acts = []
        flat(c.GetRootActions(), acts)
        draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
        texs = {int(t.resourceId): t for t in c.GetTextures()}
        hashes = {}

        def shader_hash(p, st):
            sid = int(p.GetShader(st))
            if sid == 0:
                return 0
            if sid not in hashes:
                hashes[sid] = fnv(bytes(p.GetShaderReflection(st).rawBytes))
            return hashes[sid]

        tdepth_first = tdepth_last = first_model = tcolour = camvel = 0
        tdepth_after_model = 0
        gb, dsv = [], 0
        for a in draws:
            c.SetFrameEvent(a.eventId, False)
            p = c.GetPipelineState()
            vs, ps = shader_hash(p, rd.ShaderStage.Vertex), shader_hash(p, rd.ShaderStage.Pixel)
            if vs == TERRAIN_DEPTH_VS:
                tdepth_first = tdepth_first or a.eventId
                if first_model:
                    tdepth_after_model += 1
                else:
                    tdepth_last = a.eventId
            elif tdepth_first and not first_model and not tcolour:
                first_model = a.eventId
            if ps in TERRAIN_PS and not tcolour:
                tcolour = a.eventId
                om = c.GetD3D11PipelineState().outputMerger
                gb = [int(om.renderTargets[k].resource) for k in range(3)]
                dsv = int(om.depthTarget.resource)
            if ps == CAMVEL_PS:
                camvel = a.eventId
                break
        log.write("EID terrain_depth_first %d terrain_depth_last %d first_model %d terrain_colour %d camvel %d\n" % (
            tdepth_first, tdepth_last, first_model, tcolour, camvel))
        log.write("terrain depth draws after the first model: %d\n" % tdepth_after_model)
        if not (tdepth_last and tcolour and camvel and dsv):
            log.write("MISSING a pass: stop\n")
            return
        for k, rid in enumerate(gb + [dsv]):
            t = texs[rid]
            log.write("TARGET %s %d %d %d %s\n" % ("gb%d" % k if k < 3 else "ds", rid, t.width, t.height, t.format.Name()))

        def save(eid, rid, name):
            c.SetFrameEvent(eid, True)
            data = c.GetTextureData(texs[rid].resourceId, rd.Subresource(0, 0, 0))
            open(os.path.join(OUT, name), "wb").write(bytes(data))

        save(tdepth_last, dsv, "ds_terrain.bin")
        before = max(a.eventId for a in acts if a.eventId < camvel)
        for k, rid in enumerate(gb):
            save(before, rid, "gb%d.bin" % k)
        save(before, dsv, "ds_final.bin")

        def save_cbs(eid):
            c.SetFrameEvent(eid, False)
            p = c.GetPipelineState()
            for st, label in ((rd.ShaderStage.Vertex, "VS"), (rd.ShaderStage.Pixel, "PS")):
                refl = p.GetShaderReflection(st)
                if refl is None:
                    continue
                for i, cb in enumerate(refl.constantBlocks):
                    b = p.GetConstantBlock(st, i, 0)
                    data = c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, cb.byteSize)
                    fn = "cb_%d_%s_%d.bin" % (eid, label, cb.fixedBindNumber)
                    open(os.path.join(OUT, fn), "wb").write(bytes(data))
                    log.write("CB %d %s %d %s %d B\n" % (eid, label, cb.fixedBindNumber, cb.name, cb.byteSize))
            return p

        # the heightmap: the first terrain depth draw's VS textures, as tools/terrain_height.py reads them
        p = save_cbs(tdepth_first)
        sc = open(os.path.join(OUT, "scene.txt"), "w")
        for desc in p.GetAllUsedDescriptors(True):
            acc = desc.access
            if acc.stage != rd.ShaderStage.Vertex:
                continue
            rid = int(desc.descriptor.resource)
            if rid == 0 or rid not in texs:
                continue
            slot = acc.index
            try:
                slot = p.GetShaderReflection(acc.stage).readOnlyResources[acc.index].fixedBindNumber
            except Exception:
                pass
            t = texs[rid]
            data = c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
            open(os.path.join(OUT, "tex_%d_m0_s0.bin" % rid), "wb").write(bytes(data))
            sc.write("TEX %d 0 %d %d %s\n" % (rid, t.width, t.height, t.format.Name()))
            sc.write("SRV VS %d %d %s\n" % (slot, rid, t.format.Name()))
            log.write("TERRAIN VS t%d = %d %dx%d %s\n" % (slot, rid, t.width, t.height, t.format.Name()))
        sc.close()
        save_cbs(camvel)
        save_cbs(tcolour)
        save_cbs(first_model)
    except Exception:
        traceback.print_exc(file=log)
    log.write("DONE_EXPORT\n")
    log.close()
    print("DONE_EXPORT")


if "pyrenderdoc" in globals():
    if not pyrenderdoc.IsCaptureLoaded():
        import renderdoc as rd
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(run)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
