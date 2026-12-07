# Package, audit (no game data), zip and checksum. Publishes nothing.
#   powershell -File release.ps1 -Version 1.0 [-NoBuild]
& "$PSScriptRoot\vj\release.ps1" @args
