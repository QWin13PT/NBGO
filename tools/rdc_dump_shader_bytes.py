"""Write the raw DXBC of every stage bound at chosen draws to a scratch folder (never the repo).

Use when rdc_dump_shader_asm.py fails to decode a shader's source comments: disassemble the bytes
yourself with D3DDisassemble(..., D3D_DISASM_DISABLE_DEBUG_INFO).
  set MGSVCS_RDC=captures\inbox\water_River_africa.rdc
  set MGSVCS_EIDS=10541
  set MGSVCS_OUT=<scratch dir>
  set MGSVCS_RDC_QUIT=1
  "C:\Program Files\RenderDoc\qrenderdoc.exe" --py tools\rdc_dump_shader_bytes.py
Writes <out>\<stage>_<fnv1a64>.bin
"""
import os

ROOT = r"C:\Users\Miguel\Desktop\MGSV Modding"
_env = os.environ.get("MGSVCS_RDC", "")
RDC = os.path.join(ROOT, _env) if _env and not os.path.isabs(_env) else _env
EIDS = [int(x) for x in os.environ.get("MGSVCS_EIDS", "").split(",") if x.strip()]
OUT = os.environ.get("MGSVCS_OUT", "")


def fnv1a64(data):
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def run(controller):
    import renderdoc as rd
    os.makedirs(OUT, exist_ok=True)
    for eid in EIDS:
        controller.SetFrameEvent(eid, True)
        pipe = controller.GetPipelineState()
        for stage, label in ((rd.ShaderStage.Vertex, "vs"), (rd.ShaderStage.Hull, "hs"),
                             (rd.ShaderStage.Domain, "ds"), (rd.ShaderStage.Pixel, "ps")):
            refl = pipe.GetShaderReflection(stage)
            raw = bytes(getattr(refl, "rawBytes", b"") or b"") if refl else b""
            if raw:
                with open(os.path.join(OUT, "%s_%016x.bin" % (label, fnv1a64(raw))), "wb") as f:
                    f.write(raw)
    print("DONE_BYTES_DUMP")


def _ui_entry(controller):
    run(controller)


if "pyrenderdoc" in globals():
    import renderdoc as rd
    if not pyrenderdoc.IsCaptureLoaded():
        pyrenderdoc.LoadCapture(RDC, rd.ReplayOptions(), RDC, False, True)
    pyrenderdoc.Replay().BlockInvoke(_ui_entry)
    if os.environ.get("MGSVCS_RDC_QUIT"):
        os._exit(0)
else:
    import sys
    rd.InitialiseReplay(rd.GlobalEnvironment(), [])
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(RDC, "", None) != rd.ResultCode.Succeeded:
        sys.exit(1)
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    run(controller)
    controller.Shutdown()
    cap.Shutdown()
    rd.ShutdownReplay()
