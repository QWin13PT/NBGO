"""Read Fox Engine textures (.ftex + .N.ftexs, MGSV TPP / GZ, version 2.03) from your own unpacked game files and write
the top mip as PNG. Read-only; no game file is changed.

Layout (worked out 2026-10-18 on /Assets/tpp/ui/texture/ActionIcon/hud_acticon_icon_01_alp, matches FtexTool by
Atvaark): header 0x40: 'FTEX', f32 2.03, u16 pixel format (0 RGBA8, 2 BC1, 3 BC2, 4 BC3), u16 width, u16 height,
u16 depth, u8 mip count, ...; then one 16-byte mip record per mip {u32 offset, u32 size, u32 compressed size, u8 mip
index, u8 ftexs file number, u16 chunk count}. In the .N.ftexs file a mip starts with chunk count x {u16 compressed
size, u16 size, u32 offset from the mip start (bit 31 = stored, not zlib)}, then the chunks.

Usage: python tools/ftex_tool.py <file.ftex> [out.png]     (out defaults to the .ftex path with .png)
       python tools/ftex_tool.py --sheet out.png <file.ftex> ...   (all of them side by side, labelled)
"""
from __future__ import annotations

import os
import struct
import sys
import zlib

import numpy as np


def _rgb565(c):
    r = ((c >> 11) & 31) * 255 // 31
    g = ((c >> 5) & 63) * 255 // 63
    b = (c & 31) * 255 // 31
    return np.stack([r, g, b], -1).astype(np.int32)


def decode_bc(data: bytes, w: int, h: int, fmt: int) -> np.ndarray:
    """BC1 / BC3 -> RGBA uint8 (h, w, 4)."""
    bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
    step = 8 if fmt == 2 else 16
    blk = np.frombuffer(data[:bw * bh * step], dtype=np.uint8).reshape(bh * bw, step)
    out = np.zeros((bh * bw, 16, 4), np.uint8)
    col = blk[:, step - 8:]
    c0 = col[:, 0].astype(np.int32) | col[:, 1].astype(np.int32) << 8
    c1 = col[:, 2].astype(np.int32) | col[:, 3].astype(np.int32) << 8
    p0, p1 = _rgb565(c0), _rgb565(c1)
    four = (c0 > c1) | (fmt != 2)
    pal = np.stack([p0, p1,
                    np.where(four[:, None], (2 * p0 + p1) // 3, (p0 + p1) // 2),
                    np.where(four[:, None], (p0 + 2 * p1) // 3, 0)], 1)
    idx = col[:, 4:8].astype(np.uint32)
    bits = idx[:, 0] | idx[:, 1] << 8 | idx[:, 2] << 16 | idx[:, 3] << 24
    sel = (bits[:, None] >> (2 * np.arange(16, dtype=np.uint32))) & 3
    out[:, :, :3] = np.take_along_axis(pal, sel[:, :, None].astype(np.int64).repeat(3, 2), 1)
    if fmt == 4:
        a0 = blk[:, 0].astype(np.int32)
        a1 = blk[:, 1].astype(np.int32)
        ab = np.zeros(len(blk), np.uint64)
        for k in range(6):
            ab |= blk[:, 2 + k].astype(np.uint64) << np.uint64(8 * k)
        asel = ((ab[:, None] >> (np.uint64(3) * np.arange(16, dtype=np.uint64))) & np.uint64(7)).astype(np.int64)
        apal = np.zeros((len(blk), 8), np.int32)
        apal[:, 0], apal[:, 1] = a0, a1
        big = a0 > a1
        for k in range(1, 7):
            apal[:, 1 + k] = np.where(big, ((7 - k) * a0 + k * a1) // 7, 0)
        for k in range(1, 5):
            apal[:, 1 + k] = np.where(big, apal[:, 1 + k], ((5 - k) * a0 + k * a1) // 5)
        apal[:, 6] = np.where(big, apal[:, 6], 0)
        apal[:, 7] = np.where(big, apal[:, 7], 255)
        out[:, :, 3] = np.take_along_axis(apal, asel, 1)
    else:
        out[:, :, 3] = 255
    img = out.reshape(bh, bw, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)
    return img[:h, :w]


def read_mip_bytes(path: str, mip: int = 0) -> tuple[bytes, int, int, int]:
    """raw (still block-compressed) bytes of one mip: (data, pixel format, width, height)"""
    d = open(path, "rb").read()
    fmt, w, h, _ = struct.unpack_from("<HHHH", d, 8)
    off, size, csize, idx, fileno, chunks = struct.unpack_from("<IIIBBH", d, 0x40 + 16 * mip)
    s = open(f"{path[:-len('.ftex')]}.{fileno}.ftexs", "rb").read()
    raw = bytearray()
    for c in range(chunks):
        cs, us, co = struct.unpack_from("<HHI", s, off + 8 * c)
        chunk = s[off + (co & 0x7FFFFFFF): off + (co & 0x7FFFFFFF) + cs]
        raw += chunk if co & 0x80000000 else zlib.decompress(chunk)
    return bytes(raw), fmt, max(1, w >> mip), max(1, h >> mip)


def read_ftex(path: str) -> tuple[np.ndarray, dict]:
    d = open(path, "rb").read()
    if d[:4] != b"FTEX":
        raise SystemExit(f"{path}: not an FTEX file")
    fmt, w, h, depth = struct.unpack_from("<HHHH", d, 8)
    mips = d[0x10]
    recs = [struct.unpack_from("<IIIBBH", d, 0x40 + 16 * i) for i in range(mips)]
    off, size, csize, idx, fileno, chunks = recs[0]
    base = path[:-len(".ftex")]
    s = open(f"{base}.{fileno}.ftexs", "rb").read()
    raw = bytearray()
    for c in range(chunks):
        cs, us, co = struct.unpack_from("<HHI", s, off + 8 * c)
        stored = co & 0x80000000
        chunk = s[off + (co & 0x7FFFFFFF): off + (co & 0x7FFFFFFF) + cs]
        raw += chunk if stored else zlib.decompress(chunk)
    if fmt == 0:
        img = np.frombuffer(bytes(raw[:w * h * 4]), np.uint8).reshape(h, w, 4)
    elif fmt in (2, 4):
        img = decode_bc(bytes(raw), w, h, fmt)
    else:
        raise SystemExit(f"{path}: pixel format {fmt} not handled")
    return img, {"format": fmt, "width": w, "height": h, "mips": mips, "top_mip_bytes": len(raw)}


def main() -> None:
    from PIL import Image, ImageDraw
    a = sys.argv[1:]
    if a and a[0] == "--sheet":
        out, files = a[1], a[2:]
        tiles = []
        for f in files:
            img, info = read_ftex(f)
            im = Image.fromarray(img, "RGBA")
            bg = Image.new("RGBA", im.size, (40, 60, 90, 255))
            bg.alpha_composite(im)
            bg.thumbnail((256, 256))
            tiles.append((os.path.basename(f), bg))
        cols = min(7, len(tiles))
        rows = (len(tiles) + cols - 1) // cols
        sheet = Image.new("RGB", (cols * 266, rows * 280), "white")
        dr = ImageDraw.Draw(sheet)
        for k, (n, t) in enumerate(tiles):
            x, y = (k % cols) * 266, (k // cols) * 280
            sheet.paste(t, (x + 5, y + 20))
            dr.text((x + 5, y + 4), n, fill=(0, 0, 0))
        sheet.save(out)
        print("wrote", out)
        return
    img, info = read_ftex(a[0])
    out = a[1] if len(a) > 1 else a[0][:-5] + ".png"
    Image.fromarray(img, "RGBA").save(out)
    print(out, info)


if __name__ == "__main__":
    main()
