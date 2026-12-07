// The port's overlay text: rows of text drawn into an RGBA panel with the system's fonts (Windows GDI).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct OvLine {
    std::string text;      // "label\tvalue": the value is drawn at the right edge
    int style = 0;         // 0 normal, 1 heading, 2 chosen, 3 hint, 4 the fps box (plain, rounded, grey)
};
// Draws the lines into a width x (rows * row_h + margins) panel; px is the font's height in pixels.
// Fills rgba (top row first) and returns the panel's height; 0 when text can't be drawn here.
int ov_render(const std::vector<OvLine>& lines, int width, int row_h, int px, std::vector<uint8_t>& rgba);
