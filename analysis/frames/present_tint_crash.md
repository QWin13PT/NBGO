# Present tint overlay crash (2026-10-02)

Dump-only plugin was stable. After deploying Present overlay (`tint_overlay=1`):

`mgsvcs_core.log`:

```
mgsvcs_core: loaded
mgsvcs_core: CreatePixelShader hook installed
mgsvcs_core: Present hook installed
mgsvcs_core: tint overlay shaders ready
```

Human: game crashes on launch. Overlay is now forced off. See ADR-0007.
