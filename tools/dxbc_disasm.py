"""Disassemble raw DXBC files (from rdc_dump_shader_bytes.py) without their debug info.

Use when rdc_dump_shader_asm.py crashes on a shader's non-UTF-8 source comments. Calls Windows' own
d3dcompiler_47.dll D3DDisassemble with D3D_DISASM_DISABLE_DEBUG_INFO; no RenderDoc needed.

  python tools\\dxbc_disasm.py <scratch>\\ps_d5e8cbe4ed6207cf.bin [more .bin ...]

Writes <file>.asm next to each input (keep inputs in scratch: full shader dumps never go in the repo).
"""

from __future__ import annotations

import ctypes
import sys

D3D_DISASM_DISABLE_DEBUG_INFO = 0x10


def disassemble(data: bytes) -> str:
    d3d = ctypes.WinDLL("d3dcompiler_47.dll")
    blob = ctypes.c_void_p()
    hr = d3d.D3DDisassemble(ctypes.c_char_p(data), ctypes.c_size_t(len(data)),
                            ctypes.c_uint(D3D_DISASM_DISABLE_DEBUG_INFO), None, ctypes.byref(blob))
    if hr != 0:
        raise RuntimeError("D3DDisassemble failed, hr=0x%08x" % (hr & 0xFFFFFFFF))
    # ID3DBlob vtable: QueryInterface, AddRef, Release, GetBufferPointer, GetBufferSize
    vt = ctypes.cast(blob, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    get_ptr = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(vt[3])
    get_size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(vt[4])
    release = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vt[2])
    text = ctypes.string_at(get_ptr(blob), get_size(blob)).decode("latin-1")
    release(blob)
    return text


def main(paths: list[str]) -> int:
    if not paths:
        print(__doc__)
        return 1
    for path in paths:
        with open(path, "rb") as f:
            text = disassemble(f.read())
        out = path[:-4] + ".asm" if path.lower().endswith(".bin") else path + ".asm"
        with open(out, "w", encoding="utf-8") as f:
            f.write(text)
        print("%s (%d lines)" % (out, text.count("\n")))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
