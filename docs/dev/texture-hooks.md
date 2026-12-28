# Button-prompt texture hooks

The runtime hashes each decoded UI texture (`hash(tile data) ^ hash(palette) ^ palette_fmt`). `wiikit/runtime/glyphs.cpp` maps known hashes to a glyph id and box-filters the CC0 glyph PNG into the texture at decode time. Family (Xbox/PlayStation/Switch) follows the last-used device; keyboard keeps the originals. Users can override glyphs with PNGs in `data/textures/buttons/<family>/`.

"Z Button" text images are patched per image (erase rectangle, band, tail copied after the glyph) from the `zlines[]` table.

Find hashes offline by parsing the disc UI containers (`files/core/st*mes.eff`, `files/data/*.dat`), reproducing the hash, and checking the decoded sheets by eye. `--dump-textures` dumps what the running game uploads.

## Skip prompt and Start
Start pauses and skips by itself in Joe 2, so `update_pad()` does not translate it. `glyphs_seen()` (from `gx.cpp`) is left from Recompful Joe and only logs.
