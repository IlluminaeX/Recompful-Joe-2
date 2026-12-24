// wiikit runtime — savestates (GameCube).
//
// A state is guest memory, ARAM, every guest thread's registers and the
// devices' registers. It is taken and put back at one place in the game's frame
// loop (the game layer's hook calls savestate_frame), where the main thread's
// host stack is always the same. Every other guest thread waits inside
// OSLoadContext: the state keeps its guest call chain, and loading makes a new
// host thread that goes on through that chain (ppc_resume). Recompiled functions
// keep nothing in host locals, so registers and memory are all there is.
#pragma once
#include "ppc.h"
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

// Reads or writes the same fields in the same order.
struct StateIO {
    std::vector<uint8_t>& b;
    const bool loading;
    size_t pos = 0;
    bool ok = true;

    void raw(void* p, size_t n) {
        if (!loading) {
            const uint8_t* s = static_cast<const uint8_t*>(p);
            b.insert(b.end(), s, s + n);
        } else if (ok && n <= b.size() - pos) {
            std::memcpy(p, b.data() + pos, n);
            pos += n;
        } else {
            ok = false;
        }
    }
    template <class T> void v(T& x) {
        static_assert(std::is_trivially_copyable_v<T>);
        raw(&x, sizeof x);
    }
    template <class C> void seq(C& c) {          // a vector or deque of plain values
        uint32_t n = (uint32_t)c.size();
        v(n);
        if (loading) {
            if (!ok || (uint64_t)n * sizeof(typename C::value_type) > b.size() - pos) { ok = false; return; }
            c.resize(n);
        }
        if constexpr (requires { c.data(); })
            raw(c.data(), n * sizeof(typename C::value_type));
        else
            for (auto& e : c) v(e);
    }
    // host time points are kept as their distance from now
    void time(std::chrono::steady_clock::time_point& t) {
        using namespace std::chrono;
        int64_t d = INT64_MIN;
        if (!loading && t != steady_clock::time_point{}) d = duration_cast<nanoseconds>(t - steady_clock::now()).count();
        v(d);
        if (loading)
            t = d == INT64_MIN ? steady_clock::time_point{}
                               : steady_clock::now() + duration_cast<steady_clock::duration>(nanoseconds(d));
    }
};

// ---- each module's part ----------------------------------------------------------------------
bool hw_quiet();                              // no transfer in flight (call with the hardware locked)
void hw_state(StateIO& s);                    // devices, ARAM, graphics and audio state (hardware locked)
bool gx_quiet();
void gx_state(StateIO& s);
void ax_state(StateIO& s);
bool os_state_save(StateIO& s, const PPCContext& running);   // false: not at this moment
// Reads the threads' part; when it fits the thread at the savestate point, keeps it for os_state_load_apply (after guest memory is restored).
bool os_state_load_check(StateIO& s, const PPCContext& running, std::string& why);
void os_state_load_apply(PPCContext& running);

// ---- the service -----------------------------------------------------------------------------
constexpr int kStateSlots = 4;
void savestate_init(const std::string& dir, const std::string& game_id);
bool savestate_available();                   // the game layer has its frame hook
void savestate_set_available();
void savestate_request(int slot, bool load);  // from any thread; done at the next frame
void savestate_frame(PPCContext& c);          // the game layer's per-frame hook
std::string savestate_slot_info(int slot);    // "empty", or when it was written
bool savestate_wants_skip();                  // a load is waiting for a movie to be skipped
bool savestate_busy();                        // a state is still being written
std::string savestate_message();
bool savestate_take_loaded();
