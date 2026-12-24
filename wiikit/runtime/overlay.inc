// ---- the port's overlay: F1 menu, F2 frame rate (included by video.cpp) -------------------
// Drawn over the finished picture in present(): text is rendered into a panel (overlay_text.cpp) that
// is uploaded as a texture when it changes. While the menu is open the game gets no input.
struct OvAct { const char* id; const char* name; uint32_t bits; const char* kb[2]; };
const OvAct ov_acts[] = {
    {"jump", "Jump", CL_A, {"A", nullptr}},
    {"zoom", "Zoom", CL_B, {"B", nullptr}},
    {"punch", "Punch", CL_Y, {"Y", nullptr}},
    {"kick", "Kick", CL_X, {"X", nullptr}},
    {"z", "Swap Joe / Silvia", CL_MINUS | CL_ZL, {"ZL", "Minus"}},
    {"start", "Pause / skip / exit tutorial", CL_PLUS, {"Plus", nullptr}},
    {"l", "VFX slow", CL_L, {"L", nullptr}},
    {"r", "Mach speed", CL_R, {"R", nullptr}},
};
constexpr int kOvActs = (int)(sizeof ov_acts / sizeof ov_acts[0]);

enum OvPage { OV_MAIN, OV_VIDEO, OV_CONTROLS, OV_PAD, OV_KEYS };
int ov_page = OV_MAIN, ov_sel = 0;
int ov_from[5] = {};                // the row each page was opened from, to go back to it
bool ov_by_pad = false;             // the menu was last driven by a gamepad: its hints are shown
int ov_pad_down = -1;               // capturing: the button held, taken when it is let go
int ov_capture = -1;                 // an action waiting for the button or key that is to press it
bool ov_info = false, ov_dirty = true;
int state_slot = 0;                 // the savestate slot the menu and F5/F8 use
double ov_fps = 0;
std::string ov_scale_text;           // resolution as saved (applies at the next start)
GLuint ov_prog = 0, ov_tex = 0;
int ov_tex_w = 0, ov_tex_h = 0, ov_last_ww = 0, ov_last_wh = 0;
std::vector<uint8_t> ov_px;
int ov_panel_w = 0, ov_panel_h = 0;
std::vector<uint8_t> ov_info_px;
GLuint ov_info_tex = 0;
int ov_info_w = 0, ov_info_h = 0, ov_info_tw = 0, ov_info_th = 0;
std::string ov_info_key;
std::vector<std::string> ov_rows_cache;

std::string ini_get(const std::string& key, const std::string& def) {
    std::ifstream in(opt.ini_path);
    std::string ln;
    while (std::getline(in, ln)) {
        size_t eq = ln.find('=');
        if (eq == std::string::npos || ln[0] == '#') continue;
        std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
        auto trim = [](std::string s) { while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back(); size_t b = 0; while (b < s.size() && std::isspace((unsigned char)s[b])) ++b; return s.substr(b); };
        if (trim(k) == key) return trim(v);
    }
    return def;
}
void ini_set(const std::string& key, const std::string& value) {
    if (opt.ini_path.empty()) return;
    std::vector<std::string> lines;
    bool done = false;
    {
        std::ifstream in(opt.ini_path);
        std::string ln;
        while (std::getline(in, ln)) {
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            size_t eq = ln.find('=');
            if (eq != std::string::npos && ln[0] != '#') {
                std::string k = ln.substr(0, eq);
                while (!k.empty() && std::isspace((unsigned char)k.back())) k.pop_back();
                if (k == key) { if (!done) lines.push_back(key + " = " + value); done = true; continue; }
            }
            lines.push_back(ln);
        }
    }
    if (!done) lines.push_back(key + " = " + value);
    std::ofstream out(opt.ini_path, std::ios::binary | std::ios::trunc);
    for (auto& l : lines) out << l << "\r\n";
}

void ov_load_binds() {
    for (int i = 0; i < kOvActs; ++i) {
        std::string v = ini_get(std::string("pad_") + ov_acts[i].id, "");
        if (!v.empty()) pad_bind[i] = (int)SDL_GetGamepadButtonFromString(v.c_str());
        if (pad_bind[i] == SDL_GAMEPAD_BUTTON_INVALID) pad_bind[i] = -1;
    }
    std::string r = ini_get("rumble", "1");
    rumble_enabled = r != "0";
    ov_scale_text = ini_get("scale", "auto");
    if (const char* t = std::getenv("WIIKIT_OVERLAY")) { ov_info = std::strchr(t, 'i') != nullptr; ov_open = std::strchr(t, 'm') != nullptr; for (; *t; ++t) if (*t >= '0' && *t <= '4') ov_page = *t - '0'; }   // testing
}

// rewrites one line of keys.txt's [Classic Controller] section (the action's key list becomes one key)
void keys_rebind(const char* name, const std::string& key) {
    std::string path = opt.keys.empty() ? std::string("keys.txt") : opt.keys;
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        std::string ln;
        while (std::getline(in, ln)) { if (!ln.empty() && ln.back() == '\r') ln.pop_back(); lines.push_back(ln); }
    }
    bool classic = false, done = false;
    size_t section_end = lines.size();
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string& l = lines[i];
        if (!l.empty() && l[0] == '[') { classic = l.find("Classic") != std::string::npos; continue; }
        if (!classic || l.empty() || l[0] == '#') continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = l.substr(0, eq);
        while (!k.empty() && std::isspace((unsigned char)k.back())) k.pop_back();
        if (SDL_strcasecmp(k.c_str(), name) == 0) { l = std::string(name) + " = " + key; done = true; }
        section_end = i + 1;
    }
    if (!done) lines.insert(lines.begin() + (long)section_end, std::string(name) + " = " + key);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (auto& l : lines) out << l << "\r\n";
}

struct OvItem {
    std::string label, value;
    std::function<void(int)> change;
    bool arrows = false;    // left/right change the value
    bool sub = false;       // opens a page
    bool gap = false;       // a divider above
};
std::vector<OvItem> ov_items;

void ov_go(int page) { ov_from[page] = ov_sel; ov_page = page; ov_sel = 0; }
void ov_back() {
    if (ov_page == OV_MAIN) { ov_open = false; return; }
    const int was = ov_page;
    ov_page = was == OV_PAD || was == OV_KEYS ? OV_CONTROLS : OV_MAIN;
    ov_sel = ov_from[was];
}

const char* const kModes[] = {"auto", "xbox", "playstation", "switch", "original"};
const char* const kModeNames[] = {"Auto (last used)", "Xbox", "PlayStation", "Switch", "Original (GameCube)"};
const int kCaps[] = {0, 30, 60, 90, 120, 144};
const int kAniso[] = {1, 2, 4, 8, 16};

template <class T, size_t N> int idx_of(const T (&a)[N], T v) { for (size_t i = 0; i < N; ++i) if (a[i] == v) return (int)i; return 0; }
int cycle(int i, int n, int d) { return ((i + d) % n + n) % n; }

void ov_build() {
    ov_items.clear();
    bool gap = false;
    auto add = [&](std::string l, std::string v, std::function<void(int)> c) {
        OvItem it;
        it.label = std::move(l); it.value = std::move(v); it.change = std::move(c); it.gap = gap;
        gap = false;
        ov_items.push_back(std::move(it));
    };
    auto pick = [&](std::string l, std::string v, std::function<void(int)> c) { add(std::move(l), std::move(v), std::move(c)); ov_items.back().arrows = true; };
    auto page = [&](std::string l, int p) { add(std::move(l), "", [p](int d) { if (!d) ov_go(p); }); ov_items.back().sub = true; };
    if (ov_page == OV_MAIN) {
        add("Resume", "", [](int) { ov_open = false; });
        if (savestate_available()) {
            gap = true;
            add("Save state", ov_by_pad ? "" : "F5", [](int d) { if (!d) { savestate_request(state_slot, false); ov_open = false; } });
            add("Load state", ov_by_pad ? "" : "F8", [](int d) { if (!d) { savestate_request(state_slot, true); ov_open = false; } });
            pick("Slot", std::to_string(state_slot + 1) + "  \u00B7  " + savestate_slot_info(state_slot), [](int d) {
                state_slot = cycle(state_slot, kStateSlots, d ? d : 1);
            });
        }
        gap = true;
        page("Video", OV_VIDEO);
        page("Controls", OV_CONTROLS);
        gap = true;
        add("Quit game", "", [](int d) { if (!d) { ov_quit = true; ov_open = false; } });
    } else if (ov_page == OV_VIDEO) {
        pick("Fullscreen", (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) ? "On" : "Off", [](int) {
            bool fs = !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(win, fs);
            ini_set("fullscreen", fs ? "1" : "0");
        });
        pick("Aspect ratio", opt.widescreen ? "16:9" : "4:3", [](int) {
            opt.widescreen = !opt.widescreen;
            ini_set("aspect", opt.widescreen ? "16:9" : "4:3");
        });
        pick("Resolution (next start)", ov_scale_text == "auto" ? "Auto" : ov_scale_text + "x", [](int d) {
            const char* v[] = {"auto", "1", "2", "3", "4"};
            int i = 0;
            for (int k = 0; k < 5; ++k) if (ov_scale_text == v[k]) i = k;
            ov_scale_text = v[cycle(i, 5, d ? d : 1)];
            ini_set("scale", ov_scale_text);
        });
        pick("Anisotropic filtering", opt.aniso > 1 ? std::to_string(opt.aniso) + "x" : "Off", [](int d) {
            int i = cycle(idx_of(kAniso, opt.aniso), 5, d ? d : 1);
            opt.aniso = kAniso[i];
            for (bool& b : sampler_set) b = false;
            ini_set("aniso", std::to_string(opt.aniso));
        });
        gap = true;
        pick("VSync", opt.vsync ? "On" : "Off", [](int) {
            opt.vsync = !opt.vsync;
            SDL_GL_SetSwapInterval(opt.vsync ? 1 : 0);
            ini_set("vsync", opt.vsync ? "1" : "0");
        });
        pick("Frame limit", opt.fps_cap ? std::to_string(opt.fps_cap) + " fps" : "Off", [](int d) {
            int i = cycle(idx_of(kCaps, opt.fps_cap), 6, d ? d : 1);
            opt.fps_cap = kCaps[i];
            ini_set("fps_cap", opt.fps_cap ? std::to_string(opt.fps_cap) : "off");
        });
        pick("Frame interpolation", opt.interp ? "Auto" : "Off", [](int) {
            opt.interp = !opt.interp;
            interp_reset();
            ini_set("interpolation", opt.interp ? "auto" : "0");
        });
        gap = true;
        add("Back", "", [](int d) { if (!d) ov_back(); });
    } else if (ov_page == OV_CONTROLS) {
        int mi = 0;
        for (int k = 0; k < 5; ++k) if (opt.button_icons == kModes[k]) mi = k;
        pick("Button prompts", kModeNames[mi], [](int d) {
            int i = 0;
            for (int k = 0; k < 5; ++k) if (opt.button_icons == kModes[k]) i = k;
            opt.button_icons = kModes[cycle(i, 5, d ? d : 1)];
            glyphs_init(opt.button_icons, face_by_label);
            glyphs_refresh();
            ini_set("button_icons", opt.button_icons);
        });
        pick("Face buttons", face_by_label ? "By label (Cross = jump)" : "By position", [](int) {
            face_by_label = !face_by_label;
            glyphs_init(opt.button_icons, face_by_label);
            glyphs_refresh();
            ini_set("face", face_by_label ? "label" : "position");
        });
        pick("Vibration", rumble_enabled ? "On" : "Off", [](int) {
            rumble_enabled = !rumble_enabled;
            ini_set("rumble", rumble_enabled ? "1" : "0");
        });
        gap = true;
        page("Gamepad buttons", OV_PAD);
        page("Keyboard keys", OV_KEYS);
        gap = true;
        add("Back", "", [](int d) { if (!d) ov_back(); });
    } else {
        const bool pad_page = ov_page == OV_PAD;
        for (int i = 0; i < kOvActs; ++i) {
            std::string v;
            if (ov_capture == i) v = pad_page ? "press a button..." : "press a key...";
            else if (pad_page) v = pad_bind[i] >= 0 ? SDL_GetGamepadStringForButton((SDL_GamepadButton)pad_bind[i]) : "default";
            add(ov_acts[i].name, v, [i](int d) { if (!d) ov_capture = i; });
        }
        gap = true;
        add(pad_page ? "Reset gamepad buttons" : "Reset keyboard keys", "", [pad_page](int d) {
            if (d) return;
            if (pad_page) {
                for (int i = 0; i < kOvActs; ++i) { pad_bind[i] = -1; ini_set(std::string("pad_") + ov_acts[i].id, ""); }
            } else {
                std::string path = opt.keys.empty() ? std::string("keys.txt") : opt.keys;
                std::remove(path.c_str());
                load_keys(path);
            }
        });
        add("Back", "", [](int d) { if (!d) ov_back(); });
    }
    ov_sel = std::clamp(ov_sel, 0, (int)ov_items.size() - 1);
}

void ov_bind_pad(int act, int button) {
    for (int i = 0; i < kOvActs; ++i)       // a button does one thing: the action that had it loses it
        if (i != act && pad_bind[i] == button) { pad_bind[i] = -1; ini_set(std::string("pad_") + ov_acts[i].id, ""); }
    pad_bind[act] = button;
    ini_set(std::string("pad_") + ov_acts[act].id, SDL_GetGamepadStringForButton((SDL_GamepadButton)button));
}

void ov_toggle() {
    ov_open = !ov_open; ov_page = OV_MAIN; ov_sel = 0; ov_capture = -1; ov_dirty = true;
}

void ov_move(int nav, int dir) {
    if (nav) ov_sel = cycle(ov_sel, (int)ov_items.size(), nav);
    else if (dir && ov_sel < (int)ov_items.size() && ov_items[ov_sel].arrows) ov_items[ov_sel].change(dir);
    ov_dirty = true;
}

// The d-pad and the left stick, held down: one step, then repeats.
void ov_poll() {
    static int was = 0;
    static uint64_t next = 0;
    int now = 0;          // 1 up, 2 down, 3 left, 4 right
    if (ov_open && ov_capture < 0)
        for (SDL_Gamepad* g : chan_pad) {
            if (!g || now) continue;
            const int x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
            const bool upright = std::abs(y) >= std::abs(x);
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP) || (upright && y < -18000)) now = 1;
            else if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || (upright && y > 18000)) now = 2;
            else if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || (!upright && x < -18000)) now = 3;
            else if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || (!upright && x > 18000)) now = 4;
        }
    const uint64_t t = SDL_GetTicks();
    if (now && (now != was || t >= next)) {
        next = t + (now != was ? 400 : 130);
        ov_by_pad = true;
        ov_move(now == 1 ? -1 : now == 2 ? 1 : 0, now == 3 ? -1 : now == 4 ? 1 : 0);
    }
    was = now;
}

// returns true when the event was the overlay's
bool ov_event(const SDL_Event& e) {
    if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
        if (e.key.scancode == SDL_SCANCODE_F2) { ov_info = !ov_info; return true; }
        if (e.key.scancode == SDL_SCANCODE_F5 || e.key.scancode == SDL_SCANCODE_F8) {
            savestate_request(state_slot, e.key.scancode == SDL_SCANCODE_F8);
            ov_open = false;
            return true;
        }
        if (e.key.scancode == SDL_SCANCODE_F1) { ov_by_pad = false; ov_toggle(); return true; }
    }
    // both sticks pressed in (L3 + R3), or the Guide button, opens and closes the menu
    static bool chord = false;
    const bool stick = (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
                       (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK || e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    if (stick && e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) chord = false;
    if (stick && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        SDL_Gamepad* g = SDL_GetGamepadFromID(e.gbutton.which);
        if (g && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK) && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) {
            if (!chord) {
                chord = true;
                ov_by_pad = true;
                ov_pad_down = -1;
                if (ov_capture >= 0) { ov_capture = -1; ov_dirty = true; }   // cancels a button capture
                else ov_toggle();
            }
            return true;
        }
    }
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) { ov_by_pad = true; ov_toggle(); return true; }
    if (!ov_open) return false;
    ov_dirty = true;
    int nav = 0, dir = 0;       // nav: -1 up, 1 down; dir: -1 left, 1 right; act: enter
    bool act = false, back = false;
    if (ov_capture >= 0) {
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) { ov_capture = -1; return true; }
        // a button is taken when it is let go, so that L3 + R3 can still cancel
        if (ov_page == OV_PAD && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) { ov_pad_down = e.gbutton.button; return true; }
        if (ov_page == OV_PAD && e.type == SDL_EVENT_GAMEPAD_BUTTON_UP && e.gbutton.button == ov_pad_down) {
            ov_bind_pad(ov_capture, ov_pad_down);
            ov_capture = ov_pad_down = -1;
            return true;
        }
        if (ov_page == OV_KEYS && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) { ov_capture = -1; return true; }   // a key is wanted
        if (ov_page == OV_KEYS && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            const char* nm = SDL_GetScancodeName(e.key.scancode);
            if (nm && *nm) {
                for (int k = 0; k < 2; ++k)
                    if (ov_acts[ov_capture].kb[k]) keys_rebind(ov_acts[ov_capture].kb[k], nm);
                load_keys(opt.keys.empty() ? std::string("keys.txt") : opt.keys);
            }
            ov_capture = -1;
            return true;
        }
        return e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (e.type == SDL_EVENT_KEY_DOWN) {
        ov_by_pad = false;
        switch (e.key.scancode) {
            case SDL_SCANCODE_UP: case SDL_SCANCODE_W: nav = -1; break;
            case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: nav = 1; break;
            case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: dir = -1; break;
            case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: dir = 1; break;
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: if (!e.key.repeat) act = true; break;
            case SDL_SCANCODE_ESCAPE: if (!e.key.repeat) back = true; break;
            default: break;
        }
    } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        ov_by_pad = true;
        // OK and Back are the buttons that jump and zoom: by label (A / Cross is OK) or by position
        int b = e.gbutton.button;
        SDL_Gamepad* g = SDL_GetGamepadFromID(e.gbutton.which);
        const SDL_GamepadButtonLabel l = g ? SDL_GetGamepadButtonLabel(g, (SDL_GamepadButton)b) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
        if (face_by_label && (l == SDL_GAMEPAD_BUTTON_LABEL_A || l == SDL_GAMEPAD_BUTTON_LABEL_CROSS)) act = true;
        else if (face_by_label && (l == SDL_GAMEPAD_BUTTON_LABEL_B || l == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE)) back = true;
        else if (!face_by_label && b == SDL_GAMEPAD_BUTTON_SOUTH) act = true;
        else if (!face_by_label && b == SDL_GAMEPAD_BUTTON_EAST) back = true;
        else if (b == SDL_GAMEPAD_BUTTON_START) back = true;
    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL) {
        return true;
    } else {
        return e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (back) ov_back();
    else if (nav || dir) ov_move(nav, dir);
    else if (act && ov_sel < (int)ov_items.size() && ov_items[ov_sel].change) ov_items[ov_sel].change(0);
    return true;
}

void ov_init_gl() {
    const char* vs = "#version 450 core\nlayout(location=0) uniform ivec4 rect; layout(location=1) uniform ivec4 win;\nout vec2 uv;\n"
                     "void main(){ vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1 & 1); uv = p;\n"
                     " vec2 px = vec2(rect.xy) + p * vec2(rect.zw);\n gl_Position = vec4(px.x / win.x * 2.0 - 1.0, 1.0 - px.y / win.y * 2.0, 0.0, 1.0); }\n";
    const char* fs = "#version 450 core\nlayout(binding=0) uniform sampler2D t; in vec2 uv; out vec4 c;\nvoid main(){ c = texture(t, uv); }\n";
    Linking l = link_start(vs, fs);
    ov_prog = link_finish(l, vs, fs);
}

// puts rgba w x h on the texture (made again when the size changes)
void ov_upload(GLuint& tex, int& tw, int& th, const std::vector<uint8_t>& px, int w, int h) {
    if (!tex || tw != w || th != h) {
        if (tex) glDeleteTextures(1, &tex);
        glCreateTextures(GL_TEXTURE_2D, 1, &tex);
        glTextureStorage2D(tex, 1, GL_RGBA8, w, h);
        glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tw = w; th = h;
    }
    glTextureSubImage2D(tex, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
}
void ov_quad(GLuint tex, int x, int y, int w, int h, int ww, int wh) {
    if (!ov_prog) ov_init_gl();
    if (!ov_prog) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_COLOR_LOGIC_OP);
    glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glViewport(0, 0, ww, wh);
    glUseProgram(ov_prog);
    glProgramUniform4i(ov_prog, 0, x, y, w, h);
    glProgramUniform4i(ov_prog, 1, ww, wh, 0, 0);
    glBindTextureUnit(0, tex);
    glBindSampler(0, 0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(vao);
    glDisable(GL_BLEND);
}

void ov_draw(int ww, int wh) {
    if (savestate_take_loaded()) { interp_reset(); achieve_state_loaded(); }
    const std::string state_msg = savestate_message();
    if (!ov_open && !ov_info && state_msg.empty()) return;
    const int px = std::clamp(wh / 36, 13, 40), row = px * 2;
    if (ov_open) {
        const int w = std::min(ww - 20, px * 25);
        if (ov_dirty || ww != ov_last_ww || wh != ov_last_wh || !ov_tex) {
            ov_build();
            static const char* const kTitles[] = {"RECOMPFUL JOE 2\tMenu", "VIDEO\tMenu", "CONTROLS\tMenu", "GAMEPAD\tControls", "KEYBOARD\tControls"};
            std::vector<OvLine> lines;
            lines.push_back({kTitles[ov_page], 1});
            for (size_t i = 0; i < ov_items.size(); ++i) {
                const OvItem& it = ov_items[i];
                lines.push_back({it.label + "\t" + it.value, (int)i == ov_sel ? 2 : 0, it.arrows, it.sub, it.gap});
            }
            const char* hint = !ov_by_pad ? "\u2191\u2193 Choose     \u2190\u2192 Change     Enter: OK     Esc: Back"
                                          : "D-pad / stick     A: OK     B: Back     L3+R3: Close";
            if (ov_capture >= 0) hint = !ov_by_pad ? "Esc: cancel" : ov_page == OV_PAD ? "L3+R3: cancel" : "Any button: cancel";
            lines.push_back({hint, 3});
            // a long page in a small window: smaller rows, so that all of it shows
            int fit_row = row, fit_px = px;
            while (fit_row > 14 && ov_height(lines, fit_row) > wh - 12) { --fit_row; fit_px = std::min(px, fit_row / 2 + 1); }
            ov_panel_h = ov_render(lines, w, fit_row, fit_px, ov_px);
            ov_panel_w = w;
            if (ov_panel_h) ov_upload(ov_tex, ov_tex_w, ov_tex_h, ov_px, ov_panel_w, ov_panel_h);
            ov_dirty = false;
            ov_last_ww = ww; ov_last_wh = wh;
        }
        static GLuint dim = 0;   // the game behind the menu, darkened
        static int dw = 0, dh = 0;
        if (!dim) ov_upload(dim, dw, dh, {6, 4, 12, 150}, 1, 1);
        ov_quad(dim, 0, 0, ww, wh, ww, wh);
        if (ov_panel_h && ov_tex) ov_quad(ov_tex, (ww - ov_panel_w) / 2, std::max(6, (wh - ov_panel_h) / 2), ov_panel_w, ov_panel_h, ww, wh);
    }
    if (!state_msg.empty()) {   // what a savestate did, bottom left
        static std::vector<uint8_t> spx;
        static GLuint stex = 0;
        static int stw = 0, sth = 0, sw = 0, sh = 0;
        static std::string skey;
        const std::string key = state_msg + "|" + std::to_string(px);
        if (key != skey || !stex) {
            skey = key;
            sw = std::min(ww - 24, px * 22);
            sh = ov_render({{state_msg, 5}}, sw, row, px, spx);
            if (sh) ov_upload(stex, stw, sth, spx, sw, sh);
        }
        if (sh && stex) ov_quad(stex, 12, wh - sh - 12, sw, sh, ww, wh);
    }
    if (ov_info) {   // F2: the frame rate, nothing else
        char b[32];
        std::vector<OvLine> lines;
        std::snprintf(b, sizeof b, "%.0f FPS", ov_fps);
        lines.push_back({b, 4});
        std::string key;
        for (auto& l : lines) key += l.text + "|";
        key += std::to_string(px);
        if (key != ov_info_key || !ov_info_tex) {
            ov_info_key = key;
            ov_info_h = ov_render(lines, px * 5, px * 3 / 2, px, ov_info_px);
            ov_info_w = px * 5;
            if (ov_info_h) ov_upload(ov_info_tex, ov_info_tw, ov_info_th, ov_info_px, ov_info_w, ov_info_h);
        }
        if (ov_info_h && ov_info_tex) ov_quad(ov_info_tex, 10, 10, ov_info_w, ov_info_h, ww, wh);
    }
}
