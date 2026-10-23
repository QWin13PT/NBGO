# Pull files out of the .fpk / .fpkd packs inside the game's .dat archives (read-only) through GzsTool.Core: each
# matching pack is read in memory, and its entries whose path matches -Inner are written under -OutDir (once per path).
# Usage: powershell -File tools/fpk_pick.ps1 -Pack <regex on the pack path> -Inner <regex on the file path> -OutDir <dir>
#        [-Only <dat name regex>] [-ListOnly]
param([string]$Pack, [string]$Inner, [string]$OutDir, [switch]$ListOnly, [string]$Only = "")
$tools = (Resolve-Path (Join-Path $PSScriptRoot "..\game_dumps\tools\GzsTool")).Path
[Reflection.Assembly]::LoadFrom("$tools\GzsTool.Core.dll") | Out-Null
[GzsTool.Core.Utility.Hashing]::ReadDictionary("$tools\qar_dictionary.txt")
$m = "C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP\master"
$dats = Get-ChildItem $m -Recurse -Filter *.dat | Where-Object { $_.Name -notmatch '^texture' -and $_.Name -notmatch '^e2f' -and ($Only -eq '' -or $_.Name -match $Only) }
$seen = @{}
$packs = 0
foreach ($d in $dats) {
  $fs = [IO.File]::Open($d.FullName, 'Open', 'Read', 'Read')
  try {
    $q = New-Object GzsTool.Core.Qar.QarFile
    $q.Read($fs)
    foreach ($e in $q.Entries) {
      if ($e.FilePath -notmatch $Pack) { continue }
      $packs++
      $c = $e.Export($fs)
      $ms = New-Object IO.MemoryStream
      $s = $c.DataStream.Invoke(); $s.CopyTo($ms); $s.Close()
      $ms.Position = 0
      try {
        $f = New-Object GzsTool.Core.Fpk.FpkFile
        $f.Read($ms)
        foreach ($fe in $f.Entries) {
          $p = $fe.FilePath
          if ($p -notmatch $Inner -or $seen.ContainsKey($p)) { continue }
          $seen[$p] = 1
          "{0}`t{1}`t{2}" -f $e.FilePath, $p, $fe.DataSize
          if (-not $ListOnly) {
            $ms.Position = 0
            $fc = $fe.Export($ms)
            $out = Join-Path $OutDir ($p.TrimStart('/', '\'))
            New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
            $fsd = $fc.DataStream.Invoke(); $o = [IO.File]::Create($out); $fsd.CopyTo($o); $o.Close(); $fsd.Close()
          }
        }
      } catch { "ERR pack $($e.FilePath): $_" } finally { $ms.Dispose() }
    }
  } catch { "ERR $($d.Name): $_" } finally { $fs.Close() }
}
"packs read: $packs, files: $($seen.Count)"
