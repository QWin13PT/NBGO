# CLAUDE.md

Project rules live in `.cursor/rules/` (shared with Cursor — edit them there, not here).

## Always apply

@.cursor/rules/00-core.mdc
@.cursor/rules/05-mentor.mdc

## Apply when relevant (read the file first)

- Editing `src/shaders/**/*.hlsl` / `*.hlsli` → read `.cursor/rules/10-shaders.mdc`
- Working in `analysis/**` or `tools/**`, or doing frame recon → read `.cursor/rules/20-recon.mdc`
- Planning work or checking phase gates → read `.cursor/rules/30-phases.mdc`
- Verification, tests, perf budgets, failure handling → read `.cursor/rules/40-testing.mdc`
- Working in `website/**` (landing page) → read `.cursor/rules/50-website.mdc`
