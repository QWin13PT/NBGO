# Simple PS magenta tint (2026-10-02)

`tint_simple_ps=1`. No Present hook.

`mgsvcs_core.log`:

```
mgsvcs_core: CreatePixelShader hook installed
mgsvcs_core: tint_simple_ps=1 (magenta replace on)
mgsvcs_core: replacing simple pixel shaders with magenta
```

Human: game ran; top IHHook overlay looked pink. Fox world not reported as tinted.

**Off (human 2026-10-02):** `tint_simple_ps=0`; overlay looked normal. Log: `CreatePixelShader hook installed` only.

**VERIFIED:** create-time replacement of small single-RT pixel shaders works and is reversible. LIKELY ImGui/IHHook, not Fox lighting (`< 4096` byte cap). See ADR-0009.
