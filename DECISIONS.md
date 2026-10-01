# DECISIONS

Architecture Decision Records. Newest first.

---

## ADR-0001 — Phase 0 baseline

**Status:** accepted  
**Date:** 2026-10-01  
**Phase:** 0

### Context

The repository started as `AGENTS.md` only. We need a safe place to work that never edits the Steam install in-place, never commits game assets, and can be rolled back with one command.

### Decision

- All work lives in this git repository.
- `tools/deploy.py` is the only supported way to copy files into the game folder.
- Game path is stored in gitignored `config.local.json` (from `config.local.json.example`), not hard-coded.
- Deploy will **refuse** to copy `mgsvtpp.exe` or anything under `master/`.
- Payload is assembled in `dist/` (gitignored contents).
- Injection route (3DMigoto vs ASI vs custom hook) is **not** chosen yet; that is Phase 1.
- Target build remains Steam exe **1.0.15.4** / title **1.15**. Other copies are out of scope.

### Alternatives considered

- Editing files directly in `steamapps/common/MGS_TPP` — rejected: no rollback, easy to destroy a working install.
- Committing compiled DLLs and dumps — rejected: license, size, and "never commit game assets".

### Consequences

Phase 0 gate is a human-verified deploy + rollback of a harmless text file, plus an unmodified Steam launch. No overlay or shader replacement is expected to work until Phase 1.
