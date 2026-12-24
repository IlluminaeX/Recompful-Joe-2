#include "overlay_text.h"
#include <algorithm>
#ifdef _WIN32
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

static int line_h(const OvLine& l, int row) { return (l.style == 1 ? row * 2 : l.style == 3 ? row * 3 / 2 : row) + (l.gap ? row / 3 : 0); }

int ov_height(const std::vector<OvLine>& lines, int row_h) {
    int h = row_h / 2;
    for (const OvLine& l : lines) h += line_h(l, row_h);
    return h;
}

// The menu in the launcher's colours: ink blue, one red accent, cyan values. Drawn at twice the size with
// magenta as "nothing here" and averaged down, which smooths the rounded corners and the lettering.
int ov_render(const std::vector<OvLine>& lines, int width, int row_h, int px, std::vector<uint8_t>& rgba) {
    if (lines.empty() || width < 16) return 0;
    const bool fps = lines.size() == 1 && lines[0].style == 4, pill = lines.size() == 1 && lines[0].style == 5;
    const int height = fps ? row_h * 2 : pill ? row_h : ov_height(lines, row_h);
    if (height > 2048) return 0;
    const int S = fps ? 1 : 2, W = width * S, H = height * S;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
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
    const COLORREF kInk = RGB(18, 17, 30), kEdge = RGB(92, 98, 126), kRed = RGB(226, 30, 58), kCyan = RGB(104, 200, 240),
                   kSoft = RGB(228, 231, 242), kDim = RGB(140, 146, 170), kLine = RGB(52, 54, 78), kWhite = RGB(255, 255, 255);
    auto box = [&](int x0, int y0, int x1, int y1, int rad, COLORREF fill, COLORREF edge) {
        HBRUSH b = CreateSolidBrush(fill);
        HPEN p = CreatePen(PS_INSIDEFRAME, S, edge);
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
        RoundRect(dc, x0, y0, x1, y1, rad, rad);
        SelectObject(dc, op); SelectObject(dc, ob);
        DeleteObject(p); DeleteObject(b);
    };
    auto rect = [&](int x0, int y0, int x1, int y1, COLORREF c) {
        RECT r{x0, y0, x1, y1};
        HBRUSH b = CreateSolidBrush(c);
        FillRect(dc, &r, b);
        DeleteObject(b);
    };
    rect(0, 0, W, H, RGB(255, 0, 255));
    const int R = row_h * S, P = px * S;
    box(0, 0, W, H, pill ? R / 2 : R, kInk, kEdge);
    HFONT normal = CreateFontW(-P, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HFONT small_ = CreateFontW(-P * 4 / 5, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HFONT title = CreateFontW(-P * 2, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Impact");
    const UINT fmt = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    auto text = [&](const std::wstring& t, RECT r, HFONT f, COLORREF c, UINT align) {
        if (t.empty()) return;
        SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c);
        DrawTextW(dc, t.c_str(), (int)t.size(), &r, fmt | align);
    };
    const int inset = R / 3, pad = R * 2 / 3;
    int top = pill ? 0 : R / 4;
    for (const OvLine& l : lines) {
        const size_t tab = l.text.find('\t');
        const std::wstring a = wide(tab == std::string::npos ? l.text : l.text.substr(0, tab));
        std::wstring v = tab == std::string::npos ? std::wstring() : wide(l.text.substr(tab + 1));
        if (l.gap) { rect(pad, top + R / 6, W - pad, top + R / 6 + S, kLine); top += R / 3; }
        const int h = line_h(OvLine{l.text, l.style}, row_h) * S;
        RECT r{pad, top, W - pad, top + h};
        if (pill) {
            box(R / 4, R / 4, R / 4 + 4 * S, H - R / 4, 4 * S, kRed, kRed);
            r.left = R / 2 + 4 * S;
            text(a, r, normal, kWhite, DT_LEFT | DT_END_ELLIPSIS);
        } else if (l.style == 1) {   // a slanted red tab, the title, and a rule under them
            const int y0 = top + h / 2 - P, y1 = top + h / 2 + P;
            POINT pt[4] = {{pad + P / 3, y0}, {pad + P * 2 / 3, y0}, {pad + P / 3, y1}, {pad, y1}};
            HBRUSH red = CreateSolidBrush(kRed);
            HGDIOBJ ob = SelectObject(dc, red), op = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, pt, 4);
            SelectObject(dc, op); SelectObject(dc, ob);
            DeleteObject(red);
            r.left += P;
            text(a, r, title, kWhite, DT_LEFT);
            text(v, r, small_, kDim, DT_RIGHT);
            rect(pad, top + h - 2 * S, W - pad, top + h, kRed);
        } else if (l.style == 3) {
            rect(pad, top + R / 6, W - pad, top + R / 6 + S, kLine);
            r.top += R / 6;
            text(a, r, small_, kDim, DT_CENTER);
        } else {
            const bool on = l.style == 2;
            if (on) box(inset, top + S, W - inset, top + h - S, R / 2, kRed, RGB(255, 150, 164));
            text(a, r, normal, on ? kWhite : kSoft, DT_LEFT);
            if (l.sub) v = L"\u203A";
            else if (on && l.arrows) v = L"\u2039   " + v + L"   \u203A";
            text(v, r, normal, on ? kWhite : l.sub ? kDim : kCyan, DT_RIGHT);
        }
        top += h;
    }
    GdiFlush();
    rgba.resize((size_t)width * height * 4);
    const uint8_t* s = (const uint8_t*)bits;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            int sum[3] = {0, 0, 0}, n = 0;
            for (int j = 0; j < S; ++j)
                for (int i = 0; i < S; ++i) {
                    const uint8_t* q = s + ((size_t)(y * S + j) * W + x * S + i) * 4;
                    if (q[0] == 255 && q[1] == 0 && q[2] == 255) continue;
                    sum[0] += q[2]; sum[1] += q[1]; sum[2] += q[0]; ++n;
                }
            uint8_t* o = &rgba[((size_t)y * width + x) * 4];
            for (int k = 0; k < 3; ++k) o[k] = (uint8_t)(n ? sum[k] / n : 0);
            o[3] = (uint8_t)(n * 246 / (S * S));
        }
    SelectObject(dc, old);
    DeleteObject(normal); DeleteObject(small_); DeleteObject(title);
    DeleteObject(bmp);
    DeleteDC(dc);
    return height;
}
#else
int ov_height(const std::vector<OvLine>&, int) { return 0; }
int ov_render(const std::vector<OvLine>&, int, int, int, std::vector<uint8_t>&) { return 0; }
#endif
