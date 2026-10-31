// HUD icon swaps (mgsvcs_bike_icon.h, mgsvcs_dog_icon.h): which game textures a search already read back.
//
// 2026-10-31: in some runs the wolf came back at the "pet the dog" prompt. The searches remembered checked textures by
// address; Fox frees HUD textures and makes new ones at the same addresses, so the dog sheet could be taken for an
// already-checked texture and never read back. A checked texture is now marked on the texture itself (private data): a
// new texture at an old address has no mark. The searches also keep running after a find, so a sheet a load makes anew
// is found too. (Telling when the game lets go of a sheet we keep is not possible from its reference count: the game's
// views of it do not count there - checked in the offline test, tests\emu\run_icon_seen_emu.bat.)
#pragma once

// {6D677376-6963-6F6E-0001-73656E000001} / ...0002: "mgsv" "icon", one per search
static const GUID kIconSeenBike = {0x6d677376, 0x6963, 0x6f6e, {0x00, 0x01, 0x73, 0x65, 0x6e, 0x00, 0x00, 0x01}};
static const GUID kIconSeenDog = {0x6d677376, 0x6963, 0x6f6e, {0x00, 0x02, 0x73, 0x65, 0x6e, 0x00, 0x00, 0x02}};

// at most this many textures read back per search and run (each is a small copy and a wait on the GPU)
static const LONG kIconCheckBudget = 4096;

static bool icon_seen(ID3D11Texture2D* t, const GUID& search)
{
    BYTE v = 0;
    UINT n = 1;
    return SUCCEEDED(t->GetPrivateData(search, &n, &v)) && n == 1 && v == 1;
}

static void icon_mark_seen(ID3D11Texture2D* t, const GUID& search)
{
    const BYTE one = 1;
    t->SetPrivateData(search, 1, &one);
}
