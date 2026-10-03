# Present no-op crash (2026-10-02)

After dump-only recovery succeeded, `present_noop=1` was deployed (hook Present, draw nothing).

`mgsvcs_core.log` (latest session):

```
mgsvcs_core: loaded
mgsvcs_core: CreatePixelShader hook installed
mgsvcs_core: Present no-op hook installed
mgsvcs_core: Present no-op called
```

Human: game crashes. **VERIFIED:** vtable Present hook is unsafe alongside IHHook, even with no overlay draw. See ADR-0008.
