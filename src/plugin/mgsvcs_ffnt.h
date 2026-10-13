// Fox FFNT font as a Dear ImGui font: the menu draws in MGSV's own UI typeface (font_def_ltn.ffnt).
// Format: pt-pc docs/formats/ui.md (LoreanXavier, MIT); MGSV's file matches it (FINDINGS "UI files").
// The .ffnt comes from the player's own game files ([menu] game_font); nothing of the game is in this repo.
//
// FFNT: "FXFT" header, entry table at 0x10 of {tag, offset, size}. GLYP: 16-byte header (+2 em, +6 count, +0xC pad),
// then 20-byte records sorted by code point. FTDT: 16-byte header (+1 log2 width, +2 log2 height), then one byte per
// texel; a glyph's pixels are bit (1 << layer). Glyph y is measured from the line top.
//
// Included once by mgsvcs_menu.h; ImGui 1.92 custom ImFontLoader (the documented replacement for custom glyph rects).

#include "imgui_internal.h"

struct FfntGlyph
{
    unsigned int cp;
    unsigned short x, y;
    unsigned char w, h, layer, advance, bearing;
    signed char top;
    unsigned short flags;
};

struct FfntFont
{
    unsigned char* file;
    const unsigned char* texels;
    int texW, texH;
    int em, pad;
    int baseline;  // font pixels from the line top to the baseline ('H' bottom)
    FfntGlyph* glyphs;
    int count;
};

static FfntFont g_ffnt = {};

static unsigned int ffnt_u32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned int)p[3] << 24); }
static unsigned short ffnt_u16(const unsigned char* p) { return (unsigned short)(p[0] | (p[1] << 8)); }

static const FfntGlyph* ffnt_find(const FfntFont* f, unsigned int cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (f->glyphs[mid].cp == cp)
        {
            return &f->glyphs[mid];
        }
        if (f->glyphs[mid].cp < cp)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }
    return NULL;
}

static void ffnt_free(FfntFont* f)
{
    free(f->file);
    free(f->glyphs);
    memset(f, 0, sizeof(*f));
}

// Reads and checks the whole file; 0 (with a log line) if it is not an FFNT we understand.
static int ffnt_load(FfntFont* f, const char* path)
{
    FILE* fp = NULL;
    long size = 0;
    unsigned int glypOff = 0, glypSize = 0, ftdtOff = 0, ftdtSize = 0;
    char line[300];

    memset(f, 0, sizeof(*f));
    if (fopen_s(&fp, path, "rb") != 0 || fp == NULL)
    {
        sprintf_s(line, sizeof(line), "mgsvcs_core: menu font: %s not found, using ImGui's font", path);
        log_core(line);
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 0x40 || size > 16 * 1024 * 1024 || (f->file = (unsigned char*)malloc((size_t)size)) == NULL ||
        fread(f->file, 1, (size_t)size, fp) != (size_t)size)
    {
        fclose(fp);
        ffnt_free(f);
        log_core("mgsvcs_core: menu font: read failed, using ImGui's font");
        return 0;
    }
    fclose(fp);

    const unsigned char* d = f->file;
    if (memcmp(d, "FXFT", 4) != 0)
    {
        ffnt_free(f);
        log_core("mgsvcs_core: menu font: not an FFNT (no FXFT), using ImGui's font");
        return 0;
    }
    for (int i = 0; i < d[6] && 0x10 + 12 * (i + 1) <= size; i++)
    {
        const unsigned char* e = d + 0x10 + 12 * i;
        if (memcmp(e, "GLYP", 4) == 0)
        {
            glypOff = ffnt_u32(e + 4);
            glypSize = ffnt_u32(e + 8);
        }
        else if (memcmp(e, "FTDT", 4) == 0)
        {
            ftdtOff = ffnt_u32(e + 4);
            ftdtSize = ffnt_u32(e + 8);
        }
    }
    if (glypOff == 0 || ftdtOff == 0 || (long)(glypOff + glypSize) > size || (long)(ftdtOff + ftdtSize) > size)
    {
        ffnt_free(f);
        log_core("mgsvcs_core: menu font: GLYP/FTDT missing or out of range, using ImGui's font");
        return 0;
    }
    f->em = d[glypOff + 2];
    f->pad = d[glypOff + 0xC];
    f->count = ffnt_u16(d + glypOff + 6);
    f->texW = 1 << d[ftdtOff + 1];
    f->texH = 1 << d[ftdtOff + 2];
    f->texels = d + ftdtOff + 16;
    if (f->em == 0 || f->count == 0 || 16u + 20u * (unsigned int)f->count > glypSize ||
        16u + (unsigned int)(f->texW * f->texH) > ftdtSize)
    {
        ffnt_free(f);
        log_core("mgsvcs_core: menu font: bad GLYP/FTDT sizes, using ImGui's font");
        return 0;
    }
    f->glyphs = (FfntGlyph*)calloc((size_t)f->count, sizeof(FfntGlyph));
    if (f->glyphs == NULL)
    {
        ffnt_free(f);
        return 0;
    }
    for (int i = 0; i < f->count; i++)
    {
        const unsigned char* r = d + glypOff + 16 + 20 * i;
        FfntGlyph* g = &f->glyphs[i];
        g->cp = ffnt_u32(r) & 0x0FFFFFFF;
        g->x = ffnt_u16(r + 4);
        g->y = ffnt_u16(r + 6);
        g->w = r[8];
        g->h = r[9];
        g->layer = r[10] & 7;
        g->advance = r[11];
        g->bearing = r[12];
        g->top = (signed char)r[13];
        g->flags = ffnt_u16(r + 14);
        if (g->x + g->w > f->texW || g->y + g->h > f->texH)
        {
            g->w = g->h = 0;  // outside the texture: keep the advance, draw nothing
        }
    }
    const FfntGlyph* H = ffnt_find(f, 'H');
    f->baseline = H != NULL ? f->pad + H->top + H->h : (f->em * 5) / 6;
    sprintf_s(line, sizeof(line), "mgsvcs_core: menu font: %s (%d glyphs, em %d, %dx%d)", path, f->count, f->em,
        f->texW, f->texH);
    log_core(line);
    return 1;
}

// Coverage of a glyph texel after the game's own 3x3 cache filter (1 2 1 / 2 4 2 / 1 2 1, /16; pt-pc ui.md), 0..1.
static float ffnt_texel(const FfntFont* f, const FfntGlyph* g, int x, int y)
{
    static const int k[3] = { 1, 2, 1 };
    int sum = 0;
    for (int j = -1; j <= 1; j++)
    {
        for (int i = -1; i <= 1; i++)
        {
            const int tx = x + i, ty = y + j;
            if (tx < 0 || ty < 0 || tx >= g->w || ty >= g->h)
            {
                continue;
            }
            if (f->texels[(g->y + ty) * f->texW + g->x + tx] & (1 << g->layer))
            {
                sum += k[i + 1] * k[j + 1];
            }
        }
    }
    return (float)sum / 16.0f;
}

static bool ffnt_src_init(ImFontAtlas*, ImFontConfig* src)
{
    src->FontLoaderData = &g_ffnt;
    return g_ffnt.glyphs != NULL;
}

static bool ffnt_contains(ImFontAtlas*, ImFontConfig* src, ImWchar cp)
{
    return ffnt_find((const FfntFont*)src->FontLoaderData, cp) != NULL;
}

// ImGui's font size is the line height: one FFNT line is em + 2 pad font pixels.
static float ffnt_scale(const FfntFont* f, const ImFontBaked* baked)
{
    return baked->Size / (float)(f->em + 2 * f->pad);
}

static bool ffnt_baked_init(ImFontAtlas*, ImFontConfig* src, ImFontBaked* baked, void*)
{
    const FfntFont* f = (const FfntFont*)src->FontLoaderData;
    if (!src->MergeMode)
    {
        const float s = ffnt_scale(f, baked);
        baked->Ascent = ImCeil(f->baseline * s);
        baked->Descent = -ImFloor((f->em + 2 * f->pad - f->baseline) * s);
    }
    return true;
}

static bool ffnt_load_glyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked, void*, ImWchar cp,
    ImFontGlyph* out_glyph, float* out_advance_x)
{
    const FfntFont* f = (const FfntFont*)src->FontLoaderData;
    const FfntGlyph* g = ffnt_find(f, cp);
    if (g == NULL)
    {
        return false;
    }
    const float s = ffnt_scale(f, baked);
    const int padsOff = (g->flags & 1) + ((g->flags >> 1) & 1);
    const float advance = (float)(g->advance + 2 * f->pad - padsOff * f->pad) * s;
    if (out_advance_x != NULL)
    {
        *out_advance_x = advance;
        return true;
    }
    out_glyph->Codepoint = cp;
    out_glyph->AdvanceX = advance;
    if (g->w == 0 || g->h == 0)
    {
        return true;
    }

    // Resample the 1-bit glyph (em 60 px) to the baked size: 4 x 4 bilinear taps per output pixel, so it reads
    // smooth both shrunk (menu sizes) and enlarged (4K). One spare pixel each side holds the filtered edge.
    const float density = src->RasterizerDensity * baked->RasterizerDensity;
    const float rs = s * density;
    const int w = (int)ImCeil(g->w * rs) + 2;
    const int h = (int)ImCeil(g->h * rs) + 2;
    ImFontAtlasRectId pack_id = ImFontAtlasPackAddRect(atlas, w, h);
    if (pack_id == ImFontAtlasRectId_Invalid)
    {
        return false;
    }
    ImTextureRect* r = ImFontAtlasPackGetRect(atlas, pack_id);
    ImFontAtlasBuilder* builder = atlas->Builder;
    builder->TempBuffer.resize(w * h);
    unsigned char* px = builder->TempBuffer.Data;
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            float acc = 0.0f;
            for (int sy = 0; sy < 4; sy++)
            {
                for (int sx = 0; sx < 4; sx++)
                {
                    // output pixel (x, y) covers glyph texels [(x - 1) / rs, x / rs)
                    const float gx = ((float)x - 1.0f + (sx + 0.5f) * 0.25f) / rs - 0.5f;
                    const float gy = ((float)y - 1.0f + (sy + 0.5f) * 0.25f) / rs - 0.5f;
                    const int ix = (int)ImFloor(gx), iy = (int)ImFloor(gy);
                    const float fx = gx - ix, fy = gy - iy;
                    const float a = ffnt_texel(f, g, ix, iy) * (1 - fx) + ffnt_texel(f, g, ix + 1, iy) * fx;
                    const float b = ffnt_texel(f, g, ix, iy + 1) * (1 - fx) + ffnt_texel(f, g, ix + 1, iy + 1) * fx;
                    acc += a * (1 - fy) + b * fy;
                }
            }
            px[y * w + x] = (unsigned char)ImClamp((int)(acc / 16.0f * 255.0f + 0.5f), 0, 255);
        }
    }
    const float x0 = (f->pad + g->bearing) * s - 1.0f / density;
    const float y0 = (f->pad + g->top) * s - 1.0f / density;
    out_glyph->X0 = x0;
    out_glyph->Y0 = y0;
    out_glyph->X1 = x0 + w / density;
    out_glyph->Y1 = y0 + h / density;
    out_glyph->Visible = true;
    out_glyph->PackId = pack_id;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out_glyph, r, px, ImTextureFormat_Alpha8, w);
    return true;
}

static const ImFontLoader* ffnt_loader(void)
{
    static ImFontLoader loader;
    loader.Name = "fox_ffnt";
    loader.FontSrcInit = ffnt_src_init;
    loader.FontSrcContainsGlyph = ffnt_contains;
    loader.FontBakedInit = ffnt_baked_init;
    loader.FontBakedLoadGlyph = ffnt_load_glyph;
    return &loader;
}

// Adds the FFNT as the menu's main font with ImGui's own font merged in for any character it lacks
// (the Latin menu font has 186). 0 if the file is missing or bad: ImGui's default font stays.
static int ffnt_add_menu_font(const char* path, float size_px)
{
    if (!ffnt_load(&g_ffnt, path))
    {
        return 0;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig cfg;
    cfg.FontData = g_ffnt.file;
    cfg.FontDataSize = 1;
    cfg.FontDataOwnedByAtlas = false;
    cfg.FontLoader = ffnt_loader();
    cfg.SizePixels = size_px;
    strcpy_s(cfg.Name, sizeof(cfg.Name), "MGSV font_def_ltn");
    ImFont* font = io.Fonts->AddFont(&cfg);
    if (font == NULL)
    {
        ffnt_free(&g_ffnt);
        log_core("mgsvcs_core: menu font: ImGui rejected it, using ImGui's font");
        return 0;
    }
    ImFontConfig fallback;
    fallback.MergeMode = true;
    io.Fonts->AddFontDefaultVector(&fallback);
    io.FontDefault = font;
    return 1;
}
