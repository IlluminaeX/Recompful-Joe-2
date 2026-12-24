# Builds dist\RecompfulJoe2: the shareable folder. It holds NO game data and NO recompiled game code:
# on first run the player picks their own disc and the launcher extracts it, translates main.dol and
# compiles recompful.dll with the bundled compiler (vj\setup.py). Everything generated goes to
# <install>data (or RECOMPLAUNCHER_DATA); the zip and a fresh package never include data.
#   powershell -File vj\package.ps1 [-NoBuild] [-Zip]
# Needs: tools\ intact. Builds the runtime (cmake) and the launcher (csc) unless -NoBuild.
param([switch]$NoBuild, [switch]$Zip)
$ErrorActionPreference = 'Stop'
$P = Split-Path -Parent $PSScriptRoot
$D = "$P\dist\RecompfulJoe2"
$T = "$P\tools"
$cm = (Get-ChildItem $T -Directory -Filter 'cmake-*' | Select-Object -First 1).FullName
$S = (Get-ChildItem $T -Directory -Filter 'llvm-mingw-*' | Select-Object -First 1).FullName

if (-not $NoBuild) {
    $env:PATH = "$S\bin;$cm\bin;$T;$env:PATH"
    Push-Location $P
    cmake --build build\native
    if ($LASTEXITCODE) { throw 'runtime build failed' }
    Pop-Location
    & "$PSScriptRoot\launcher\build.ps1"
}

if (Test-Path $D) { Get-ChildItem $D -Force | Where-Object { $_.Name -ne "data" } | Remove-Item -Recurse -Force }   # keep your own data folder when repackaging
foreach ($sub in 'vj', 'tools', 'wiikit\runtime', 'wiikit\recomp', 'python') { New-Item -ItemType Directory "$D\$sub" -Force | Out-Null }

# the runtime (one GUI exe, no console) and its import library (the game module links against it)
Copy-Item "$P\build\native\Recompful Joe 2.exe", "$P\build\native\SDL3.dll", "$P\build\native\libwiiboot.dll.a" $D
Copy-Item "$P\build\launcher\Recompful Joe 2 Launcher.exe" $D

# recompiler (pure Python) and the headers the generated code includes
Copy-Item "$P\wiikit\*.py" "$D\wiikit"
Copy-Item "$P\wiikit\recomp\*.py" "$D\wiikit\recomp"
Copy-Item "$P\wiikit\runtime\ppc.h", "$P\wiikit\runtime\hooks.txt" "$D\wiikit\runtime"
Copy-Item "$P\wiikit\LICENSE" "$D\wiikit"

# licences of the libraries built into the exe (Recomp Achievements)
$ra = "$P\wiikit\third_party\rl-achievements"
New-Item -ItemType Directory "$D\licenses" -Force | Out-Null
Copy-Item "$ra\LICENSE" "$D\licenses\rl-achievements.txt"
Copy-Item "$ra\sdk\third_party\rcheevos\LICENSE" "$D\licenses\rcheevos.txt"
Copy-Item "$ra\sdk\third_party\cjson\LICENSE" "$D\licenses\cJSON.txt"

# our scripts and data
foreach ($f in 'setup.py', 'build_module.py', 'module.cpp', 'sigmatch.py', 'names.py', 'names-manual.tsv', 'names-manual-eu.tsv', 'vj-hooks.txt') { Copy-Item "$P\vj\$f" "$D\vj" }
Copy-Item "$P\vj\buttons" "$D\buttons" -Recurse   # CC0 controller glyphs for the button prompts
New-Item -ItemType Directory "$D\tools\dolphin-sys" -Force | Out-Null
Copy-Item "$P\tools\dolphin-sys\*" "$D\tools\dolphin-sys" -Recurse
Copy-Item "$P\tools\dtk.exe" "$D\tools"
Copy-Item "$P\vj\recomplauncher.json", "$P\keys.txt", "$P\vj\README.md", "$P\vj\LICENSE", "$P\vj\NOTICE.txt" $D

# minimal Python (standard library only)
$py = (Get-ChildItem "$T\python" -Directory -Filter 'cpython-3.*.*-windows*' | Select-Object -First 1).FullName
Copy-Item "$py\python.exe", "$py\python3.dll", "$py\python3*.dll", "$py\vcruntime140.dll", "$py\vcruntime140_1.dll", "$py\LICENSE.txt" "$D\python" -ErrorAction SilentlyContinue
robocopy "$py\DLLs" "$D\python\DLLs" /E /XF "_tkinter.pyd" "tcl*.dll" "tk*.dll" "*.pdb" /NFL /NDL /NJH /NJS /NP | Out-Null
robocopy "$py\Lib" "$D\python\Lib" /E /XD site-packages venv macholib test tests idlelib tkinter turtledemo ensurepip lib2to3 __pycache__ /NFL /NDL /NJH /NJS /NP | Out-Null

# slim compiler: clang + lld + the x86_64 mingw/libc++ headers and import libraries
$L = "$D\tools\llvm"
New-Item -ItemType Directory "$L\bin", "$L\lib" -Force | Out-Null
foreach ($f in 'clang.exe', 'clang++.exe', 'clang-23.exe', 'ld.lld.exe', 'libLLVM-23.dll', 'libc++.dll', 'libclang-cpp.dll', 'libffi-8.dll', 'libunwind.dll', 'libwinpthread-1.dll') { Copy-Item "$S\bin\$f" "$L\bin" }
Copy-Item "$S\bin\*.cfg" "$L\bin" -ErrorAction SilentlyContinue
robocopy "$S\lib\clang" "$L\lib\clang" /E /XD linux /NFL /NDL /NJH /NJS /NP | Out-Null
Get-ChildItem "$L\lib\clang\*\lib\windows" -File | Where-Object { $_.Name -notmatch 'builtins-x86_64|profile-x86_64' } | Remove-Item -Force
robocopy "$S\include" "$L\include" /E /XD ddk /XF "*.idl" "mshtml*.h" /NFL /NDL /NJH /NJS /NP | Out-Null
robocopy "$S\x86_64-w64-mingw32" "$L\x86_64-w64-mingw32" /E /XD bin share /NFL /NDL /NJH /NJS /NP | Out-Null
foreach ($lic in 'LICENSE', 'LICENSE.TXT', 'COPYING') { if (Test-Path "$S\$lic") { Copy-Item "$S\$lic" "$L\LICENSE-llvm-mingw.txt"; break } }

$mb = [math]::Round((Get-ChildItem $D -Recurse -File | Measure-Object Length -Sum).Sum / 1MB)
Write-Host "Packaged to $D ($mb MB)"
if ($Zip) {
    $z = "$P\dist\RecompfulJoe2-windows-x64.zip"
    Remove-Item $z -ErrorAction SilentlyContinue
    Compress-Archive -Path (Get-ChildItem $D -Force | Where-Object { $_.Name -ne "data" }).FullName -DestinationPath $z -CompressionLevel Optimal
    Write-Host "Zip: $z"
}
