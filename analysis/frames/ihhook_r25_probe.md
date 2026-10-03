# IHHook r25 load probe (2026-10-02)

Unpatched English `mgsvtpp.exe` 1.0.15.4. Payload: Nexus 1226 IHHook r25 as `dinput8.dll` (no `d3d11.dll`). Human: game runs; ImGui intro stays until Escape.

Log: `MGS_TPP\ihhook_log.txt` (not in git). Excerpts:

```
info: IHHook r25
error: ERROR: IH mod folder not found.
info: detected mgsvtpp.exe version 1.0.15.4 (EN)
info: Hooking D3D11
info: Hooked D3D11
info: Initializing ImGui
info: Initializing ImGui D3D11
```

**VERIFIED:** `dinput8` proxy + D3D11 Present/ImGui works without an exe hex patch.  
The folder error is Infinite Heaven missing, not a failed D3D hook. Overlay staying until Escape matches IHHook’s “intro stays if IH missing” behaviour.
