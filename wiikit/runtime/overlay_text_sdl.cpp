// The overlay panel drawn with SDL3_ttf and plain pixel code: the portable counterpart of the GDI
// renderer in overlay_text.cpp (same looks: crimson stripes, yellow/black/red frame, slanted bars,
// outlined lettering). Used on Linux, and on Windows with -DWIIKIT_SDL_TEXT=ON.
// Fonts: Impact if installed (headings), else the system's bold sans; found with fontconfig, else known paths.
#include "overlay_text.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace {
struct RGB { uint8_t r, g, b; };
struct Img {
    int w, h; std::vector<uint8_t>& p;
    void set(int x, int y, RGB c, int a = 255) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t* d = &p[((size_t)y * w + x) * 4];
        d[0] = (uint8_t)((c.r * a + d[0] * (255 - a)) / 255); d[1] = (uint8_t)((c.g * a + d[1] * (255 - a)) / 255); d[2] = (uint8_t)((c.b * a + d[2] * (255 - a)) / 255); d[3] = 255;
    }
    void rect(int x0, int y0, int x1, int y1, RGB c) { for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) set(x, y, c); }
    // a slanted bar (parallelogram), grown by e pixels on every side
    void bar(int l, int t, int rr, int b, int slant, RGB c, int e = 0) {
        for (int y = t - e; y < b + e; ++y) {
            float k = b > t ? std::clamp((y - t) / (float)(b - t), 0.f, 1.f) : 0.f;
            int xl = (int)std::lround(l - slant * k) - e, xr = (int)std::lround(rr - slant * k) + e;
            for (int x = xl; x < xr; ++x) set(x, y, c);
        }
    }
};

bool have(const std::string& p) {
#ifdef _WIN32
    FILE* f = std::fopen(p.c_str(), "rb"); if (f) std::fclose(f); return f != nullptr;
#else
    return access(p.c_str(), R_OK) == 0;
#endif
}
std::string find_font(const char* pattern, const std::initializer_list<const char*>& fallbacks) {
#ifndef _WIN32
    std::string cmd = std::string("fc-match -f '%{file}' '") + pattern + "' 2>/dev/null";
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char b[1024] = {}; size_t n = std::fread(b, 1, sizeof b - 1, p); pclose(p);
        if (n && have(b)) return b;
    }
#endif
    for (const char* f : fallbacks) if (have(f)) return f;
    return "";
}
struct Fonts {
    std::string impact, sans;
    std::map<int, TTF_Font*> a, b;   // by pixel size: heading face, text face
    bool ok = false;
    Fonts() {
        ok = TTF_WasInit() || TTF_Init();
        impact = find_font("Impact", {"C:/Windows/Fonts/impact.ttf", "/usr/share/fonts/TTF/impact.ttf", "/usr/share/fonts/truetype/msttcorefonts/Impact.ttf"});
        sans = find_font("sans:semibold", {"/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf", "C:/Windows/Fonts/segoeuib.ttf"});
        if (impact.empty() || impact.find("mpact") == std::string::npos) impact = find_font("sans:bold", {"/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"});
        if (impact.empty()) impact = sans;
        if (sans.empty()) sans = impact;
    }
    TTF_Font* get(std::map<int, TTF_Font*>& m, const std::string& path, int px) {
        if (!ok || path.empty()) return nullptr;
        auto it = m.find(px);
        if (it != m.end()) return it->second;
        TTF_Font* f = TTF_OpenFont(path.c_str(), (float)px);
        return m[px] = f;
    }
};
Fonts& fonts() { static Fonts f; return f; }

struct Glyphs { SDL_Surface* s = nullptr; ~Glyphs() { if (s) SDL_DestroySurface(s); } };
// the width/height of a string
void measure(TTF_Font* f, const std::string& t, int& w, int& h) { w = h = 0; if (f && !t.empty()) TTF_GetStringSize(f, t.c_str(), 0, &w, &h); }
// blends the string's coverage in colour c with its top-left at (x, y)
void blit(Img& im, TTF_Font* f, const std::string& t, int x, int y, RGB c, int alpha = 255) {
    if (!f || t.empty()) return;
    SDL_Surface* s = TTF_RenderText_Blended(f, t.c_str(), 0, SDL_Color{255, 255, 255, 255});
    if (!s) return;
    SDL_Surface* q = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    if (!q) return;
    for (int j = 0; j < q->h; ++j) {
        const uint8_t* row = (const uint8_t*)q->pixels + (size_t)j * q->pitch;
        for (int i = 0; i < q->w; ++i) if (row[i * 4 + 3]) im.set(x + i, y + j, c, row[i * 4 + 3] * alpha / 255);
    }
    SDL_DestroySurface(q);
}
void outlined(Img& im, TTF_Font* f, const std::string& t, int x, int y, RGB fill, int stroke) {
    for (int dy = -stroke; dy <= stroke; ++dy)
        for (int dx = -stroke; dx <= stroke; ++dx)
            if ((dx || dy) && dx * dx + dy * dy <= stroke * stroke + 1) blit(im, f, t, x + dx, y + dy, RGB{0, 0, 0});
    blit(im, f, t, x, y, fill);
}
}  // namespace

int ov_render(const std::vector<OvLine>& lines, int width, int row_h, int px, std::vector<uint8_t>& rgba) {
    const int margin = row_h / 2;
    const int height = margin * 2 + (int)lines.size() * row_h;
    if (lines.empty() || width < 16 || height > 4096) return 0;
    Fonts& F = fonts();
    if (!F.ok || (F.impact.empty() && F.sans.empty())) return 0;   // no font: nothing can be drawn here
    rgba.assign((size_t)width * height * 4, 0);
    Img im{width, height, rgba};
    TTF_Font* normal = F.get(F.a, F.impact, px);
    TTF_Font* title = F.get(F.a, F.impact, px * 3 / 2);
    TTF_Font* hint = F.get(F.b, F.sans, std::max(8, px * 4 / 5));

    if (lines.size() == 1 && lines[0].style == 4) {   // the fps counter: a plain rounded grey box
        const int rad = std::max(8, row_h / 2) / 2;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                int cx = std::clamp(x, rad, width - 1 - rad), cy = std::clamp(y, rad, height - 1 - rad);
                float d = std::hypot((float)(x - cx), (float)(y - cy));
                if (d > rad + 0.5f) continue;
                uint8_t* o = &rgba[((size_t)y * width + x) * 4];
                bool edge = d > rad - 1.0f || x == 0 || y == 0 || x == width - 1 || y == height - 1;
                o[0] = edge ? 96 : 48; o[1] = edge ? 96 : 48; o[2] = edge ? 102 : 52; o[3] = 215;
            }
        TTF_Font* f = F.get(F.b, F.sans, px);
        int tw, th; measure(f, lines[0].text, tw, th);
        Img over{width, height, rgba};
        blit(over, f, lines[0].text, (width - tw) / 2, (height - th) / 2, RGB{255, 255, 255});
        for (size_t i = 0; i < (size_t)width * height; ++i) if (rgba[i * 4 + 3] == 255) rgba[i * 4 + 3] = 215;   // text drawn over the box keeps its alpha
        return height;
    }

    const RGB kYellow{255, 212, 0}, kRed{232, 17, 45};
    im.rect(0, 0, width, height, RGB{20, 0, 6});
    {   // diagonal stripes, as on the launcher's backdrop
        int sw = std::max(6, row_h / 2), step = std::max(24, row_h * 3 / 2);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (((x + y + sw / 2) % step) < sw) im.set(x, y, RGB{48, 0, 12});
    }
    {   // frame: yellow, black, red, 2 px each
        const RGB cols[3] = {kYellow, RGB{0, 0, 0}, kRed};
        for (int i = 0; i < 3; ++i) {
            int o = i * 2;
            im.rect(o, o, width - o, o + 2, cols[i]); im.rect(o, height - o - 2, width - o, height - o, cols[i]);
            im.rect(o, o, o + 2, height - o, cols[i]); im.rect(width - o - 2, o, width - o, height - o, cols[i]);
        }
    }
    const int slant = row_h / 4, stroke = std::max(1, px / 14);
    for (size_t i = 0; i < lines.size(); ++i) {
        const OvLine& l = lines[i];
        const int top = margin + (int)i * row_h, bot = top + row_h;
        const int rl = margin + slant + px / 2, rr = width - margin - slant - px / 2;
        const int bl = margin / 2 + slant, br = width - margin / 2;   // the bar's top edge; its bottom edge leans left by `slant`
        if (l.style == 1) {
            im.bar(bl, top + 3, br, bot - 3, slant, RGB{0, 0, 0}, 1);
            im.bar(bl, top + 3, br, bot - 3, slant, kRed);
        } else if (l.style == 2) {
            im.bar(bl, top + 3, br, bot - 3, slant, RGB{255, 255, 255}, 3);
            im.bar(bl, top + 3, br, bot - 3, slant, RGB{0, 0, 0}, 1);
            im.bar(bl, top + 3, br, bot - 3, slant, kYellow);
        }
        size_t tab = l.text.find('\t');
        std::string a = tab == std::string::npos ? l.text : l.text.substr(0, tab);
        std::string v = tab == std::string::npos ? std::string() : l.text.substr(tab + 1);
        TTF_Font* f = l.style == 1 ? title : l.style == 3 ? hint : normal;
        int aw, ah, vw, vh;
        measure(f, a, aw, ah); measure(f, v, vw, vh);
        int ay = top + (row_h - ah) / 2, vy = top + (row_h - vh) / 2;
        switch (l.style) {
            case 1: outlined(im, f, a, rl, ay, RGB{255, 255, 255}, stroke); break;
            case 2: blit(im, f, a, rl, ay, RGB{0, 0, 0}); if (!v.empty()) blit(im, f, v, rr - vw, vy, RGB{0, 0, 0}); break;
            case 3: blit(im, f, a, rl, ay, RGB{255, 190, 150}); break;
            default: outlined(im, f, a, rl, ay, RGB{255, 255, 255}, 1); if (!v.empty()) outlined(im, f, v, rr - vw, vy, kYellow, 1); break;
        }
    }
    for (size_t i = 0; i < (size_t)width * height; ++i) rgba[i * 4 + 3] = 240;
    return height;
}
