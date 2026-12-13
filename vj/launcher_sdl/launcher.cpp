// Recompful Joe 2 Launcher (SDL3 + SDL3_ttf): the cross-platform launcher. Same job as the Windows
// launcher (vj/launcher/Launcher.cs): choose the disc, COMPILE GAME, PLAY, and the settings rows
// that are written to recompful.ini. It drives the game program (recompful-joe-2) with --check,
// --prepare and a plain start, exactly like the Windows one. English only.
//   recompful-joe-2-launcher [--data DIR] [--exe PATH]
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef RECOMPFUL_VERSION
#define RECOMPFUL_VERSION "dev"
#endif
#ifdef _WIN32
#error "the SDL launcher uses POSIX processes; on Windows use vj/launcher/Launcher.cs"
#endif

typedef std::string S;
namespace {

const int LW = 900, LH = 480, BAR = 30, WH = LH + 2 * BAR;   // the canvas between the film strips
const SDL_Color RED{226, 30, 58, 255}, REDHI{250, 76, 100, 255}, CYAN{104, 200, 240, 255}, BLUE{34, 104, 168, 255}, BLUEHI{50, 130, 200, 255},
    SLATE{34, 36, 50, 255}, SLATEHI{54, 58, 80, 255}, EDGE{92, 98, 126, 255}, SOFT{228, 231, 242, 255}, DIM{130, 134, 156, 255}, BLACK{10, 10, 14, 255};

enum Kind { Chip, Toggle, Button, Big };
struct Widget { S id, text, group, value; SDL_FRect r; Kind kind; };
enum St { Checking, NeedsSetup, Ready, Busy };

SDL_Window* win; SDL_Renderer* ren;
S fontPath;
std::map<int, TTF_Font*> fonts;
std::map<S, std::pair<SDL_Texture*, SDL_FPoint>> texCache;

S inst, dataDir, gameExe, disc;
std::map<S, S> cfg;
std::vector<Widget> widgets;
St state = Checking;
S status; bool statusBad = false; float progress = 0;
S detail;                                   // extra lines under the status (an error's reason)
int hover = -1, down = -1;
bool quit = false;

// ---------- files ----------
bool exists(const S& p) { return access(p.c_str(), F_OK) == 0; }
S iniPath() { return dataDir + "/recompful.ini"; }
S discCfg() { return dataDir + "/launcher.cfg"; }
S trim(S s) { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); return a == S::npos ? "" : s.substr(a, b - a + 1); }
void mkdirs(const S& p) { for (size_t i = 1; i <= p.size(); ++i) if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0777); }
std::vector<S> readLines(const S& p) { std::vector<S> v; std::ifstream f(p); S l; while (std::getline(f, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); v.push_back(l); } return v; }

void loadSettings() {
    cfg = {{"scale", "auto"}, {"aspect", "16:9"}, {"input", "auto"}, {"face", "label"}, {"button_icons", "auto"}, {"fullscreen", "1"}};
    for (auto& ln : readLines(iniPath())) {
        size_t eq = ln.find('=');
        S t = trim(ln);
        if (eq == S::npos || eq < 1 || t[0] == '#' || t[0] == ';') continue;
        cfg[trim(ln.substr(0, eq))] = trim(ln.substr(eq + 1));
    }
    for (auto& ln : readLines(discCfg())) if (ln.rfind("disc=", 0) == 0) disc = trim(ln.substr(5));
    auto in = [](const S& v, std::initializer_list<const char*> l) { for (auto* s : l) if (v == s) return true; return false; };
    if (!in(cfg["face"], {"label", "position"})) cfg["face"] = "label";
    if (!in(cfg["button_icons"], {"auto", "xbox", "playstation", "switch", "original"})) cfg["button_icons"] = "auto";
}

void saveSettings() {   // unknown keys survive, like the Windows launcher
    mkdirs(dataDir);
    const char* known[] = {"scale", "aspect", "input", "face", "button_icons", "fullscreen"};
    std::vector<S> lines; std::set<S> seen;
    for (auto& ln : readLines(iniPath())) {
        size_t eq = ln.find('=');
        S k = eq != S::npos && eq > 0 ? trim(ln.substr(0, eq)) : "";
        bool isKnown = false; for (auto* n : known) if (k == n) isKnown = true;
        if (isKnown && cfg.count(k)) { lines.push_back(k + " = " + cfg[k]); seen.insert(k); }
        else if (k == "audio" || k == "card") {}
        else lines.push_back(ln);
    }
    for (auto* n : known) if (!seen.count(n) && cfg.count(n)) lines.push_back(S(n) + " = " + cfg[n]);
    if (std::ofstream f(iniPath(), std::ios::binary); f) for (auto& l : lines) f << l << "\n";
    if (std::ofstream f(discCfg(), std::ios::binary); f) f << "disc=" << disc << "\n";
}

// ---------- widgets ----------
void add(const S& id, const S& text, const S& group, const S& value, Kind k, float x, float y, float w, float h) { widgets.push_back({id, text, group, value, {x, y, w, h}, k}); }
void row(const S& id, const S& group, Kind k, std::vector<std::pair<S, S>> items, float y) {
    float x0 = 488, total = 366, gap = 8, w = (total - gap * (items.size() - 1)) / items.size(), x = x0;
    for (auto& it : items) { add(id, it.first, group, it.second, k, x, y, w, 28); x += w + gap; }
}
void buildWidgets() {
    add("disc", "", "", "", Button, 488, 44, 366, 34);
    row("chip", "scale", Chip, {{"AUTO", "auto"}, {"1X", "1"}, {"2X", "2"}, {"3X", "3"}, {"4X", "4"}}, 98);
    row("chip", "aspect", Chip, {{"16:9 WIDESCREEN", "16:9"}, {"4:3 ORIGINAL", "4:3"}}, 152);
    row("chip", "input", Chip, {{"AUTO", "auto"}, {"GAMEPAD", "pad"}, {"KEYBOARD", "keyboard"}}, 206);
    row("chip", "face", Chip, {{"LABEL: CROSS = JUMP", "label"}, {"POSITION", "position"}}, 260);
    row("chip", "button_icons", Chip, {{"AUTO", "auto"}, {"XBOX", "xbox"}, {"PS", "playstation"}, {"SWITCH", "switch"}, {"GC", "original"}}, 314);
    row("toggle", "toggle", Toggle, {{"FULLSCREEN", "fullscreen"}}, 368);
    row("folder", "folder", Button, {{"SAVES", "saves"}, {"GAME FILES", "game"}, {"LOG", "log"}}, 422);
    add("compile", "COMPILE GAME", "", "", Big, 44, 338, 396, 50);
    add("play", "PLAY", "", "", Big, 44, 398, 396, 64);
}
bool isOn(const Widget& w) {
    if (w.kind == Toggle) return w.value == "widescreen" ? cfg["aspect"] != "4:3" : cfg[w.value] == "1";
    if (w.kind == Chip) return cfg[w.group] == w.value;
    return false;
}
bool discUsable() { return !disc.empty() && exists(disc); }
bool extracted() { return exists(dataDir + "/orig/sys/boot.bin"); }
bool enabled(const Widget& w) {
    if (w.id == "play") return state == Ready;
    if (w.id == "compile") return state != Busy && state != Checking && (discUsable() || extracted());
    if (state == Busy) return w.id == "folder";
    return true;
}
void setStatus(const S& s, bool bad, const S& d = "") { status = s; statusBad = bad; detail = d; }

// ---------- child processes ----------
struct Proc {
    pid_t pid = -1; int fd = -1; S buf; bool done = false; int code = -1;
    bool start(const std::vector<S>& args) {
        int pp[2];
        if (pipe(pp)) return false;
        pid = fork();
        if (pid < 0) { close(pp[0]); close(pp[1]); return false; }
        if (pid == 0) {
            setsid();   // its own process group: closing the launcher can stop the whole setup
            int nul = open("/dev/null", O_RDONLY);
            dup2(nul, 0); dup2(pp[1], 1); dup2(pp[1], 2);
            close(pp[0]); close(pp[1]);
            if (chdir(inst.c_str())) _exit(127);
            std::vector<char*> av;
            for (auto& s : args) av.push_back(const_cast<char*>(s.c_str()));
            av.push_back(nullptr);
            execv(av[0], av.data());
            _exit(127);
        }
        close(pp[1]); fd = pp[0];
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        return true;
    }
    // reads what is available, one call per line; returns true while there may be more
    template <class F> void pump(F on_line) {
        if (pid < 0 || done) return;
        char tmp[4096]; ssize_t n;
        while (fd >= 0 && (n = read(fd, tmp, sizeof tmp)) > 0) {
            buf.append(tmp, n);
            size_t nl;
            while ((nl = buf.find('\n')) != S::npos) { S ln = buf.substr(0, nl); buf.erase(0, nl + 1); if (!ln.empty() && ln.back() == '\r') ln.pop_back(); on_line(ln); }
        }
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == pid) {
            while (fd >= 0 && (n = read(fd, tmp, sizeof tmp)) > 0) buf.append(tmp, n);
            if (!buf.empty()) { std::istringstream is(buf); S l; while (std::getline(is, l)) on_line(l); buf.clear(); }
            done = true; code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
            close(fd); fd = -1;
        }
    }
    void kill_tree() { if (pid > 0 && !done) { ::kill(-pid, SIGTERM); usleep(200000); ::kill(-pid, SIGKILL); int st; waitpid(pid, &st, 0); done = true; } }
};
Proc check, prep, game;
S prepWhy, prepErr;
Uint64 gameT0 = 0;

void startCheck() {
    if (!exists(gameExe)) { state = NeedsSetup; setStatus("recompful-joe-2 is missing next to the launcher.", true); return; }
    check = Proc{};
    if (!check.start({gameExe, "--check", "--data", dataDir})) { state = NeedsSetup; setStatus("Could not run the game program.", true); }
}

void doCompile() {
    if (state == Busy) return;
    bool redo = state == Ready;
    if (!discUsable() && !extracted()) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Recompful Joe 2", "Choose your game disc first (the .iso, .rvz, ... file).", win); return; }
    if (redo) {
        const SDL_MessageBoxButtonData b[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Rebuild"}, {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"}};
        SDL_MessageBoxData d{SDL_MESSAGEBOX_INFORMATION, win, "Recompful Joe 2", "Rebuild the game from your disc? This takes about a minute.", 2, b, nullptr};
        int r = 0;
        if (!SDL_ShowMessageBox(&d, &r) || r != 1) return;
    }
    saveSettings();
    state = Busy; progress = 0; setStatus("Starting...", false);
    prepWhy.clear(); prepErr.clear();
    std::vector<S> a = {gameExe, "--prepare", "--data", dataDir, "--game=" + (disc.empty() ? S("none") : disc)};
    if (redo) a.push_back("--force");
    prep = Proc{};
    if (!prep.start(a)) { state = NeedsSetup; setStatus("Could not start the setup.", true); }
}

void doPlay() {
    if (state != Ready) return;
    saveSettings();
    setStatus("Starting...", false);
    game = Proc{};
    if (!game.start({gameExe, "--data", dataDir})) { setStatus("Could not start the game.", true); return; }
    gameT0 = SDL_GetTicks();
}

void openPath(const S& p) { SDL_OpenURL(("file://" + p).c_str()); }
void openFolder(const S& which) {
    S p = which == "saves" ? dataDir + "/saves" : which == "game" ? dataDir + "/orig" : dataDir;
    if (which == "log") {
        for (const char* n : {"/run.log", "/setup.log"}) if (exists(dataDir + n)) { openPath(dataDir + n); return; }
    }
    mkdirs(p); openPath(p);
}

// ---------- disc chooser ----------
SDL_Mutex* dlgMx; S dlgPick; bool dlgOpen = false;
void SDLCALL onPicked(void*, const char* const* list, int) {
    SDL_LockMutex(dlgMx);
    if (list && list[0]) dlgPick = list[0];
    dlgOpen = false;
    SDL_UnlockMutex(dlgMx);
}
void setDisc(const S& p) {
    disc = p; saveSettings();
    setStatus(state == Ready ? "Disc changed. Press RECOMPILE to rebuild from it." : "Disc chosen. Press COMPILE GAME.", false);
}
void chooseDisc() {
    if (dlgOpen) return;
    static const SDL_DialogFileFilter filters[] = {{"GameCube disc images", "iso;rvz;gcm;wia;ciso;gcz"}, {"All files", "*"}};
    dlgOpen = true;
    SDL_ShowOpenFileDialog(onPicked, nullptr, win, filters, 2, disc.empty() ? nullptr : disc.c_str(), false);
}

void activate(const Widget& w) {
    if (!enabled(w)) return;
    if (w.id == "chip") { cfg[w.group] = w.value; saveSettings(); }
    else if (w.id == "toggle") {
        if (w.value == "widescreen") cfg["aspect"] = cfg["aspect"] == "4:3" ? "16:9" : "4:3";
        else cfg[w.value] = cfg[w.value] == "1" ? "0" : "1";
        saveSettings();
    }
    else if (w.id == "folder") openFolder(w.value);
    else if (w.id == "disc") chooseDisc();
    else if (w.id == "compile") doCompile();
    else if (w.id == "play") doPlay();
}

// ---------- drawing ----------
TTF_Font* font(int px) {
    auto it = fonts.find(px);
    if (it != fonts.end()) return it->second;
    TTF_Font* f = TTF_OpenFont(fontPath.c_str(), (float)px);
    if (f) TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    return fonts[px] = f;
}
SDL_FPoint textSize(const S& s, int px) { int w = 0, h = 0; if (TTF_Font* f = font(px)) TTF_GetStringSize(f, s.c_str(), 0, &w, &h); return {(float)w, (float)h}; }
void text(const S& s, float x, float y, int px, SDL_Color c, int anchor = 0 /*0 left, 1 centre, 2 right*/, float wrapW = 0) {
    if (s.empty()) return;
    char key[64]; std::snprintf(key, sizeof key, "|%d|%02x%02x%02x|%d", px, c.r, c.g, c.b, (int)wrapW);
    auto& e = texCache[s + key];
    if (!e.first) {
        TTF_Font* f = font(px);
        if (!f) return;
        SDL_Surface* sf = wrapW > 0 ? TTF_RenderText_Blended_Wrapped(f, s.c_str(), 0, c, (int)wrapW) : TTF_RenderText_Blended(f, s.c_str(), 0, c);
        if (!sf) return;
        e.first = SDL_CreateTextureFromSurface(ren, sf);
        e.second = {(float)sf->w, (float)sf->h};
        SDL_DestroySurface(sf);
        if (texCache.size() > 600) { for (auto& kv : texCache) if (kv.second.first) SDL_DestroyTexture(kv.second.first); texCache.clear(); return; }
    }
    if (!e.first) return;
    SDL_FRect d{anchor == 1 ? x - e.second.x / 2 : anchor == 2 ? x - e.second.x : x, y, e.second.x, e.second.y};
    SDL_RenderTexture(ren, e.first, nullptr, &d);
}
void fill(SDL_FRect r, SDL_Color c) { SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a); SDL_RenderFillRect(ren, &r); }
void frame(SDL_FRect r, SDL_Color c, float t = 1) { fill({r.x, r.y, r.w, t}, c); fill({r.x, r.y + r.h - t, r.w, t}, c); fill({r.x, r.y, t, r.h}, c); fill({r.x + r.w - t, r.y, t, r.h}, c); }
SDL_Color mix(SDL_Color a, SDL_Color b, float t) { return {(Uint8)(a.r + (b.r - a.r) * t), (Uint8)(a.g + (b.g - a.g) * t), (Uint8)(a.b + (b.b - a.b) * t), 255}; }
SDL_FRect off(SDL_FRect r) { return {r.x, r.y + BAR, r.w, r.h}; }

S baseName(const S& p) { size_t i = p.find_last_of('/'); return i == S::npos ? p : p.substr(i + 1); }

void drawWidget(int i) {
    const Widget& w = widgets[i];
    SDL_FRect r = off(w.r);
    bool en = enabled(w), hov = hover == i && en, dn = down == i && hov, on = isOn(w);
    SDL_Color bg, fg = en ? SOFT : DIM, edge = EDGE;
    switch (w.kind) {
        case Chip: case Toggle: bg = on ? (hov ? BLUEHI : BLUE) : (hov ? SLATEHI : SLATE); if (on) edge = CYAN; break;
        case Big: bg = !en ? SLATE : w.id == "play" ? (hov ? REDHI : RED) : (hov ? BLUEHI : BLUE); edge = en ? SOFT : EDGE; break;
        default: bg = hov ? SLATEHI : SLATE; break;
    }
    if (dn) { r.y += 1; }
    fill(r, bg); frame(r, edge, w.kind == Big ? 2 : 1);
    if (w.id == "disc") {
        S t = discUsable() ? baseName(disc) : extracted() ? "DISC READY (CLICK TO CHANGE)" : "CLICK TO CHOOSE YOUR DISC (.ISO / .RVZ)";
        if (discUsable() && textSize(t, 15).x > r.w - 16) t = "..." + t.substr(t.size() - 40);
        text(t, r.x + r.w / 2, r.y + 6, 15, discUsable() ? SOFT : CYAN, 1);
        return;
    }
    S label = w.text;
    if (w.id == "compile" && state == Busy) label = "COMPILING...";
    else if (w.id == "compile" && state == Ready) label = "RECOMPILE";
    int px = w.kind == Big ? (w.id == "play" ? 34 : 24) : 14;
    SDL_FPoint ts = textSize(label, px);
    while (ts.x > r.w - 8 && px > 9) ts = textSize(label, --px);
    text(label, r.x + r.w / 2, r.y + (r.h - ts.y) / 2, px, fg, 1);
}

void draw() {
    SDL_SetRenderDrawColor(ren, BLACK.r, BLACK.g, BLACK.b, 255); SDL_RenderClear(ren);
    fill({0, (float)BAR, (float)LW, (float)LH}, {20, 21, 32, 255});
    // film strips with perforations
    for (float y : {0.f, (float)(BAR + LH)}) {
        fill({0, y, (float)LW, (float)BAR}, {16, 16, 20, 255});
        for (float x = 10; x < LW; x += 34) fill({x, y + 9, 18, 12}, {40, 42, 56, 255});
    }
    // left panel: title, version, red stripes
    fill({0, (float)BAR, 484, 276}, {26, 27, 40, 255});
    for (int i = 0; i < 6; ++i) fill({-60.f + i * 92, (float)BAR + 320 - 20.f * 0, 40, 0}, RED);
    for (float x = -200; x < 484; x += 46) {   // diagonal crimson stripes
        for (int k = 0; k < 276; ++k) { float xx = x + k * 0.5f; if (xx >= 0 && xx < 484 - 2) fill({xx, (float)BAR + k, 8, 1}, {70, 18, 32, 255}); }
    }
    text("RECOMPFUL", 44, BAR + 52, 64, RED);
    text("JOE 2", 44, BAR + 118, 88, SOFT);
    text("VIEWTIFUL JOE 2 FOR PC  v" RECOMPFUL_VERSION, 46, BAR + 218, 15, CYAN);
    text("built from your own disc", 46, BAR + 240, 13, DIM);
    fill({0, (float)BAR + 276, 484, 4}, RED);
    // right panel labels
    text("GAME DISC", 488, BAR + 22, 13, CYAN);
    const char* lab[][2] = {{"RESOLUTION", "76"}, {"ASPECT RATIO", "130"}, {"INPUT", "184"}, {"FACE BUTTONS", "238"}, {"BUTTON ICONS", "292"}, {"OPTIONS", "346"}, {"OPEN FOLDERS", "400"}};
    for (auto& l : lab) text(l[0], 488, BAR + (float)atoi(l[1]), 13, CYAN);
    for (int i = 0; i < (int)widgets.size(); ++i) drawWidget(i);
    // status line + progress bar under the left panel
    SDL_FRect pb{44, (float)BAR + 316, 396, 10};
    fill(pb, SLATE); frame(pb, EDGE);
    if (state == Busy || progress > 0) fill({pb.x + 1, pb.y + 1, (pb.w - 2) * std::clamp(progress, 0.f, 1.f), pb.h - 2}, state == Busy ? CYAN : BLUE);
    if (state == Busy && progress <= 0) { float t = (SDL_GetTicks() % 1200) / 1200.f; fill({pb.x + 1 + (pb.w - 60) * t, pb.y + 1, 58, pb.h - 2}, CYAN); }
    S st = status.empty() && state == Checking ? "Checking..." : status;
    text(st, 44, BAR + 286, 14, statusBad ? REDHI : SOFT, 0, 420);
    if (!detail.empty()) text(detail, 488, BAR + 455, 11, REDHI, 0, 366);
}

// ---------- events and per-frame work ----------
void tick() {
    check.pump([](const S&) {});
    if (check.pid > 0 && check.done) {
        int rc = check.code; check = Proc{};
        if (state != Busy) {
            state = rc == 0 ? Ready : NeedsSetup;
            bool updated = state != Ready && extracted() && (exists(dataDir + "/recompful.so") || exists(dataDir + "/recompful.dll"));
            setStatus(state == Ready ? "Game compiled. Press PLAY." : updated ? "Update installed. Press RECOMPILE once to finish (about a minute)." : "Step 1: choose your disc. Step 2: COMPILE GAME.", false);
        }
    }
    prep.pump([](const S& ln) {
        if (ln.rfind("progress ", 0) == 0) {
            size_t a = ln.find(' ', 9);
            progress = std::clamp((float)atof(ln.substr(9, a == S::npos ? S::npos : a - 9).c_str()), 0.f, 1.f);
            if (a != S::npos) setStatus(ln.substr(a + 1), false);
        } else if (ln.rfind("wrong-input ", 0) == 0) { size_t a = ln.find(' ', 12); prepWhy = a == S::npos ? "that is not the right disc" : ln.substr(a + 1); }
        else prepErr += ln + "\n";
    });
    if (prep.pid > 0 && prep.done) {
        int rc = prep.code; prep = Proc{};
        if (rc == 0) { state = Ready; progress = 1; setStatus("Game compiled. Press PLAY.", false); }
        else {
            state = NeedsSetup; progress = 0;
            S m = !prepWhy.empty() ? prepWhy : trim(prepErr).empty() ? "Setup failed. See setup.log in the data folder." : trim(prepErr);
            if (m.size() > 400) m = m.substr(m.size() - 400);
            setStatus(!prepWhy.empty() ? "Wrong disc." : "Setup failed.", true, m);
        }
    }
    game.pump([](const S&) {});
    if (game.pid > 0) {
        if (game.done && game.code != 0) {
            S tail; auto l = readLines(dataDir + "/run.log");
            for (size_t i = l.size() > 6 ? l.size() - 6 : 0; i < l.size(); ++i) tail += l[i] + "\n";
            setStatus("The game closed with an error.", true, tail + "Log: " + dataDir + "/run.log");
            game = Proc{};
        } else if (game.done || SDL_GetTicks() - gameT0 > 3000) quit = true;   // it is up (or finished cleanly): the launcher's job is done
    }
    SDL_LockMutex(dlgMx);
    S pick; pick.swap(dlgPick);
    SDL_UnlockMutex(dlgMx);
    if (!pick.empty() && state != Busy) setDisc(pick);
}

S findFont() {
    for (const char* q : {"sans:bold", "sans"}) {
        S cmd = S("fc-match -f '%{file}' '") + q + "' 2>/dev/null";
        if (FILE* p = popen(cmd.c_str(), "r")) { char b[1024] = {}; size_t n = fread(b, 1, sizeof b - 1, p); pclose(p); if (n && exists(b)) return b; }
    }
    for (const char* p : {"/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"})
        if (exists(p)) return p;
    return "";
}
int hit(float x, float y) {
    for (int i = (int)widgets.size() - 1; i >= 0; --i) { SDL_FRect r = off(widgets[i].r); if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i; }
    return -1;
}

}  // namespace

int main(int argc, char** argv) {
    S dataArg, exeArg;
    for (int i = 1; i < argc; ++i) {
        S a = argv[i];
        if (a == "--data" && i + 1 < argc) dataArg = argv[++i];
        else if (a.rfind("--data=", 0) == 0) dataArg = a.substr(7);
        else if (a == "--exe" && i + 1 < argc) exeArg = argv[++i];
    }
    char b[4096]; ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    S self(b, n > 0 ? n : 0);
    inst = self.substr(0, self.find_last_of('/'));
    gameExe = exeArg.empty() ? inst + "/recompful-joe-2" : exeArg;
    dataDir = dataArg;
    if (dataDir.empty()) if (const char* e = getenv("RECOMPLAUNCHER_DATA")) dataDir = e;
    if (dataDir.empty()) dataDir = inst + "/data";
    if (dataDir[0] != '/') { char cwd[4096]; if (getcwd(cwd, sizeof cwd)) dataDir = S(cwd) + "/" + dataDir; }
    mkdirs(dataDir);
    loadSettings();
    buildWidgets();

    if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    if (!TTF_Init()) { std::fprintf(stderr, "TTF: %s\n", SDL_GetError()); return 1; }
    fontPath = findFont();
    if (fontPath.empty()) { std::fprintf(stderr, "no usable font found (install fontconfig and a sans font)\n"); return 1; }
    dlgMx = SDL_CreateMutex();
    if (!SDL_CreateWindowAndRenderer("Recompful Joe 2 Launcher", LW, WH, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren)) { std::fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderLogicalPresentation(ren, LW, WH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetWindowMinimumSize(win, 720, 480);
    SDL_SetRenderVSync(ren, 1);
    startCheck();

    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) quit = true;
            else if (e.type == SDL_EVENT_MOUSE_MOTION) { SDL_ConvertEventToRenderCoordinates(ren, &e); hover = hit(e.motion.x, e.motion.y); }
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) { SDL_ConvertEventToRenderCoordinates(ren, &e); down = hit(e.button.x, e.button.y); }
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) {
                SDL_ConvertEventToRenderCoordinates(ren, &e);
                int i = hit(e.button.x, e.button.y);
                if (i >= 0 && i == down) activate(widgets[i]);
                down = -1;
            }
            else if (e.type == SDL_EVENT_DROP_FILE && state != Busy && e.drop.data) setDisc(e.drop.data);
            else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (e.key.key == SDLK_ESCAPE) quit = true;
                else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) { for (auto& w : widgets) if (w.id == (state == Ready ? "play" : "compile")) activate(w); }
                else if (e.key.key == SDLK_V && (e.key.mod & SDL_KMOD_CTRL) && state != Busy) {   // paste a disc path
                    if (char* t = SDL_GetClipboardText()) { S p = trim(t); SDL_free(t); if (!p.empty() && exists(p)) setDisc(p); }
                }
            }
        }
        tick();
        draw();
        SDL_RenderPresent(ren);
        if (state == Busy || check.pid > 0 || game.pid > 0) SDL_Delay(8);
    }
    prep.kill_tree();   // closing the window stops a running setup
    for (auto& kv : texCache) if (kv.second.first) SDL_DestroyTexture(kv.second.first);
    SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); TTF_Quit(); SDL_Quit();
    return 0;
}
