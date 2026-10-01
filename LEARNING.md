# LEARNING

One short entry per phase, in plain language. Max about 10 lines each.

## Phase 0 (in progress)

- A **frame** is one picture. The GPU builds it by running **shaders** (tiny GPU programs) over meshes and then over the whole screen.
- We will not rewrite the game. We sit next to DirectX, replace a few shaders, and add a few extra full-screen passes. Each change has an on/off toggle.
- Work stays in this repo. A script copies a payload into the game folder and can put it back. That is how we avoid breaking the install.
- Offline only: hooked graphics tools can trip the game's own checks, and FOB is out of bounds.
- Shader fingerprints belong to one game version. If the exe is not 1.0.15.4, our notes are wrong.
- Next: prove deploy/rollback on your Steam copy, then learn how the game blocks graphics injectors (Phase 1).
