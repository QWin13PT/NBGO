# Two day snapshots for the reflection check (ADR-0057 amendment 5)

Built 2026-10-23, **not deployed yet**: it goes in with the first deploy after the "game not loading" fix.

## HUMAN ACTION REQUIRED

Goal: two snapshots by day, one under a clear sky and one overcast, so the offline reflection check (R-a v2) can be scored
on frames it was not tuned on.

Why it matters: the 0-45 deg sky constant that sets the reflection's level was chosen on three frames, and only one of them
was by day. If it also holds on these two, the reflection switch gets built; if not, we learn that before writing shader code.

Steps (max 5):
1. Load free roam **by day** in **Afghanistan or Africa** (not Mother Base: the check needs open, rough ground in view).
   Stand where the picture holds open ground or rock, some shade (a wall, a rock, a tree) and Snake.
2. **Clear sky:** press **Home** (or: Insert menu > System page > Developer tools (or D) > LIGHT > Lighting model >
   "Take snapshot"). Keep still until that section's "Last snapshot" line shows the folder name (about 3 x 30 frames, a few
   seconds).
3. **Overcast:** change the weather to cloudy (photo mode > TIME AND WEATHER, or wait for it), let it blend in for ~30 s,
   then press **Home** again at a similar spot. If the snapshot does not finish inside photo mode, leave photo mode and take
   it there.
4. Tell me "snapshots taken". Nothing else to copy: I read them from the game folder.

Success looks like: two new folders in `MGS_TPP\mgsvcs_snapshots\` ending in `_fox` (with `_legacy` / `_unified`
beside them), and in the log `snapshot` lines without errors.

If it goes wrong:
- The "Last snapshot" line never appears: send me the last 30 lines of `mgsvcs_core.log`.
- The game stalls on loading again: that is the separate stall (its own session), not this change; tell me.
- Disk: each snapshot set is ~250-750 MB (C: had ~29 GB free on 2026-10-23).

Expected artifacts: `<game>\mgsvcs_snapshots\<time>_fox\` x 2.

What I will do once received: `python tools/snap_import.py --no-run` for those two only, then
`python tools/env_ra_predict.py captures/emu/ref_snap_<time>_fox` on each: the gate is the 0-45 deg k within +-25 % of
the measured k. Then the per-material table, and the switch if it passes.
