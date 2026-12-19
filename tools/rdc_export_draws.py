"""Export a range of draws from a RenderDoc capture for the water frame emulator (ADR-0031 river v2).

Writes captures/emu/<capture>/ (gitignored: contains game data, never commit):
  scene.txt          line-based description (textures, draws, states) read by tests/emu/water_emu.cpp
  tex_<id>_m<mip>_s<slice>.bin   raw subresource bytes (tightly packed)
  buf_<id>.bin       whole vertex / index buffers
  cb_<eid>_<stage>_<slot>.bin    constant buffer contents at the draw
  sh_<hash>.dxbc     shader bytecode
  ref_before.bin / ref_after.bin colour target before the first / after the last exported draw
Usage (close other qrenderdoc first):
  set MGSVCS_RDC=captures\\inbox\\water_river_afegan.rdc
  set MGSVCS_EID_RANGE=35744-35887
  set MGSVCS_RDC_QUIT=1
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_export_draws.py
"""

from __future__ import annotations

import os
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
NAME = os.path.splitext(os.path.basename(RDC))[0]
RANGE = [int(x) for x in os.environ.get("MGSVCS_EID_RANGE", "0-0").split("-")]
# MGSVCS_EIDS=35020,35105,35744-35887: explicit draws / ranges instead of one range (e.g. sun pass + combine +
# water, to replay the combine with the sun pass's resources). MGSVCS_EMU_TAG: suffix of the output folder.
EIDS = set()
for part in os.environ.get("MGSVCS_EIDS", "").split(","):
    if "-" in part:
        lo, hi = part.split("-")
        EIDS.update(range(int(lo), int(hi) + 1))
    elif part.strip():
        EIDS.add(int(part))
OUT = os.path.join(ROOT, "captures", "emu", NAME + os.environ.get("MGSVCS_EMU_TAG", ""))
# MGSVCS_PS_ONLY=4ee9adc038d68116,b712a123bdfffa62: only the draws with these pixel shaders (FNV-1a 64 of the bytecode,
# as the plugin hashes), e.g. every terrain colour draw of a range (ADR-0072 terrain over).
PS_ONLY = {int(x, 16) for x in os.environ.get("MGSVCS_PS_ONLY", "").split(",") if x.strip()}

# RenderDoc ResourceFormat name -> DXGI_FORMAT value (extend when the log reports an unknown name)
DXGI = {
    "R32G32B32A32_TYPELESS": 1, "R32G32B32A32_FLOAT": 2, "R32G32B32A32_UINT": 3, "R32G32B32_FLOAT": 6,
    "R16G16B16A16_TYPELESS": 9, "R16G16B16A16_FLOAT": 10, "R16G16B16A16_UNORM": 11, "R16G16B16A16_UINT": 12,
    "R16G16B16A16_SNORM": 13, "R32G32_FLOAT": 16, "R32G8X24_TYPELESS": 19, "D32S8_TYPELESS": 19,
    "D32_FLOAT_S8X24_UINT": 20, "D32S8": 20, "R32_FLOAT_X8X24_TYPELESS": 21, "R10G10B10A2_UNORM": 24,
    "R11G11B10_FLOAT": 26, "R8G8B8A8_TYPELESS": 27, "R8G8B8A8_UNORM": 28, "R8G8B8A8_SRGB": 29,
    "R8G8B8A8_UINT": 30, "R8G8B8A8_SNORM": 31, "R16G16_TYPELESS": 33, "R16G16_FLOAT": 34, "R16G16_UNORM": 35,
    "R16G16_SNORM": 37, "R32_TYPELESS": 39, "D32_FLOAT": 40, "R32_FLOAT": 41, "R32_UINT": 42,
    "R24G8_TYPELESS": 44, "D24S8_TYPELESS": 44, "D24_UNORM_S8_UINT": 45, "D24S8": 45, "R24_UNORM_X8_TYPELESS": 46,
    "R8G8_UNORM": 49, "R16_FLOAT": 54, "R16_UNORM": 56, "R16_UINT": 57, "R8_TYPELESS": 60, "R8_UNORM": 61, "R8_UINT": 62, "A8_UNORM": 65,
    "BC1_TYPELESS": 70, "BC1_UNORM": 71, "BC1_SRGB": 72, "BC2_UNORM": 74, "BC3_TYPELESS": 76, "BC3_UNORM": 77,
    "BC3_SRGB": 78, "BC4_UNORM": 80, "BC5_UNORM": 83, "BC5_SNORM": 84, "B8G8R8A8_UNORM": 87, "B8G8R8X8_UNORM": 88,
    "B8G8R8A8_TYPELESS": 90, "B8G8R8A8_SRGB": 91, "BC7_UNORM": 98, "BC7_SRGB": 99, "BC6H_UF16": 95,
    "R16_TYPELESS": 53, "R32G32_UINT": 17, "R16G16_UINT": 36,
}


def fnv(b):
    h = 14695981039346656037
    for x in b:
        h ^= x
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def fmt_id(f, log):
    n = f.Name()
    if n in DXGI:
        return DXGI[n]
    log.write("UNKNOWN FORMAT %s\n" % n)
    return 0


def flat(a, o):
    for x in a:
        o.append(x)
        flat(x.children, o)


def enum_name(v):
    s = str(v)
    return s.split(".")[-1]


# RenderDoc enum names -> D3D11 values
BLEND = {"Zero": 1, "One": 2, "SrcCol": 3, "InvSrcCol": 4, "SrcAlpha": 5, "InvSrcAlpha": 6, "DstAlpha": 7,
         "InvDstAlpha": 8, "DstCol": 9, "InvDstCol": 10, "SrcAlphaSat": 11, "FactorRGB": 14, "InvFactorRGB": 15,
         "FactorAlpha": 14, "InvFactorAlpha": 15}
BLENDOP = {"Add": 1, "Subtract": 2, "ReversedSubtract": 3, "Minimum": 4, "Maximum": 5}
CMP = {"Never": 1, "Less": 2, "Equal": 3, "LessEqual": 4, "Greater": 5, "NotEqual": 6, "GreaterEqual": 7, "AlwaysTrue": 8}
STENCILOP = {"Keep": 1, "Zero": 2, "Replace": 3, "IncSat": 4, "DecSat": 5, "Invert": 6, "IncWrap": 7, "DecWrap": 8}
ADDR = {"Wrap": 1, "Mirror": 2, "ClampEdge": 3, "ClampBorder": 4, "MirrorOnce": 5}


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    log = open(os.path.join(OUT, "export.log"), "w")
    sc = open(os.path.join(OUT, "scene.txt"), "w")
    try:
        acts = []
        flat(c.GetRootActions(), acts)
        draws = [a for a in acts if (int(a.flags) & int(rd.ActionFlags.Drawcall)) and
                 ((a.eventId in EIDS) if EIDS else (RANGE[0] <= a.eventId <= RANGE[1]))]
        texs = {int(t.resourceId): t for t in c.GetTextures()}
        bufs = {int(b.resourceId): b for b in c.GetBuffers()}
        done_tex, done_buf, done_sh = set(), set(), set()

        def dump_tex(rid):
            if rid in done_tex or rid not in texs:
                return
            done_tex.add(rid)
            t = texs[rid]
            cube = 1 if getattr(t, "cubemap", False) else 0
            sc.write("TEX %d %d %d %d %d %d %d %d %s\n" % (rid, fmt_id(t.format, log), t.width, t.height, t.depth,
                                                          t.arraysize, t.mips, cube, t.format.Name()))
            for s in range(t.arraysize):
                for m in range(t.mips):
                    data = c.GetTextureData(t.resourceId, rd.Subresource(m, s, 0))
                    open(os.path.join(OUT, "tex_%d_m%d_s%d.bin" % (rid, m, s)), "wb").write(bytes(data))

        def dump_buf(rid):
            if rid in done_buf or rid not in bufs:
                return
            done_buf.add(rid)
            data = c.GetBufferData(bufs[rid].resourceId, 0, 0)
            open(os.path.join(OUT, "buf_%d.bin" % rid), "wb").write(bytes(data))

        def save_rt(eid, name, rid):
            c.SetFrameEvent(eid, True)
            t = texs[rid]
            data = c.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
            open(os.path.join(OUT, name), "wb").write(bytes(data))

        first, last = draws[0].eventId, draws[-1].eventId
        prev_eid = max(a.eventId for a in acts if a.eventId < first)
        for a in draws:
            c.SetFrameEvent(a.eventId, False)
            p = c.GetPipelineState()
            d = c.GetD3D11PipelineState()
            if PS_ONLY:
                refl = p.GetShaderReflection(rd.ShaderStage.Pixel)
                if refl is None or fnv(bytes(refl.rawBytes)) not in PS_ONLY:
                    continue
            sc.write("DRAW %d %d %d %d %d %d %d\n" % (a.eventId, a.numIndices, a.indexOffset, a.baseVertex,
                                                    max(a.numInstances, 1), a.instanceOffset,
                                                    1 if (int(a.flags) & int(rd.ActionFlags.Indexed)) else 0))
            sc.write("TOPO %s\n" % enum_name(p.GetPrimitiveTopology()))
            for st, label in ((rd.ShaderStage.Vertex, "VS"), (rd.ShaderStage.Pixel, "PS")):
                refl = p.GetShaderReflection(st)
                raw = bytes(refl.rawBytes)
                h = fnv(raw)
                if h not in done_sh:
                    done_sh.add(h)
                    open(os.path.join(OUT, "sh_%016x.dxbc" % h), "wb").write(raw)
                sc.write("SHADER %s %016x\n" % (label, h))
                for i, cb in enumerate(refl.constantBlocks):
                    b = p.GetConstantBlock(st, i, 0)
                    slot = cb.fixedBindNumber
                    data = c.GetBufferData(b.descriptor.resource, b.descriptor.byteOffset, cb.byteSize)
                    fn = "cb_%d_%s_%d.bin" % (a.eventId, label, slot)
                    open(os.path.join(OUT, fn), "wb").write(bytes(data))
                    sc.write("CB %s %d %s\n" % (label, slot, fn))
            for l in d.inputAssembly.layouts:
                sc.write("LAYOUT %s %d %d %d %d %d %d\n" % (l.semanticName, l.semanticIndex, fmt_id(l.format, log),
                                                          l.inputSlot, l.byteOffset, 1 if l.perInstance else 0,
                                                          l.instanceDataStepRate))
            for i, vb in enumerate(d.inputAssembly.vertexBuffers):
                rid = int(vb.resourceId)
                if rid != 0:
                    dump_buf(rid)
                    sc.write("VB %d %d %d %d\n" % (i, rid, vb.byteStride, vb.byteOffset))
            ib = d.inputAssembly.indexBuffer
            if int(ib.resourceId) != 0:
                dump_buf(int(ib.resourceId))
                ifmt = 42 if getattr(ib, "byteStride", 2) == 4 else 57
                try:
                    ifmt = 42 if a.indexByteWidth == 4 else 57
                except Exception:
                    pass
                sc.write("IB %d %d %d\n" % (int(ib.resourceId), ifmt, ib.byteOffset))
            # resources (all stages that read them)
            for desc in p.GetAllUsedDescriptors(True):
                acc = desc.access
                stage = "VS" if acc.stage == rd.ShaderStage.Vertex else ("PS" if acc.stage == rd.ShaderStage.Pixel else None)
                if stage is None:
                    continue
                cat = enum_name(getattr(acc, "type", getattr(acc, "category", "")))
                dd = desc.descriptor
                if not getattr(run, "_logged", False):
                    run._logged = True
                    log.write("access fields %s\ndescriptor fields %s\n" % (
                        [x for x in dir(acc) if not x.startswith("_")], [x for x in dir(dd) if not x.startswith("_")]))
                if cat == "Sampler":
                    smp = desc.sampler
                    slot = acc.index
                    try:
                        slot = p.GetShaderReflection(acc.stage).samplers[acc.index].fixedBindNumber
                    except Exception:
                        pass
                    filt = smp.filter
                    lin = lambda x: 1 if enum_name(x) == "Linear" else 0
                    aniso = 1 if enum_name(filt.minify) == "Anisotropic" else 0
                    cmpf = 1 if enum_name(filt.filter) == "Comparison" else 0
                    sc.write("SMP %s %d %d %d %d %d %d %d %d %d %d %f %f %f\n" % (
                        stage, slot, lin(filt.minify), lin(filt.magnify), lin(filt.mip), aniso, cmpf,
                        ADDR.get(enum_name(smp.addressU), 1), ADDR.get(enum_name(smp.addressV), 1),
                        ADDR.get(enum_name(smp.addressW), 1), CMP.get(enum_name(smp.compareFunction), 8),
                        smp.maxAnisotropy, smp.minLOD, smp.maxLOD))
                    continue
                if cat in ("ConstantBuffer", "ImageSampler"):
                    continue
                if True:
                    rid = int(dd.resource)
                    if rid == 0 or rid not in texs:
                        continue
                    dump_tex(rid)
                    slot = acc.index
                    try:
                        slot = p.GetShaderReflection(acc.stage).readOnlyResources[acc.index].fixedBindNumber
                    except Exception:
                        pass
                    sc.write("SRV %s %d %d %d %s %d %d %d %d\n" % (stage, slot, rid, fmt_id(dd.format, log),
                                                                enum_name(dd.textureType), dd.firstMip, dd.numMips,
                                                                dd.firstSlice, dd.numSlices))
            for sd in p.GetAllUsedSamplerDescriptors(True) if hasattr(p, "GetAllUsedSamplerDescriptors") else []:
                acc = sd.access
                if not getattr(run, "_slogged", False):
                    run._slogged = True
                    log.write("sampler fields %s\n" % [x for x in dir(sd.sampler) if not x.startswith("_")])
                stage = "VS" if acc.stage == rd.ShaderStage.Vertex else ("PS" if acc.stage == rd.ShaderStage.Pixel else None)
                if stage is None:
                    continue
                s = sd.sampler
                slot = acc.index
                try:
                    slot = p.GetShaderReflection(acc.stage).samplers[acc.index].fixedBindNumber
                except Exception:
                    pass
                filt = s.filter
                aniso = 1 if enum_name(filt.minify) == "Anisotropic" else 0
                lin = lambda x: 1 if enum_name(x) == "Linear" else 0
                cmpf = 1 if enum_name(filt.filter) == "Comparison" else 0
                sc.write("SMP %s %d %d %d %d %d %d %d %d %d %s %f %f %f\n" % (
                    stage, slot, lin(filt.minify), lin(filt.magnify), lin(filt.mip), aniso, cmpf,
                    ADDR.get(enum_name(s.addressU), 1), ADDR.get(enum_name(s.addressV), 1), ADDR.get(enum_name(s.addressW), 1),
                    CMP.get(enum_name(s.compareFunction), 8), s.maxAnisotropy, s.minLOD, s.maxLOD))
            om = d.outputMerger
            b = om.blendState.blends[0]
            sc.write("BLEND %d %d %d %d %d %d %d %d\n" % (
                1 if b.enabled else 0, BLEND.get(enum_name(b.colorBlend.source), 2), BLEND.get(enum_name(b.colorBlend.destination), 1),
                BLENDOP.get(enum_name(b.colorBlend.operation), 1), BLEND.get(enum_name(b.alphaBlend.source), 2),
                BLEND.get(enum_name(b.alphaBlend.destination), 1), BLENDOP.get(enum_name(b.alphaBlend.operation), 1), b.writeMask))
            ds = om.depthStencilState
            ff = ds.frontFace
            sc.write("DEPTH %d %d %d %d %d %d %d %d %d %d %d\n" % (
                1 if ds.depthEnable else 0, 1 if ds.depthWrites else 0, CMP.get(enum_name(ds.depthFunction), 8),
                1 if ds.stencilEnable else 0, ff.compareMask, ff.writeMask, CMP.get(enum_name(ff.function), 8),
                STENCILOP.get(enum_name(ff.passOperation), 1), STENCILOP.get(enum_name(ff.failOperation), 1),
                STENCILOP.get(enum_name(ff.depthFailOperation), 1), ff.reference))
            rs = d.rasterizer.state
            sc.write("RAST %s %s %d %d\n" % (enum_name(rs.fillMode), enum_name(rs.cullMode), 1 if rs.frontCCW else 0,
                                           1 if rs.depthClip else 0))
            vp = d.rasterizer.viewports[0]
            sc.write("VIEWPORT %f %f %f %f %f %f\n" % (vp.x, vp.y, vp.width, vp.height, vp.minDepth, vp.maxDepth))
            rtv = om.renderTargets[0]
            dsv = om.depthTarget
            sc.write("RTV %d %d\n" % (int(rtv.resource), fmt_id(rtv.format, log)))
            if int(dsv.resource) != 0:
                dump_tex(int(dsv.resource))
                sc.write("DSV %d %d\n" % (int(dsv.resource), fmt_id(dsv.format, log)))
            rt_rid = int(rtv.resource)
            sc.write("END\n")
            sc.flush()
        # colour target before / after, depth-stencil before
        t = texs[rt_rid]
        sc.write("TARGET %d %d %d %d %s\n" % (rt_rid, fmt_id(t.format, log), t.width, t.height, t.format.Name()))
        save_rt(prev_eid, "ref_before.bin", rt_rid)
        save_rt(last, "ref_after.bin", rt_rid)
        # depth-stencil target content before the first draw (river tests against it)
        c.SetFrameEvent(prev_eid, True)
        for rid in list(done_tex):
            pass
        log.write("draws %d, textures %d, buffers %d, shaders %d\n" % (len(draws), len(done_tex), len(done_buf), len(done_sh)))
    except Exception:
        traceback.print_exc(file=log)
    sc.close()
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
