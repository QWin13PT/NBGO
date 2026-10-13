// Offline check of the menu's FFNT font loader (src/plugin/mgsvcs_ffnt.h): loads the font into a real ImGui
// context, lays out text at the menu's size, and writes what ImGui would draw (glyph quads sampled from its
// font atlas) as a PGM. Usage: ffnt_emu.exe font.ffnt out.pgm [size_px]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "imgui.h"

static void log_core(const char* s) { printf("%s\n", s); }
#include "../../src/plugin/mgsvcs_ffnt.h"

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: ffnt_emu font.ffnt out.pgm [size_px]\n");
        return 2;
    }
    const float size = argc > 3 ? (float)atof(argv[3]) : 17.0f * 1.25f;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.DisplaySize = ImVec2(900, 260);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    if (!ffnt_add_menu_font(argv[1], 17.0f))
    {
        printf("FAIL: font not loaded\n");
        return 1;
    }
    ImGui::GetStyle().FontScaleMain = size / 17.0f;
    const char* lines[] = { "METAL GEAR SOLID V - PHOTO MODE", "Time of day 06:30   Weather: Sandstorm",
        "Focus distance 2.5 m   Aperture f/2.8", "Missing glyph fallback: \xE2\x86\x92 \xE2\x9C\x93" };
    for (int frame = 0; frame < 2; frame++)  // frame 0 bakes glyphs, frame 1 draws with them
    {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("t", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
        for (const char* l : lines)
        {
            ImGui::TextUnformatted(l);
        }
        ImGui::End();
        ImGui::Render();
        for (ImTextureData* t : *ImGui::GetDrawData()->Textures)
        {
            if (t->Status != ImTextureStatus_OK)
            {
                t->SetTexID((ImTextureID)1);
                t->SetStatus(ImTextureStatus_OK);
            }
        }
    }

    ImTextureData* tex = io.Fonts->TexData;
    const int W = (int)io.DisplaySize.x, H = (int)io.DisplaySize.y;
    std::vector<unsigned char> img(W * H, 0);
    int quads = 0;
    ImDrawData* dd = ImGui::GetDrawData();
    printf("draw lists %d, vertices %d, valid %d\n", dd->CmdLists.Size, dd->TotalVtxCount, (int)dd->Valid);
    for (int n = 0; n < dd->CmdLists.Size; n++)
    {
        const ImDrawList* dl = dd->CmdLists[n];
        for (int i = 0; i + 5 < dl->IdxBuffer.Size; i += 6)
        {
            // each glyph is two triangles; take the bounding box of its 6 indices
            ImVec2 p0(1e9f, 1e9f), p1(-1e9f, -1e9f), u0(1e9f, 1e9f), u1(-1e9f, -1e9f);
            for (int k = 0; k < 6; k++)
            {
                const ImDrawVert& v = dl->VtxBuffer[dl->IdxBuffer[i + k]];
                p0.x = ImMin(p0.x, v.pos.x); p0.y = ImMin(p0.y, v.pos.y); p1.x = ImMax(p1.x, v.pos.x); p1.y = ImMax(p1.y, v.pos.y);
                u0.x = ImMin(u0.x, v.uv.x); u0.y = ImMin(u0.y, v.uv.y); u1.x = ImMax(u1.x, v.uv.x); u1.y = ImMax(u1.y, v.uv.y);
            }
            if (p1.x - p0.x < 1 || p1.y - p0.y < 1)
            {
                continue;
            }
            quads++;
            for (int y = (int)p0.y; y < (int)p1.y; y++)
            {
                for (int x = (int)p0.x; x < (int)p1.x; x++)
                {
                    if (x < 0 || y < 0 || x >= W || y >= H)
                    {
                        continue;
                    }
                    const float u = u0.x + (x + 0.5f - p0.x) / (p1.x - p0.x) * (u1.x - u0.x);
                    const float v = u0.y + (y + 0.5f - p0.y) / (p1.y - p0.y) * (u1.y - u0.y);
                    const int tx = ImClamp((int)(u * tex->Width), 0, tex->Width - 1);
                    const int ty = ImClamp((int)(v * tex->Height), 0, tex->Height - 1);
                    const unsigned char* px = (const unsigned char*)tex->GetPixelsAt(tx, ty);
                    const unsigned char a = tex->Format == ImTextureFormat_RGBA32 ? px[3] : px[0];
                    img[y * W + x] = ImMax(img[y * W + x], a);
                }
            }
        }
    }
    FILE* f = NULL;
    if (fopen_s(&f, argv[2], "wb") != 0 || f == NULL)
    {
        return 1;
    }
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    fwrite(img.data(), 1, img.size(), f);
    fclose(f);
    ImFont* font = io.FontDefault;
    printf("font %s, %d sources, quads %d, line height %.1f px\n", font->GetDebugName(), font->Sources.Size, quads,
        ImGui::GetFontSize());
    ImGui::DestroyContext();
    return quads > 50 ? 0 : 1;
}
