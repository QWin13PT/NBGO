// Wall relief (ADR-0062) at Fox's draws: what the draw hooks of mgsvcs_core.cpp need before mgsvcs_wall_relief.h is
// included (that comes after the first hook). WallReliefScope recognises the walls' normal maps (W1b) and, for a listed
// wall with the relief on, binds the patched shader (W4) until the draw's hook returns, then puts Fox's bindings back.
// Shared with tests/emu/wall_relief_emu.cpp. Needs <d3d11.h> and <string.h>.
#pragma once

struct WallReliefSaved   // Fox's bindings the wall relief takes for one draw
{
    ID3D11PixelShader* ps;
    ID3D11Buffer* cb[2];
    UINT first[2], num[2];
    ID3D11ShaderResourceView* srv;
    ID3D11SamplerState* smp;
    int on;
};

static void wall_relief_note_draw(ID3D11DeviceContext* ctx, WallReliefSaved& s);
static void wall_relief_after_draw(ID3D11DeviceContext* ctx, WallReliefSaved& s);

struct WallReliefScope
{
    ID3D11DeviceContext* ctx;
    WallReliefSaved s;
    explicit WallReliefScope(ID3D11DeviceContext* c) : ctx(c)
    {
        memset(&s, 0, sizeof(s));
        wall_relief_note_draw(c, s);
    }
    ~WallReliefScope()
    {
        if (s.on) wall_relief_after_draw(ctx, s);
    }
};
