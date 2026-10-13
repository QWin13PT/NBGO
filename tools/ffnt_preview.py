# Render sample text with a Fox FFNT font, to check the decoder (format: pt-pc docs/formats/ui.md, MIT).
# Fonts come from your own unpacked game files (game_dumps/, gitignored); never commit the output PNG.
import struct, sys
from PIL import Image
d = open(sys.argv[1], 'rb').read()
ents = {struct.unpack_from('<4s', d, 0x10 + 12*i)[0]: struct.unpack_from('<II', d, 0x14 + 12*i) for i in range(d[6])}
go, _ = ents[b'GLYP']; to, _ = ents[b'FTDT']
em, cnt, pad = d[go+2], struct.unpack_from('<H', d, go+6)[0], d[go+0xC]
W, H = 1 << d[to+1], 1 << d[to+2]
tex = d[to+16:to+16+W*H]
glyphs = {}
for k in range(cnt):
    cp, x, y, w, h, layer, adv, bear, top, fl, _ = struct.unpack_from('<IHHBBBBBbHI', d, go+16+20*k)
    glyphs[chr(cp & 0xFFFFFFF)] = (x, y, w, h, layer, adv, bear, top)
lines = ["METAL GEAR SOLID V", "PHOTO MODE  -  Time of day 06:30", "Focus distance 2.5 m   Aperture f/2.8"]
lh = em + 2*pad + 10
img = Image.new('L', (1400, lh*len(lines) + 20), 0)
for li, text in enumerate(lines):
    pen = 10
    for ch in text:
        if ch not in glyphs: pen += em//3; continue
        x, y, w, h, layer, adv, bear, top = glyphs[ch]
        g = Image.new('L', (max(w,1), max(h,1)))
        g.putdata([255 if tex[(y+j)*W + x+i] & (1 << layer) else 0 for j in range(h) for i in range(w)])
        img.paste(g, (pen + pad + bear, 10 + li*lh + pad + top))
        pen += adv + 2*pad
img.save(sys.argv[2]); print('saved', img.size, len(glyphs), 'glyphs')
