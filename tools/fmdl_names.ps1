# Build a names file (hex hash -> name) for tools/fmdl_tool.py.
# FMDL bone/mesh names are GzsTool Hashing.HashFileNameLegacy(name) (verified on SKL_000_ROOT, SKL_110_WHEELLF).
# Brute-forces SKL_<000-299>_<word> over a vehicle word list, plus any extra names given.
# Usage: powershell -File tools/fmdl_names.ps1 -Out names.json [-Extra "CNP_foo,SKL_123_BAR"]
param([Parameter(Mandatory)][string]$Out, [string]$Extra = "")
$gzs = Join-Path $PSScriptRoot "..\game_dumps\tools\GzsTool\GzsTool.Core.dll"
[Reflection.Assembly]::LoadFrom((Resolve-Path $gzs)) | Out-Null
$words = 'ROOT HANDLE WINDOW GUNBASE GUN MIRROR WHEEL WHEELLF WHEELRF WHEELLB WHEELRB WHEELF WHEELB SUSLF SUSRF SUSLB SUSRB SUSF SUSB SPRLB SPRRB SPRF SPRB BODY FRAME FORK ARM SWINGARM CHAIN PEDAL STEP STAND MIRRORL MIRRORR LEVER LEVERL LEVERR GRIP GRIPL GRIPR BAR SEAT TANK MUFFLER EXHAUST METER LIGHT LAMP FENDER SHOCK DAMPER BRAKE CLUTCH THROTTLE DOOR HOOD ANTENNA HUB DUMMY POS REAR FRONT TOP KEY'.Split(' ')
$h = @{}
foreach ($n in 0..299) { foreach ($w in $words) { $s = 'SKL_{0:d3}_{1}' -f $n, $w; $h['{0:x}' -f [GzsTool.Core.Utility.Hashing]::HashFileNameLegacy($s, $false)] = $s } }
foreach ($s in ($Extra.Split(',') | Where-Object { $_ })) { $h['{0:x}' -f [GzsTool.Core.Utility.Hashing]::HashFileNameLegacy($s, $false)] = $s }
$h | ConvertTo-Json | Out-File -Encoding ascii $Out
"$($h.Count) names -> $Out"
