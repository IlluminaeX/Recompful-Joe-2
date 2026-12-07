// Recompful Joe 2 — the port's own layer over the wiikit runtime.
//
// Linked into wiiboot by vj.cmake. Only what this game alone needs belongs
// here; anything every GameCube game needs goes into wiikit.
#include "mem.h"
#include "rt.h"
#include <cstdio>

namespace {

// The game was built with a GCC toolchain (SN ProDG), not CodeWarrior: its C
// library's console output is (buf, len) -> len, not MSL's __write_console
// (handle, buf, &count, ref) that wiikit's own hook expects. printf and
// OSReport (the SDK's version banners) end here.
void write_console(PPCContext& c) {
    uint32_t buf = c.r[3], len = c.r[4];
    if (len) std::fwrite(host(buf), 1, len, stdout);
    std::fflush(stdout);
    c.r[3] = len;
}

void install() {
    if (!ppc_hook("vj_write_console", write_console)) rt_die("vj_write_console is missing from the build");
}

RtGameLayer layer("Recompful Joe 2", install);

}  // namespace
