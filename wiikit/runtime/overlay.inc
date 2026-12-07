// ---- the port's overlay: F1 settings menu, F2 frame rate (included by video.cpp) -------------------
// Drawn over the finished picture in present(): text is rendered into a panel (overlay_text.cpp) that
// is uploaded as a texture when it changes. While the menu is open the game gets no input.
const char* const kOvPadHelp = "Press the button to use";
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

enum OvPage { OV_MAIN, OV_PAD, OV_KEYS };
int ov_page = OV_MAIN, ov_sel = 0;
int ov_capture = -1;                 // an action waiting for the button or key that is to press it
bool ov_info = false, ov_dirty = true;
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
    if (const char* t = std::getenv("WIIKIT_OVERLAY")) { ov_info = std::strchr(t, 'i') != nullptr; ov_open = std::strchr(t, 'm') != nullptr; }   // testing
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

struct OvItem { std::string label; std::string value; std::function<void(int)> change; bool header = false; };
std::vector<OvItem> ov_items;

const char* const kModes[] = {"auto", "xbox", "playstation", "switch", "original"};
const char* const kModeNames[] = {"Auto (last used)", "Xbox", "PlayStation", "Switch", "Original (GameCube)"};
const int kCaps[] = {0, 30, 60, 90, 120, 144};
const int kAniso[] = {1, 2, 4, 8, 16};

template <class T, size_t N> int idx_of(const T (&a)[N], T v) { for (size_t i = 0; i < N; ++i) if (a[i] == v) return (int)i; return 0; }
int cycle(int i, int n, int d) { return ((i + d) % n + n) % n; }

void ov_build() {
    ov_items.clear();
    auto add = [&](std::string l, std::string v, std::function<void(int)> c) { ov_items.push_back({std::move(l), std::move(v), std::move(c), false}); };
    if (ov_page == OV_MAIN) {
        add("Resume", "", [](int) { ov_open = false; });
        add("Fullscreen", (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) ? "On" : "Off", [](int) {
            bool fs = !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(win, fs);
            ini_set("fullscreen", fs ? "1" : "0");
        });
        add("VSync", opt.vsync ? "On" : "Off", [](int) {
            opt.vsync = !opt.vsync;
            SDL_GL_SetSwapInterval(opt.vsync ? 1 : 0);
            ini_set("vsync", opt.vsync ? "1" : "0");
        });
        add("Frame limit", opt.fps_cap ? std::to_string(opt.fps_cap) + " fps" : "Off", [](int d) {
            int i = cycle(idx_of(kCaps, opt.fps_cap), 6, d ? d : 1);
            opt.fps_cap = kCaps[i];
            ini_set("fps_cap", opt.fps_cap ? std::to_string(opt.fps_cap) : "off");
        });
        add("Anisotropic filtering", opt.aniso > 1 ? std::to_string(opt.aniso) + "x" : "Off", [](int d) {
            int i = cycle(idx_of(kAniso, opt.aniso), 5, d ? d : 1);
            opt.aniso = kAniso[i];
            for (bool& b : sampler_set) b = false;
            ini_set("aniso", std::to_string(opt.aniso));
        });
        add("Resolution (next start)", ov_scale_text == "auto" ? "Auto" : ov_scale_text + "x", [](int d) {
            const char* v[] = {"auto", "1", "2", "3", "4"};
            int i = 0;
            for (int k = 0; k < 5; ++k) if (ov_scale_text == v[k]) i = k;
            ov_scale_text = v[cycle(i, 5, d ? d : 1)];
            ini_set("scale", ov_scale_text);
        });
        {
            int mi = 0;
            for (int k = 0; k < 5; ++k) if (opt.button_icons == kModes[k]) mi = k;
            add("Button prompts", kModeNames[mi], [](int d) {
                int i = 0;
                for (int k = 0; k < 5; ++k) if (opt.button_icons == kModes[k]) i = k;
                opt.button_icons = kModes[cycle(i, 5, d ? d : 1)];
                glyphs_init(opt.button_icons, face_by_label);
                glyphs_refresh();
                ini_set("button_icons", opt.button_icons);
            });
        }
        add("Face buttons", face_by_label ? "By label (Cross = jump)" : "By position", [](int) {
            face_by_label = !face_by_label;
            glyphs_init(opt.button_icons, face_by_label);
            glyphs_refresh();
            ini_set("face", face_by_label ? "label" : "position");
        });
        add("Vibration", rumble_enabled ? "On" : "Off", [](int) {
            rumble_enabled = !rumble_enabled;
            ini_set("rumble", rumble_enabled ? "1" : "0");
        });
        add("Gamepad buttons...", "", [](int) { ov_page = OV_PAD; ov_sel = 0; });
        add("Keyboard keys...", "", [](int) { ov_page = OV_KEYS; ov_sel = 0; });
        add("Quit game", "", [](int) { ov_quit = true; });
    } else {
        const bool pad_page = ov_page == OV_PAD;
        add("Back", "", [](int) { ov_page = OV_MAIN; ov_sel = 0; });
        for (int i = 0; i < kOvActs; ++i) {
            std::string v;
            if (ov_capture == i) v = pad_page ? "press a button..." : "press a key...";
            else if (pad_page) {
                v = pad_bind[i] >= 0 ? SDL_GetGamepadStringForButton((SDL_GamepadButton)pad_bind[i]) : "default";
            } else {
                v = "";
            }
            add(ov_acts[i].name, v, [i](int) { ov_capture = i; });
        }
        add(pad_page ? "Reset gamepad buttons" : "Reset keyboard keys", "", [pad_page](int) {
            if (pad_page) {
                for (int i = 0; i < kOvActs; ++i) { pad_bind[i] = -1; ini_set(std::string("pad_") + ov_acts[i].id, ""); }
            } else {
                std::string path = opt.keys.empty() ? std::string("keys.txt") : opt.keys;
                std::remove(path.c_str());
                load_keys(path);
            }
        });
    }
    ov_sel = std::clamp(ov_sel, 0, (int)ov_items.size() - 1);
}

void ov_bind_pad(int act, int button) {
    for (int i = 0; i < kOvActs; ++i)       // a button does one thing: the action that had it loses it
        if (i != act && pad_bind[i] == button) { pad_bind[i] = -1; ini_set(std::string("pad_") + ov_acts[i].id, ""); }
    pad_bind[act] = button;
    ini_set(std::string("pad_") + ov_acts[act].id, SDL_GetGamepadStringForButton((SDL_GamepadButton)button));
}

// returns true when the event was the overlay's
bool ov_event(const SDL_Event& e) {
    if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
        if (e.key.scancode == SDL_SCANCODE_F2) { ov_info = !ov_info; return true; }
        if (e.key.scancode == SDL_SCANCODE_F1) { ov_open = !ov_open; ov_page = OV_MAIN; ov_sel = 0; ov_capture = -1; ov_dirty = true; return true; }
    }
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) {
        ov_open = !ov_open; ov_page = OV_MAIN; ov_sel = 0; ov_capture = -1; ov_dirty = true; return true;
    }
    if (!ov_open) return false;
    ov_dirty = true;
    int nav = 0, dir = 0;       // nav: -1 up, 1 down; dir: -1 left, 1 right; act: enter
    bool act = false, back = false;
    if (ov_capture >= 0) {
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) { ov_capture = -1; return true; }
        if (ov_page == OV_PAD && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            ov_bind_pad(ov_capture, e.gbutton.button);
            ov_capture = -1;
            return true;
        }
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
        return e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    }
    if (e.type == SDL_EVENT_KEY_DOWN) {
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
        switch (e.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP: nav = -1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: nav = 1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: dir = -1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: dir = 1; break;
            case SDL_GAMEPAD_BUTTON_SOUTH: act = true; break;
            case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_START: back = true; break;
            default: break;
        }
    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL) {
        return true;
    } else {
        return e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (back) { if (ov_page != OV_MAIN) { ov_page = OV_MAIN; ov_sel = 0; } else ov_open = false; }
    else if (nav) ov_sel = cycle(ov_sel, (int)ov_items.size(), nav);
    else if ((dir || act) && ov_sel < (int)ov_items.size() && ov_items[ov_sel].change) ov_items[ov_sel].change(dir);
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
    if (!ov_open && !ov_info) return;
    int px = std::clamp(wh / 32, 14, 40), row = px * 3 / 2 + 4;
    if (ov_open) {
        int w = std::min(ww - 20, px * 30);
        if (ov_dirty || ww != ov_last_ww || wh != ov_last_wh || !ov_tex) {
            ov_build();
            std::vector<OvLine> lines;
            lines.push_back({ov_page == OV_MAIN ? "SETTINGS" : ov_page == OV_PAD ? "GAMEPAD BUTTONS" : "KEYBOARD KEYS", 1});
            for (size_t i = 0; i < ov_items.size(); ++i)
                lines.push_back({ov_items[i].label + (ov_items[i].value.empty() ? "" : "\t" + ov_items[i].value), (int)i == ov_sel ? 2 : 0});
            std::string hint = ov_capture >= 0 ? "Esc: cancel" : "Up/Down choose    Left/Right/Enter change    Esc back";
            lines.push_back({hint, 3});
            ov_panel_h = ov_render(lines, w, row, px, ov_px);
            ov_panel_w = w;
            if (ov_panel_h) ov_upload(ov_tex, ov_tex_w, ov_tex_h, ov_px, ov_panel_w, ov_panel_h);
            ov_dirty = false;
            ov_last_ww = ww; ov_last_wh = wh;
        }
        if (ov_panel_h && ov_tex) ov_quad(ov_tex, (ww - ov_panel_w) / 2, std::max(10, (wh - ov_panel_h) / 2), ov_panel_w, ov_panel_h, ww, wh);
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
