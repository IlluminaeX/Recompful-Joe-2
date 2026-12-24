# Builds "Recompful Joe 2 Launcher.exe" with the .NET Framework's own C# compiler (nothing to install).
#   powershell -File vj\launcher\build.ps1 [-Out DIR]
param([string]$Out = (Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'build\launcher'))
$ErrorActionPreference = 'Stop'
$vj = Split-Path -Parent $PSScriptRoot
New-Item -ItemType Directory $Out -Force | Out-Null
# one source for the version: RECOMPFUL_VERSION in vj\app.cpp
$ver = ([regex]::Match((Get-Content -Raw "$vj\app.cpp"), '#define RECOMPFUL_VERSION "([^"]+)"')).Groups[1].Value
if (-not $ver) { throw "RECOMPFUL_VERSION not found in app.cpp" }
$gen = Join-Path $Out 'BuildInfo.g.cs'
[IO.File]::WriteAllText($gen, "static class BuildInfo { public const string Version = `"$ver`"; }", (New-Object Text.UTF8Encoding($false)))
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /target:winexe /optimize+ /platform:x64 "/out:$Out\Recompful Joe 2 Launcher.exe" "/win32icon:$vj\assets\recompful.ico" "/win32manifest:$vj\assets\app.manifest" /r:System.Windows.Forms.dll /r:System.Drawing.dll "$PSScriptRoot\Launcher.cs" "$gen"
if ($LASTEXITCODE) { throw "csc failed" }
Write-Host "built $Out\Recompful Joe 2 Launcher.exe"
