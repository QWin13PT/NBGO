# 3DMigoto-as-ASI probe (2026-10-02)

IHHook r25 `LoadLibrary` on `plugins\3dmigoto.asi` (renamed 1.3.16 `d3d11.dll`).

Human: game ran; no 3DMigoto overlay; Numpad 2 did nothing.

`ihhook_log.txt`:

```
info: Found plugin and loading: 3dmigoto.asi
error: Failed to load plugin '3dmigoto.asi'. Error code: 1114
info: No plugins found.
```

Win32 **1114** = `ERROR_DLL_INIT_FAILED` — DllMain of 3DMigoto’s wrapper aborted because it was not loaded as `d3d11.dll`.

**VERIFIED:** renaming 3DMigoto to `.asi` under IHHook does not work. Do not retry. No `d3d11_log.txt` was created.
