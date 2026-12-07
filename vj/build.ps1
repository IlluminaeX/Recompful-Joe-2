# Regenerate the names and the C++ from orig/sys/main.dol, then build wiiboot.exe.
#   powershell -File vj\build.ps1
$ErrorActionPreference = "Stop"
$P = Split-Path -Parent $PSScriptRoot
$T = "$P\tools"
$py = (Get-ChildItem "$T\python" -Recurse -Filter python.exe | Select-Object -First 1).FullName
$env:PATH = "$T\llvm-mingw-20261202-ucrt-x86_64\bin;$T\cmake-4.5.1-windows-x86_64\bin;$T;$env:PATH"
Set-Location $P
& $py -X utf8 -B vj\sigmatch.py orig\sys\main.dol --dsy tools\dolphin-sys\totaldb.dsy --out build\sig_guess.tsv
& $py -X utf8 -B vj\names.py
& $py -X utf8 -B -m wiikit.recomp orig\sys\main.dol --symbols build\names.tsv --hooks vj\vj-hooks.txt --no-comments --out build\recomp
if (-not (Test-Path build\native\build.ninja)) {
    cmake -S build\recomp -B build\native -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ `
        -DCMAKE_PREFIX_PATH="$T\SDL3-3.4.20\x86_64-w64-mingw32" -DWIIKIT_EXTRA="$P\vj\vj.cmake"
}
cmake --build build\native
