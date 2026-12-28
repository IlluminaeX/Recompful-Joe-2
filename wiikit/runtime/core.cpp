// wiikit runtime — the part every build shares: guest memory pointer, the
// address -> function dispatch, hooks, the address space above 0xC0000000,
// symbol names and crash reports.
#include "rt.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

// The recompiled code: a game module (DLL) loaded at start, which hands over its tables.
const PPCModule* g_ppc_module = nullptr;
#define g_ppc_funcs (g_ppc_module->funcs)
#define g_ppc_nfuncs (g_ppc_module->nfuncs)
#define g_ppc_hooks (g_ppc_module->hooks)
#define g_ppc_symbols (g_ppc_module->symbols)

#ifdef _WIN32
#include <windows.h>
bool ppc_module_load(const char* path) {
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, path, -1, w.data(), n);
    HMODULE h = LoadLibraryW(w.c_str());
    if (!h) { std::fprintf(stderr, "wiikit: cannot load the game module %s (error %lu)\n", rt_file(path), GetLastError()); return false; }
    auto fn = (const PPCModule* (*)())GetProcAddress(h, "ppc_module");
    if (!fn) { std::fprintf(stderr, "wiikit: %s is not a game module\n", rt_file(path)); return false; }
    g_ppc_module = fn();
    return g_ppc_module != nullptr;
}
#endif

uint8_t* g_mem = nullptr;
thread_local PPCContext* t_ppc = nullptr;

PPCFunc ppc_lookup(uint32_t addr) {
    size_t lo = 0, hi = g_ppc_nfuncs;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_ppc_funcs[mid].addr < addr) lo = mid + 1; else hi = mid;
    }
    if (lo < g_ppc_nfuncs && g_ppc_funcs[lo].addr == addr) return g_ppc_funcs[lo].fn;
    // a loaded RSO module's code: recompiled at a virtual address
    if (uint32_t v = rso_virtual(addr)) return ppc_lookup(v);
    return nullptr;
}

// WIIKIT_ICALLS=1: indirect calls (bctrl, blrl: virtual calls, callbacks, a
// script engine's natives) counted by target, the most called reported every
// five seconds with their names. A window on code that runs through tables.
namespace {
struct ICalls {
    std::mutex mx;
    std::unordered_map<uint32_t, uint64_t> n;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
ICalls* icalls() {
    static ICalls* ic = std::getenv("WIIKIT_ICALLS") ? new ICalls : nullptr;
    return ic;
}
void count_icall(ICalls& ic, uint32_t addr) {
    std::lock_guard<std::mutex> lk(ic.mx);
    ++ic.n[addr];
    auto now = std::chrono::steady_clock::now();
    if (now - ic.last < std::chrono::seconds(5)) return;
    ic.last = now;
    std::vector<std::pair<uint64_t, uint32_t>> top;
    for (auto& [a, k] : ic.n) top.push_back({k, a});
    std::sort(top.rbegin(), top.rend());
    std::fprintf(stderr, "icalls: %zu targets in 5 s\n", top.size());
    for (size_t i = 0; i < top.size() && i < 40; ++i)
        std::fprintf(stderr, "  %10llu  %s\n", (unsigned long long)top[i].first, rt_name(top[i].second).c_str());
    ic.n.clear();
}
}  // namespace

void ppc_call_indirect(PPCContext& c, uint32_t addr) {
    if (ICalls* ic = icalls()) count_icall(*ic, addr);
    PPCFunc f = ppc_lookup(addr);
    if (!f) {
        std::fprintf(stderr, "wiikit: indirect call to %s, not a function\n", rt_name(addr).c_str());
        rt_backtrace(c, stderr);
        rt_end("a fatal error (a call to something that is not a function, see above)");
        std::exit(1);
    }
    f(c);
}

// Goes on in the function that holds `addr`, a return point, until it returns. The
// nearest entry at or below it that knows the point takes it; a hooked function is
// entered as its recompiled original.
void ppc_resume(PPCContext& c, uint32_t addr) {
    size_t lo = 0, hi = g_ppc_nfuncs;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_ppc_funcs[mid].addr <= addr) lo = mid + 1; else hi = mid;
    }
    for (int tries = 0; lo > 0 && tries < 64; ++tries) {
        const uint32_t entry = g_ppc_funcs[--lo].addr;
        PPCFunc f = g_ppc_funcs[lo].fn;
        for (const PPCHook* h = g_ppc_hooks; h->name; ++h)
            if (h->addr == entry) { f = h->orig; break; }
        c.resume = addr;
        f(c);
        if (!c.resume) return;               // taken
    }
    rt_die("cannot resume at %08X", addr);
}

PPCFunc ppc_hook(const char* name, PPCFunc fn) {
    for (const PPCHook* h = g_ppc_hooks; h->name; ++h)
        if (!std::strcmp(h->name, name)) { *h->slot = fn; return h->orig; }
    return nullptr;
}

namespace {
struct Layer { const char* name; void (*install)(); };
std::vector<Layer>& layers() { static std::vector<Layer> v; return v; }   // filled during static init
}

RtGameLayer::RtGameLayer(const char* name, void (*install)()) { layers().push_back({name, install}); }

void rt_game_install() {
    for (const Layer& l : layers()) {
        rt_log("wiiboot: game layer %s", l.name);
        l.install();
    }
}

uint32_t ppc_symbol(const char* name) {
    for (const PPCSymbol* s = g_ppc_symbols; s->name; ++s)
        if (!std::strcmp(s->name, name)) return s->addr;
    return 0;
}

// ---- above 0xC0000000 ---------------------------------------------------------------------
uint32_t (*g_efb_peek)(uint32_t addr) = nullptr;

uint32_t ppc_io_read(uint32_t a, int size) {
    if ((a & 0xFE000000u) == 0xCC000000u) return ppc_mmio_read(a, size);
    if ((a & 0xFF000000u) == 0xC8000000u) {            // the EFB, as the CPU reads it
        uint32_t v = g_efb_peek ? g_efb_peek(a & ~3u) : 0;
        return size == 4 ? v : size == 2 ? v >> (16 - 8 * (a & 2)) & 0xFFFF : v >> (24 - 8 * (a & 3)) & 0xFF;
    }
    uint8_t* p = host(a);
    switch (size) {
    case 1: return *p;
    case 2: { uint16_t v; std::memcpy(&v, p, 2); return PPC_BSWAP16(v); }
    default: { uint32_t v; std::memcpy(&v, p, 4); return PPC_BSWAP32(v); }
    }
}

void ppc_io_write(uint32_t a, uint32_t v, int size) {
    if ((a & 0xFE000000u) == 0xCC000000u) { ppc_mmio_write(a, v, size); return; }
    if ((a & 0xFF000000u) == 0xC8000000u) {            // the EFB written by the CPU (GXPoke*): not kept
        static bool told = false;
        if (!told) { told = true; rt_log("wiikit: the CPU writes the EFB (%08X): ignored", a); }
        return;
    }
    uint8_t* p = host(a);
    switch (size) {
    case 1: *p = (uint8_t)v; break;
    case 2: { uint16_t x = PPC_BSWAP16((uint16_t)v); std::memcpy(p, &x, 2); break; }
    default: { uint32_t x = PPC_BSWAP32(v); std::memcpy(p, &x, 4); break; }
    }
}

// The locked cache's DMA engine (LCLoadData, LCStoreData): writing DMA_L with
// its trigger bit moves (DMA_U length << 2 | DMA_L length) 32-byte lines,
// 0 meaning 128, between memory and the locked cache, in the direction of
// DMA_L's load bit. It completes at once: the trigger reads back clear and
// HID2's queue length stays 0, so LCQueueWait never waits. A store to the
// gather pipe's address feeds the GX FIFO, as NW4R's display-list path does.
uint32_t g_ppc_spr[1024];

uint32_t ppc_lc_dma(uint32_t dma_u, uint32_t dma_l) {
    if (!(dma_l & 2)) return dma_l;
    uint32_t lines = (dma_u & 0x1F) << 2 | (dma_l >> 2 & 3);
    if (!lines) lines = 128;
    uint32_t mem = dma_u & 0xFFFFFFE0u, lc = dma_l & 0xFFFFFFE0u, n = lines * 32;
    uint8_t* cache = host(lc);
    if (dma_l & 0x10) {                                          // memory -> locked cache
        std::memcpy(cache, host(virt(mem & 0x1FFFFFFFu)), n);
    } else if ((mem & 0x0FFFF000u) == 0x0C008000u) {             // locked cache -> the GX FIFO
        for (uint32_t i = 0; i < n; i += 4) {
            uint32_t w;
            std::memcpy(&w, cache + i, 4);
            ppc_mmio_write(0xCC008000u, PPC_BSWAP32(w), 4);
        }
    } else {                                                     // locked cache -> memory
        std::memcpy(host(virt(mem & 0x1FFFFFFFu)), cache, n);
    }
    return dma_l & ~2u;
}

void ppc_lswx(PPCContext& c, int rd, uint32_t ea, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        int r = (rd + i / 4) & 31;
        if (i % 4 == 0) c.r[r] = 0;
        c.r[r] |= (uint32_t)ld8(ea + i) << (24 - 8 * (i % 4));
    }
}
void ppc_stswx(PPCContext& c, int rs, uint32_t ea, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i)
        st8(ea + i, (uint8_t)(c.r[(rs + i / 4) & 31] >> (24 - 8 * (i % 4))));
}

std::string guest_cstr(uint32_t addr, size_t max) {
    std::string s;
    for (size_t i = 0; i < max; ++i) {
        char ch = (char)ld8(addr + (uint32_t)i);
        if (!ch) break;
        s += ch;
    }
    return s;
}

// ---- names -----------------------------------------------------------------------------
static std::map<uint32_t, std::pair<uint32_t, std::string>> g_names;   // addr -> (size, name)

void rt_load_symbols(const char* tsv) {
    std::ifstream f(tsv);
    std::string line;
    std::getline(f, line);                         // header
    while (std::getline(f, line)) {
        std::vector<std::string> col;
        std::stringstream ss(line);
        std::string x;
        while (std::getline(ss, x, '\t')) col.push_back(x);
        if (col.size() < 7 || col[3] != "2") continue;   // functions only
        uint32_t a = (uint32_t)std::stoul(col[0], nullptr, 16), sz = (uint32_t)std::stoul(col[1]);
        if (a && sz) g_names[a] = {sz, col[6].empty() ? col[5] : col[6]};
    }
}

std::string rt_name(uint32_t a) {
    char buf[32];
    auto it = g_names.upper_bound(a);
    if (it != g_names.begin()) {
        --it;
        if (a < it->first + it->second.first) {
            std::string n = it->second.second;
            if (n.size() > 90) n = n.substr(0, 87) + "...";
            if (a == it->first) return n;
            std::snprintf(buf, sizeof buf, "+0x%X", a - it->first);
            return n + buf;
        }
    }
    if (const RsoModule* m = rso_module_at(a)) {       // a module's code, recompiled
        std::string n = m->name;
        n = n.substr(n.find_last_of("\\/") + 1);
        std::snprintf(buf, sizeof buf, "+0x%X", a - m->vbase);
        return n + buf;
    }
    if (uint32_t v = rso_virtual(a)) return rt_name(v) + " (loaded)";
    std::snprintf(buf, sizeof buf, "%08X", a);
    return buf;
}

namespace {
const auto rt_t0 = std::chrono::steady_clock::now();
double rt_secs() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - rt_t0).count(); }
std::mutex fact_mx;
std::vector<std::string> facts;          // said once at the start of a run, needed at its end too
std::atomic<uint64_t> shown{0};
std::atomic<int> stalls{0};
std::atomic<double> longest_stall{0};

void rt_vlog(const char* fmt, va_list ap) {
    char line[1024];
    std::vsnprintf(line, sizeof line, fmt, ap);
    std::fprintf(stderr, "[%8.1fs] %s\n", rt_secs(), line);
    std::fflush(stderr);
}

void print_facts() {
    std::unique_lock<std::mutex> lk(fact_mx, std::try_to_lock);   // (also called from the crash report)
    if (!lk) return;
    for (const std::string& f : facts) std::fprintf(stderr, "  %s\n", f.c_str());
}

void watch() {   // once a second: a picture that stops, and a line a minute saying how it runs
    uint64_t last = 0, at_beat = 0;
    double last_new = rt_secs(), beat = rt_secs();
    bool stalled = false;
    int beats = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const uint64_t now = shown.load();
        const double t = rt_secs();
        if (now != last) {
            if (stalled) {
                const double d = t - last_new;
                if (d > longest_stall.load()) longest_stall = d;
                rt_log("watch: the picture moves again after %.0f s", d);
                stalled = false;
            }
            last = now; last_new = t;
        } else if (!stalled && now && t - last_new >= 5) {
            stalled = true;
            ++stalls;
            rt_log("watch: no new picture for %.0f s (frozen, loading very long, or the window is held by Windows)", t - last_new);
        }
        if (t - beat >= 60) {
            MEMORYSTATUSEX ms = {sizeof ms};
            GlobalMemoryStatusEx(&ms);
            rt_log("watch: %.1f new pictures a second, %llu MB RAM free", (double)(now - at_beat) / (t - beat), (unsigned long long)(ms.ullAvailPhys >> 20));
            beat = t; at_beat = now;
            if (++beats % 10 == 0) print_facts();   // a very long log loses its start: say who this is again
        }
    }
}
}  // namespace

void rt_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    rt_vlog(fmt, ap);
    va_end(ap);
}

void rt_fact(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    {
        std::lock_guard<std::mutex> lk(fact_mx);
        if (facts.size() < 40) facts.emplace_back(line);
    }
    rt_log("%s", line);
}

void rt_frame_shown(int presents) { shown.fetch_add((uint64_t)presents, std::memory_order_relaxed); }

void rt_watch_start() {
    static bool started = false;
    if (!started) { started = true; std::thread(watch).detach(); }
}

void rt_end(const char* why) {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    std::fflush(stdout);
    std::fprintf(stderr, "\n==== SUMMARY ====\nended: %s, after %.0f s\n", why, rt_secs());
    print_facts();
    std::fprintf(stderr, "  new pictures: %llu; times the picture stopped for 5 s or more: %d (longest that ended: %.0f s)\n==== END SUMMARY ====\n",
                 (unsigned long long)shown.load(), stalls.load(), longest_stall.load());
    std::fflush(stderr);
}

void rt_backtrace(const PPCContext& c, FILE* out, int max) {
    std::fprintf(out, "  lr  %08X  %s\n", c.lr, rt_name(c.lr).c_str());
    uint32_t sp = c.r[1];
    for (int i = 0; i < max && sp >= 0x80000000u && sp < 0x94000000u; ++i) {
        uint32_t next = ld32(sp);
        if (next <= sp || next >= 0x94000000u) break;
        uint32_t lr = ld32(next + 4);
        std::fprintf(out, "  %08X  %s\n", lr, rt_name(lr).c_str());
        sp = next;
    }
}

[[noreturn]] void rt_die(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "wiikit: ");
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
    if (t_ppc) rt_backtrace(*t_ppc, stderr);
    rt_end("a fatal error (the line starting 'wiikit:' above says which)");
    std::fflush(stderr);
    std::fflush(stdout);
    std::_Exit(1);
}
