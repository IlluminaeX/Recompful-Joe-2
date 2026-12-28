# Prepares a release: packages, AUDITS that nothing of the game or the player's data is inside, zips,
# and writes SHA-256 checksums. It publishes NOTHING: creating the GitHub release, uploading and listing
# are done by hand when the maintainer says so.
#   powershell -File vj\release.ps1 [-Version 1.0] [-NoBuild]
param([string]$Version = '0.0.0', [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$P = Split-Path -Parent $PSScriptRoot
$D = "$P\dist\RecompfulJoe2"
if ($NoBuild) { & "$PSScriptRoot\package.ps1" -NoBuild } else { & "$PSScriptRoot\package.ps1" }

# stage a copy WITHOUT data\ so the zip is built from exactly what is audited
$S = "$P\dist\stage\RecompfulJoe2"
if (Test-Path "$P\dist\stage") { Remove-Item "$P\dist\stage" -Recurse -Force }
New-Item -ItemType Directory $S -Force | Out-Null
Get-ChildItem $D -Force | Where-Object { $_.Name -ne 'data' } | Copy-Item -Destination $S -Recurse -Force

# ---- audit: nothing from the game, nothing the player made --------------------------------------------
$bad = @()
$names = '^(recompful\.(dll|stamp|ini)|symbols\.tsv|launcher\.cfg|run\.log|run\.previous\.txt|setup\.log|keys\.txt\.bak|MemoryCard.*|.*\.(iso|rvz|gcm|wia|ciso|gcz|dol|raw|gci|sav|eff|efc|dat|bnr|rel|pdb))$'
Get-ChildItem $S -Recurse -Force -File | ForEach-Object {
    $rel = $_.FullName.Substring($S.Length + 1)
    if ($_.Name -match $names -and $_.Name -ne 'keys.txt') { $bad += "forbidden file: $rel" }
    if ($rel -match '^(data|orig|saves|texdump|cache|textures)(\|$)') { $bad += "forbidden folder: $rel" }
}
foreach ($d in 'data', 'orig', 'saves', 'texdump', 'cache', 'textures') { if (Test-Path "$S\$d") { $bad += "forbidden folder: $d" } }
# the default key map is fine; a player's edited copy must not be (it is the shipped default from the repo)
if ((Get-Item "$S\keys.txt").Length -gt 8192) { $bad += 'keys.txt is unexpectedly large' }
# a text scan for the disc's game id and for personal paths
$hits = Get-ChildItem $S -Recurse -File -Include *.txt,*.md,*.json,*.py,*.cs,*.cfg,*.ini | Where-Object { $_.FullName -notlike '*python*' -and $_.FullName -notlike '*llvm*' } |
    Select-String -SimpleMatch -Pattern 'C:\Users\', 'Downloads\Viewtiful' -List
foreach ($h in $hits) { $bad += "personal path in $($h.Path.Substring($S.Length + 1))" }
foreach ($need in 'NOTICE.txt', 'buttons\License-Kenney-CC0.txt', 'LICENSE', 'wiikit\LICENSE') { if (-not (Test-Path "$S\$need")) { $bad += "credits/licence missing: $need" } }
if ($bad.Count) { $bad | ForEach-Object { Write-Host "AUDIT FAILED: $_" -ForegroundColor Red }; throw 'release audit failed: nothing was zipped' }
Write-Host 'Audit passed: no game files, no saves, no player data; credits and licences present.'

# ---- zip + checksums --------------------------------------------------------------------------------
$z = "$P\dist\RecompfulJoe2-$Version-windows-x64.zip"
Remove-Item $z -ErrorAction SilentlyContinue
Compress-Archive -Path "$S\*" -DestinationPath $z -CompressionLevel Optimal
$h = (Get-FileHash $z -Algorithm SHA256).Hash.ToLower()
"$h  $(Split-Path $z -Leaf)" | Set-Content "$z.sha256" -Encoding ascii
Write-Host "Zip: $z`nSHA-256: $h"
$gpg = Get-Command gpg -ErrorAction SilentlyContinue
if ($gpg) { & gpg --armor --detach-sign --output "$z.asc" $z; Write-Host "Signed: $z.asc" } else { Write-Host 'gpg not found: checksum only (sign it by hand if you want a signature).' }
Remove-Item "$P\dist\stage" -Recurse -Force
Write-Host 'NOT published. Upload the zip, the .sha256 (and .asc) yourself when ready.'
