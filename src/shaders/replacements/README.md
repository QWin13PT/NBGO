# src/shaders/replacements

Hash-named replacement shaders, for example `1234abcd-ps_replace.hlsl`.

Header every file with `// ORIGINAL_HASH:` and `// GAME_BUILD:`. Preserve the original input/output signature and register bindings; change only the math.
