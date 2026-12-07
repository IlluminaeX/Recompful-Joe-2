# Button-prompt texture hooks

The runtime hashes each decoded UI texture (`hash(tile data) ^ hash(palette) ^ palette_fmt`). `wiikit/runtime/glyphs.cpp` maps known hashes to a glyph id and box-filters the CC0 glyph PNG into the texture at decode time. Family (Xbox/PlayStation/Switch) follows the last-used device; keyboard keeps the originals. Users can override glyphs with PNGs in `data/textures/buttons/<family>/`.

"Z Button" text images are patched per image (erase rectangle, band, tail copied after the glyph) from the `zlines[]` table.

Find hashes offline by parsing the disc UI containers (`files/core/st*mes.eff`, `files/data/*.dat`), reproducing the hash, and checking the decoded sheets by eye. `--dump-textures` dumps what the running game uploads.

## Skip prompt and Start
The "When you've had enough, press ..." text images (keys B30A68DE59916863, 3BA50AF5868181EC, 76EA96385CDF3A97, FCC9C1CBDB4667CF) get a Start glyph; the Devil Trigger tutorial line (934A539CA47A51DE) gets a Z glyph. `gx.cpp` calls `glyphs_seen(hash)` whenever one of them is bound for a draw; `glyphs_skip_prompt()` is true for 400 ms after that. `update_pad()` turns Start into Z (`CL_MINUS | CL_ZL`) only while it is true, so Start pauses everywhere else. The log prints `glyphs: skip prompt shown` once per prompt.
