# mgsvcs_core.asi load probe (2026-10-02)

Unpatched English `mgsvtpp.exe` 1.0.15.4. IHHook r25 `dinput8.dll` loaded `plugins\mgsvcs_core.asi` (our compile from `src/plugin/mgsvcs_core.cpp`).

`MGS_TPP\mgsvcs_core.log`:

```
mgsvcs_core: loaded
```

`ihhook_log.txt` (excerpt; full log stays in the game folder, not git):

```
info: Searching for plugins in C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP\plugins
info: Found plugin and loading: mgsvcs_core.asi
info: Successfully loaded plugin 'mgsvcs_core.asi'.
info: Plugin loading complete. 1 plugin(s) loaded.
```

No Win32 1114. Game continued (Afghanistan / s10036 lua loads) and shut down with `IHHook DLL_PROCESS_DETACH`.

**VERIFIED:** IHHook’s ASI loader can run our plugin. Route C load path is open. Shader dump/tint still to do.
