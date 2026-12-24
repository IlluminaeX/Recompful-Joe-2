// The port's overlay text: rows of text drawn into an RGBA panel with the system's fonts (Windows GDI).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct OvLine {
    std::string text;      // "label\tvalue": the value is drawn at the right edge
    int style = 0;         // 0 row, 1 heading ("title\tsmall text"), 2 chosen row, 3 hint, 4 the fps box, 5 a message on its own
    bool arrows = false;   // a chosen row whose value left/right change
    bool sub = false;      // a row that opens a page
    bool gap = false;      // a divider above
};
// The height ov_render gives these lines.
int ov_height(const std::vector<OvLine>& lines, int row_h);
// Draws the lines into a panel; px is the font's height in pixels.
// Fills rgba (top row first) and returns the panel's height; 0 when text can't be drawn here.
int ov_render(const std::vector<OvLine>& lines, int width, int row_h, int px, std::vector<uint8_t>& rgba);
