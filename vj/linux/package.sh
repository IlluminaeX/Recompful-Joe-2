#!/bin/sh
# Stages dist/RecompfulJoe2-linux: the exe, the SDL launcher, and the scripts setup.py needs.
# Holds NO game data and no recompiled game code (the player's first run builds recompful.so into data/).
# Needs: cmake --build build/linux done; tools/dtk (or dtk on PATH at run time); tools/dolphin-sys/ (SDK signature db + fonts);
# at run time: python3, clang++, lld, SDL3, SDL3_ttf.
set -e
P=$(cd "$(dirname "$0")/../.." && pwd)
D=$P/dist/RecompfulJoe2-linux
rm -rf "$D"; mkdir -p "$D/vj" "$D/wiikit/recomp" "$D/wiikit/runtime" "$D/tools"
cp "$P/build/linux/recompful-joe-2" "$P/build/linux/recompful-joe-2-launcher" "$D/"
cp "$P"/wiikit/*.py "$D/wiikit/"; cp "$P"/wiikit/recomp/*.py "$D/wiikit/recomp/"
cp "$P/wiikit/runtime/ppc.h" "$P/wiikit/runtime/hooks.txt" "$D/wiikit/runtime/"; cp "$P/wiikit/LICENSE" "$D/wiikit/"
for f in setup.py build_module.py module.cpp sigmatch.py names.py names-manual.tsv names-manual-eu.tsv vj-hooks.txt; do [ -f "$P/vj/$f" ] && cp "$P/vj/$f" "$D/vj/"; done
cp -r "$P/vj/buttons" "$D/buttons"
[ -d "$P/tools/dolphin-sys" ] && cp -r "$P/tools/dolphin-sys" "$D/tools/"
[ -f "$P/tools/dtk" ] && cp "$P/tools/dtk" "$D/tools/"
cp "$P/vj/README.md" "$P/vj/LICENSE" "$P/vj/NOTICE.txt" "$D/" 2>/dev/null || true
[ -f "$P/keys.txt" ] && cp "$P/keys.txt" "$D/"
echo "staged $D"
