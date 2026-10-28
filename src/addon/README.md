# NBGO Lighting add-on (ADR-0070)

Our build of the lighting add-on: Phantom FX v1.8.0 (MIT, Copyright (c) 2026 Bustanity; github.com/teemupynnonen/mgsv-phantom-fx,
tag `v1.8.0`) with `nbgo-lighting.patch` applied:

- `src/nbgo_control.cpp`: the control link the NBGO plugin calls (`NbgoApplySettingsFile`, `NbgoWriteSettingsFile`,
  `NbgoSetEnhancements`, `NbgoEnhancementsOn`), so the NBGO menu and End drive it.
- Its own tab in ReShade's overlay is left out (`NBGO_OVERLAY`, off).
- File names: `NBGO-Lighting.addon64`, `NBGO-Lighting.ini`, `NBGO-Lighting.log`.

Rebuild: clone their repository into `third_party/phantom_fx_addon`, `git checkout -b nbgo v1.8.0`,
`git apply ../../src/addon/nbgo-lighting.patch`, then `tools\build_addon.bat`. Their LICENSE (MIT) ships with the add-on.
