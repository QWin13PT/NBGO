# Resolve the hashes tools/fmdl_materials.py writes: texture paths (FMDL 2.04 path codes = GzsTool
# Hashing.HashFileNameWithExtension("<path>.ftex"), verified 2026-10-23 on 2843 TPP environment models) against
# qar_dictionary.txt, and names (StrCode = HashFileNameLegacy(name)) against a candidate list (one name per line:
# shader names seen in captures, texture slot names).
# Usage: powershell -File tools/fmdl_hashes.ps1 -Materials <materials.json> -Names <candidates.txt> -Out <hashes.json>
param([Parameter(Mandatory)][string]$Materials, [Parameter(Mandatory)][string]$Names, [Parameter(Mandatory)][string]$Out)
$gzs = (Resolve-Path (Join-Path $PSScriptRoot "..\game_dumps\tools\GzsTool")).Path
[Reflection.Assembly]::LoadFrom("$gzs\GzsTool.Core.dll") | Out-Null
$m = Get-Content -Raw $Materials | ConvertFrom-Json
$paths = @{}; $nameSet = @{}
foreach ($model in $m.PSObject.Properties) {
  foreach ($mi in $model.Value) {
    $nameSet[$mi.name] = 1; $nameSet[$mi.shader] = 1; $nameSet[$mi.type] = 1
    foreach ($t in $mi.textures) { $paths[$t.path] = 1; $nameSet[$t.param] = 1; $nameSet[$t.texname] = 1 }
  }
}
$res = @{}
foreach ($p in [IO.File]::ReadLines("$gzs\qar_dictionary.txt")) {
  $h = '{0:x}' -f [GzsTool.Core.Utility.Hashing]::HashFileNameWithExtension("$p.ftex")
  if ($paths.ContainsKey($h)) { $res[$h] = $p }
}
$np = $res.Count
foreach ($s in (Get-Content $Names | Where-Object { $_ })) {
  foreach ($v in @($s, $s.ToLower())) {
    $h = '{0:x}' -f [GzsTool.Core.Utility.Hashing]::HashFileNameLegacy($v, $false)
    if ($nameSet.ContainsKey($h) -and -not $res.ContainsKey($h)) { $res[$h] = $v }
  }
}
$res | ConvertTo-Json | Out-File -Encoding ascii $Out
"paths: $np of $($paths.Count) resolved; names: $($res.Count - $np) of $($nameSet.Count) resolved -> $Out"
