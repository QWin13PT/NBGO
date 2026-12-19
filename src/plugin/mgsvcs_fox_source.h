// Fox's own shader source, taken at runtime from the bytecode the game hands to CreatePixelShader (ADR-0062 W3). Fox ships
// its shaders with SDBG debug info: the chunk holds the whole preprocessed HLSL as plain text (Shift-JIS comments),
// preceded by the file's path and followed by a symbol table (one line, no newline). Nothing of Fox's is kept in this
// repository: the plugin reads it from the player's own game, patches it, compiles it (mgsvcs_wall_relief.h).
// fox_patch_parallax puts the wall relief march into it (W4). Shared by the plugin and tests/emu/blinn_ps_emu.cpp.
// Needs only <string> and <string.h>.
#pragma once
#include <string.h>
#include <string>

// The HLSL text of a DXBC blob's SDBG chunk; 0 when the blob has none. The longest run without NUL bytes in the chunk is
// the main source (tools/dxbc_source.py); its first line is the file's path and its last line the symbol table.
static int fox_source_from_dxbc(const void* blob, size_t n, std::string& out)
{
    const unsigned char* b = (const unsigned char*)blob;
    if (b == NULL || n < 32 || memcmp(b, "DXBC", 4) != 0)
    {
        return 0;
    }
    unsigned count = 0;
    memcpy(&count, b + 28, 4);
    if (32 + (size_t)count * 4 > n)
    {
        return 0;
    }
    for (unsigned k = 0; k < count; ++k)
    {
        unsigned off = 0, size = 0;
        memcpy(&off, b + 32 + k * 4, 4);
        if ((size_t)off + 8 > n || memcmp(b + off, "SDBG", 4) != 0)
        {
            continue;
        }
        memcpy(&size, b + off + 4, 4);
        const unsigned char* c = b + off + 8;
        size_t len = (size_t)off + 8 + size <= n ? size : n - off - 8;
        size_t best = 0, bestAt = 0, run = 0;
        for (size_t i = 0; i <= len; ++i)
        {
            if (i == len || c[i] == 0)
            {
                if (run > best)
                {
                    best = run;
                    bestAt = i - run;
                }
                run = 0;
            }
            else
            {
                ++run;
            }
        }
        if (best < 200)
        {
            return 0;
        }
        std::string s((const char*)c + bestAt, best);
        size_t first = s.find('\n');
        size_t last = s.rfind('\n');
        if (first == std::string::npos || last == std::string::npos || last <= first)
        {
            return 0;
        }
        out = s.substr(first + 1, last - first);   // without the path line and the symbol table
        return 1;
    }
    return 0;
}

// The one place of `what` in s (0 when it is missing or there twice).
static int fox_source_once(const std::string& s, const char* what, size_t& at)
{
    at = s.find(what);
    return at != std::string::npos && s.find(what, at + 1) == std::string::npos;
}

// Wall relief (ADR-0062 W4): Fox's parallax node, a stub in its model shaders, becomes the march of
// src/shaders/custom/wall_relief_march.hlsli (`march`, pasted in front of the node). Three edits, each on text that
// must be there exactly once (else 0 and src unchanged):
//   the node's body       outUV = inTexcoord;  ->  outUV = WrParallaxUV(inTexcoord, inParallaxVec, inViewTS);
//   its call in ps_main   inParallaxVec = 0    ->  the tangent-space view ray (WrRay; WR_CALLSITE_PREP before it)
//                         inViewTS = 0         ->  the distance fade (WrFade)
// The call site's uv is assigned before both; ps_main has inVPos (VPOS) and inTangentToView. Amendment 5 (layered rock
// and cliff shaders): ps_main's "= inBaseUV.zw ;" and "= inSubUV.xy ;" reads, all after the call, take the march's
// shift (WR_DZW, WR_DSUB: zero for walls, which have no such reads); the march text is compiled with WR_MODE 1 / 2.
// Amendment 7: WR_ALBEDO_POST before Fox's G-buffer node (the rocks' crevice shading; empty for walls).
static int fox_patch_parallax(std::string& src, const std::string& march)
{
    static const char kNode[] = "inline void NGetParallaxUV(";
    static const char kBody[] = "outUV = inTexcoord;";
    static const char kUv[] = "NGetParallaxUV_getParallaxUV_inTexcoord = ";
    static const char kVec[] = "NGetParallaxUV_getParallaxUV_inParallaxVec = 0 ;";
    static const char kTs[] = "NGetParallaxUV_getParallaxUV_inViewTS = 0 ;";
    size_t node, uv, vec, ts, a, b;
    if (!fox_source_once(src, kNode, node) || !fox_source_once(src, kUv, uv) || !fox_source_once(src, kVec, vec) ||
        !fox_source_once(src, kTs, ts) || !fox_source_once(src, "in\tfloat4\tinVPos\t: VPOS", a) ||
        !fox_source_once(src, "in\tHTANGENT2VIEW\tinTangentToView\t: TEXCOORD5", b) || uv > vec || uv > ts)
    {
        return 0;
    }
    size_t body = src.find(kBody, node);
    size_t close = src.find('}', node);
    if (body == std::string::npos || close == std::string::npos || body > close || body > vec || body > ts)
    {
        return 0;
    }
    static const char kTsNew[] = "NGetParallaxUV_getParallaxUV_inViewTS = WrFade(inVPos) ;";
    // WR_CALLSITE_PREP / WR_HEIGHT_UV: nothing / the node's uv for walls; the layered shaders' uv sets and zw (march)
    static const char kVecNew[] =
        "WR_CALLSITE_PREP NGetParallaxUV_getParallaxUV_inParallaxVec = WrRay(inVPos, inTangentToView, WR_HEIGHT_UV) ;";
    std::string s = src;
    // layered shaders (amendment 5): ps_main's reads of the normal map's uv set and the layer's take the march's shift
    // too (after the node's call, so the shift is known; walls have none of these)
    const size_t main = s.find("void ps_main(");
    if (main == std::string::npos || main > vec || main > ts)
    {
        return 0;
    }
    static const struct { const char* from; const char* to; } kReads[] = {
        { "= inBaseUV.zw ;", "= inBaseUV.zw + WR_DZW ;" },
        { "= inSubUV.xy ;", "= inSubUV.xy + WR_DSUB ;" },
    };
    for (const auto& r : kReads)
    {
        for (size_t at = s.find(r.from, main); at != std::string::npos; at = s.find(r.from, at + strlen(r.to)))
        {
            if (at < vec || at < ts) return 0;   // read before the march: cannot take its shift
            s.replace(at, strlen(r.from), r.to);
        }
    }
    // amendment 7: WR_ALBEDO_POST (the rocks' crevice shading; nothing for walls) on the albedo Fox writes, just before
    // its G-buffer node (after the march: later than ts / vec, so their offsets stay good)
    static const char kGbuf[] = "NNormalGBufferOut( NNormalGBufferOut_ourGBuffer_Albedo,";
    size_t gb = 0;
    if (fox_source_once(s, kGbuf, gb) && gb > vec && gb > ts)
    {
        s.insert(gb, "WR_ALBEDO_POST ");
    }
    // back to front, so the earlier offsets stay good
    if (ts > vec)
    {
        s.replace(ts, strlen(kTs), kTsNew);
        s.replace(vec, strlen(kVec), kVecNew);
    }
    else
    {
        s.replace(vec, strlen(kVec), kVecNew);
        s.replace(ts, strlen(kTs), kTsNew);
    }
    s.replace(body, strlen(kBody), "outUV = WrParallaxUV(inTexcoord, inParallaxVec, inViewTS);");
    s.insert(node, march + "\n");
    src.swap(s);
    return 1;
}

// Road relief (ADR-0074): Fox's road decal shaders (NewTerrain_Decal / _DecalOrthogonal) have no parallax node. Their
// NMakeGBufferColor makes the road's uv (across and along the strip; the orthogonal variant from its texcoord) and then
// reads albedo, srm and normal at it: the march (`march`, compiled with WR_MODE 3) goes right before those reads, so all
// three move together. NMakeGBufferColor has no pixel position: ps_main keeps it in a static first. Three edits, each on
// text that must be there exactly once (else 0 and src unchanged).
static int fox_patch_road(std::string& src, const std::string& march)
{
    static const char kFn[] = "inline void NMakeGBufferColor(";
    static const char kRead[] = "albedoColor = TFetch2DH(inAlbedoTexture, inAlbedoSampler, uv.xy);";
    static const char kVPos[] = "inVPos = ToVPos4( inVPos ) ;";
    size_t fn, rd, vp, tv;
    if (!fox_source_once(src, kFn, fn) || !fox_source_once(src, kRead, rd) || !fox_source_once(src, kVPos, vp) ||
        !fox_source_once(src, "in\tTANGENT2VIEW\tinTangent2View\t: TEXCOORD5", tv) || fn > vp)
    {
        return 0;
    }
    const size_t line = src.rfind('\n', rd);   // the read's line: its declaration (half4) goes after the march
    if (line == std::string::npos || line < fn || rd > vp)
    {
        return 0;
    }
    std::string s = src;
    // back to front, so the earlier offsets stay good
    s.insert(vp + strlen(kVPos), " g_wrRoadVPos = inVPos ;");
    s.insert(line + 1, "\tuv = WrParallaxUV(uv, WrRay(g_wrRoadVPos, inTangent2View, uv), WrFade(g_wrRoadVPos));\n");
    s.insert(fn, march + "\nstatic float4 g_wrRoadVPos;\n");
    src.swap(s);
    return 1;
}
