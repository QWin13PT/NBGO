# Offline exe copy (ADR-0010, 2026-10-02)

Human consented. `tools/prepare_offline_copy.py --i-consent-offline-copy`.

| File | Offset `0x2B90AB` |
|---|---|
| `mgsvtpp.exe` (Steam) | `75 2D` — unpatched |
| `mgsvtpp_offline.exe` | `EB 2D` — wiki table jump |

Both 166517760 bytes. English 1.0.15.4. Offline / no FOB. RenderDoc capture **not yet**.
