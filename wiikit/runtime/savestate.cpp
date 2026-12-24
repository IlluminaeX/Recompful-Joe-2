// wiikit runtime — savestates. See savestate.h.
#include "savestate.h"
#include "rt.h"
#include <atomic>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace {

namespace fs = std::filesystem;

constexpr char kMagic[4] = {'W', 'K', 'S', 'S'};
constexpr uint32_t kVersion = 1;
struct Header {
    char magic[4];
    uint32_t version;
    char game[8];
    uint64_t bytes, sum;                       // the body's length and checksum
};
struct Range { uint32_t addr, size; };
constexpr Range kMemory[] = {{0x80000000u, 0x01800000u}, {0xE0000000u, 0x00004000u}};   // MEM1, locked cache
constexpr size_t kPage = 4096;

std::string g_dir, g_game;
bool g_available = false;
std::atomic<int> g_request{0};                 // 0 none; (slot + 1) * 2 + load
std::atomic<int64_t> g_since{0};               // when it was asked for, ms
std::atomic<bool> g_loaded{false};
std::mutex g_msg_mx;
std::string g_msg;
int64_t g_msg_until = 0;

std::atomic<bool> g_writing{false};            // the writer thread is at work
std::atomic<int64_t> g_frame_at{0};            // the newest frame hook call, ms
std::atomic<bool> g_skipping{false};           // the pending load is pressing skip to get out of a movie
std::thread g_writer;
std::vector<uint8_t> g_body;                   // the state being saved (kept: allocating 48 MB each time costs frames)

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void say(const std::string& m, int64_t ms = 3000) {
    rt_log("savestate: %s", m.c_str());
    std::lock_guard<std::mutex> lk(g_msg_mx);
    g_msg = m;
    g_msg_until = now_ms() + ms;
}

// WIIKIT_STATE="30:save 45:load": for test runs, at these seconds after the start (slot 1)
void scripted() {
    static const char* q = std::getenv("WIIKIT_STATE");
    static const int64_t t0 = now_ms();
    if (!q) return;
    while (*q == ' ') ++q;
    char* end = nullptr;
    const double at = std::strtod(q, &end);
    if (end == q || *end != ':' || (now_ms() - t0) < (int64_t)(at * 1000)) return;
    const bool load = !std::strncmp(end + 1, "load", 4);
    savestate_request(0, load);
    q = end + 1 + 4;
}

std::string slot_path(int slot) { return g_dir + "/slot" + std::to_string(slot + 1) + ".state"; }

uint64_t checksum(const std::vector<uint8_t>& b) {
    uint64_t h = 1469598103934665603ull;
    size_t i = 0;
    for (; i + 8 <= b.size(); i += 8) { uint64_t q; std::memcpy(&q, b.data() + i, 8); h = (h ^ q) * 1099511628211ull; }
    for (; i < b.size(); ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// guest memory: only the pages that are not all zero are kept
void memory_state(StateIO& s) {
    static const uint8_t zero[kPage] = {};
    for (const Range& r : kMemory) {
        uint8_t* p = host(r.addr);
        for (size_t at = 0; at < r.size; at += kPage) {
            const size_t n = std::min<size_t>(kPage, r.size - at);
            uint8_t used = s.loading ? 0 : std::memcmp(p + at, zero, n) != 0;
            s.v(used);
            if (!s.ok) return;
            if (used) s.raw(p + at, n);
            else if (s.loading) std::memset(p + at, 0, n);
        }
    }
}

// The slow part, on its own thread: checksum, file, then the old state is replaced.
void write_state(int slot) {
    Header h{};
    std::memcpy(h.magic, kMagic, 4);
    h.version = kVersion;
    std::memcpy(h.game, g_game.data(), std::min<size_t>(g_game.size(), sizeof h.game));
    h.bytes = g_body.size();
    h.sum = checksum(g_body);
    std::error_code ec;
    fs::create_directories(g_dir, ec);
    const std::string path = slot_path(slot), tmp = path + ".tmp";
    bool good;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&h), sizeof h);
        out.write(reinterpret_cast<const char*>(g_body.data()), (std::streamsize)g_body.size());
        out.close();
        good = !out.fail();
    }
    if (good) { fs::rename(tmp, path, ec); good = !ec; }
    if (!good) say("Could not write the state");
    else say("Saved to slot " + std::to_string(slot + 1));
    g_writing = false;
}

// Under the hardware lock: the clock thread touches neither the devices nor
// guest memory meanwhile. false: not at this moment, try again next frame.
bool save(PPCContext& c, int slot) {
    if (g_writing) return false;
    if (g_writer.joinable()) g_writer.join();
    const int64_t t0 = now_ms();
    g_body.clear();
    g_body.reserve(48u << 20);
    bool quiet = false;
    hw_run_locked([&] {
        if (!hw_quiet()) return;
        StateIO s{g_body, false};
        if (!(quiet = os_state_save(s, c))) return;
        memory_state(s);
        hw_state(s);
    });
    if (!quiet) return false;
    if (now_ms() - t0 > 40) rt_log("savestate: taking the state held the game for %lld ms", (long long)(now_ms() - t0));
    g_writing = true;
    g_writer = std::thread(write_state, slot);
    return true;
}

bool load(PPCContext& c, int slot, std::string& why) {
    if (g_writing) return false;               // the file may be the one being written
    const std::string name = "slot " + std::to_string(slot + 1);
    std::ifstream in(slot_path(slot), std::ios::binary);
    if (!in) { why = "Nothing saved in " + name; return true; }
    Header h{};
    in.read(reinterpret_cast<char*>(&h), sizeof h);
    if (!in || std::memcmp(h.magic, kMagic, 4) || h.version != kVersion || h.bytes > (256u << 20)) {
        why = "That state is from another version";
        return true;
    }
    char game[8] = {};
    std::memcpy(game, g_game.data(), std::min<size_t>(g_game.size(), sizeof game));
    if (std::memcmp(h.game, game, sizeof game)) { why = "That state is from another disc"; return true; }
    std::vector<uint8_t> body((size_t)h.bytes);
    in.read(reinterpret_cast<char*>(body.data()), (std::streamsize)body.size());
    if (!in || checksum(body) != h.sum) { why = "That state is damaged"; return true; }

    bool done = false;
    hw_run_locked([&] {
        if (!hw_quiet()) return;
        StateIO s{body, true};
        std::string reason;
        if (!os_state_load_check(s, c, reason)) {
            static std::string last;
            if (reason != last) rt_log("savestate: cannot load here: %s", (last = reason).c_str());
            return;                            // the threads may be elsewhere next frame
        }
        memory_state(s);
        hw_state(s);
        if (!s.ok) rt_die("savestate: the state ended early");
        os_state_load_apply(c);
        done = true;
    });
    if (!done) return false;
    g_loaded = true;
    why = "Loaded " + name;
    return true;
}

}  // namespace

void savestate_init(const std::string& dir, const std::string& game_id) {
    g_dir = dir;
    g_game = game_id;
}
void savestate_set_available() { g_available = true; }
bool savestate_available() { return g_available && !g_dir.empty(); }

void savestate_request(int slot, bool load) {
    if (!savestate_available() || slot < 0 || slot >= kStateSlots) return;
    std::error_code ec;
    if (load && !fs::exists(slot_path(slot), ec)) { say("Nothing saved in slot " + std::to_string(slot + 1)); return; }
    g_skipping = false;
    g_since = now_ms();
    g_request = (slot + 1) * 2 + (load ? 1 : 0);
}

// A state can only be loaded from the game's frame loop. When a load is waiting and the loop is not
// running (a movie, the start-up screens), the caller presses skip until it is.
bool savestate_wants_skip() {
    scripted();                                // here, so that test runs can ask during a movie too
    const int q = g_request.load();
    if (!q || !(q & 1) || now_ms() - g_frame_at.load() < 300) return false;
    if (!g_skipping.exchange(true)) say("Skipping the movie to load...", 6000);
    return true;
}

void savestate_frame(PPCContext& c) {
    g_frame_at = now_ms();
    int q = g_request.load();
    if (!q) return;
    const int slot = q / 2 - 1;
    std::string why;
    if (q & 1) {
        if (!load(c, slot, why)) return;
        say(why);
    } else if (!save(c, slot)) {               // a save reports when the file is written
        return;
    }
    g_request.compare_exchange_strong(q, 0);
}

bool savestate_busy() { return g_writing; }

std::string savestate_slot_info(int slot) {
    std::error_code ec;
    auto t = fs::last_write_time(slot_path(slot), ec);
    if (ec) return "empty";
    const auto sys = std::chrono::system_clock::now() +
                     std::chrono::duration_cast<std::chrono::system_clock::duration>(t - fs::file_time_type::clock::now());
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    char buf[32] = "saved";
    if (const std::tm* tm = std::localtime(&tt)) std::strftime(buf, sizeof buf, "%d %b %H:%M", tm);
    return buf;
}

std::string savestate_message() {
    // a request the frame hook has not been able to serve: give up
    int q = g_request.load();
    if (q && now_ms() - g_since.load() > (g_skipping ? 30000 : 3000) && g_request.compare_exchange_strong(q, 0))
        say(q & 1 ? "Cannot load here. Try again during play" : "Cannot save here. Try again during play");
    std::lock_guard<std::mutex> lk(g_msg_mx);
    return now_ms() < g_msg_until ? g_msg : std::string();
}

bool savestate_take_loaded() { return g_loaded.exchange(false); }
