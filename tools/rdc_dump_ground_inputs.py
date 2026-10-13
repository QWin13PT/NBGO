"""Dump the footprint pass inputs of one capture as raw arrays (for tests/ground_check.py).

At Fox's camera-velocity draw (MotionBlurCameraVelocity_ps, ADR-0043 hook point) the G-buffer is complete and the
object-velocity target is written. Dumps, into MGSVCS_OUT (a scratch folder, never the repo: these are game frames):
  depth.f32      main depth (float32, reversed Z), W x H
  objvel.u8      object velocity target, W x H x 4 (BGRA8 as stored)
  mat.u8         G-buffer RT2 (roughness, spec, material index, translucent), W x H x 4
  albedo.u8      G-buffer RT0, W x H x 4
  scene.f32      cPSScene (480 B) of the camera-velocity draw
  meta.txt       sizes, formats, event ids

Headless:
  set MGSVCS_RDC=captures\\inbox\\materials-frame3483.rdc
  set MGSVCS_OUT=<scratch folder>
  "C:\\Program Files\\RenderDoc\\qrenderdoc.exe" --py tools\\rdc_dump_ground_inputs.py
"""

from __future__ import annotations

import os
import struct
import traceback

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else (
    _env or os.path.join(ROOT, "captures", "inbox", "materials-frame3483.rdc"))
OUT = os.environ.get("MGSVCS_OUT", "")
CAMVEL_PS = 0x6C3754E98C3381C0
TERRAIN_PS = {0x4EE9ADC038D68116, 0xB712A123BDFFFA62}
OBJVEL_PS = 0x2816917A8A906472   # GBufferVelocity_ps: its only target is the object-velocity texture


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


_HASH = {}


def ps_hash(pipe, rd):
    key = int(pipe.GetShader(rd.ShaderStage.Pixel))
    if key not in _HASH:
        refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
        raw = bytes(getattr(refl, "rawBytes", b"") or b"") if refl else b""
        _HASH[key] = fnv1a64(raw) if raw else None
    return _HASH[key]


def flatten(actions, out):
    for a in actions:
        out.append(a)
        if a.children:
            flatten(a.children, out)


def run(c):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    meta = open(os.path.join(OUT, "meta.txt"), "w")
    acts = []
    flatten(c.GetRootActions(), acts)
    acts.sort(key=lambda a: a.eventId)
    draws = [a for a in acts if int(a.flags) & int(rd.ActionFlags.Drawcall)]
    gbuf = None
    camvel = None
    objvel_rt = None
    for a in draws:
        c.SetFrameEvent(a.eventId, False)
        pipe = c.GetPipelineState()
        h = ps_hash(pipe, rd)
        if h in TERRAIN_PS and gbuf is None:
            gbuf = [o for o in a.outputs if int(o)]
        if h == OBJVEL_PS and objvel_rt is None:
            objvel_rt = a.outputs[0]
        if h == CAMVEL_PS:
            camvel = a
            break
    if camvel is None or gbuf is None:
        meta.write("camera-velocity draw or terrain draw not found\n")
        meta.close()
        return
    c.SetFrameEvent(camvel.eventId, False)
    pipe = c.GetPipelineState()
    tex = {int(t.resourceId): t for t in c.GetTextures()}
    depth_id = camvel.depthOut
    objvel_id = None
    for u in pipe.GetReadOnlyResources(rd.ShaderStage.Pixel):
        idx = getattr(getattr(u, "access", None), "index", None)
        if idx == 3:
            objvel_id = u.descriptor.resource
    if objvel_id is None or not int(objvel_id):
        objvel_id = objvel_rt
    meta.write("camvel EID %d depth %d objvel %s gbuffer %s\n" % (
        camvel.eventId, int(depth_id), int(objvel_id) if objvel_id else None, [int(x) for x in gbuf]))
    sub = rd.Subresource(0, 0, 0)

    def dump(rid, name):
        t = tex[int(rid)]
        data = bytes(c.GetTextureData(rid, sub))
        open(os.path.join(OUT, name), "wb").write(data)
        meta.write("%s %dx%d %s bytes=%d\n" % (name, t.width, t.height, t.format.Name(), len(data)))

    dump(depth_id, "depth.raw")
    dump(objvel_id, "objvel.u8")
    dump(gbuf[2], "mat.u8")
    dump(gbuf[0], "albedo.u8")
    # cPSScene: PS constant block bound at slot 2
    refl = pipe.GetShaderReflection(rd.ShaderStage.Pixel)
    done = False
    for i, cb in enumerate(refl.constantBlocks):
        if getattr(cb, "fixedBindNumber", i) == 2 or cb.name == "cPSScene":
            bind = pipe.GetConstantBlock(rd.ShaderStage.Pixel, i, 0).descriptor
            data = bytes(c.GetBufferData(bind.resource, bind.byteOffset, 480))
            open(os.path.join(OUT, "scene.f32"), "wb").write(data)
            meta.write("scene from block %d (%s) offset %d\n" % (i, cb.name, bind.byteOffset))
            done = True
            break
    if not done:
        meta.write("cPSScene not found\n")
    meta.write("DONE\n")
    meta.close()


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)

    def _ui(c):
        try:
            run(c)
        except Exception:
            with open(os.path.join(OUT, "meta.txt"), "a") as f:
                traceback.print_exc(file=f)
    pyrenderdoc.Replay().BlockInvoke(_ui)
    os._exit(0)
