"""Approval gallery for the parallax candidates tools/surface_scan.py scored: one self-contained HTML page (thumbnails
inlined) with a tick box per normal map, grouped (walls and buildings first), and a button that copies the ticked
names. The page holds game textures: it stays in scratch, never the repo, never published.

Usage: python -I tools/surface_gallery.py <scan folder> <out.html> [pre-tick score, default 0.40]
"""
from __future__ import annotations

import base64
import html
import json
import os
import re
import sys

GROUPS = [
    ("walls", "Walls and buildings", True,
     "wall buld cncr blck crnr msnr tnwl hutt gate fndt pllr brdg mudd roof flor chmn star stfr wtct wttw sttw".split()),
    ("rock", "Rock, cliff and rubble", False, "clff rock rbbl clod grvl".split()),
    ("ground", "Ground and roads", False, "grnd road rivr pddl soil slop swmp".split()),
]
TECH = {"fox3DDF_Blin_LNM": "Blinn", "fox3DDF_Blin_NC_LNM": "Blinn two-sided", "fox3DDF_Blin_SubNorm_LNM": "Blinn + detail normal",
        "fox3DDF_Blin_SubNorm_NC_LNM": "Blinn + detail normal, two-sided", "fox3DDF_Blin_2MT_LNM": "Blinn 2 materials",
        "fox3DDF_Blin_3MT_LNM": "Blinn 3 materials", "18ecaba1dbcf": "Blinn variant (name unresolved)"}


def stem(asset: str) -> str:
    n = re.sub(r"^(cm_)?(afgh|mafr)_", "", asset.split("/")[-1])
    m = re.match(r"[a-z]+", n)
    return m.group(0) if m else ""


def words(x: dict) -> str:
    d = x["depth"]
    depth = "deep" if d >= 8 else ("medium" if d >= 4 else "shallow")
    edges = "crisp edges" if x["crisp"] >= 0.35 else ("some edges" if x["crisp"] >= 0.15 else "soft")
    grid = ", regular courses" if x["lines"] >= 0.3 and x["grid"] >= 0.7 else ""
    return "%s, %s%s" % (depth, edges, grid)


def tech(x: dict) -> str:
    t = list(x["techniques"].items())
    if not t:
        return "no model found"
    k = t[0][0]
    if k in TECH:
        name = TECH[k]
    elif k.startswith("fox3DDF") or k.startswith("tpp3DDF"):
        name = k
    else:
        name = "layered or other (%s)" % k[:6]
    return "%s; %d models" % (name, x["models"])


def img(path: str) -> str:
    if not os.path.exists(path):
        return ""
    return "data:image/jpeg;base64," + base64.b64encode(open(path, "rb").read()).decode("ascii")


def main(scan: str, out: str, tick: float = 0.40) -> None:
    rows = [x for x in json.load(open(os.path.join(scan, "scan.json"))) if x["repeats"]]
    parts = []
    total = 0
    for key, title, pretick, stems in GROUPS:
        sel = sorted((x for x in rows if stem(x["asset"]) in stems), key=lambda x: -x["score"])
        total += len(sel)
        cards = []
        for x in sel:
            name = x["asset"].split("/")[-1][:-4]
            checked = " checked" if pretick and x["score"] >= tick else ""
            a = img(os.path.join(scan, "thumbs", "%d_a.jpg" % x["id"]))
            r = img(os.path.join(scan, "thumbs", "%d_r.jpg" % x["id"]))
            cards.append(
                '<label class="card"><input type="checkbox" data-asset="%s"%s>'
                '<div class="pics">%s<img src="%s" alt="height"></div>'
                '<div class="name">%s</div><div class="meta">score %.2f &middot; %s</div><div class="meta">%s</div></label>' % (
                    html.escape(x["asset"]), checked,
                    ('<img src="%s" alt="colour">' % a) if a else '<div class="nocol">no colour map</div>', r,
                    html.escape(name), x["score"], html.escape(words(x)), html.escape(tech(x))))
        parts.append('<section><h2>%s <span class="count" data-group="%s"></span></h2><p class="hint">%s</p><div class="grid" id="%s">%s</div></section>' % (
            html.escape(title), key, "Ticked: score %.2f and up." % tick if pretick else "None ticked: tick the ones you want.",
            key, "".join(cards)))
    page = """<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Wall Relief Picks</title><style>
:root{--bg:#f6f5f2;--fg:#1d1d1b;--card:#fff;--muted:#6b6a66;--line:#e2e0da;--accent:#b5541c}
@media (prefers-color-scheme: dark){:root:not([data-theme="light"]){--bg:#171716;--fg:#ecebe7;--card:#22221f;--muted:#a3a19b;--line:#33322e;--accent:#e08a4f}}
:root[data-theme="dark"]{--bg:#171716;--fg:#ecebe7;--card:#22221f;--muted:#a3a19b;--line:#33322e;--accent:#e08a4f}
body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.4 system-ui,sans-serif}
header{position:sticky;top:0;background:var(--bg);border-bottom:1px solid var(--line);padding:12px 16px;z-index:2;display:flex;gap:12px;flex-wrap:wrap;align-items:center}
header h1{font-size:18px;margin:0 12px 0 0}button{background:var(--accent);color:#fff;border:0;border-radius:6px;padding:8px 14px;font-weight:600;cursor:pointer}
button.ghost{background:transparent;color:var(--fg);border:1px solid var(--line)}
main{padding:0 16px 40px}h2{font-size:16px;margin:24px 0 4px}.hint{color:var(--muted);margin:0 0 10px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(250px,1fr));gap:10px}
.card{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:8px;display:block;cursor:pointer;position:relative}
.card input{position:absolute;top:12px;left:12px;width:18px;height:18px;accent-color:var(--accent)}
.card:has(input:checked){outline:2px solid var(--accent)}
.pics{display:grid;grid-template-columns:1fr 1fr;gap:4px}.pics img,.nocol{width:100%;aspect-ratio:1;object-fit:cover;border-radius:4px;background:var(--line)}
.nocol{display:flex;align-items:center;justify-content:center;color:var(--muted);font-size:12px}
.name{font-weight:600;margin-top:6px;word-break:break-all}.meta{color:var(--muted);font-size:12px}
textarea{width:100%;min-height:90px;margin-top:8px;font:12px monospace;background:var(--card);color:var(--fg);border:1px solid var(--line)}
#out{display:none;padding:0 16px}</style></head><body>
<header><h1>Wall relief picks</h1><span id="total"></span><button id="copy">Copy my picks</button>
<button class="ghost" id="none">Untick all</button><span class="meta">Left: the texture's colour. Right: the height rebuilt from its normal map (what POM would carve).</span></header>
<div id="out"><textarea id="txt" readonly></textarea></div><main>""" + "".join(parts) + """</main><script>
const boxes=[...document.querySelectorAll('input[type=checkbox]')];
function upd(){document.getElementById('total').textContent=boxes.filter(b=>b.checked).length+' of '+boxes.length+' ticked';
document.querySelectorAll('.count').forEach(c=>{const g=document.getElementById(c.dataset.group);const bs=[...g.querySelectorAll('input')];
c.textContent='('+bs.filter(b=>b.checked).length+' of '+bs.length+')'});}
boxes.forEach(b=>b.addEventListener('change',upd));upd();
document.getElementById('none').onclick=()=>{boxes.forEach(b=>b.checked=false);upd()};
document.getElementById('copy').onclick=async()=>{const t=boxes.filter(b=>b.checked).map(b=>b.dataset.asset.split('/').pop()).join('\\n');
const o=document.getElementById('out'),x=document.getElementById('txt');o.style.display='block';x.value='WALL RELIEF PICKS\\n'+t;x.select();
try{await navigator.clipboard.writeText(x.value)}catch(e){}};
</script></body></html>"""
    open(out, "w", encoding="utf-8").write(page)
    print("%d candidates -> %s (%.1f MB)" % (total, out, os.path.getsize(out) / 1e6))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], float(sys.argv[3]) if len(sys.argv) > 3 else 0.40)
