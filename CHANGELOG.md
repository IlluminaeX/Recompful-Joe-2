# Changelog

## 1.1.1

- Better `run.log` and `setup.log` for problem reports: a summary at the end of every run (system, settings, graphics, audio, pads), notes when the picture stops, timestamps, the last lines of a run that did not end properly, and fuller setup errors. Folder paths are kept out. Nothing is sent automatically.
- Possible fix for an all-black screen (reported on integrated Intel graphics with Recompful Joe, not reproduced): the game checks that its picture reaches the window and draws it another way if it does not. `run.log` says what it found.
- Fixed: setup failed with "extraction failed: ... not found" when the disc image was on a different drive from the game.

## 1.1
- Brings in what Recompful Joe got after its 1.0 (runtime and launcher), for Viewtiful Joe 2.
- Savestates, four slots: F5 saves, F8 loads, or use the F1 menu. A state can be loaded after restarting the game; loading during a movie skips the movie first. States are kept in `data/saves/states`. A state does not turn the memory card back, and cannot be taken during movies.
- New F1 menu in the launcher's colours, with Video and Controls pages. It opens with L3 + R3 as well as F1 or the Guide button and is usable with a gamepad.
- Real 16:9 (launcher: WIDESCREEN; F1 menu; ini `aspect = 16:9`): the 3D world is widened and everything 2D (menus, HUD, text, film-strip frame, fades) fills the whole screen; movies stay 4:3 with bars. `--stretch` gives the old stretched picture.
- Frame interpolation (F1 menu, ini `interpolation = auto|0`, `--no-interp`) for screens above 60 Hz. Experimental. It stays off in movies and film-strip cutscenes.
- European disc (G2VP08) supported next to the US one; switching disc rebuilds the game by itself. Languages (English, French, German, Italian, Spanish) via the launcher's Language row, ini `language` or `--language`. The "60Hz mode?" question is skipped and the game starts in 60 Hz (ini `pal60 = 0` keeps 50 Hz). The European disc's localized button-prompt pictures are not replaced yet.
- Recomp Achievements events (movies and stage files) for RecompLauncher.
- Launcher: new calmer look, Language row, live translations, update notice.
- Keyboard: Enter / Keypad Enter also jump and confirm; Tab also swaps Joe and Silvia (Z). The default `keys.txt` is version 5 (an older one is kept as `keys.old.txt`).
- Laptops with two graphics cards use the NVIDIA or AMD one.
- `run.log` keeps its first lines and shows file names only, never folders.
- The compiled game is rebuilt after any update whose inputs changed.
- Resolution "Auto" stops at 2x on integrated Intel graphics.

## 1.0
- First build of Recompful Joe 2 (Viewtiful Joe 2, US, G2VE08), forked from Recompful Joe's runtime and launcher.
- Boots from the .rvz, plays the intro and the first cutscenes with video and audio; new blue/pink launcher theme.
- Button prompts: the Z pill and the Tutorial 01 "(press the START/PAUSE to exit the screen.)" line now follow your controller (Xbox / PlayStation / Switch / keyboard). Controls: Options/Start = pause / skip / exit tutorial, triggers (R2) = swap Joe / Silvia.
- Known gaps: other tutorials' button prompts were not found on the disc and still show the GameCube pictures; Silvia's moves need a play-through to confirm.
