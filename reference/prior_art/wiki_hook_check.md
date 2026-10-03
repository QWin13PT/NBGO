# Wiki: Attaching graphics debuggers (hook check)

Source (follow this page; never invent offsets):
https://mgsvmoddingwiki.github.io/Attaching_graphics_debuggers/

Raw markdown (fetched 2026-10-02):
https://github.com/mgsvmoddingwiki/mgsvmoddingwiki.github.io/blob/master/wiki/Attaching_graphics_debuggers.md

## What the wiki says (plain language)

Before and after it creates Direct3D 11 objects, TPP calls `fox::gr::dg::CheckModuleHook` to see whether `d3d11.dll` has been intercepted. The wiki believes this is aimed at MGO cheats. Side effect: RenderDoc and ReShade-style wrappers usually fail.

Documented fix: ignore the result of that check by turning a **conditional jump** into an **unconditional jump** so the “not hooked” path always runs.

## Signatures copied from the wiki (do not “remember” other bytes)

CheckModuleHook (wiki: tested 1.0.15.3 and 1.0.15.4, English and Japanese):

`75 2D FF 15 ?? ?? ?? ?? 49 8B 14 FF`

DgDx11::Initialize (wiki: same builds):

`0F 84 1F 04 00 00 C7 44 24 48 40 00 00 00`

Table (wiki):

| Version | File JP | Mem JP | File EN | Mem EN | Original | Replace |
|---|---|---|---|---|---|---|
| 1.0.15.3 | `0x2B96CB` | `0x1402ba1c0` | `0x2B9C2B` | `0x1402BA82B` | `75 2D` | `EB 2D` |
| 1.0.15.4 | `0x2B963B` | `0x1402ba130` | `0x2B90AB` | `0x1402B9CAB` | `75 2D` | `EB 2D` |

The same markdown file still describes a **six-byte** edit (`0F 84 1F 04 00 00` → `48 E9 00 00 00 00`) under screenshots. That is a different instruction (JZ rel32) than the table’s two-byte `75 2D` (JNZ rel8). Treat them as two documented recipes, not one.

## Verification on this install (2026-10-02)

Exe: `C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP\mgsvtpp.exe`  
File version 1.0.15.4, size 166517760. English Steam copy.

| Check | Result |
|---|---|
| Bytes at wiki EN 1.0.15.4 **file** `0x2B90AB` | `75 2D FF 15 05 37 DD 01 49 8B 14 FF` |
| CheckModuleHook signature search | **exactly one hit**, at `0x2B90AB` |
| Bytes at wiki JP 1.0.15.4 `0x2B963B` | not the signature (expected: this is English) |
| Bytes at old prose file `0x2BA642` | not `0F 84 1F 04 00 00` — **do not patch here** |
| Initialize JZ signature search | **exactly one hit**, at file `0x2B9A12` |

**VERIFIED:** the two-byte table recipe for English 1.0.15.4 matches this exe uniquely.

The Initialize JZ exists on this build at `0x2B9A12` (signature), but the wiki table does **not** list that file offset for 1.0.15.4. Do not apply the six-byte patch unless we re-read the wiki and agree which recipe to use.

## Rules for us

- Never patch the Steam original. Copy first, human consent, offline only (rule 3 / 3b).
- Re-run `python tools/verify_hookcheck.py` if the exe changes.
- If the two bytes are already `EB 2D`, someone already applied the table patch.

## Runtime alternative (Route C)

IHHook loads as `dinput8.dll` and hooks `IDXGISwapChain::Present` with MinHook. It does **not** document a CheckModuleHook patch. HYPOTHESIS: a `dinput8` proxy that does not replace `d3d11.dll` may survive the check. Must test. IHHook errors if an unknown `d3d11.dll` sits in the game folder — so a 3DMigoto wrapper and IHHook fight over that file.
