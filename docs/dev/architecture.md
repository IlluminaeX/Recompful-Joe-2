# Architecture

**Runtime/game split.** `Recompful Joe 2.exe` (runtime, exports its services) loads `recompful.dll` (generated PowerPC→C++ code) with LoadLibrary. The DLL is built on the player's PC by `vj/setup.py` from their own disc, so the download holds no game code. The import library records the exe's file name: rename the exe and the module must be rebuilt.

**First run.** Launcher → `--prepare`: dtk extracts the disc to `data/orig`, the game ID is checked (`G2VE08` US or `G2VP08` Europe), `main.dol` is recompiled with SDK-signature and manual names, then compiled in parallel with the bundled clang and linked with lld. A stamp (`stamp()` in `vj/setup.py`: hash of every module input plus the disc ID) forces a rebuild after updates.

**Data folder.** Everything generated lives in `<exe dir>/data` (or `RECOMPLAUNCHER_DATA`): `orig`, `recompful.dll`, `recompful.ini`, `keys.txt`, `saves`, `cache`, `setup.log`, `run.log`.

**Video.** GX is emulated on OpenGL 4.5 with an internal render scale (1–4×). `present()` blits the XFB to the window with `picture_rect()`: 4:3 or 16:9 (`aspect`), scaled to the full window height, centred.

**Savestates.** `wiikit/runtime/savestate.cpp`, taken at main's per-frame function (hook `vj_frame`): guest memory, ARAM, thread registers and device registers. Other guest threads are rebuilt from their guest call chains (`ppc_resume`). The memory card is not part of a state.
