// wiiboot — run a recompiled Wii or GameCube disc game.
//
//     wiiboot EXTRACT_DIR [--nand DIR] [--fonts DIR] [--symbols symbols.tsv] [--mmio-log] [--watch SECONDS]
//                         [--no-video] [--no-audio] [--scale N] [--frames-ahead N] [--dump DIR]
//                         [--dump-every N] [--quit-after SECONDS] [--aspect 16:9|4:3]
//                         [--language en|fr|es|de|it|nl|ja] [--fullscreen] [--window WxH] [--keys FILE]
//                         [--input auto|pad|keyboard] [--shader-list FILE]...
//
// EXTRACT_DIR comes from `python -m wiikit.disc GAME --extract`. The NAND
// (saves, SYSCONF) is a host folder, EXTRACT_DIR/../nand by default; its
// SYSCONF is written on the first run (16:9, English), and --aspect and
// --language change it for this run and the next ones. The key map is
// EXTRACT_DIR/../keys.txt unless --keys says otherwise; a missing one is
// written with the defaults. For a game played with the Classic Controller,
// --input says what channel 1 is: the keyboard, the mouse and the first
// gamepad at once (auto, the default, unless the key file says otherwise),
// the pad alone or the keyboard and mouse alone. The
// boot ROM's fonts (font_western.bin, font_japanese.bin) and the DSP ROM's
// resampling table (dsp_coef.bin) are looked for in EXTRACT_DIR/../fonts:
// Dolphin's Sys/GC has free ones.
//
// Linked programs are kept in EXTRACT_DIR/../shadercache; the programs the
// game has used are listed in EXTRACT_DIR/../shaderlist.txt, and those of
// that list and of each --shader-list (a port's own, say) that the cache
// lacks are linked in the background at the start (video.h).
//
// A GameCube game has no NAND, SYSCONF, IOS or Remote: --aspect,
// --language and --input do not apply to it.
//
// The game runs on its own threads; the main thread runs the window and the
// renderer (video.cpp), or with --no-video only waits.
#include "boot.h"
#include "disc.h"
#include "mem.h"
#include "rt.h"
#include "savestate.h"
#include "video.h"
#include "achieve.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef WIIKIT_APP_MAIN
std::string g_app_version = "dev";

int wiiboot_main(int argc, char** argv) {   // the port's own main (vj.cpp) handles the modes and calls this
#else
int main(int argc, char** argv) {
#endif
    if (argc < 2) {
        std::fprintf(stderr, "usage: wiiboot EXTRACT_DIR [--nand DIR] [--fonts DIR] [--symbols symbols.tsv] "
                             "[--mmio-log] [--watch SECONDS]\n"
                             "                            [--no-video] [--no-audio] [--scale N] [--frames-ahead N] "
                             "[--dump DIR] [--dump-every N] [--quit-after SECONDS]\n"
                             "                            [--aspect 16:9|4:3] [--language en|fr|es|de|it|nl|ja] "
                             "[--fullscreen|--windowed] [--window WxH] [--keys FILE]\n"
                             "                            [--input auto|pad|keyboard] [--button-icons auto|xbox|playstation|switch|original]\n");
        return 2;
    }
    // recompful.ini (next to the extracted game, or --ini FILE) holds the launcher's settings as
    // key = value lines; they become options in front of the command line's own.
    std::vector<std::string> ini_args;
    bool windowed = false;   // fullscreen is the default; only "fullscreen = 0" (or --windowed) opens a window
    {
        std::string ini_path = std::string(argv[1]) + "/../recompful.ini";
        for (int i = 2; i + 1 < argc; ++i)
            if (!std::strcmp(argv[i], "--ini")) ini_path = argv[i + 1];
        std::ifstream in(ini_path);
        std::string ln;
        while (std::getline(in, ln)) {
            size_t eq = ln.find('=');
            if (eq == std::string::npos || ln[0] == '#') continue;
            auto trim = [](std::string s) {
                while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
                size_t b = 0; while (b < s.size() && std::isspace((unsigned char)s[b])) ++b;
                return s.substr(b);
            };
            std::string k = trim(ln.substr(0, eq)), v = trim(ln.substr(eq + 1));
            auto lower = [](std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; };
            if (k == "scale" && lower(v) != "auto" && v != "0") ini_args.insert(ini_args.end(), {"--scale", v});
            else if (k == "aspect") ini_args.insert(ini_args.end(), {"--aspect", v});
            else if (k == "input") ini_args.insert(ini_args.end(), {"--input", v});
            else if (k == "button_icons") ini_args.insert(ini_args.end(), {"--button-icons", lower(v)});
            else if (k == "face") ini_args.insert(ini_args.end(), {"--face", lower(v)});
            else if (k == "vsync" && v == "1") ini_args.push_back("--vsync");
            else if (k == "interpolation" && v == "0") ini_args.push_back("--no-interp");
            else if (k == "language") ini_args.insert(ini_args.end(), {"--language", lower(v)});
            else if (k == "pal60" && v == "0") ini_args.push_back("--no-pal60");
            else if (k == "fps_cap" && v != "0" && lower(v) != "off") ini_args.insert(ini_args.end(), {"--fps-cap", v});
            else if (k == "aniso" && v != "1" && v != "0") ini_args.insert(ini_args.end(), {"--aniso", v});
            else if (k == "fullscreen" && v == "0") windowed = true;
            else if (k == "audio" && v == "0") ini_args.push_back("--no-audio");
            else if (k == "card" && v == "0") ini_args.push_back("--no-card");
        }
    }
    if (!windowed) ini_args.push_back("--fullscreen");
    std::vector<char*> av{argv[0], argv[1]};
    for (auto& a : ini_args) av.push_back(a.data());
    for (int i = 2; i < argc; ++i) av.push_back(argv[i]);
    argc = (int)av.size();
    argv = av.data();
    int watch = 0;
    bool audio = true;
    VideoOptions vo;
    vo.ini_path = std::string(argv[1]) + "/../recompful.ini";
    for (int i = 2; i + 1 < argc; ++i) if (!std::strcmp(argv[i], "--ini")) vo.ini_path = argv[i + 1];
    SysconfOptions so;
    std::string root = argv[1], nand = root + "/../nand", fonts = root + "/../fonts";
    std::string card_path = root + "/../saves/MemoryCardA.USA.raw";
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--nand") && i + 1 < argc) nand = argv[++i];
        else if (!std::strcmp(argv[i], "--fonts") && i + 1 < argc) fonts = argv[++i];
        else if (!std::strcmp(argv[i], "--card") && i + 1 < argc) card_path = argv[++i];
        else if (!std::strcmp(argv[i], "--no-card")) card_path.clear();
        else if ((!std::strcmp(argv[i], "--ini") || !std::strcmp(argv[i], "--module")) && i + 1 < argc) ++i;
        else if (!std::strcmp(argv[i], "--button-icons") && i + 1 < argc) vo.button_icons = argv[++i];
        else if (!std::strcmp(argv[i], "--vsync")) vo.vsync = 1;
        else if (!std::strcmp(argv[i], "--interp")) vo.interp = true;
        else if (!std::strcmp(argv[i], "--no-interp")) vo.interp = false;
        else if (!std::strcmp(argv[i], "--no-pal60")) g_pal60 = false;   // a European disc stays at 50 Hz
        else if (!std::strcmp(argv[i], "--stretch")) vo.wide_fix = false;   // 16:9 by stretching the 4:3 picture (for comparing)
        else if (!std::strcmp(argv[i], "--fps-cap") && i + 1 < argc) vo.fps_cap = std::max(0, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--aniso") && i + 1 < argc) vo.aniso = std::clamp(std::atoi(argv[++i]), 1, 16);
        else if (!std::strcmp(argv[i], "--face") && i + 1 < argc) vo.face = !std::strcmp(argv[++i], "label") ? 1 : 0;
        else if (!std::strcmp(argv[i], "--symbols") && i + 1 < argc) rt_load_symbols(argv[++i]);
        else if (!std::strcmp(argv[i], "--mmio-log")) g_mmio_log = true;
        else if (!std::strcmp(argv[i], "--watch") && i + 1 < argc) watch = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--no-video")) vo.enabled = false;
        else if (!std::strcmp(argv[i], "--no-audio")) audio = false;
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) vo.scale = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--frames-ahead") && i + 1 < argc) vo.frames_ahead = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) vo.dump_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-every") && i + 1 < argc) vo.dump_every = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--quit-after") && i + 1 < argc) vo.quit_after = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--aspect") && i + 1 < argc) {
            std::string a = argv[++i];
            if (a == "16:9") so.aspect = 1;
            else if (a == "4:3") so.aspect = 0;
            else { std::fprintf(stderr, "wiiboot: --aspect is 16:9 or 4:3\n"); return 2; }
        } else if (!std::strcmp(argv[i], "--language") && i + 1 < argc) {
            static const char* codes[] = {"ja", "en", "de", "fr", "es", "it", "nl"};   // IPL.LNG's order
            for (int l = 0; l < 7; ++l)
                if (!std::strcmp(argv[i + 1], codes[l])) { so.language = l; g_gc_language = l >= 1 ? l - 1 : 0; }
            if (so.language < 0) { std::fprintf(stderr, "wiiboot: --language is one of en fr es de it nl ja\n"); return 2; }
            ++i;
        } else if (!std::strcmp(argv[i], "--fullscreen")) vo.fullscreen = true;
        else if (!std::strcmp(argv[i], "--windowed")) vo.fullscreen = false;
        else if (!std::strcmp(argv[i], "--keys") && i + 1 < argc) vo.keys = argv[++i];
        else if (!std::strcmp(argv[i], "--shader-list") && i + 1 < argc) vo.shader_lists.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--input") && i + 1 < argc) {
            std::string m = argv[++i];
            vo.input = m == "auto" ? INPUT_MODE_AUTO : m == "pad" ? INPUT_MODE_PAD : m == "keyboard" ? INPUT_MODE_KEYBOARD : -2;
            if (vo.input == -2) {
                std::fprintf(stderr, "wiiboot: --input is auto, pad or keyboard\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--window") && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%dx%d", &vo.window_w, &vo.window_h) != 2 || vo.window_w < 64 || vo.window_h < 48) {
                std::fprintf(stderr, "wiiboot: --window is WIDTHxHEIGHT\n");
                return 2;
            }
        }
        else { std::fprintf(stderr, "wiiboot: unknown option %s\n", argv[i]); return 2; }
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 1 << 16);
    {   // the game module: --module FILE, else recompful.dll next to the game's folder or the exe
        std::string mod;
        for (int i = 2; i + 1 < argc; ++i)
            if (!std::strcmp(argv[i], "--module")) mod = argv[i + 1];
        if (mod.empty()) mod = root + "/../recompful.dll";
        if (!ppc_module_load(mod.c_str())) return 1;
    }
    if (!mem_init()) rt_die("cannot reserve the guest address space");
    if (vo.keys.empty()) vo.keys = root + "/../keys.txt";
    {   // caches live in <data>/cache
        std::error_code ec;
        std::filesystem::create_directories(root + "/../cache", ec);
    }
    vo.shader_cache = root + "/../cache/shaders";
    vo.shader_list = root + "/../cache/shaderlist.txt";
    const bool gamecube = disc_open(root.c_str()) && disc_is_gamecube();
    if (!gamecube) vo.widescreen = sysconf_prepare(nand.c_str(), so);
    else vo.widescreen = so.aspect != 0;   // a GameCube game has no SYSCONF: --aspect / the ini say (16:9 unless 4:3)
    uint32_t entry = boot_disc(root.c_str(), g_sysconf_eurgb60);
    video_configure(vo);
    achieve_init(g_app_version);   // RecompLauncher achievements (does nothing outside it)
    gx_init();
    hw_init();
    if (gamecube && !card_path.empty()) {
        try { hw_attach_card(card_path.c_str(), false); }
        catch (const std::exception& ex) { rt_log("wiiboot: no memory card: %s", ex.what()); }
    }
    if (!hw_load_fonts(fonts.c_str())) rt_log("wiiboot: no boot ROM fonts in %s", rt_file(fonts.c_str()));
    if (!ax_load_coefs(fonts.c_str())) rt_log("wiiboot: no dsp_coef.bin in %s: linear resampling", rt_file(fonts.c_str()));
    audio_init(audio);
    if (!gamecube) ios_init(root.c_str(), nand.c_str());
    os_install();
    rso_install();
    if (!gamecube) wpad_install();
    rt_game_install();
    if (watch) os_watch(watch);
    if (std::getenv("WIIKIT_PROFILE")) os_profile();
    char id[7] = {}, name[65] = {};                           // the disc header: game id and name
    std::memcpy(id, host(0x80000000), 6);
    if (FILE* f = std::fopen((root + "/sys/boot.bin").c_str(), "rb")) {
        if (std::fseek(f, 0x20, SEEK_SET) == 0 && std::fread(name, 1, 64, f)) {}
        std::fclose(f);
    }
#ifdef WIIKIT_APP_TITLE
    std::string title = WIIKIT_APP_TITLE;
#else
    std::string title = std::string(name[0] ? name : "wiiboot") + " [" + id + "]";
#endif
    rt_log("wiiboot: %s, entry %08X", title.c_str(), entry);
    if (gamecube) savestate_init(root + "/../saves/states", std::string(reinterpret_cast<const char*>(host(0x80000000u)), 6));
    os_start_main(entry);
    if (vo.enabled) video_run(title.c_str());                 // does not return
    if (vo.quit_after > 0) {
        std::this_thread::sleep_for(std::chrono::duration<double>(vo.quit_after));
        gx_report();
        std::fflush(stdout);
        rt_end("test run time over");
        std::_Exit(0);
    }
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
}
