// wiikit runtime — Recomp Achievements. See achieve.h.
#include "achieve.h"
#include "rt.h"
#include <cstring>
#include <mutex>
#include <set>
#include <vector>

extern "C" {
#include "rl_achievements.h"
}

namespace {
std::mutex qmu;
std::vector<std::string> queued;
bool launcher_on = false;    // the Recomp Achievements channel (harmless outside RecompLauncher)

uint32_t read_ram(uint32_t address, uint8_t* buf, uint32_t n, void*) {
    constexpr uint32_t kRam = 24u * 1024 * 1024;           // the GameCube's main memory
    if (address >= kRam) return 0;
    if (address + n > kRam) n = kRam - address;
    std::memcpy(buf, host(virt(address)), n);
    return n;
}
}  // namespace

void achieve_init(const std::string& version) {
    if (launcher_on) return;
    rl_ach_set_info("recompful-joe-2", version.c_str());   // does nothing unless RecompLauncher started the game
    rl_ach_init("gc", read_ram, nullptr);
    launcher_on = true;
}

// events can come from the emulation threads; the library is driven from the present thread, so they wait in a queue
void achieve_event(const char* name) {
    if (!launcher_on) return;
    std::lock_guard<std::mutex> lk(qmu);
    static std::set<std::string> seen;   // each name once per session: the disc is re-read all the time
    if (name[0] == '!' || seen.insert(name).second) queued.push_back(name);
}
void achieve_save_loaded() { achieve_event("!save_loaded"); }
void achieve_state_loaded() { achieve_event("!state_loaded"); }

void achieve_disc_file(const std::string& path) {   // first read of a disc file: the events RecompLauncher's list can use
    if (!launcher_on) return;
    size_t slash = path.find_last_of("/\\");
    std::string n = slash == std::string::npos ? path : path.substr(slash + 1);
    std::string dir = slash == std::string::npos ? "" : path.substr(0, slash);
    size_t ds = dir.find_last_of("/\\");
    std::string d = ds == std::string::npos ? dir : dir.substr(ds + 1);
    size_t dot = n.find('.');
    std::string stem = dot == std::string::npos ? n : n.substr(0, dot);
    if (d == "movie") achieve_event(("movie_" + stem).c_str());
    else if (d.size() == 4 && d[0] == 's' && d[1] == 't' && stem.size() == 5 && stem[0] == 's' && stem[1] == 't') achieve_event(("stage_" + stem).c_str());
}

void achieve_frame() {
    if (!launcher_on) return;
    std::vector<std::string> q;
    { std::lock_guard<std::mutex> lk(qmu); q.swap(queued); }
    for (auto& n : q) {
        if (n == "!save_loaded") rl_ach_save_loaded();
        else if (n == "!state_loaded") rl_ach_casual("save_state");
        else rl_ach_event(n.c_str());
    }
    rl_ach_frame();
}
