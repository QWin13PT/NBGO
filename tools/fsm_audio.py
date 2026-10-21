"""Pull the embedded audio out of Fox demo streams (.fsm, cutscenes) and decode it.

A demo stream is a chain of chunks: 'SYS ' (header), 'DEMO' (animation), 'SND ' (audio), 'END '. The SND payloads,
joined in order, are one Wwise .wem (the first SND chunk has a 32-byte header, the others 16; found on
p61_000030.fsm, analysis/motorcycle_recon.md). The .wem is decoded with vgmstream-cli
(game_dumps/tools/vgmstream, local).
Usage: python tools/fsm_audio.py in.fsm [more.fsm ...]   -> <name>.wem / <name>.wav next to game_dumps/bike_cutscene/wem
"""
from __future__ import annotations

import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "game_dumps", "bike_cutscene", "wem")
VGM = os.path.join(ROOT, "game_dumps", "tools", "vgmstream", "vgmstream-cli.exe")


def extract(path: str) -> str | None:
    d = open(path, "rb").read()
    p, parts, first = 0, [], True
    while p < len(d) - 8:
        tag = d[p:p + 4]
        size = struct.unpack_from("<I", d, p + 4)[0]
        if tag == b"END " or size < 8:
            break
        if tag == b"SND ":
            parts.append(d[p + (32 if first else 16):p + size])
            first = False
        p += size
    blob = b"".join(parts)
    if blob[:4] != b"RIFF":
        print(os.path.basename(path), ": no audio (%d SND chunks)" % len(parts))
        return None
    size = struct.unpack_from("<I", blob, 4)[0]
    name = os.path.splitext(os.path.basename(path))[0]
    wem = os.path.join(OUT, name + ".wem")
    os.makedirs(OUT, exist_ok=True)
    open(wem, "wb").write(blob[:size + 8])
    wav = wem[:-4] + ".wav"
    r = subprocess.run([VGM, "-o", wav, wem], capture_output=True, text=True)
    info = [l for l in r.stdout.splitlines() if "channels" in l or "play duration" in l]
    print(os.path.basename(path), ":", "; ".join(info) if info else r.stdout[-200:])
    return wav


if __name__ == "__main__":
    for f in sys.argv[1:]:
        extract(f)
