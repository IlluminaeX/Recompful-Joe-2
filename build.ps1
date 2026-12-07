# Builds the runtime and launcher and packages dist\RecompfulJoe2 (no game data inside).
#   powershell -File build.ps1 [-NoBuild] [-Zip]
param([switch]$NoBuild, [switch]$Zip)
& "$PSScriptRoot\vj\package.ps1" @PSBoundParameters
