// The menu's title: the NBGO logo (the website's logo.svg, baked by tools/make_logo_header.py) in place of the "NBGO"
// text, with the game's chromatic copies (mgsvcs_photo.h ph_title). The 256 px alpha is area-filtered on the CPU to the
// exact height drawn, so it stays sharp at any resolution (ImGui's sampler reads mip 0 only); made again only when the
// menu scale changes. Render thread, inside the ImGui frame (menu lock held).

#include "mgsvcs_logo_data.h"

static ID3D11ShaderResourceView* g_logoSrv = NULL;
static int g_logoTexW = 0;
static int g_logoTexH = 0;      // the height the texture was made for; 0 = none yet
static int g_logoFailed = 0;    // the texture could not be made: the text title stays

// one axis of an area (box) filter: n source samples -> m, `count` lines `stride` apart
static void logo_box(const float* src, int n, int srcStep, int srcStride, float* dst, int m, int dstStep, int dstStride,
    int count)
{
    const float scale = (float)n / (float)m;
    for (int line = 0; line < count; ++line)
    {
        const float* s = src + line * srcStride;
        float* d = dst + line * dstStride;
        for (int j = 0; j < m; ++j)
        {
            const float x0 = j * scale;
            const float x1 = (j + 1) * scale;
            float sum = 0.0f;
            for (int i = (int)x0; i < n && (float)i < x1; ++i)
            {
                const float lo = (float)i > x0 ? (float)i : x0;
                const float hi = (float)(i + 1) < x1 ? (float)(i + 1) : x1;
                sum += s[i * srcStep] * (hi - lo);
            }
            d[j * dstStep] = sum / scale;
        }
    }
}

static int logo_make(int h)
{
    const int W = kNbgoLogoW;
    const int H = kNbgoLogoH;
    const int w = (h * W + H / 2) / H;
    if (h < 4 || h > H || w < 4 || g_menuImmediate == NULL)
    {
        return 0;
    }
    std::vector<float> full((size_t)W * H, 0.0f);
    size_t at = 0;
    for (size_t k = 0; k + 1 < sizeof(kNbgoLogoRle) && at < full.size(); k += 2)
    {
        const float v = kNbgoLogoRle[k + 1] / 255.0f;
        for (int c = 0; c < kNbgoLogoRle[k] && at < full.size(); ++c)
        {
            full[at++] = v;
        }
    }
    std::vector<float> wide((size_t)w * H);
    std::vector<float> fit((size_t)w * h);
    logo_box(full.data(), W, 1, W, wide.data(), w, 1, w, H);       // rows
    logo_box(wide.data(), H, w, 1, fit.data(), h, w, 1, w);      // columns
    std::vector<UINT> px((size_t)w * h);
    for (size_t i = 0; i < px.size(); ++i)
    {
        const float a = fit[i] < 0.0f ? 0.0f : (fit[i] > 1.0f ? 1.0f : fit[i]);
        px[i] = 0x00FFFFFFu | ((UINT)(a * 255.0f + 0.5f) << 24);   // white; the draw colour tints it
    }

    ID3D11Device* dev = NULL;
    g_menuImmediate->GetDevice(&dev);
    if (dev == NULL)
    {
        return 0;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { px.data(), (UINT)w * 4, 0 };
    ID3D11Texture2D* tex = NULL;
    HRESULT hr = dev->CreateTexture2D(&d, &init, &tex);
    if (SUCCEEDED(hr))
    {
        hr = dev->CreateShaderResourceView(tex, NULL, &g_logoSrv);
        tex->Release();
    }
    dev->Release();
    char line[128];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: menu: logo %dx%d %s (hr 0x%08lX)", w, h,
        SUCCEEDED(hr) ? "made" : "FAILED, the text title stays", (unsigned long)hr);
    log_core(line);
    if (FAILED(hr))
    {
        g_logoSrv = NULL;
        return 0;
    }
    g_logoTexW = w;
    return 1;
}

// ph_title with the logo: red / green / blue copies a hair apart, white on top, then the thin header line.
// 0 = no logo (the caller draws the text title).
static int logo_title(float s)
{
    const int h = (int)(36.0f * s + 0.5f);   // two lines of the logo's lettering (46 * s until 2026-10-31, human: "a bit smaller")
    if (h != g_logoTexH && !g_logoFailed)
    {
        if (g_logoSrv != NULL)
        {
            g_logoSrv->Release();
            g_logoSrv = NULL;
        }
        g_logoTexH = h;
        g_logoFailed = !logo_make(h);
    }
    if (g_logoSrv == NULL)
    {
        return 0;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImTextureID id = (ImTextureID)(intptr_t)g_logoSrv;
    const ImVec2 c = ImGui::GetCursorScreenPos();
    const ImVec2 p(floorf(c.x), floorf(c.y));   // whole pixels: one texel per pixel
    const ImVec2 size((float)g_logoTexW, (float)g_logoTexH);
    const float o = 1.2f * s;   // ph_title's offsets
    const ImVec2 offs[4] = { ImVec2(o, -o * 0.5f), ImVec2(-o * 0.5f, o), ImVec2(-o, 0.0f), ImVec2(0.0f, 0.0f) };
    const ImU32 cols[4] = { IM_COL32(255, 0, 0, 150), IM_COL32(0, 255, 0, 150), IM_COL32(0, 0, 255, 150),
        IM_COL32(255, 255, 255, 240) };
    for (int k = 0; k < 4; ++k)
    {
        const ImVec2 a(p.x + offs[k].x, p.y + offs[k].y);
        dl->AddImage(id, a, ImVec2(a.x + size.x, a.y + size.y), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), cols[k]);
    }
    ImGui::Dummy(ImVec2(size.x, size.y + 4.0f * s));
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(a, ImVec2(a.x + w, a.y), IM_COL32(255, 255, 255, 200), 1.0f);
    ImGui::Dummy(ImVec2(w, 6.0f * s));
    return 1;
}
