// Button prompts that follow the player's controller: the game's own A, B, L, R, stick and C-stick
// pictures are swapped for the Xbox / PlayStation / Switch glyphs when the last device used is such a
// pad. The pictures are found by the hash of their data (as the game's files hold them), so nothing
// of the game is shipped. Glyph PNGs: <data>/textures/buttons/<family>/<id>.png first, then the ones
// installed next to the program (buttons/<family>/<id>.png). ids: a b l r stick_l stick_r.
#pragma once
#include <cstdint>
#include <string>

void glyphs_init(const std::string& mode, bool face_by_label);   // auto | xbox | playstation | switch | original
void glyphs_connected(int sdl_pad_type);                          // the first pad's type, -1 none
void glyphs_used(int sdl_pad_type);                               // a device was just used: pad type, -1 the keyboard
int glyphs_epoch();                                               // changes when the pictures to show change
bool glyphs_known(uint64_t key);                                  // one of the game's button pictures
void glyphs_apply(uint64_t key, int w, int h, uint8_t* rgba);     // replaces the decoded picture, if a glyph is due
void glyphs_refresh();                                            // the pictures are drawn again (a setting changed)
void glyphs_seen(uint64_t key);                                   // a picture was just used for a draw (notes the cutscene skip prompt)
bool glyphs_skip_prompt();                                        // the "When you've had enough, press ..." text is on screen: Start skips
