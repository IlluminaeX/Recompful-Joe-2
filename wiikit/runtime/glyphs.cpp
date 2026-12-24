#include "glyphs.h"
#include "rt.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
enum Family { ORIGINAL = 0, XBOX = 1, PLAYSTATION = 2, SWITCH = 3, KEYBOARD = 4 };   // KEYBOARD: only the Z lines change (Esc / F keys)
const char* family_dir[] = {"", "xbox", "playstation", "switch", "keyboard"};

// the game's pictures, by the hash of their data and palette (offline, from the disc's files)
struct Known { uint64_t key; const char* id; };
const Known known[] = {
    {0x224C71124E32CA39ull, "a"},       {0xD71EA9EC01BCA7E1ull, "b"},
    {0xB3334B4F22DF340Eull, "l"},       {0x3B7D781FE1F4B0FAull, "r"},
    {0x0B059CC075701EC3ull, "stick_l"}, {0xEF7DD5CCBBE97DFCull, "stick_r"},
    {0x21FD270F93DF50D5ull, "z"},       // Joe 2: the Z pill (swap Joe / Silvia)
};

// the "press the Z Button" lines: the words are painted out and the Back / Select glyph goes in their place
struct ZLine { uint64_t key; int sw, sh, gh; const char* gid; int ex0, ex1, y0, y1, tx0, tx1, gap; int px0, px1, py0, py1; };   // erase, tail to keep, extra erase (the word "the" on the line above)
const ZLine zlines[] = {
    // Tutorial 01 end line: "(press the START/PAUSE to exit the screen.)"
    {0x728258F7BA32E7F5ull, 512, 128, 19, "start", 82, 190, 57, 77, 193, 331, 5, 0, -1, 0, 0},
};
const ZLine* zline_of(uint64_t k) { for (auto& z : zlines) if (z.key == k) return &z; return nullptr; }
// the Z lines that are the cutscene skip prompt ("When you've had enough, press ..."): Start skips them. The other one is the Devil Trigger tutorial.
bool is_skip(uint64_t) { return false; }   // Joe 2: Start works everywhere, no skip detection
std::atomic<int64_t> skip_seen{-1000000};   // when one of them was last drawn (ms)
int64_t now_ms() { return (int64_t)SDL_GetTicksNS() / 1000000; }

std::string mode_ = "auto";
bool by_label = true;
std::atomic<int> forced{-1};             // a family named by the setting
std::atomic<int> last_used{-2};          // -2 nothing yet, -1 keyboard, else an SDL pad type
std::atomic<int> connected{-1};
std::atomic<int> family_now{ORIGINAL};
std::atomic<int> epoch{1};

int family_of_type(int t) {
    switch (t) {
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return PLAYSTATION;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return SWITCH;
        case SDL_GAMEPAD_TYPE_GAMECUBE: return ORIGINAL;
        default: return XBOX;            // Xbox pads and any standard pad
    }
}
void recompute() {
    int f = ORIGINAL;
    if (forced >= 0) f = forced;
    else {
        int d = last_used.load();
        if (d == -2) d = connected.load();      // nothing pressed yet: the pad that is plugged in
        f = d < 0 ? KEYBOARD : family_of_type(d);   // the keyboard keeps the game's own pictures, but for the Z lines
    }
    if (f != family_now.exchange(f)) ++epoch;
}

struct Img { int w = 0, h = 0; std::vector<uint8_t> px; };   // RGBA, trimmed to what is drawn
std::mutex mx;
std::map<std::string, Img> files;
std::unordered_map<std::string, std::vector<uint8_t>> composed;

const Img* load(const std::string& path) {
    auto it = files.find(path);
    if (it != files.end()) return it->second.w ? &it->second : nullptr;
    Img img;
    if (SDL_Surface* s0 = SDL_LoadSurface(path.c_str())) {
        if (SDL_Surface* s = SDL_ConvertSurface(s0, SDL_PIXELFORMAT_RGBA32)) {
            int x0 = s->w, y0 = s->h, x1 = -1, y1 = -1;
            const uint8_t* p = (const uint8_t*)s->pixels;
            for (int y = 0; y < s->h; ++y)
                for (int x = 0; x < s->w; ++x)
                    if (p[y * s->pitch + x * 4 + 3] > 8) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
            if (x1 >= x0) {
                img.w = x1 - x0 + 1; img.h = y1 - y0 + 1; img.px.resize((size_t)img.w * img.h * 4);
                for (int y = 0; y < img.h; ++y) std::memcpy(&img.px[(size_t)y * img.w * 4], p + (y0 + y) * s->pitch + x0 * 4, (size_t)img.w * 4);
            }
            SDL_DestroySurface(s);
        }
        SDL_DestroySurface(s0);
    }
    Img& slot = files[path];
    slot = std::move(img);
    return slot.w ? &slot : nullptr;
}

std::string find_file(int fam, const std::string& id) {
    std::string name = id;
    if (!by_label && fam != SWITCH) {            // by position the game's A is the right button: B on an Xbox pad, Circle on a PlayStation one
        if (id == "a") name = "b"; else if (id == "b") name = "a";
    }
    std::string rel = std::string(family_dir[fam]) + "/" + name + ".png";
    std::string user = "textures/buttons/" + rel;
    if (SDL_GetPathInfo(user.c_str(), nullptr)) return user;
    const char* base = SDL_GetBasePath();
    return std::string(base ? base : "") + "buttons/" + rel;
}

// box-filter the glyph into the picture's size, centred, premultiplied so the edges stay clean
void draw(const Img& g, int w, int h, uint8_t* out) {
    std::fill(out, out + (size_t)w * h * 4, 0);
    int m = 1;
    float sc = std::min((float)(w - 2 * m) / g.w, (float)(h - 2 * m) / g.h);
    int dw = std::max(1, (int)std::lround(g.w * sc)), dh = std::max(1, (int)std::lround(g.h * sc));
    int ox = (w - dw) / 2, oy = (h - dh) / 2;
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            float sx0 = (float)x * g.w / dw, sx1 = (float)(x + 1) * g.w / dw;
            float sy0 = (float)y * g.h / dh, sy1 = (float)(y + 1) * g.h / dh;
            float r = 0, gg = 0, b = 0, a = 0, wsum = 0;
            for (int yy = (int)sy0; yy < std::min(g.h, (int)std::ceil(sy1)); ++yy)
                for (int xx = (int)sx0; xx < std::min(g.w, (int)std::ceil(sx1)); ++xx) {
                    float wx = std::min<float>(xx + 1, sx1) - std::max<float>(xx, sx0);
                    float wy = std::min<float>(yy + 1, sy1) - std::max<float>(yy, sy0);
                    float ww = wx * wy;
                    const uint8_t* s = &g.px[((size_t)yy * g.w + xx) * 4];
                    float al = s[3] / 255.0f;
                    r += s[0] * al * ww; gg += s[1] * al * ww; b += s[2] * al * ww; a += al * ww; wsum += ww;
                }
            uint8_t* d = &out[((size_t)(oy + y) * w + ox + x) * 4];
            if (a > 0.0001f) { d[0] = (uint8_t)(r / a + 0.5f); d[1] = (uint8_t)(gg / a + 0.5f); d[2] = (uint8_t)(b / a + 0.5f); d[3] = (uint8_t)(255.0f * a / wsum + 0.5f); }
        }
}

void apply_z(const ZLine& z, int fam, int w, int h, uint8_t* rgba) {
    if (w != z.sw || h != z.sh) return;
    std::lock_guard<std::mutex> lk(mx);
    const char* gid = z.gid;
    std::string tag = std::string(family_dir[fam]) + "/z" + std::to_string(z.key);
    auto c = composed.find(tag);
    if (c == composed.end()) {
        std::vector<uint8_t> px(rgba, rgba + (size_t)w * h * 4);
        const Img* g = load(find_file(fam, gid));
        if (!g) { composed[tag] = {}; return; }
        uint8_t bg[4]; std::memcpy(bg, rgba + ((size_t)(h - 2) * w + 1) * 4, 4);   // the plain background (the top left can hold a letter)
        auto fill = [&](int x0, int x1, int y0, int y1) {
            for (int y = std::max(0, y0); y < std::min(h, y1); ++y)
                for (int x = std::max(0, x0); x <= std::min(w - 1, x1); ++x) std::memcpy(&px[((size_t)y * w + x) * 4], bg, 4);
        };
        const int gh = z.gh, gw = std::max(1, (int)std::lround((double)g->w * gh / g->h));
        std::vector<uint8_t> glyph((size_t)gw * gh * 4, 0);
        {   // the glyph scaled to the line's height
            Img gi = *g;
            std::vector<uint8_t> tmp((size_t)gw * gh * 4, 0);
            // reuse the box filter: draw() fits with a margin, so scale by hand here
            for (int y = 0; y < gh; ++y)
                for (int x = 0; x < gw; ++x) {
                    float sx0 = (float)x * gi.w / gw, sx1 = (float)(x + 1) * gi.w / gw, sy0 = (float)y * gi.h / gh, sy1 = (float)(y + 1) * gi.h / gh;
                    float r = 0, gg = 0, b = 0, a = 0, ws = 0;
                    for (int yy = (int)sy0; yy < std::min(gi.h, (int)std::ceil(sy1)); ++yy)
                        for (int xx = (int)sx0; xx < std::min(gi.w, (int)std::ceil(sx1)); ++xx) {
                            float ww = (std::min<float>(xx + 1, sx1) - std::max<float>(xx, sx0)) * (std::min<float>(yy + 1, sy1) - std::max<float>(yy, sy0));
                            const uint8_t* sp = &gi.px[((size_t)yy * gi.w + xx) * 4];
                            float al = sp[3] / 255.0f;
                            r += sp[0] * al * ww; gg += sp[1] * al * ww; b += sp[2] * al * ww; a += al * ww; ws += ww;
                        }
                    uint8_t* d = &glyph[((size_t)y * gw + x) * 4];
                    if (a > 0.0001f) { d[0] = (uint8_t)(r / a + 0.5f); d[1] = (uint8_t)(gg / a + 0.5f); d[2] = (uint8_t)(b / a + 0.5f); d[3] = (uint8_t)(255.0f * a / ws + 0.5f); }
                }
        }
        std::vector<uint8_t> src(px);                 // the original, to copy the tail from
        if (z.px1 >= z.px0) fill(z.px0, z.px1, z.py0, z.py1);
        int tx1 = std::min(z.tx1, w - 1);
        fill(z.ex0, tx1 + 4 < w ? tx1 + 4 : w - 1, z.y0, z.y1);
        int cy = (z.y0 + z.y1) / 2 + 1, gx = z.ex0, gy = cy - gh / 2;
        for (int y = 0; y < gh; ++y)
            for (int x = 0; x < gw; ++x) {
                const uint8_t* s0 = &glyph[((size_t)y * gw + x) * 4];
                int X = gx + x, Y = gy + y;
                if (X < 0 || X >= w || Y < 0 || Y >= h) continue;
                uint8_t* d = &px[((size_t)Y * w + X) * 4];
                float a = s0[3] / 255.0f, da = d[3] / 255.0f, oa = a + da * (1 - a);
                if (oa > 0.0001f) for (int k = 0; k < 3; ++k) d[k] = (uint8_t)((s0[k] * a + d[k] * da * (1 - a)) / oa + 0.5f);
                d[3] = (uint8_t)(oa * 255.0f + 0.5f);
            }
        int dx = gx + gw + z.gap;
        for (int y = z.y0; y < z.y1; ++y)
            for (int x = z.tx0; x <= tx1; ++x) {
                int X = dx + (x - z.tx0);
                if (X < w) std::memcpy(&px[((size_t)y * w + X) * 4], &src[((size_t)y * w + x) * 4], 4);
            }
        rt_log("glyphs: %s/%s drawn into %016llX", family_dir[fam], gid, (unsigned long long)z.key);
        c = composed.emplace(tag, std::move(px)).first;
    }
    if (c->second.size() == (size_t)w * h * 4) std::memcpy(rgba, c->second.data(), c->second.size());
}
}  // namespace

void glyphs_init(const std::string& mode, bool face_by_label) {
    mode_ = mode;
    by_label = face_by_label;
    forced = mode == "xbox" ? XBOX : mode == "playstation" ? PLAYSTATION : mode == "switch" ? SWITCH : mode == "original" ? ORIGINAL : -1;
    recompute();
}
void glyphs_connected(int t) { if (connected.exchange(t) != t) recompute(); }
void glyphs_used(int t) { if (last_used.exchange(t) != t) recompute(); }
int glyphs_epoch() { return epoch; }
bool glyphs_known(uint64_t key) {
    for (auto& k : known) if (k.key == key) return true;
    return zline_of(key) != nullptr;
}
void glyphs_apply(uint64_t key, int w, int h, uint8_t* rgba) {
    int fam = family_now;
    if (fam == ORIGINAL || w < 4 || h < 4) return;
    const char* id = nullptr;
    for (auto& k : known) if (k.key == key) id = k.id;
    if (const ZLine* z = zline_of(key)) { apply_z(*z, fam, w, h, rgba); return; }
    if (!id || fam == KEYBOARD) return;
    std::lock_guard<std::mutex> lk(mx);
    std::string tag = std::string(family_dir[fam]) + "/" + id + (by_label ? "L" : "P") + std::to_string(w) + "x" + std::to_string(h);
    auto c = composed.find(tag);
    if (c == composed.end()) {
        std::vector<uint8_t> px((size_t)w * h * 4, 0);
        const Img* g = load(find_file(fam, id));
        if (!g) { composed[tag] = {}; return; }    // no glyph file: the game's own picture stays
        draw(*g, w, h, px.data());
        rt_log("glyphs: %s/%s drawn at %dx%d", family_dir[fam], id, w, h);
        c = composed.emplace(tag, std::move(px)).first;
    }
    if (c->second.size() == (size_t)w * h * 4) std::memcpy(rgba, c->second.data(), c->second.size());
}
void glyphs_refresh() { ++epoch; }
void glyphs_seen(uint64_t key) {
    if (!zline_of(key) || !is_skip(key)) return;
    if (!glyphs_skip_prompt()) rt_log("glyphs: skip prompt shown (Start skips)");   // once per prompt
    skip_seen = now_ms();
}
bool glyphs_skip_prompt() { return now_ms() - skip_seen.load() < 400; }
