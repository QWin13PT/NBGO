"""Second relief picker (2026-10-29, human: "there are still several textures and decals that arent 3d ... build the html
page again for me to select ... mention the ones that we already did"). Same scan as tools/surface_gallery.py (the
10-23 wall picker), every normal map this time: walls and buildings, decals (Fox's model decal shader), rocks and cliffs,
ground and road models, everything else, plus the terrain's own decals (roads, tracks) as one choice. What is 3D already
comes first: the terrain (ground detail), the 74 wall picks (3D Walls), Afghan rocks and cliffs (3D Rocks), and what was
archived. Each card says whether today's wall shader patch can carry it (the Fox shaders 3D Walls patches) or whether
another of Fox's shaders has to be patched first. One self-contained HTML page (thumbnails inlined): it holds game
textures, so it stays in scratch, never the repo, never published.

Usage: python -I tools/relief_gallery.py <scan folder> <picks.txt> <out.html>
"""
from __future__ import annotations

import html
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import surface_gallery as sg  # noqa: E402  (stem, words, img; the 10-23 groups)

# the techniques whose runtime shaders 3D Walls patches (mgsvcs_wall_relief.h kWallReliefPs, families 0-2): a picked
# texture drawn by them is marched; 18ecaba1dbcf = fox3ddf_blin_decal (analysis/surface_relief_scan.md)
WALL_TECH = {"fox3DDF_Blin_LNM": "Blinn", "fox3DDF_Blin_NC_LNM": "Blinn two-sided",
             "fox3DDF_Blin_SubNorm_LNM": "Blinn + detail normal", "18ecaba1dbcf": "decal"}
DECAL = "18ecaba1dbcf"
GROUPS = [
    ("walls", "Walls and buildings", "wall buld cncr blck crnr msnr tnwl hutt gate fndt pllr brdg mudd roof flor chmn star "
     "stfr wtct wttw sttw tnrf wndw door clng".split(),
     "Brick, stone, plaster, concrete, tin. Not ticked on the 10-23 page, or not shown there (it had tiling textures only)."),
    ("decals", "Decals on walls, roads and ground models", None,
     "Drawn with Fox's model decal shader: stains, cracks, patches and dirt laid over another surface. 3D Walls already "
     "patches that shader, so any of these can be added to the list."),
    ("rock", "Rock, cliff, rubble and gravel", "clff rock rbbl clod grvl ston".split(),
     "3D Rocks (WIP) already marches every rock and cliff drawn by Fox's two Afghan rock shaders, whatever the texture "
     "(weak: \"not much noticeable\"). Africa's rock shaders and the plain Blinn ones below are not covered."),
    ("ground", "Ground and road models", "grnd road rivr pddl soil slop swmp sndb".split(),
     "Meshes lying on the ground (road pieces, river beds, sandbags). The terrain itself is 3D already (ground detail)."),
    ("other", "Everything else (metal, wood, props)", [], "Machines, tanks, pipes, fences, crates, cloth."),
]
TECH_NAMES = dict(sg.TECH, **{DECAL: "decal"})


def basename(asset: str) -> str:
    return asset.split("/")[-1]


def region(asset: str) -> str:
    n = basename(asset)
    return "Afghanistan" if "afgh" in n or "/afghanistan/" in asset else ("Africa" if "mafr" in n or "/middle_africa/" in asset else "")


def group_of(x: dict) -> str:
    t = x["techniques"]
    if t and max(t, key=t.get) == DECAL:
        return "decals"
    s = sg.stem(x["asset"])
    for key, _, stems, _ in GROUPS:
        if stems and s in stems:
            return key
    return "other"


def coverage(x: dict) -> tuple[float, str]:
    """Share of the texture's material uses drawn by a shader 3D Walls patches, and a line saying so."""
    t = x["techniques"]
    n = sum(t.values())
    if not n:
        return 0.0, "no model found that uses it"
    ok = sum(v for k, v in t.items() if k in WALL_TECH)
    share = ok / n
    other = sorted({TECH_NAMES.get(k, "layered or other") for k in t if k not in WALL_TECH})
    if share >= 0.999:
        return share, "3D Walls can carry it (%s)" % ", ".join(sorted({WALL_TECH[k] for k in t}))
    if share > 0.0:
        return share, "3D Walls can carry %d %% of its uses; the rest needs %s patched" % (round(share * 100), ", ".join(other))
    return 0.0, "needs another of Fox's shaders patched first (%s)" % ", ".join(other)


def card(x: dict, scan: str, done: bool, seen: bool) -> str:
    name = basename(x["asset"])[:-4]
    a = sg.img(os.path.join(scan, "thumbs", "%d_a.jpg" % x["id"]))
    r = sg.img(os.path.join(scan, "thumbs", "%d_r.jpg" % x["id"]))
    share, cov = coverage(x)
    if group_of(x) == "rock" and share < 0.999:
        # 3D Rocks goes by shader, not by texture; the technique hashes of its two shaders are not resolved in the scan
        cov += ("; if that is one of the two Afghan layered rock shaders, 3D Rocks already marches it"
                if region(x["asset"]) == "Afghanistan" else "; Africa's layered rock shaders are not patched yet")
    tiles ="tiles" if x["repeats"] else "does not tile (trim / unique: the height build may seam)"
    badge = '<span class="badge done">3D now: 3D Walls</span>' if done else (
        '<span class="badge seen">on the 10-23 page, not ticked</span>' if seen else "")
    box = "" if done else '<input type="checkbox" data-asset="%s">' % html.escape(basename(x["asset"]))
    cls = "card done" if done else ("card" + (" hard" if share == 0.0 else ""))
    return ('<label class="%s">%s<div class="pics">%s<img src="%s" alt="height"></div><div class="name">%s</div>'
            '<div class="meta">%s &middot; %s &middot; %s</div><div class="meta">%s</div><div class="meta">%d models</div>%s</label>') % (
        cls, box, ('<img src="%s" alt="colour">' % a) if a else '<div class="nocol">no colour map</div>', r,
        html.escape(name), html.escape(region(x["asset"]) or "?"), html.escape(sg.words(x)), html.escape(tiles),
        html.escape(cov), x["models"], badge)


def main(scan: str, picks_file: str, out: str) -> None:
    rows = json.load(open(os.path.join(scan, "scan.json")))
    picks = {ln.strip() for ln in open(picks_file, encoding="utf-8") if ln.strip() and not ln.startswith("#")}
    old_stems = {s for _, _, _, stems in sg.GROUPS for s in stems}
    done = [x for x in rows if basename(x["asset"]) in picks]
    # the 10-23 page: tiling textures of its three groups (walls, rock, ground)
    seen = {x["id"] for x in rows if x["repeats"] and sg.stem(x["asset"]) in old_stems}
    rest = [x for x in rows if basename(x["asset"]) not in picks]

    order = lambda x: (-x["repeats"], -coverage(x)[0], -x["score"])  # noqa: E731  tiling first, then carried, then score
    done.sort(key=lambda x: -x["score"])
    done_cards = "".join(card(x, scan, True, False) for x in done)
    parts = []
    total = 0
    for key, title, _, hint in GROUPS:
        sel = sorted((x for x in rest if group_of(x) == key), key=order)
        total += len(sel)
        cards = "".join(card(x, scan, False, x["id"] in seen) for x in sel)
        n_ok = sum(1 for x in sel if coverage(x)[0] > 0.0)
        body = ('<section><h2>%s <span class="count" data-group="%s"></span></h2><p class="hint">%s %d of %d can be carried '
                'by today\'s 3D Walls patch (at least partly); the others are greyed a little.</p><div class="grid" id="%s">%s'
                '</div></section>') % (html.escape(title), key, html.escape(hint), n_ok, len(sel), key, cards)
        if key == "other":
            body = '<details><summary>%s (%d, folded)</summary>%s</details>' % (html.escape(title), len(sel), body)
        parts.append(body)
    terrain_decal = ('<section><h2>Roads and tracks on the terrain <span class="count" data-group="tdecal"></span></h2>'
                     '<p class="hint">Fox\'s terrain decals (dirt roads, tyre tracks, paths) are drawn over the ground with '
                     'their own shader. Today the ground detail is flattened under them on purpose, so roads stay smooth. '
                     'Not in the texture scan (they live with the terrain), so one choice for all of them.</p>'
                     '<div class="grid" id="tdecal"><label class="card wide"><input type="checkbox" '
                     'data-asset="TERRAIN_DECALS"><div class="name">Give roads and tracks their own relief</div>'
                     '<div class="meta">Ruts, stones and wheel tracks from the decal\'s own normal map, instead of a flat '
                     'strip. Needs Fox\'s terrain decal shader patched (new work, like the walls).</div></label></div></section>')

    page = """<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Relief Picks 2</title><style>
:root{--bg:#f6f5f2;--fg:#1d1d1b;--card:#fff;--muted:#6b6a66;--line:#e2e0da;--accent:#b5541c;--ok:#2f7d4f;--okbg:#e3f1e8;--seen:#7a6a2a;--seenbg:#f3eed9}
@media (prefers-color-scheme: dark){:root:not([data-theme="light"]){--bg:#171716;--fg:#ecebe7;--card:#22221f;--muted:#a3a19b;--line:#33322e;--accent:#e08a4f;--ok:#7fd3a0;--okbg:#1f3328;--seen:#d9c77f;--seenbg:#33301f}}
:root[data-theme="dark"]{--bg:#171716;--fg:#ecebe7;--card:#22221f;--muted:#a3a19b;--line:#33322e;--accent:#e08a4f;--ok:#7fd3a0;--okbg:#1f3328;--seen:#d9c77f;--seenbg:#33301f}
body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.45 system-ui,sans-serif}
header{position:sticky;top:0;background:var(--bg);border-bottom:1px solid var(--line);padding:12px 16px;z-index:2;display:flex;gap:12px;flex-wrap:wrap;align-items:center}
header h1{font-size:18px;margin:0 12px 0 0}button{background:var(--accent);color:#fff;border:0;border-radius:6px;padding:8px 14px;font-weight:600;cursor:pointer}
button.ghost{background:transparent;color:var(--fg);border:1px solid var(--line)}
main{padding:0 16px 40px;max-width:1800px}h2{font-size:16px;margin:28px 0 4px}.hint{color:var(--muted);margin:0 0 10px;max-width:900px}
.done-box{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:12px 16px;margin-top:16px;max-width:1100px}
.done-box h2{margin:0 0 8px}.done-box ul{margin:0;padding-left:18px}.done-box li{margin:3px 0}
.tag{display:inline-block;font-size:11px;font-weight:600;border-radius:4px;padding:1px 6px;margin-right:4px}
.tag.ok{background:var(--okbg);color:var(--ok)}.tag.arch{background:var(--line);color:var(--muted)}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(240px,1fr));gap:10px}
.card{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:8px;display:block;cursor:pointer;position:relative}
.card.hard{opacity:.72}.card.done{cursor:default;border-color:var(--ok)}.card.wide{max-width:520px}
.card input{position:absolute;top:12px;left:12px;width:18px;height:18px;accent-color:var(--accent)}
.card:has(input:checked){outline:2px solid var(--accent);opacity:1}
.pics{display:grid;grid-template-columns:1fr 1fr;gap:4px}.pics img,.nocol{width:100%;aspect-ratio:1;object-fit:cover;border-radius:4px;background:var(--line)}
.nocol{display:flex;align-items:center;justify-content:center;color:var(--muted);font-size:12px}
.name{font-weight:600;margin-top:6px;word-break:break-all}.meta{color:var(--muted);font-size:12px}
.badge{display:inline-block;margin-top:6px;font-size:11px;font-weight:600;border-radius:4px;padding:2px 6px}
.badge.done{background:var(--okbg);color:var(--ok)}.badge.seen{background:var(--seenbg);color:var(--seen)}
details>summary{cursor:pointer;font-size:16px;font-weight:600;margin:28px 0 4px}
textarea{width:100%;min-height:110px;margin-top:8px;font:12px monospace;background:var(--card);color:var(--fg);border:1px solid var(--line)}
#out{display:none;padding:0 16px}</style></head><body>
<header><h1>Relief picks 2</h1><span id="total"></span><button id="copy">Copy my picks</button>
<button class="ghost" id="none">Untick all</button><span class="meta">Left: the texture's colour. Right: the height rebuilt from its normal map (what the relief would carve).</span></header>
<div id="out"><textarea id="txt" readonly></textarea></div><main>
<div class="done-box"><h2>Already 3D</h2><ul>
<li><span class="tag ok">in game</span><b>The terrain</b>: every ground layer (sand, soil, pebbles, river banks), WORLD &gt; Ground detail (tessellation or POM). Roads and tracks on it stay flat on purpose.</li>
<li><span class="tag ok">in game</span><b>Walls</b>: the 74 textures you ticked on 10-23 (shown below), WORLD &gt; 3D Walls (WIP).</li>
<li><span class="tag ok">in game</span><b>Afghan rocks and cliffs</b>: Fox's two Afghan rock shaders, WORLD &gt; 3D Rocks (WIP). Weak (you found it not much noticeable).</li>
<li><span class="tag arch">archived</span>Rock crevice shading, rock tessellation, terrain blending (rock feet into the ground): off, kept in the developer tools.</li>
</ul></div>
<details><summary>The walls already 3D (@@NDONE@@ shown)</summary><p class="hint">Ticked on 10-23, live in 3D Walls. Nothing to do here.</p><div class="grid">@@DONE@@</div></details>
""".replace("@@NDONE@@", str(len(done))).replace("@@DONE@@", done_cards) + terrain_decal + "".join(parts) + """</main><script>
const boxes=[...document.querySelectorAll('input[type=checkbox]')];
function upd(){document.getElementById('total').textContent=boxes.filter(b=>b.checked).length+' of '+boxes.length+' ticked';
document.querySelectorAll('.count').forEach(c=>{const g=document.getElementById(c.dataset.group);if(!g)return;const bs=[...g.querySelectorAll('input')];
c.textContent='('+bs.filter(b=>b.checked).length+' of '+bs.length+')'});}
boxes.forEach(b=>b.addEventListener('change',upd));upd();
document.getElementById('none').onclick=()=>{boxes.forEach(b=>b.checked=false);upd()};
document.getElementById('copy').onclick=async()=>{const t=boxes.filter(b=>b.checked).map(b=>b.dataset.asset).join('\\n');
const o=document.getElementById('out'),x=document.getElementById('txt');o.style.display='block';x.value='RELIEF PICKS 2\\n'+t;x.select();
try{await navigator.clipboard.writeText(x.value)}catch(e){}};
</script></body></html>"""
    open(out, "w", encoding="utf-8").write(page)
    print("%d done + %d to pick -> %s (%.1f MB)" % (len(done), total, out, os.path.getsize(out) / 1e6))
    for key, title, _, _ in GROUPS:
        sel = [x for x in rest if group_of(x) == key]
        print("  %-7s %4d (tiling %d, carried by 3D Walls %d)" % (key, len(sel), sum(x["repeats"] for x in sel),
                                                                sum(coverage(x)[0] > 0 for x in sel)))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3])
