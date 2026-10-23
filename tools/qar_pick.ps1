# Pull single files out of the game's .dat archives (read-only) through GzsTool.Core; names from qar_dictionary.txt.
# Usage: powershell -File tools/qar_pick.ps1 -Pattern <regex on the file path> -OutDir <dir> [-Only <dat name regex>] [-ListOnly]
#        [-ExtraNames "/Assets/a/b,/Assets/c/d"]  (paths without extension that the dictionary lacks)
# After SnakeBite setup the game's patched files live in a_chunk7.dat; older copies stay in chunk0..4 (use -Only).
# -Textures: also the texture*.dat archives (the .ftexs pixel data of the textures; slow, 11 GB).
param([string]$Pattern, [string]$OutDir, [switch]$ListOnly, [string]$Only = "", [string]$ExtraNames = "", [switch]$Textures)
$tools = (Resolve-Path (Join-Path $PSScriptRoot "..\game_dumps\tools\GzsTool")).Path
[Reflection.Assembly]::LoadFrom("$tools\GzsTool.Core.dll") | Out-Null
[GzsTool.Core.Utility.Hashing]::ReadDictionary("$tools\qar_dictionary.txt")
if ($ExtraNames -ne "") {   # comma-separated paths (no extension) missing from the dictionary
  $tmp = [IO.Path]::GetTempFileName(); Set-Content -Encoding ascii $tmp ($ExtraNames -split ","); [GzsTool.Core.Utility.Hashing]::ReadDictionary($tmp); Remove-Item $tmp
}
$m = "C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP\master"
$dats = Get-ChildItem $m -Recurse -Filter *.dat | Where-Object { ($Textures -or $_.Name -notmatch '^texture') -and $_.Name -notmatch '^e2f' -and ($Only -eq '' -or $_.Name -match $Only) }
foreach ($d in $dats) {
  $fs = [IO.File]::Open($d.FullName, 'Open', 'Read', 'Read')
  try {
    $q = New-Object GzsTool.Core.Qar.QarFile
    $q.Read($fs)
    foreach ($e in $q.Entries) {
      if ($e.FilePath -match $Pattern) {
        "{0}`t{1}`t{2}" -f $d.Name, $e.FilePath, $e.UncompressedSize
        if (-not $ListOnly) {
          $c = $e.Export($fs); $out = Join-Path $OutDir ($c.FileName.TrimStart('/', '\'))
          New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
          $s = $c.DataStream.Invoke(); $o = [IO.File]::Create($out); $s.CopyTo($o); $o.Close(); $s.Close()
        }
      }
    }
  } catch { "ERR $($d.Name): $_" } finally { $fs.Close() }
}
