# Recompful Joe 2

A PC port of the GameCube game **Viewtiful Joe 2 (US G2VE08 or Europe G2VP08)**, built from **your own disc** on your own PC.
Nothing from the game is in this download: no game files and no recompiled game code.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

**[Download the latest release](https://github.com/IlluminaeX/Recompful-Joe-2/releases/latest)** (Windows x64 zip, with SHA-256).

## Features
- Real 16:9: the 3D world is widened (more of the stage at both sides) and the menus, HUD and backgrounds fill the whole screen; movies stay 4:3. Turn it off for the original 4:3 picture.
- Frame interpolation for high refresh rate screens (120/144/180 Hz): in-between frames when the picture is shown faster than 60 fps (experimental).
- Plays at any window size; the picture always scales to the full window height.
- Render scale up to 4x, VSync, frame limit and anisotropic filtering (press F1 for the options menu, F2 for the frame rate).
- Xbox, PlayStation or Switch button prompts replace the GameCube ones in the game's own screens.
- Remappable gamepad buttons and keyboard keys, rumble, up to 4 pads.
- European disc supported, with the console language (English, French, German, Spanish, Italian) chosen in the launcher or `recompful.ini`.
- Recomp Achievements through RecompLauncher.
- Savestates, four slots (F5 save, F8 load, or the F1 menu).

## Requirements
- **Windows 10 or 11, 64-bit only.**
- A GPU with OpenGL 4.5.
- About 1.5 GB free disk space and a minute or two for the one-time build.
- Your own Viewtiful Joe 2 disc image (US or Europe): `.iso`, `.rvz`, `.gcm`, `.wia`, `.ciso` or `.gcz`.

## First run
1. Start **Recompful Joe 2 Launcher.exe**.
2. Click **Browse** and choose your disc image.
3. Click **COMPILE GAME**. The disc is read, the game code is translated and compiled for your PC (once).
4. **PLAY** unlocks when it finishes. Later runs go straight to PLAY.

A different game is rejected by its game ID. Switching to a disc of the other region rebuilds the game by itself.
You can also start `Recompful Joe 2.exe` directly; if the game is not built yet it opens the launcher.

## Controls
Default is *by label*: Cross / A = jump (the game's A), Circle / B = the game's B.
Keyboard keys are in `keys.txt` inside the data folder (see below). Gamepads are hot-pluggable, up to 4 players, with rumble.
Switch to *by position* in the launcher if you prefer the GameCube layout.
X / Square punches, Y / Triangle kicks, L / R are VFX slow and Mach speed, the analog triggers swap Joe and Silvia (the game's Z), Start (Options) pauses, skips cutscenes and leaves tutorial screens (Back / Select does nothing). The game's on-screen A, B, L, R, Start and stick prompts show the buttons of the pad you last used (Xbox, PlayStation or Switch); the keyboard shows its own keys where the game names Start or Z. Change this under *Button icons* in the launcher, or drop your own PNGs into `data/textures/buttons/<xbox|playstation|switch|keyboard>/` (`a b l r z start stick_l stick_r`).

| Action | Keyboard / mouse | Gamepad |
|---|---|---|
| Move | WASD or arrows | left stick / d-pad |
| Jump / confirm | Space, Enter | A / Cross |
| Punch | J, left click | X / Square |
| Kick | K, right click | Y / Triangle |
| Zoom (camera) | Backspace, C | B / Circle, right stick |
| Swap Joe / Silvia (Z) | F or Tab | LT / RT |
| VFX slow / Mach speed | Q / E | L / R |
| Pause, skip cutscene (Start) | Esc | Start |
| Settings menu / fps | F1 / F2 | L3 + R3 (both sticks pressed in) or Guide |
| Save / load state | F5 / F8 | menu (L3 + R3) |
| Fullscreen | F11 or Alt+Enter | |

## Achievements
- **Recomp Achievements** (RecompLauncher): the game reports events to RecompLauncher when it is started from it; nothing happens without it. Its list for this game is kept by RecompLauncher (a draft is in `vj/achievements`).

## Where files go
Everything generated lives in the `data` folder next to the exe (never shared, never inside the download):
`orig` (your extracted disc, so the `.iso` can be deleted afterwards), `recompful.dll` (the compiled game), `recompful.ini` (settings), `keys.txt`,
`saves` (Dolphin-compatible memory card; savestates in `saves/states`), `cache` (shader cache), `setup.log`, `run.log`.
Set the `RECOMPLAUNCHER_DATA` environment variable to put it somewhere else. To move the game, move the whole folder.

## RecompLauncher
`recomplauncher.json` lets RecompLauncher install, prepare and run this port. Setup prints `progress` lines and
`wrong-input` for a bad disc.

## Troubleshooting
Check `setup.log` (build) and `run.log` (game) in the data folder. To rebuild the game, press COMPILE GAME again
(or run `Recompful Joe 2.exe --prepare --force --game=<disc>`).

## Reporting problems
Open an issue at https://github.com/IlluminaeX/Recompful-Joe-2/issues and attach the log from the `data` folder next to the exe: `run.log` for the game (it holds the newest run; after a crash it ends with a `==== CRASH ====` block), `setup.log` for the one-time compile. The log lists your version, Windows version and settings, and contains no folder or user names. Never attach game files, disc images or saves. RecompLauncher users get the same log in the crash report it offers to send.

## Building from source
`build.ps1` (`vj/package.ps1`) builds the runtime and launcher and packages `dist/RecompfulJoe2`; `release.ps1` (`vj/release.ps1`) also audits that no game data is inside and writes the zip and checksum. It needs a `tools/` folder with LLVM-mingw, CMake, a standalone Python and `dtk` (not included in this repository). `wiikit/` is the recompilation runtime this port is built on, with this port's changes.

## Credits
- **wiikit** by Samuele Voltan (MIT): recompiler and runtime.
- **Kenney** (CC0): controller button glyphs.
- **rcheevos** and the RecompLauncher achievements SDK (`wiikit/third_party/rl-achievements`): Recomp Achievements; see `NOTICE.txt`.
- LLVM-mingw, Python, SDL3 and dtk are bundled in the release under their own licenses; see `NOTICE.txt`.
- *Viewtiful Joe 2* is a Capcom game. This is an unofficial fan project and contains none of its assets.

## Licenses
See `LICENSE` and `NOTICE.txt`.
