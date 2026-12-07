# Recompful Joe 2

A PC port of the GameCube game **Viewtiful Joe 2 (US, G2VE08)**, built from **your own disc** on your own PC.
Nothing from the game is in this download: no game files and no recompiled game code.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

## Requirements
- **Windows 10 or 11, 64-bit only.**
- A GPU with OpenGL 4.5.
- About 1.5 GB free disk space and a minute or two for the one-time build.
- Your own Viewtiful Joe 2 (US) disc image: `.iso`, `.rvz`, `.gcm`, `.wia`, `.ciso` or `.gcz`.

## First run
1. Start **Recompful Joe 2 Launcher.exe**.
2. Click **Browse** and choose your disc image.
3. Click **COMPILE GAME**. The disc is read, the game code is translated and compiled for your PC (once).
4. **PLAY** unlocks when it finishes. Later runs go straight to PLAY.

A wrong region or a different game is rejected by its game ID.
You can also start `Recompful Joe 2.exe` directly; if the game is not built yet it opens the launcher.

## Controls
Default is *by label*: Cross / A = jump (the game's A), Circle / B = the game's B.
Keyboard keys are in `keys.txt` inside the data folder (see below). Gamepads are hot-pluggable, up to 4 players, with rumble.
Switch to *by position* in the launcher if you prefer the GameCube layout.
X / Square punches, Y / Triangle kicks, L / R are VFX slow and Mach speed, the analog triggers are Z (Devil Trigger), Start pauses and, while the game asks "When you've had enough...", skips the cutscene (Back / Select does nothing). The game's on-screen A, B, L, R, Start and stick prompts show the buttons of the pad you last used (Xbox, PlayStation or Switch); the keyboard shows its own keys where the game names Start or Z. Change this under *Button icons* in the launcher, or drop your own PNGs into `data/textures/buttons/<xbox|playstation|switch|keyboard>/` (`a b l r z start stick_l stick_r`).

| Action | Keyboard / mouse | Gamepad |
|---|---|---|
| Move | WASD or arrows | left stick / d-pad |
| Jump | Space | A / Cross |
| Punch | J, left click | X / Square |
| Kick | K, right click | Y / Triangle |
| Zoom (camera) | Backspace, C | B / Circle, right stick |
| Devil Trigger (Z) | F | LT / RT |
| VFX slow / Mach speed | Q / E | L / R |
| Pause, skip cutscene (Start) | Esc or Enter | Start |
| Settings menu / fps | F1 / F2 | Guide button |
| Fullscreen | F11 or Alt+Enter | |

## Where files go
Everything generated lives in the `data` folder next to the exe (never shared, never inside the download):
`orig` (your extracted disc, so the `.iso` can be deleted afterwards), `recompful.dll` (the compiled game), `recompful.ini` (settings), `keys.txt`,
`saves` (Dolphin-compatible memory card), `cache` (shader cache), `setup.log`, `run.log`.
Set the `RECOMPLAUNCHER_DATA` environment variable to put it somewhere else. To move the game, move the whole folder.

## RecompLauncher
`recomplauncher.json` lets RecompLauncher install, prepare and run this port. Setup prints `progress` lines and
`wrong-input` for a bad disc.

## Troubleshooting
To report a problem, attach `run.log` (it ends with a `==== CRASH ====` block after a crash) or `setup.log` from the data folder to a GitHub issue; they contain no user names or folders and never any game files. Check `setup.log` (build) and `run.log` (game) in the data folder. To rebuild the game, press COMPILE GAME again
(or run `Recompful Joe 2.exe --prepare --force --game=<disc>`).

## Licenses
See `LICENSE` and `NOTICE.txt`. Unofficial fan project.
