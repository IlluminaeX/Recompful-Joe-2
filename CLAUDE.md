# Recompful Joe 2 (PC port) — working notes

## Goals
- Native Windows PC port of **Viewtiful Joe 2 (GameCube, US disc G2VE08)** by static recompilation: `main.dol` is translated PowerPC→C++ on the player's own PC from their own disc, then run on the **wiikit** register-level hardware runtime (GX on OpenGL 4.5, AX audio, SI pads, EXI memory card, DVD). Same method as the other wiikit ports.
- Windows x64 only. Other regions (PAL/JP) are rejected by the game-ID check; adding one means new symbol names/hook addresses (not planned).
- Everything user-facing lives in the in-game **F1 menu** (Esc/Enter/arrows/pad d-pad; Guide button also opens it; styled like the launcher: crimson stripes, yellow bar, Impact, in `overlay_text.cpp`) and in `recompful.ini`; **F2** shows the frame rate only (counted in presents, so movies read right). The window starts fullscreen unless `fullscreen = 0` in the ini or `--windowed`. Add new options to `wiikit/runtime/overlay.inc` + `VideoOptions` (`video.h`) + the ini keys in `wiiboot.cpp` (+ a CLI flag for testing), and to `vj/recomplauncher.json` `settings` if the launcher should show them.
- Planned, not done: ultrawide view extension (widen FOV/viewport, anchor HUD), MSAA/FSR, frame interpolation, texture-replacement folder, Linux/Steam Deck build.

## Release requirements
- The download holds **no game data and no generated game code**. First run (launcher → `Recompful Joe 2.exe --prepare`): dtk extracts the disc into `<exe dir>\data\orig`, game ID checked, `vj/setup.py` recompiles and builds `data\recompful.dll` with the bundled clang/lld (~1 min), then PLAY unlocks.
- Credit everything in `NOTICE.txt` and the README: wiikit (Samuele Voltan, MIT), Kenney (CC0 Input Prompts glyphs), dtk, SDL3, LLVM-mingw, Python, Dolphin system fonts/SDK signature db (`tools/dolphin-sys`), Capcom as owner of the game.
- Releases are built by `release.ps1` (package → stage a copy WITHOUT `data\` → **audit** forbidden names/folders, personal paths, licences present → zip + SHA-256). Publishing (GitHub release, RecompLauncher listing) only when the maintainer says so.

## Hard rules
- Never commit or ship game data or derived data: ISO/RVZ, `orig/`, `main.dol`, `.eff/.dat/.rel`, `recompful.dll/.stamp`, `symbols.tsv`, texture dumps, shader caches, `run.log/setup.log`, saves/memory cards, the player's `recompful.ini`/`keys.txt`. `.gitignore` and the release audit enforce this. Never put hashes of copyrighted data in the repo beyond the glyph identification keys in `glyphs.cpp`.
- Generated C++ is disposable: change behaviour with hooks (`vj/vj-hooks.txt` + `vj/vj.cpp`, `wiikit/runtime/hooks.txt`), never by editing generated code.
- No personal data in the repo (names, local paths, emails). Commits use the repo-local noreply identity and end with the `Co-Authored-By` line the harness gives.
- Don't copy GPL code (Dolphin is a behaviour reference only).

## Architecture
- **Split**: `Recompful Joe 2.exe` (runtime, `vj/app.cpp` → `wiiboot_main`; defines `WIIKIT_APP_MAIN/NAME/TITLE`) exports its services (`--out-implib` → `libwiiboot.dll.a`) and LoadLibrary's `data\recompful.dll` (generated code + `vj/module.cpp`, built with `PPC_BUILD_MODULE`). The import lib records the exe's file name: renaming the exe means rebuilding the module (`--prepare --force`). A stamp (hash of import lib + header) forces a rebuild after runtime changes.
- **Setup** (`vj/setup.py`, prints `STEP/PROGRESS/DONE/ERROR/WRONG`; `app.cpp` maps them to `progress`/`wrong-input` for RecompLauncher): dtk extract → boot.bin game-ID check → `vj/sigmatch.py` (SDK signature names from `tools/dolphin-sys/totaldb.dsy`) + `vj/names.py` + `vj/names-manual.tsv` → `python -m wiikit.recomp` → `vj/build_module.py` (parallel `clang++ -c`, lld link; no CMake on the player's PC).
- **Launcher** `vj/launcher/Launcher.cs` (C# 5, .NET Framework `csc.exe`, built by `launcher/build.ps1`): owner-drawn window, logo drawn procedurally, runs `--check/--prepare` hidden and parses progress; settings write `recompful.ini`. Unknown ini keys must survive its rewrite.
- **Runtime** (`wiikit/runtime/`): `gx.cpp`/`gxshader.cpp`/`gxtex.cpp` GX→GL (render scale S = 1–4, EFB 640×528×S); `video.cpp` window, XFB `present()`, input, rumble; `hw.cpp` VI/DI/SI/AI/DSP registers; `ax.cpp`/`audio.cpp` AX mixing + SDL audio; `memcard.cpp` Dolphin-compatible card in `data\saves`; `os.cpp`/`core.cpp` OS threads/interrupts; `disc.cpp` DVD.
- **Picture fit**: `picture_rect()` in `video.cpp` — 4:3 or 16:9 per SYSCONF, scaled to the **full window height** (no VI-line shrink), centred; the mouse/pointer mapping uses the same rect.
- **Input**: `classic_from_pad` maps SDL gamepads to Classic bits. Defaults (by label): A/Cross jump, B/Circle zoom, X/Square punch (GC Y), Y/Triangle kick (GC X), analog triggers = Z (Devil Trigger), L/R VFX slow / Mach speed, right stick = C-stick zoom, Back/Select unused. Start pauses, and is turned into Z (skip) while `glyphs_skip_prompt()` (the "When you've had enough" text image was drawn in the last 400 ms; see `docs/dev/texture-hooks.md`). Keyboard/mouse: Space jump, J/left click punch, K/right click kick, F = Z, Q/E = L/R, Esc/Enter/Keypad Enter = Start, WASD move; keys held when the F1 menu closes are ignored until released. `keys.txt` has a `keys-version` line: `app.cpp` moves an older one to `keys.old.txt` and copies the new default. Pad rebinding: ini `pad_<action> = <SDL button name>` (`pad_bind[8]`); keyboard rebinding rewrites the `[Classic Controller]` lines of `keys.txt` (Z writes ZL and Minus).
- **Button-prompt textures** (`wiikit/runtime/glyphs.cpp`): UI textures (`files/core/st*mes.eff`, `files/data/*.dat`, C4 format) are keyed by `hash_mem(tile data) ^ hash_mem(palette) ^ palette_fmt(2)`; `glyphs_known/glyphs_apply` run after decode in `gx.cpp` and box-filter CC0 PNGs (`vj/buttons/<xbox|playstation|switch>/`, user override `data/textures/buttons/<family>/`) into them. "Z Button" text images (432×70) are patched via the `zlines[]` table (erase rect, band, tail). Family follows the last-used device; keyboard keeps originals.
- **Overlay**: `overlay.inc` (menu logic, ini, remap, GL quad) + `overlay_text.cpp` (GDI text → RGBA). Game input is zeroed while the menu is open (`update_pad`).
- **Audio/FMV facts**: HVQM4 movies write YUY2 into the XFB from the CPU (present CPU-written XFBs) and stream PCM through AI in long blocks (`ai_big_blocks` plays them directly after 2 stale blocks); a never-written (all-zero) XFB decodes green, so `present()` shows black for it.

## Build / run
- Env for builds: PATH = `tools\llvm-mingw-*\bin;tools\cmake-*\bin;tools`. Python = `tools\python\cpython-*\python.exe` (system `python` is not on PATH).
- `cmake --build build\native` (no root CMakeLists: don't run `cmake -S .`) → `build\native\Recompful Joe 2.exe`.
- `powershell -File build.ps1 [-NoBuild] [-Zip]` → `dist\RecompfulJoe2`; `powershell -File release.ps1 -Version X [-NoBuild]` → zip + `.sha256` in `dist\` (needs gpg for `.asc`; delete an empty one).
- Run from the build folder with the data folder as first arg for dev, e.g. `"Recompful Joe 2.exe" <data> --module <data>\recompful.dll`; useful flags: `--no-video --quit-after N`, `--dump DIR --dump-every N`, `--scale N`, `--aspect`, `--fullscreen`, `--vsync`, `--fps-cap N`, `--aniso N`, `--keys FILE`, `--input`, `--face`, `--button-icons`.
- You can't overwrite a running exe: close the game before rebuilding.

## Debugging
- Boot headless first (`--no-video --quit-after N`), then GX frames (`--dump`), then AX audio, SI pads, EXI card. Stalls are almost always a missing device behaviour, not a CPU bug.
- Env switches: `WIIKIT_PAD="45:A 50.5:@0.2,-0.1"` scripted pad input; `WIIKIT_OVERLAY` opens the F1 menu (`m`) / F2 counter (`i`) for screenshots; `WIIKIT_AUDIOSUM=1` per-second AI blocks played/dropped; `WIIKIT_TEXDUMP`, `WIIKIT_EFBDUMP[_EVERY]`, `WIIKIT_GXTRACE`, `WIIKIT_DRAWLOG`, `WIIKIT_PERF`, `WIIKIT_GLDEBUG`, `WIIKIT_DISCLOG`, `WIIKIT_SIDBG/DIDBG/VIDBG/DSPDBG`, `WIIKIT_PROFILE`.
- Finding prompt-texture hashes offline: parse the disc UI containers, reproduce the runtime hash in Python (see `docs/dev/texture-hooks.md`), view decoded sheets, confirm with the user which are real prompts.
- Frame dumps are named by present count; read the newest lower-numbered frames, not stale files from earlier runs.

## Crash reports and logs
- RecompLauncher already does the reporting: after a crash it shows the newest `.log` in `folders.logs` (= `{data}` in `vj/recomplauncher.json`) and sends it with the player's report; a failed setup shows the last 10 lines `app.cpp` prints (reason last) with Copy / Open Full Log. Claiming the recomp at recomplauncher.com/dev (maintainer's account) is what lets the maintainer read those reports. No own uploader: never send anything automatically.
- `vj/app.cpp`: `write_header()` puts version, Windows build, CPU count, RAM and the ini settings (lines without paths) at the top of `run.log`; `crash_filter` (SetUnhandledExceptionFilter) prints `==== CRASH ====` with exception code, `module+offset` of the fault, read/write/execute address for access violations, a 48-frame stack (module file names only, never folders), then lets the process die with the exception code (the launcher treats non-zero as a crash). `RECOMPFUL_VERSION` there is the version in the log: bump it with every release.
- `RECOMPFUL_CRASHTEST=1` makes the exe crash on purpose right after the header to test this (needs the normal install so `--check` passes; run `dist\RecompfulJoe2\Recompful Joe 2.exe`). Offsets in `recompful.dll` can't be mapped to guest functions without that player's build: ask for `setup.log` and the version too.
- `run.log` is truncated every launch (holds the newest run); `setup.log` every compile. Logs must never contain user names or folders: check `grep -c "Users"` on a fresh log after adding any new `printf`. GitHub: `.github/ISSUE_TEMPLATE/bug_report.yml` asks for the log; README "Reporting problems".
- Not done: mapping a crash address to the nearest recompiled guest function; minidumps; `exit_codes` in the manifest (quitting from the F1 menu exits 0).

## Testing guidance
- Measure before claiming a fix (log counters, scan dumps). Ask the user to verify only what can't be measured (audio feel, input feel, fullscreen on their monitor).
- A scripted run (`WIIKIT_PAD`) plus `--dump` is the reproducible way to check menus/cutscenes; the overlay can't be driven by SendKeys-style injection.

## Gotchas
- Windows/Bash: heredocs and sed eat backslashes in Windows paths (use Python raw writes or `-SimpleMatch`); PowerShell variables are case-insensitive (`$d` clobbers `$D`); quote paths with spaces (`Recompful Joe 2.exe`).
- Memory card: EXI ch0 dev0, needs ID in SRAM + EXT bit in CSR, DMA delayed, Dolphin-compatible `.raw` + `.gci`.
- `OSLoadContext` inside interrupt handlers unwinds by exception: hooks need RAII cleanup.
- Never copy the default graphics ini over a user's: unknown keys must survive.

## Status (keep updated)
- 1.0 released (Windows x64). Works: launcher + one-time compile, rendering at 1–4× scale, widescreen/4:3, fit-to-height, audio, FMVs, memory card, gamepads/keyboard/mouse, Xbox/PlayStation/Switch prompt glyphs incl. Z-button text, F1 menu (fullscreen, vsync, frame limit, aniso, resolution, prompts, face buttons, vibration, pad/keyboard remap), F3 info.
- Unreleased (built, not released): Start = pause/skip-cutscene, triggers = Devil Trigger, new keyboard map, fullscreen default, F2 fps-only, restyled F1 menu (see CHANGELOG Unreleased).
- Unverified by real use: F1 remap flow, vsync/frame-limit/aniso effects, launcher logo after the rename, fullscreen on the user's monitor.
- 1.0 includes the crash report, log header, issue template and CHANGELOG.md (the v1.0 release was re-published with them). Keep `CHANGELOG.md` current (Unreleased section).
- Not in the launcher yet: vsync, fps_cap, aniso, rumble settings.

## Next steps
- Ultrawide (opt-in), MSAA/FSR, texture-replacement folder, launcher settings for the new options, more verification across levels.

## Joe 2 status (fork of Recompful Joe)
- Disc G2VE08 (US), main.dol 3 MB, code 0x800034A0-0x802AD9E0, GCC (SN ProDG) C library like game 1. Names: SDK signatures plus `vj/names-manual.tsv` (console write 802ACB38, OSLoadContext 80262468, OSCreateThread 80266DB4, PPCHalt 802602D8, RealMode 80265004).
- `tools/` is a junction to the Recompful Joe project's tools folder (not a copy); recreate it or copy the folder if you move this project.
- Checked: setup from the .rvz, boot, intro movie with audio, new game into the first cutscene.
- Glyphs: `known[]` has the Z pill (21FD270F93DF50D5); `zlines[]` has the Tutorial 01 "(press the START/PAUSE to exit the screen.)" sheet (728258F7BA32E7F5, 512x128, START/PAUSE replaced by the Start glyph). Other tutorial sheets mention no buttons so far; unverified in play. No skip-prompt detection needed (Start works everywhere). TODO: Silvia/Six Machine controls, play-through for stalls, more prompt textures if found.
- Joe 2 1.1 (merged from Recompful Joe 1.1-1.3 and its later unreleased work; not released): real 16:9, interpolation, savestates, new F1 menu, Recomp Achievements (RetroAchievements removed), EU disc G2VP08 (`vj/names-manual-eu.tsv`), Language row.
- Savestates (`wiikit/runtime/savestate.cpp`): taken/loaded only inside the hook `vj_frame` (main's per-frame function, US 801FDEAC / EU 80200E58; the two builds' code differs). Other guest threads wait in OSLoadContext; a load rebuilds them with `ppc_resume`. A new device field must be added to its module's `*_state`. Not possible during movies (the hook does not run), so a load presses Start until it does.
- EU 60Hz: hook `vj_60hz` (80245F44, same code as game 1's routine; state at byte 2 of *(r13-0x74A8), answer at byte 3, done flags at r13-0x7520). No fake button presses.
- Z swaps characters here, so game 1's Z/Start cutscene handling and `glyphs_z_prompt` were not ported: Start skips by itself.
- Testing: dev runs need `--fonts tools/dolphin-sys` (else "guest read at 00000014" in OSInitFont) and `--dump DIR` needs the folder. `WIIKIT_STATE="30:save 45:load"` (slot 1; dev states live in `build/dev-*/saves/states`). With `--no-card` the game asks to continue without saving and defaults to Retry: script `8:A 11:U 12:A`. Tutorial 01's pages are timed by audio, so they never advance with `--no-audio`.
- Unverified: L3+R3 and stick navigation on a real pad, EU prompt-glyph hashes (`WIIKIT_TEXDUMP`), tutorial exit with Start, launcher clicks, Recomp Achievements under RecompLauncher.
