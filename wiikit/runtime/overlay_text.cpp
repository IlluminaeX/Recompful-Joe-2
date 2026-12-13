#include "overlay_text.h"
#include <algorithm>
#if defined(_WIN32) && !defined(WIIKIT_SDL_TEXT)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
}  // namespace

// Text with a black outline (a comic-book title): the glyph outlines stroked wide, then the text filled over them.
static void outlined(HDC dc, const std::wstring& t, RECT r, UINT fmt, COLORREF fill, int stroke) {
    SetBkMode(dc, TRANSPARENT);
    if (stroke > 0) {
        for (int dy = -stroke; dy <= stroke; ++dy)
            for (int dx = -stroke; dx <= stroke; ++dx) {
                if ((dx || dy) && dx * dx + dy * dy <= stroke * stroke + 1) {
                    RECT o{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
                    SetTextColor(dc, RGB(0, 0, 0));
                    DrawTextW(dc, t.c_str(), (int)t.size(), &o, fmt);
                }
            }
    }
    SetTextColor(dc, fill);
    DrawTextW(dc, t.c_str(), (int)t.size(), &r, fmt);
}

// The panel wears the launcher's look: crimson stripes, a yellow frame, a slanted yellow bar on the chosen row,
// Impact lettering with a black outline.
int ov_render(const std::vector<OvLine>& lines, int width, int row_h, int px, std::vector<uint8_t>& rgba) {
    const int margin = row_h / 2;
    const int height = margin * 2 + (int)lines.size() * row_h;
    if (lines.empty() || width < 16 || height > 4096) return 0;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { DeleteDC(dc); return 0; }
    HGDIOBJ old = SelectObject(dc, bmp);
    if (lines.size() == 1 && lines[0].style == 4) {   // the fps counter: a plain rounded grey box
        const COLORREF key = RGB(255, 0, 255);
        RECT all{0, 0, width, height};
        HBRUSH kb = CreateSolidBrush(key), gb = CreateSolidBrush(RGB(48, 48, 52));
        FillRect(dc, &all, kb);
        HPEN gp = CreatePen(PS_SOLID, 1, RGB(96, 96, 102));
        HGDIOBJ ob = SelectObject(dc, gb), op = SelectObject(dc, gp);
        int rad = std::max(8, row_h / 2);
        RoundRect(dc, 0, 0, width, height, rad, rad);
        SelectObject(dc, op); SelectObject(dc, ob);
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        std::wstring t = wide(lines[0].text);
        DrawTextW(dc, t.c_str(), (int)t.size(), &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();
        rgba.resize((size_t)width * height * 4);
        const uint8_t* q = (const uint8_t*)bits;
        for (size_t i = 0; i < (size_t)width * height; ++i) {
            bool k = q[i * 4] == 255 && q[i * 4 + 1] == 0 && q[i * 4 + 2] == 255;
            rgba[i * 4] = q[i * 4 + 2]; rgba[i * 4 + 1] = q[i * 4 + 1]; rgba[i * 4 + 2] = q[i * 4]; rgba[i * 4 + 3] = k ? 0 : 215;
        }
        SelectObject(dc, of); SelectObject(dc, old);
        DeleteObject(f); DeleteObject(kb); DeleteObject(gb); DeleteObject(gp); DeleteObject(bmp); DeleteDC(dc);
        return height;
    }
    const COLORREF kYellow = RGB(255, 212, 0), kRed = RGB(232, 17, 45);
    RECT all{0, 0, width, height};
    HBRUSH bg = CreateSolidBrush(RGB(20, 0, 6)), yellow = CreateSolidBrush(kYellow), red = CreateSolidBrush(kRed);
    FillRect(dc, &all, bg);
    {   // diagonal stripes, as on the launcher's backdrop
        HRGN clip = CreateRectRgn(0, 0, width, height);
        SelectClipRgn(dc, clip);
        HPEN stripe = CreatePen(PS_SOLID, std::max(6, row_h / 2), RGB(48, 0, 12));
        HGDIOBJ op = SelectObject(dc, stripe);
        int step = std::max(24, row_h * 3 / 2);
        for (int x = -height; x < width; x += step) { MoveToEx(dc, x, height, nullptr); LineTo(dc, x + height, 0); }
        SelectObject(dc, op);
        DeleteObject(stripe);
        SelectClipRgn(dc, nullptr);
        DeleteObject(clip);
    }
    {   // frame: yellow, black, red
        HPEN pens[3] = {CreatePen(PS_SOLID, 2, kYellow), CreatePen(PS_SOLID, 2, RGB(0, 0, 0)), CreatePen(PS_SOLID, 2, kRed)};
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH)), op = SelectObject(dc, pens[0]);
        for (int i = 0; i < 3; ++i) {
            SelectObject(dc, pens[i]);
            Rectangle(dc, i * 2 + 1, i * 2 + 1, width - i * 2, height - i * 2);
        }
        SelectObject(dc, op); SelectObject(dc, ob);
        for (HPEN h : pens) DeleteObject(h);
    }
    HFONT normal = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Impact");
    HFONT title = CreateFontW(-px * 3 / 2, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Impact");
    HFONT hint = CreateFontW(-px * 4 / 5, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    const int slant = row_h / 4, stroke = std::max(1, px / 14);
    const UINT left_fmt = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, right_fmt = DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    for (size_t i = 0; i < lines.size(); ++i) {
        const OvLine& l = lines[i];
        const int top = margin + (int)i * row_h, bot = top + row_h;
        RECT r{margin + slant + px / 2, top, width - margin - slant - px / 2, bot};
        if (l.style == 1) {   // the heading: a red slanted bar
            POINT pt[4] = {{margin / 2 + slant, top + 3}, {width - margin / 2, top + 3}, {width - margin / 2 - slant, bot - 3}, {margin / 2, bot - 3}};
            HGDIOBJ ob = SelectObject(dc, red), op = SelectObject(dc, GetStockObject(BLACK_PEN));
            Polygon(dc, pt, 4);
            SelectObject(dc, op); SelectObject(dc, ob);
        } else if (l.style == 2) {   // the chosen row: a yellow slanted bar with a white rim, black edge
            POINT pt[4] = {{margin / 2 + slant, top + 3}, {width - margin / 2, top + 3}, {width - margin / 2 - slant, bot - 3}, {margin / 2, bot - 3}};
            HPEN white = CreatePen(PS_SOLID, 5, RGB(255, 255, 255)), black = CreatePen(PS_SOLID, 2, RGB(0, 0, 0));
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH)), op = SelectObject(dc, white);
            Polygon(dc, pt, 4);
            SelectObject(dc, black); SelectObject(dc, yellow);
            Polygon(dc, pt, 4);
            SelectObject(dc, op); SelectObject(dc, ob);
            DeleteObject(white); DeleteObject(black);
        }
        size_t tab = l.text.find('\t');
        std::wstring a = wide(tab == std::string::npos ? l.text : l.text.substr(0, tab));
        std::wstring v = tab == std::string::npos ? std::wstring() : wide(l.text.substr(tab + 1));
        switch (l.style) {
            case 1:   // heading: white Impact on the red bar, black outline
                SelectObject(dc, title);
                outlined(dc, a, r, left_fmt, RGB(255, 255, 255), stroke);
                break;
            case 2:   // chosen
                SelectObject(dc, normal);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(0, 0, 0));
                DrawTextW(dc, a.c_str(), (int)a.size(), &r, left_fmt);
                if (!v.empty()) DrawTextW(dc, v.c_str(), (int)v.size(), &r, right_fmt);
                break;
            case 3:   // the hint line
                SelectObject(dc, hint);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(255, 190, 150));
                DrawTextW(dc, a.c_str(), (int)a.size(), &r, left_fmt);
                break;
            default:
                SelectObject(dc, normal);
                outlined(dc, a, r, left_fmt, RGB(255, 255, 255), 1);
                if (!v.empty()) outlined(dc, v, r, right_fmt, kYellow, 1);
                break;
        }
    }
    GdiFlush();
    rgba.resize((size_t)width * height * 4);
    const uint8_t* s = (const uint8_t*)bits;
    for (size_t i = 0; i < (size_t)width * height; ++i) {
        rgba[i * 4] = s[i * 4 + 2]; rgba[i * 4 + 1] = s[i * 4 + 1]; rgba[i * 4 + 2] = s[i * 4]; rgba[i * 4 + 3] = 240;
    }
    SelectObject(dc, old);
    DeleteObject(normal); DeleteObject(title); DeleteObject(hint);
    DeleteObject(bg); DeleteObject(yellow); DeleteObject(red);
    DeleteObject(bmp);
    DeleteDC(dc);
    return height;
}
#elif !defined(WIIKIT_SDL_TEXT)
int ov_render(const std::vector<OvLine>&, int, int, int, std::vector<uint8_t>&) { return 0; }   // no text backend built
#endif
