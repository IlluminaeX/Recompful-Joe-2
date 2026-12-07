# Builds "Recompful Joe 2 Launcher.exe" with the .NET Framework's own C# compiler (nothing to install).
#   powershell -File vj\launcher\build.ps1 [-Out DIR]
param([string]$Out = (Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'build\launcher'))
$ErrorActionPreference = 'Stop'
$vj = Split-Path -Parent $PSScriptRoot
New-Item -ItemType Directory $Out -Force | Out-Null
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /target:winexe /optimize+ /platform:x64 "/out:$Out\Recompful Joe 2 Launcher.exe" "/win32icon:$vj\assets\recompful.ico" "/win32manifest:$vj\assets\app.manifest" /r:System.Windows.Forms.dll /r:System.Drawing.dll "$PSScriptRoot\Launcher.cs"
if ($LASTEXITCODE) { throw "csc failed" }
Write-Host "built $Out\Recompful Joe 2 Launcher.exe"
