// wiikit runtime — the renderer: a window, and the GX record drawn with OpenGL 4.5.
//
// It runs on the host's main thread, which owns the window and the GL
// context; the game runs on its own threads and hands over its GX record
// (video.h) in chunks, at most --frames-ahead frames ahead. The renderer keeps a mirror
// of the BP and XF registers from the record and turns each draw into GL
// state and a program generated from the TEV configuration (gxshader.cpp).
//
// The EFB is a framebuffer of 640 x 528 (times --scale), stored top row
// first as on the console. EFB copies stay on the host GPU: to the XFB they
// become the frames VI shows, by address; to textures they are converted to
// what the target format would decode to, and the game's later binds of that
// address find them (gx.cpp). On each VI retrace the XFB that VI's top-field
// register names is presented on a 4:3 or 16:9 screen (SYSCONF), as large as
// the window allows.
#include "video.h"
#include "glyphs.h"
#include "achieve.h"
#include "overlay_text.h"
#include "gl.h"
#include "rt.h"
#include "savestate.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define WIIKIT_GL_DEFINE(T, n) T n = nullptr;
WIIKIT_GL_FUNCS(WIIKIT_GL_DEFINE)
#undef WIIKIT_GL_DEFINE

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);
void gx_shader_gen(const uint32_t* bp, const uint32_t* xf, uint8_t vflags, std::string& vs, std::string& fs);

namespace {

VideoOptions opt;
constexpr int EFB_W = 640, EFB_H = 528;
using Clock = std::chrono::steady_clock;

// ---- the queue from the game ------------------------------------------------------------------
struct Chunk { std::vector<uint8_t> data; int frames; bool readback = false; uint32_t copy = 0; };   // copy: video_copy_read's
std::mutex qmx;
std::condition_variable q_space;
std::deque<Chunk> q;
std::vector<std::vector<uint8_t>> spare;           // record buffers to reuse (under qmx)
int q_frames = 0;
SDL_Semaphore* wake = nullptr;
std::atomic<uint32_t> xfb_addr{0}, retraces{0}, vi_lines{480};
// an EFB read-back asked for by the CPU (video_efb_read), done in the queue's order
std::mutex rb_mx;
std::condition_variable rb_cv;
bool rb_ready = false;
std::vector<uint32_t>*rb_argb = nullptr, *rb_z = nullptr;
std::vector<uint8_t>* rb_rgba = nullptr;           // video_copy_read's
int rb_w = 0, rb_h = 0;
std::mutex pad_mx;
std::atomic<bool> ov_open{false};            // the F1 menu is up: the game gets no input
bool ov_quit = false;
int pad_bind[8] = {-1, -1, -1, -1, -1, -1, -1, -1};   // overlay.inc: the pad button each action was moved to (-1 default)
bool rumble_enabled = true;
PadState pad;
ClassicState classic[4];

// ---- GX state, as the record left it --------------------------------------------------------
uint32_t bp[0x100], xf[0x1058];
uint32_t xf_lo = 0, xf_hi = 0x1058;                // XF words not yet uploaded
int32_t tev_reg[4][4], tev_konst[4][4];

struct PSUniforms {                                // gxshader.cpp's uniform block PS (std140)
    int32_t reg[4][4], konst[4][4], alpha[4];
    float texdim[8][4];
    int32_t indscale[4][4], indmtx[6][4];
    int32_t fogi[4];
    float fogf[4], fogk[3][4];
};

// ---- GL objects -------------------------------------------------------------------------------
SDL_Window* win = nullptr;
int S = 1;                                         // EFB scale
GLuint efb_fbo, efb_col, efb_dep, copy_fbo, vao, empty_vao, vbo, quad_ibo, xf_ubo, ps_ubo, samplers[8];
GLuint copy_prog;
GLint copy_rect_loc, copy_mode_loc;
constexpr size_t VBO_CAP = 64u << 20;
size_t vbo_off = 0;
// The vertex buffer is a ring mapped once, persistently: draws copy their
// vertices straight into it. glBufferSubData into a buffer the GPU is still
// reading makes the driver order a copy between draws, and at thousands of
// draws a frame the GPU spends its time waiting on those. The ring is fenced
// in quarters: a quarter is written again only when the GPU is done with it.
uint8_t* vbo_ptr = nullptr;
GLsync vbo_fence[4] = {};
constexpr size_t VBO_QUARTER = VBO_CAP / 4;
PSUniforms ps_last;
bool ps_valid = false;
uint32_t sampler_mode[8][2];
bool sampler_set[8];

struct Tex { GLuint name = 0; int w = 0, h = 0, levels = 0; bool wide = true; };   // wide: made for the 16:9 picture (else a 4:3 one in the middle 3/4)
std::unordered_map<uint32_t, Tex> texs;            // decoded textures, by id
std::unordered_map<uint32_t, Tex> efb_copies;      // EFB copies to texture, by address
std::unordered_map<uint32_t, Tex> xfbs;            // EFB copies to the XFB, by address
uint64_t map_src[8];                               // per map: texture id, or 1 << 32 | EFB copy address
uint32_t last_xfb = 0;
int pic_w = 640;                                   // the width of the game's picture in the EFB (its XFB copies: 512 in Viewtiful Joe)
bool frame_wide = false;                           // a 3D view (or a copy of one) was drawn since the last XFB copy
extern FILE* vp_log;
bool vp_logging();
std::atomic<uint32_t> xfb_stride{1280};                 // bytes per XFB line (VI HSR)
std::unordered_map<uint32_t, uint64_t> xfb_copied_at;   // the present count at each XFB's last EFB copy
uint64_t xfb_serial = 0;
int cine_bits = 0;      // this picture so far: 1 = a full-width bar at the top, 2 = one at the bottom (film strip / letterbox)
float bar_lo[2] = {1e9f, 1e9f}, bar_hi[2] = {-1e9f, -1e9f};   // how far across the top / bottom bar reaches so far
bool xfb_cine = false;  // the last picture copied to the XFB had both bars: a cutscene                                 // counts the GPU's copies to an XFB (a new picture)
std::unordered_map<uint32_t, uint64_t> xfb_mem_sum;     // a sample of each XFB's guest memory at its last EFB copy
uint64_t xfb_mem_hash(uint32_t xa);
Tex cpu_xfb;                                            // an XFB the CPU wrote (a movie decoder), as RGBA
std::unordered_map<std::string, GLuint> programs;       // by the registers that shape the code (gx_shader_key)
// by the code itself: registers a game rewrites with bits the generator
// ignores give new keys for the same code, and a link costs milliseconds
// (Crystal Bearers: 1 160 keys for 396 programs in its title's first minute)
std::unordered_map<std::string, GLuint> programs_by_source;

struct Counters { uint64_t frames, presents, draws, programs, linked, cached; } cnt;
bool dump_ps = false;                              // WIIKIT_SHADERDUMP: log the next uniforms

int32_t s11(uint32_t v) { return (int32_t)((v & 0x7FF) << 21) >> 21; }
int32_t s10(uint32_t v) { return (int32_t)((v & 0x3FF) << 22) >> 22; }
float fx(uint32_t a) { float f; std::memcpy(&f, &xf[a], 4); return f; }

// ---- GL helpers ---------------------------------------------------------------------------------
bool gl_load() {
    bool ok = true;
#define WIIKIT_GL_LOAD(T, n)                                                   \
    n = reinterpret_cast<T>(SDL_GL_GetProcAddress(#n));                        \
    if (!n) { rt_log("video: no %s", #n); ok = false; }
    WIIKIT_GL_FUNCS(WIIKIT_GL_LOAD)
#undef WIIKIT_GL_LOAD
    return ok;
}

// A link in two halves: started, the driver may compile on its own threads
// (GL_KHR_parallel_shader_compile) while the renderer goes on; finished, it
// waits for the driver if it has to.
struct Linking { GLuint p = 0, v = 0, f = 0; };

Linking link_start(const std::string& vs, const std::string& fs) {
    Linking l;
    auto shader = [](GLenum type, const std::string& src) {
        GLuint sh = glCreateShader(type);
        const char* c = src.c_str();
        glShaderSource(sh, 1, &c, nullptr);
        glCompileShader(sh);
        return sh;
    };
    l.v = shader(GL_VERTEX_SHADER, vs);
    l.f = shader(GL_FRAGMENT_SHADER, fs);
    l.p = glCreateProgram();
    glAttachShader(l.p, l.v);
    glAttachShader(l.p, l.f);
    glProgramParameteri(l.p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);   // for the shader cache
    glLinkProgram(l.p);
    return l;
}

GLuint link_finish(Linking& l, const std::string& vs, const std::string& fs) {
    GLint ok = 0;
    for (auto [sh, src] : {std::pair<GLuint, const std::string*>{l.v, &vs}, {l.f, &fs}}) {
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(sh, sizeof log, nullptr, log);
            rt_log("video: shader does not compile:\n%s\n%s", log, src->c_str());
        }
    }
    glDeleteShader(l.v);
    glDeleteShader(l.f);
    glGetProgramiv(l.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(l.p, sizeof log, nullptr, log);
        rt_log("video: program does not link: %s", log);
        glDeleteProgram(l.p);
        return 0;
    }
    return l.p;
}

GLuint link(const std::string& vs, const std::string& fs) {
    Linking l = link_start(vs, fs);
    return link_finish(l, vs, fs);
}

// The shader cache: each program linked is kept on disk as the driver's
// binary (VideoOptions::shader_cache, EXTRACT_DIR/../shadercache), named by
// a hash of its source and of the driver. The next time the game asks for
// it, it loads in microseconds where a link takes milliseconds: a scene seen
// once no longer stutters the first time it is drawn again. A driver that
// changed gives other names; one that refuses a binary gets the program
// linked anew.
uint64_t source_hash(const std::string& source) {
    static const std::string driver = std::string((const char*)glGetString(GL_RENDERER)) + '\0' +
                                      (const char*)glGetString(GL_VERSION) + '\0';
    uint64_t h = 0xCBF29CE484222325ull;                                  // FNV-1a
    for (const std::string* s : {&driver, &source})
        for (unsigned char ch : *s) h = (h ^ ch) * 0x100000001B3ull;
    return h;
}

std::string cache_path(uint64_t hash) {
    char name[32];
    std::snprintf(name, sizeof name, "/%016llx.bin", (unsigned long long)hash);
    return opt.shader_cache + name;
}

GLuint load_program(uint64_t hash) {
    if (opt.shader_cache.empty()) return 0;
    FILE* f = std::fopen(cache_path(hash).c_str(), "rb");
    if (!f) return 0;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    if (data.size() <= 4) return 0;
    GLenum format;
    std::memcpy(&format, data.data(), 4);
    GLuint p = glCreateProgram();
    glProgramBinary(p, format, data.data() + 4, (GLsizei)(data.size() - 4));
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}

void save_program(GLuint p, uint64_t hash) {
    if (opt.shader_cache.empty()) return;
    static bool made = false;
    if (!made) { made = true; std::error_code ec; std::filesystem::create_directories(opt.shader_cache, ec); }
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0) return;
    std::vector<uint8_t> data(4 + (size_t)len);
    GLenum format = 0;
    glGetProgramBinary(p, len, nullptr, &format, data.data() + 4);
    std::memcpy(data.data(), &format, 4);
    if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
}

void ensure_tex(Tex& t, int w, int h, int levels) {
    if (t.name && t.w == w && t.h == h && t.levels == levels) return;
    if (t.name) glDeleteTextures(1, &t.name);
    glCreateTextures(GL_TEXTURE_2D, 1, &t.name);
    glTextureStorage2D(t.name, levels, GL_RGBA8, w, h);
    t.w = w; t.h = h; t.levels = levels;
}

void APIENTRY gl_debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    static const bool all = std::getenv("WIIKIT_GLDEBUG") != nullptr;
    static std::atomic<int> said{0};
    if (!all && (type != GL_DEBUG_TYPE_ERROR || said.fetch_add(1) >= 20)) return;
    rt_log("gl: %s%s", type == GL_DEBUG_TYPE_ERROR ? "error: " : "", msg);
}

// the window and the screen it is on: at the start, and when either changes
void log_window() {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
    char line[160];
    std::snprintf(line, sizeof line, "video: window %d x %d, %s; screen %d x %d at %.0f Hz (scale %.0f%%)", ww, wh,
                  SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN ? "fullscreen" : "windowed", dm ? dm->w : 0, dm ? dm->h : 0,
                  dm ? dm->refresh_rate : 0.f, SDL_GetWindowDisplayScale(win) * 100);
    static std::string last;
    static int said = 0;
    if (line != last && said++ < 8) rt_fact("%s", (last = line).c_str());
}

// ---- the EFB copy pass --------------------------------------------------------------------------
const char* FULLSCREEN_VS = R"(#version 450 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// what a copy to each texture copy format (Dolphin's EFBCopyFormat numbering)
// reads back as when the game samples it
const char* COPY_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D efb_color;
layout(binding = 1) uniform sampler2D efb_depth;
uniform ivec4 u_rect;   // source x, y (EFB pixels at scale), half size, -
uniform ivec4 u_mode;   // format, from depth, intensity, EFB has alpha
out vec4 o;
vec4 src(ivec2 p) {
    if (u_mode.y != 0) {
        uint z = uint(clamp(texelFetch(efb_depth, p, 0).r, 0.0, 1.0) * 16777215.0);
        return vec4(float(z >> 16), float((z >> 8) & 255u), float(z & 255u), 255.0) / 255.0;
    }
    vec4 c = texelFetch(efb_color, p, 0);
    if (u_mode.w == 0) c.a = 1.0;
    return c;
}
float q(float v, float n) { return floor(v * n + 0.5) / n; }
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c;
    if (u_rect.z != 0) {
        ivec2 s = u_rect.xy + p * 2;
        c = (src(s) + src(s + ivec2(1, 0)) + src(s + ivec2(0, 1)) + src(s + ivec2(1, 1))) * 0.25;
    } else {
        c = src(u_rect.xy + p);
    }
    float i = (u_mode.z != 0 && u_mode.y == 0) ? clamp(0.257 * c.r + 0.504 * c.g + 0.098 * c.b + 16.0 / 255.0, 0.0, 1.0) : c.r;
    switch (u_mode.x) {
    case 0: o = vec4(q(i, 15.0)); break;                                  // R4 / Z4
    case 1: case 8: o = vec4(i); break;                                   // R8 / Z8
    case 2: o = vec4(vec3(q(i, 15.0)), q(c.a, 15.0)); break;              // RA4
    case 3: o = u_mode.y != 0 ? vec4(c.ggg, c.r) : vec4(vec3(i), c.a); break;   // RA8 / Z16
    case 4: o = vec4(q(c.r, 31.0), q(c.g, 63.0), q(c.b, 31.0), 1.0); break;
    case 5: o = c.a >= 0.875 ? vec4(q(c.r, 31.0), q(c.g, 31.0), q(c.b, 31.0), 1.0)
                             : vec4(q(c.r, 15.0), q(c.g, 15.0), q(c.b, 15.0), q(c.a, 7.0)); break;
    case 7: o = vec4(c.a); break;                                         // A8
    case 9: o = vec4(c.g); break;                                         // G8 / Z8M
    case 10: o = vec4(c.b); break;                                        // B8 / Z8L
    // RG8 and GB8 are two channels in an IA8-shaped texture: the second
    // channel first in memory, so it is the alpha (read as IA8: RG8 is
    // I = R, A = G; GB8 is I = G, A = B). A colour-grading pass reads G as
    // the intensity and B as the alpha of a GB8 copy, as Dolphin encodes it.
    case 11: o = vec4(c.rrr, c.g); break;                                 // RG8
    case 12: o = u_mode.y != 0 ? vec4(c.bbb, c.g) : vec4(c.ggg, c.b); break;   // Z16L / GB8
    default: o = c; break;                                                // RGBA8 / Z24X8
    }
}
)";

// ---- register side effects ----------------------------------------------------------------------
void efb_clear(int x, int y, int w, int h) {
    bool has_alpha = (bp[0x43] & 7) == 1;
    bool cu = bp[0x41] >> 3 & 1, au = bp[0x41] >> 4 & 1, zu = bp[0x40] >> 4 & 1;
    if (!cu && !au && !zu) return;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x * S, y * S, w * S, h * S);
    glColorMask(cu, cu, cu, au || !has_alpha);
    glDepthMask(zu);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    glClearColor(r, g, b, has_alpha ? a : 1.0f);
    glClearDepth((bp[0x51] & 0xFFFFFF) / 16777215.0);
    glClear((cu || au ? GL_COLOR_BUFFER_BIT : 0) | (zu ? GL_DEPTH_BUFFER_BIT : 0));
}

// WIIKIT_EFBDUMP=N: the EFB as PNGs during frame N (counted in XFB copies):
// before each EFB copy, and every WIIKIT_EFBDUMP_EVERY draws (debugging)
long efb_dump_frame = std::getenv("WIIKIT_EFBDUMP") ? std::atol(std::getenv("WIIKIT_EFBDUMP")) : -1;
long efb_dump_every = std::getenv("WIIKIT_EFBDUMP_EVERY") ? std::atol(std::getenv("WIIKIT_EFBDUMP_EVERY")) : 0;
bool efb_dumping() { return (long)cnt.frames == efb_dump_frame; }
void efb_dump(const char* tag) {
    static int k = 0;
    std::vector<uint8_t> px((size_t)EFB_W * S * EFB_H * S * 4);   // top row first, as the EFB is kept
    glGetTextureImage(efb_col, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
    char name[160];
    std::snprintf(name, sizeof name, "efb_%ld_%04d_%s.png", efb_dump_frame, k++, tag);
    write_png(name, EFB_W * S, EFB_H * S, px.data());
}

uint64_t xfb_mem_hash(uint32_t xa) {   // every 16th word of the XFB in guest memory
    if (xa < 0x1000 || xa >= 0x01800000) return 0;
    size_t nbytes = (size_t)(xfb_stride.load() / 2) * std::clamp<uint32_t>(vi_lines.load(), 240, 576) * 2;
    nbytes = std::min<size_t>(nbytes, 0x01800000 - xa);
    const uint64_t* q = (const uint64_t*)(g_mem + virt(xa));
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < nbytes / 8; i += 16) h = (h ^ q[i]) * 1099511628211ull;
    return h;
}

void efb_copy(uint32_t v) {
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    glDisable(GL_SCISSOR_TEST);
    if (vp_logging()) std::fprintf(vp_log, "f%llu COPY %s %d,%d %dx%d dest %06X fmt %u half %d clear %d\n", (unsigned long long)cnt.frames, (v >> 14 & 1) ? "XFB" : "tex", x, y, w, h, dest, v >> 3 & 15, (int)(v >> 9 & 1), (int)(v >> 11 & 1));
    if (efb_dumping()) {
        char tag[64];
        std::snprintf(tag, sizeof tag, "copy_%06X_%d_%d_%dx%d", v, x, y, w, h);
        efb_dump(tag);
    }
    if (v >> 14 & 1) {                                           // to the XFB
        Tex& t = xfbs[dest];
        t.wide = true;   // (the 4:3-crop idea was dropped: 2D is squeezed by viewport + scissor in draw())
        if (x == 0 && w >= 256) pic_w = w;
        frame_wide = false;
        ensure_tex(t, w * S, h * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBlitNamedFramebuffer(efb_fbo, copy_fbo, x * S, y * S, (x + w) * S, (y + h) * S, 0, 0, w * S, h * S,
                               GL_COLOR_BUFFER_BIT, GL_NEAREST);
        last_xfb = dest;
        xfb_copied_at[dest] = cnt.presents;
        ++xfb_serial;
        xfb_cine = cine_bits == 3;
        cine_bits = 0;
        for (int b = 0; b < 2; ++b) bar_lo[b] = 1e9f, bar_hi[b] = -1e9f;
        xfb_mem_sum[dest] = xfb_mem_hash(dest);   // EFB copies don't write guest memory: a change later is the CPU's
        ++cnt.frames;
    } else {                                                     // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        Tex& t = efb_copies[dest];
        ensure_tex(t, tw * S, th * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, copy_fbo);
        glViewport(0, 0, tw * S, th * S);
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(1, 1, 1, 1);
        glUseProgram(copy_prog);
        glProgramUniform4i(copy_prog, copy_rect_loc, x * S, y * S, half, 0);
        glProgramUniform4i(copy_prog, copy_mode_loc, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
                           (bp[0x43] & 7) == 1);
        glBindTextureUnit(0, efb_col);
        glBindTextureUnit(1, efb_dep);
        glBindSampler(0, 0);
        glBindSampler(1, 0);
        glBindVertexArray(empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(vao);
    }
    if (v >> 11 & 1) efb_clear(x, y, w, h);
}

void bp_set(uint32_t v) {
    uint32_t reg = v >> 24, val = v & 0xFFFFFF;
    bp[reg] = val;
    if (reg >= 0xE0 && reg < 0xE8) {                             // TEV colour and konst registers
        int32_t* r = (val >> 23 & 1) ? tev_konst[(reg - 0xE0) / 2] : tev_reg[(reg - 0xE0) / 2];
        if (!(reg & 1)) { r[0] = s11(val); r[3] = s11(val >> 12); }   // RA
        else { r[2] = s11(val); r[1] = s11(val >> 12); }              // BG
    }
    if (reg == 0x52) efb_copy(val);
}

// ---- the shader list ----------------------------------------------------------------------------
// A link costs 25-200 ms on a desktop driver (The Last Story: 183 in a
// quarter of an hour of play, each one a stall where something came into
// view). The cache keeps them for the next time, but only on that machine and
// that driver, and a change to the generator (fog) makes them new again. The
// list keeps what is the game's own: for each program, the registers that
// shape it (gx_shader_regs), one line of "b00=... x1009=... v=..." in hex.
// At the start, the list's programs that the cache lacks are generated again
// with today's generator and linked in the background, the driver compiling
// on its own threads (GL_KHR_parallel_shader_compile), a few at a time;
// a draw that needs one before it is ready waits only for what is left.
struct Warm { std::string vs, fs; uint64_t hash; Linking l; bool started = false; };
std::unordered_map<std::string, Warm> warming;     // by source: listed, not linked yet
std::deque<std::string> warm_order;                // sources to start, in the list's order
std::unordered_set<uint64_t> listed;               // sources (source_hash) already in a list
int warm_running = 0, warm_total = 0, warm_done = 0;
Clock::time_point warm_t0;

std::string list_line(const GxShaderReg* r, int n) {
    std::string line;
    char buf[24];
    for (int i = 0; i < n; ++i) {
        if (r[i].space == 'v') std::snprintf(buf, sizeof buf, "%sv=%X", i ? " " : "", r[i].value);
        else std::snprintf(buf, sizeof buf, "%s%c%02X=%X", i ? " " : "", r[i].space, r[i].addr, r[i].value);
        line += buf;
    }
    return line;
}

// the code a list line gives, on registers that are zero but for its own
bool list_source(const std::string& line, std::string& vs, std::string& fs) {
    static uint32_t lbp[0x100], lxf[0x1058];
    std::memset(lbp, 0, sizeof lbp);
    std::memset(lxf, 0, sizeof lxf);
    uint8_t vflags = 0;
    const char* p = line.c_str();
    int n = 0;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        char space = *p++;
        unsigned addr = 0, value = 0;
        int used = 0;
        if (space == 'v' ? std::sscanf(p, "=%x%n", &value, &used) != 1
                         : std::sscanf(p, "%x=%x%n", &addr, &value, &used) != 2) return false;
        p += used;
        if (space == 'b' && addr < 0x100) lbp[addr] = value;
        else if (space == 'x' && addr >= 0x1000 && addr < 0x1058) lxf[addr] = value;
        else if (space == 'v') vflags = (uint8_t)value;
        else return false;
        ++n;
    }
    if (!n) return false;
    gx_shader_gen(lbp, lxf, vflags, vs, fs);
    return true;
}

// a program the game uses for the first time in this run, into the list
void list_add(uint8_t vflags, const std::string& source, uint64_t hash) {
    if (opt.shader_list.empty() || !listed.insert(hash).second) return;
    GxShaderReg r[GX_SHADER_REGS_MAX];
    std::string line = list_line(r, gx_shader_regs(bp, xf, vflags, r)), vs, fs;
    // the line must give this code back, or it is no use
    if (!list_source(line, vs, fs) || vs + '\0' + fs != source) {
        static bool told = false;
        if (!told) { told = true; rt_log("video: shader list: a program its registers do not give back (not listed)"); }
        return;
    }
    if (FILE* f = std::fopen(opt.shader_list.c_str(), "ab")) {
        std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
    }
}

void warm_read(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    std::string text;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    size_t lines = 0, bad = 0, queued = 0;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        ++lines;
        Warm w;
        if (!list_source(line, w.vs, w.fs)) { ++bad; continue; }
        std::string source = w.vs + '\0' + w.fs;
        w.hash = source_hash(source);
        if (!listed.insert(w.hash).second) continue;              // in a list already
        if (std::filesystem::exists(cache_path(w.hash))) continue;  // the cache has it
        warm_order.push_back(source);
        warming.emplace(std::move(source), std::move(w));
        ++queued;
    }
    rt_log("video: shader list %s: %zu programs, %zu to link%s", rt_file(path.c_str()), lines, queued,
           bad ? (", " + std::to_string(bad) + " lines not understood").c_str() : "");
}

void warm_start() {
    if (opt.shader_cache.empty()) return;
    for (const std::string& path : opt.shader_lists) warm_read(path);
    if (!opt.shader_list.empty()) warm_read(opt.shader_list);
    warm_total = (int)warming.size();
    if (!warm_total) return;
    bool parallel = SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") ||
                    SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile");
    if (parallel) {
        using MaxThreads = void(APIENTRY*)(GLuint);
        auto max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR"));
        if (!max_threads) max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB"));
        if (max_threads) max_threads(0xFFFFFFFF);            // as many as the driver likes
    } else {
        rt_log("video: shader list: the driver cannot link in the background; the programs link when first drawn");
        warming.clear();
        warm_order.clear();
        warm_total = 0;
        return;
    }
    warm_t0 = Clock::now();
}

// once per turn of the renderer's loop: start a few, finish the ready ones
void warm_poll() {
    if (!warm_total) return;
    constexpr int RUNNING = 16, STARTS = 4;
    for (int k = 0; k < STARTS && warm_running < RUNNING && !warm_order.empty();) {
        std::string source = std::move(warm_order.front());
        warm_order.pop_front();
        auto w = warming.find(source);
        if (w == warming.end()) continue;                       // a draw took it
        w->second.l = link_start(w->second.vs, w->second.fs);
        w->second.started = true;
        ++warm_running;
        ++k;
    }
    for (auto w = warming.begin(); w != warming.end();) {
        if (!w->second.started) { ++w; continue; }
        GLint done = 0;
        glGetProgramiv(w->second.l.p, GL_COMPLETION_STATUS_KHR, &done);
        if (!done) { ++w; continue; }
        GLuint p = link_finish(w->second.l, w->second.vs, w->second.fs);
        if (p) save_program(p, w->second.hash);
        programs_by_source.emplace(w->first, p);                // where the first draw with it looks
        --warm_running;
        ++warm_done;
        w = warming.erase(w);
    }
    if (warming.empty()) {
        rt_log("video: shader list: %d of %d programs linked in the background in %.1f s", warm_done, warm_total,
               std::chrono::duration<double>(Clock::now() - warm_t0).count());
        warm_total = 0;
    }
}

// ---- draws --------------------------------------------------------------------------------------
GLuint program_for(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    auto it = programs.find(key);
    if (it != programs.end()) return it->second;
    std::string vs, fs;
    gx_shader_gen(bp, xf, vflags, vs, fs);
    std::string source = vs + '\0' + fs;
    if (auto same = programs_by_source.find(source); same != programs_by_source.end()) {
        programs.emplace(std::move(key), same->second);
        return same->second;
    }
    uint64_t hash = source_hash(source);
    // WIIKIT_PERF=1: links that hold up the frame (a scene's first sight)
    static const bool tell = std::getenv("WIIKIT_PERF") != nullptr;
    auto t0 = Clock::now();
    GLuint p = 0;
    const char* how = "linked";
    if (auto w = warming.find(source); w != warming.end()) {
        // in the shader list, not linked yet: the draw waits for the rest
        if (w->second.started) { p = link_finish(w->second.l, vs, fs); how = "waited for (listed)"; --warm_running; }
        else p = link(vs, fs);
        warming.erase(w);
        if (p) { ++cnt.linked; save_program(p, hash); }
    } else if ((p = load_program(hash))) {
        ++cnt.cached;
    } else if ((p = link(vs, fs))) {
        ++cnt.linked;
        save_program(p, hash);
    }
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (tell && ms >= 20) rt_log("video: program %llu %s in %.1f ms", (unsigned long long)cnt.programs, how, ms);
    list_add(vflags, source, hash);
    programs_by_source.emplace(std::move(source), p);
    if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the sources
        std::string path = std::string(dir) + "/prog_" + std::to_string(cnt.programs) + ".glsl";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fprintf(f, "%s\n// ---- fragment\n%s", vs.c_str(), fs.c_str());
            std::fclose(f);
        }
        dump_ps = true;
    }
    programs.emplace(std::move(key), p);
    ++cnt.programs;
    return p;
}

uint32_t used_maps() {
    uint32_t gen = bp[0x00], used = 0;
    int ntev = (int)(gen >> 10 & 15) + 1, nind = (int)(gen >> 16 & 7);
    for (int s = 0; s < ntev; ++s) {
        uint32_t t = bp[0x28 + s / 2] >> (12 * (s & 1));
        if (t & 0x40) used |= 1u << (t & 7);
    }
    for (int i = 0; i < nind && i < 4; ++i) used |= 1u << (bp[0x27] >> (6 * i) & 7);
    return used;
}

void set_ps_uniforms() {
    PSUniforms u{};
    std::memcpy(u.reg, tev_reg, sizeof u.reg);
    std::memcpy(u.konst, tev_konst, sizeof u.konst);
    u.alpha[0] = (int32_t)(bp[0xF3] & 255);
    u.alpha[1] = (int32_t)(bp[0xF3] >> 8 & 255);
    u.alpha[2] = (int32_t)(bp[0x42] & 255);
    for (int m = 0; m < 8; ++m) {
        uint32_t img0 = bp[0x88 + (m & 3) + (m >= 4 ? 0x20 : 0)];
        u.texdim[m][0] = 1.0f / (float)(((img0 & 0x3FF) + 1) * 128);
        u.texdim[m][1] = 1.0f / (float)(((img0 >> 10 & 0x3FF) + 1) * 128);
        u.texdim[m][2] = (float)(((bp[0x30 + 2 * m] & 0xFFFF) + 1) * 128);
        u.texdim[m][3] = (float)(((bp[0x31 + 2 * m] & 0xFFFF) + 1) * 128);
    }
    for (int i = 0; i < 4; ++i) {
        uint32_t r = bp[0x25 + i / 2] >> (8 * (i & 1));
        u.indscale[i][0] = (int32_t)(r & 15);
        u.indscale[i][1] = (int32_t)(r >> 4 & 15);
    }
    for (int m = 0; m < 3; ++m) {
        uint32_t c0 = bp[0x06 + 3 * m], c1 = bp[0x07 + 3 * m], c2 = bp[0x08 + 3 * m];
        int32_t scale = (int32_t)((c0 >> 22 & 3) | (c1 >> 22 & 3) << 2 | (c2 >> 22 & 3) << 4);
        int32_t r0[4] = {s11(c0), s11(c1), s11(c2), 17 - scale};
        int32_t r1[4] = {s11(c0 >> 11), s11(c1 >> 11), s11(c2 >> 11), 17 - scale};
        std::memcpy(u.indmtx[2 * m], r0, sizeof r0);
        std::memcpy(u.indmtx[2 * m + 1], r1, sizeof r1);
    }
    if (bp[0xF1] >> 21 & 7) {                                  // fog (gxshader.cpp)
        // A and C: a sign, an 8-bit exponent and an 11-bit mantissa, a float's
        // top 20 bits
        uint32_t a = (bp[0xEE] & 0xFFFFF) << 12, c = (bp[0xF1] & 0xFFFFF) << 12;
        std::memcpy(&u.fogf[0], &a, 4);
        std::memcpy(&u.fogf[1], &c, 4);
        // the range's centre is in the viewport's coordinates, the scissor offset in
        u.fogf[2] = (float)((int)(bp[0xE8] & 0x3FF) - s10(bp[0x59]) * 2);
        u.fogf[3] = std::fabs(fx(0x101A));
        u.fogi[0] = (int32_t)(bp[0xEF] & 0xFFFFFF);
        u.fogi[1] = (int32_t)(bp[0xF0] & 31);
        u.fogi[2] = (int32_t)(bp[0xF2] & 0xFFFFFF);
        u.fogi[3] = S;
        for (int i = 0; i < 12; ++i) {
            int j = i < 10 ? i : 9;
            u.fogk[i / 4][i % 4] = (float)(bp[0xE9 + j / 2] >> (12 * (j & 1)) & 0xFFF) / 256.0f;
        }
    }
    if (dump_ps) {
        dump_ps = false;
        std::string t = "video: program " + std::to_string(cnt.programs - 1) + " uniforms:";
        for (int i = 0; i < 4; ++i) t += " reg" + std::to_string(i) + "(" + std::to_string(u.reg[i][0]) + "," + std::to_string(u.reg[i][1]) + "," + std::to_string(u.reg[i][2]) + "," + std::to_string(u.reg[i][3]) + ")";
        for (int i = 0; i < 4; ++i) t += " k" + std::to_string(i) + "(" + std::to_string(u.konst[i][0]) + "," + std::to_string(u.konst[i][1]) + "," + std::to_string(u.konst[i][2]) + "," + std::to_string(u.konst[i][3]) + ")";
        for (int i = 0; i < 8; ++i) t += " td" + std::to_string(i) + "(" + std::to_string(1 / u.texdim[i][0] / 128) + "," + std::to_string(1 / u.texdim[i][1] / 128) + "," + std::to_string(u.texdim[i][2] / 128) + "," + std::to_string(u.texdim[i][3] / 128) + ")";
        for (int i = 0; i < 4; ++i) t += " is" + std::to_string(i) + "(" + std::to_string(u.indscale[i][0]) + "," + std::to_string(u.indscale[i][1]) + ")";
        for (int i = 0; i < 6; ++i) t += " im" + std::to_string(i) + "(" + std::to_string(u.indmtx[i][0]) + "," + std::to_string(u.indmtx[i][1]) + "," + std::to_string(u.indmtx[i][2]) + "," + std::to_string(u.indmtx[i][3]) + ")";
        rt_log("%s", t.c_str());
    }
    if (ps_valid && !std::memcmp(&u, &ps_last, sizeof u)) return;
    glNamedBufferSubData(ps_ubo, 0, sizeof u, &u);
    ps_last = u;
    ps_valid = true;
}

void bind_textures() {
    static const GLint wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    static const GLint minf[8] = {GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST,
                                  GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR};
    uint32_t used = used_maps();
    for (int m = 0; m < 8; ++m) {
        if (!(used >> m & 1)) continue;
        GLuint name = 0;
        if (map_src[m] >> 32) {
            auto it = efb_copies.find((uint32_t)map_src[m]);
            if (it != efb_copies.end()) name = it->second.name;
        } else {
            auto it = texs.find((uint32_t)map_src[m]);
            if (it != texs.end()) { name = it->second.name; }
        }
        glBindTextureUnit(m, name);
        int off = (m & 3) + (m >= 4 ? 0x20 : 0);
        uint32_t m0 = bp[0x80 + off], m1 = bp[0x84 + off];
        if (!sampler_set[m] || sampler_mode[m][0] != m0 || sampler_mode[m][1] != m1) {
            GLuint s = samplers[m];
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap[m0 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap[m0 >> 2 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, (m0 >> 4 & 1) ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, minf[m0 >> 5 & 7]);
            glSamplerParameterf(s, GL_TEXTURE_LOD_BIAS, (float)(int8_t)(m0 >> 9 & 0xFF) / 32.0f);
            glSamplerParameterf(s, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, (float)opt.aniso);
            glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, (float)(m1 & 0xFF) / 16.0f);
            glSamplerParameterf(s, GL_TEXTURE_MAX_LOD, (float)(m1 >> 8 & 0xFF) / 16.0f);
            sampler_mode[m][0] = m0;
            sampler_mode[m][1] = m1;
            sampler_set[m] = true;
        }
        glBindSampler(m, samplers[m]);
    }
}

// Widescreen. The game draws a 4:3 picture; shown over a 16:9 window it would be stretched. A draw's clip x is
// scaled instead, so that the picture, stretched to 16:9, is right and the 3D view shows more at the sides:
// - 3D (perspective) draws into the whole EFB: x * 3/4 (a wider view, nothing stretched);
// - 2D (orthographic) draws, the HUD, menus, pictures: x * 3/4 as well, so they keep their shape and sit in the
//   middle 4:3 of the screen;
// - what the game draws over the whole screen (fades, flashes: an untextured quad covering all of x) and what
//   re-draws the EFB copied to a texture (effects) keep x as it is, so that they cover the whole 16:9 picture;
// - draws to a smaller part of the EFB (a render to a texture) are not touched.
FILE* vp_log = nullptr;
bool vp_logging() {
    static long a = -1, b = -1, st = 1;
    if (a < 0) {
        const char* e = std::getenv("WIIKIT_VPLOG");
        a = 0; b = -1;
        if (e) { a = std::strtol(e, nullptr, 10); const char* d = std::strchr(e, '-'); b = d ? std::strtol(d + 1, nullptr, 10) : a; const char* k = std::strchr(e, ':'); if (k) st = std::max(1L, std::strtol(k + 1, nullptr, 10)); }
        if (b >= a && e) vp_log = std::fopen("vplog.txt", "w");
    }
    return vp_log && (long)cnt.frames >= a && (long)cnt.frames <= b && (long)cnt.frames % st == 0;
}

float widescreen_scale(float wd, float ht) {
    if (!opt.widescreen || !opt.wide_fix) return 1.0f;
    if (wd < 200.0f || ht < 150.0f) return 1.0f;                // a small render to a texture (half-screen ones are shown whole)
    const float k = 0.75f;
    if (xf[0x1026] == 0) return k;                              // perspective (draw() widens the full-picture view)
    // 2D (HUD, text, backgrounds, the film strip, fades) is drawn as the game made it and the 512 px picture is shown over
    // all of 16:9, so it fills the screen and sits at the real edges. The same rule for every 2D draw: nothing is
    // classified per draw, so nothing can flip from one frame to the next
    return 1.0f;
}

// A VC_DRAW's pieces (each n, then n vertices), drawn with one call.
void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces) {
    uint32_t n = 0;
    const uint8_t* vtx = pieces + 4;                           // the first vertex
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces + (size_t)n * sizeof(GVtx) + 4 * i, 4);
        n += k;
    }
    uint32_t cull = bp[0x00] >> 14 & 3;
    bool tri = prim < 0xA8;
    if (tri && cull == 3) return;
    GLuint prog = program_for(vflags);
    if (!prog) return;
    ++cnt.draws;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glUseProgram(prog);

    int offx = s10(bp[0x59]) * 2, offy = s10(bp[0x59] >> 10) * 2;
    float wd = std::fabs(fx(0x101A)), ht = std::fabs(fx(0x101B));
    // widescreen: the picture (512 px) is shown over all of 16:9, so what the game draws in 2D is stretched with it and
    // fills the screen; a 3D draw shrinks clip.x to 3/4 (in the shader) so the world keeps its shape and shows more
    const float wx = widescreen_scale(wd, ht), ui = 1.0f;
    if (xf[0x1026] != 0 && wd >= 200.0f && ht >= 150.0f && n >= 3) {      // a cutscene's film strip or letterbox bars: 2D, full width, at the top and bottom
        float xl = 1e9f, xh = -1e9f, yl = 1e9f, yh = -1e9f;
        for (uint32_t i = 0; i < n; ++i) {
            const GVtx& v = *reinterpret_cast<const GVtx*>(vtx + (size_t)i * sizeof(GVtx));
            uint32_t pm = v.mtx[0] * 4u;
            float ex = fx(pm) * v.pos[0] + fx(pm + 1) * v.pos[1] + fx(pm + 2) * v.pos[2] + fx(pm + 3);
            float ey = fx(pm + 4) * v.pos[0] + fx(pm + 5) * v.pos[1] + fx(pm + 6) * v.pos[2] + fx(pm + 7);
            float cxn = fx(0x1020) * ex + fx(0x1021), cyn = fx(0x1022) * ey + fx(0x1023);
            xl = std::min(xl, cxn); xh = std::max(xh, cxn); yl = std::min(yl, cyn); yh = std::max(yh, cyn);
        }
        const float ys = yh - yl;
        // one full-width bar, or the film strip: tiles exactly half the screen wide and 40 of 448 lines high, which
        // are added up (nothing looser: backgrounds are tiled too)
        const float xs = xh - xl;
        const bool whole = xs > 1.9f && ys > 0.08f && ys < 0.45f;
        const bool tile = n == 4 && xs > 0.98f && xs < 1.02f && ys > 0.16f && ys < 0.20f;
        if (whole || tile) {
            for (int b = 0; b < 2; ++b) {
                if (b == 0 ? (yh <= 0.95f || yh > 1.02f) : (yl >= -0.95f || yl < -1.02f)) continue;
                bar_lo[b] = std::min(bar_lo[b], xl);
                bar_hi[b] = std::max(bar_hi[b], xh);
                if (bar_lo[b] <= -0.95f && bar_hi[b] >= 0.95f) cine_bits |= 1 << b;
            }
        }
    }
    const float vcx = fx(0x101D) - (float)offx;
    const float pc = (float)pic_w * 0.5f;
    if (vp_logging()) {                                         // debugging: WIIKIT_VPLOG=a-b logs each draw of frames a..b
        float lo = 1e9f, hi = -1e9f, ylo = 1e9f, yhi = -1e9f;
        for (uint32_t i = 0; i < n; ++i) {
            const GVtx& v = *reinterpret_cast<const GVtx*>(vtx + (size_t)i * sizeof(GVtx));
            uint32_t pm = v.mtx[0] * 4u;
            float ex = fx(pm) * v.pos[0] + fx(pm + 1) * v.pos[1] + fx(pm + 2) * v.pos[2] + fx(pm + 3);
            float ez = fx(pm + 8) * v.pos[0] + fx(pm + 9) * v.pos[1] + fx(pm + 10) * v.pos[2] + fx(pm + 11);
            float c = xf[0x1026] == 0 ? (fx(0x1020) * ex + fx(0x1021) * ez) / (ez != 0 ? -ez : 1) : fx(0x1020) * ex + fx(0x1021);
            lo = std::min(lo, c); hi = std::max(hi, c);
            float ey = fx(pm + 4) * v.pos[0] + fx(pm + 5) * v.pos[1] + fx(pm + 6) * v.pos[2] + fx(pm + 7);
            float cy = xf[0x1026] == 0 ? 0 : fx(0x1022) * ey + fx(0x1023);
            ylo = std::min(ylo, cy); yhi = std::max(yhi, cy);
        }
        uint32_t used = used_maps(); int efbm = 0;
        for (int m = 0; m < 8; ++m) if ((used >> m & 1) && (map_src[m] >> 32)) efbm |= 1 << m;
        std::fprintf(vp_log, "f%llu d prim %02X n %u proj %u vp %g,%g %gx%g sc %d..%d,%d..%d maps %X efb %X ndc %.2f..%.2f y %.2f..%.2f wx %g ui %g z %X cm %X P %g %g %g %g\n",
                     (unsigned long long)cnt.frames, prim, n, xf[0x1026], vcx, fx(0x101E) - offy, wd, ht,
                     (int)(bp[0x20] >> 12 & 0x7FF) - offx, (int)(bp[0x21] >> 12 & 0x7FF) - offx, (int)(bp[0x20] & 0x7FF) - offy,
                     (int)(bp[0x21] & 0x7FF) - offy, used, efbm, lo, hi, ylo, yhi, wx, ui, bp[0x40], bp[0x41] & 0xFFF, fx(0x1020), fx(0x1021), fx(0x1022), fx(0x1023));
    }
    auto sqx = [&](float x) { return (x * ui + pc * (1 - ui)) * (float)S; };
    glViewportIndexedf(0, sqx(vcx - wd), (fx(0x101E) - ht - (float)offy) * (float)S, 2 * wd * ui * (float)S, 2 * ht * (float)S);
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) return;
    glEnable(GL_SCISSOR_TEST);
    { int l = (int)std::lround(sqx((float)sx0)), r = (int)std::lround(sqx((float)sx1));
      glScissor(l, sy0 * S, r - l, (sy1 - sy0) * S); }

    static const GLenum zf[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    uint32_t zm = bp[0x40];
    if (zm & 1) { glEnable(GL_DEPTH_TEST); glDepthFunc(zf[zm >> 1 & 7]); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(zm >> 4 & 1);

    uint32_t cm = bp[0x41];
    bool has_alpha = (bp[0x43] & 7) == 1;
    glColorMask(cm >> 3 & 1, cm >> 3 & 1, cm >> 3 & 1, (cm >> 4 & 1) && has_alpha);
    if (cm & 1) {
        glDisable(GL_COLOR_LOGIC_OP);
        glEnable(GL_BLEND);
        if (cm >> 11 & 1) {                                      // subtract: dst - src
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        } else {
            GLenum da = has_alpha ? GL_DST_ALPHA : GL_ONE, ida = has_alpha ? GL_ONE_MINUS_DST_ALPHA : GL_ZERO;
            const GLenum src[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            const GLenum dst[8] = {GL_ZERO, GL_ONE, GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            GLenum sf = src[cm >> 8 & 7], df = dst[cm >> 5 & 7];
            glBlendEquation(GL_FUNC_ADD);
            glBlendFuncSeparate(sf, df, sf, df);
        }
    } else if (cm >> 1 & 1) {
        static const GLenum lo[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_AND_INVERTED, GL_NOOP,
                                      GL_XOR, GL_OR, GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                                      GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET};
        glDisable(GL_BLEND);
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(lo[cm >> 12 & 15]);
    } else {
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
    }
    // GX's front faces are clockwise on screen: counter-clockwise for GL,
    // whose y runs the other way over the same rows
    if (tri && cull) { glEnable(GL_CULL_FACE); glCullFace(cull == 1 ? GL_BACK : GL_FRONT); }
    else glDisable(GL_CULL_FACE);

    if (xf_lo < xf_hi) {
        glNamedBufferSubData(xf_ubo, xf_lo * 4, (xf_hi - xf_lo) * 4, &xf[xf_lo]);
        xf_lo = 0x1058;
        xf_hi = 0;
    }
    set_ps_uniforms();
    bind_textures();
    glProgramUniform1f(prog, 0, wx);
    if (std::getenv("WIIKIT_WXLOG") && wx == 1.0f) {   // debugging: draws the widescreen fix leaves alone
        static FILE* wf = std::fopen("wxlog.txt", "w");
        std::fprintf(wf, "frame %llu prim %02X n %u vp %g %g proj%u tev %u maps %X efb %d\n", (unsigned long long)cnt.frames, prim, n, wd, ht,
                     xf[0x1026], (bp[0x00] >> 10 & 15) + 1, used_maps(), (int)((map_src[0] >> 32) != 0));
        std::fflush(wf);
    }

    if (efb_dumping() && std::getenv("WIIKIT_DRAWLOG")) {         // debugging: where each draw lands
        static FILE* lf = std::fopen("drawlog.txt", "w");
        const GVtx& v0 = *reinterpret_cast<const GVtx*>(vtx);
        uint32_t pm = v0.mtx[0] * 4u;
        float pos[3];
        for (int r = 0; r < 3; ++r)
            pos[r] = fx(pm + r * 4) * v0.pos[0] + fx(pm + r * 4 + 1) * v0.pos[1] + fx(pm + r * 4 + 2) * v0.pos[2] + fx(pm + r * 4 + 3);
        float c[4];
        if (xf[0x1026] == 0) { c[0] = fx(0x1020) * pos[0] + fx(0x1021) * pos[2]; c[1] = fx(0x1022) * pos[1] + fx(0x1023) * pos[2];
                               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = -pos[2]; }
        else { c[0] = fx(0x1020) * pos[0] + fx(0x1021); c[1] = fx(0x1022) * pos[1] + fx(0x1023);
               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = 1; }
        std::fprintf(lf, "%ld prim %02X n %u zm %X cm %X pix %X at %X ztex %X fog %X | vp %g %g %g %g %g %g | proj%u %g %g %g %g %g %g | "
                     "mtx %u obj %g %g %g eye %g %g %g ndc %g %g w %g | tev %u chans %u wx %g\n",
                     (long)cnt.draws, prim, n, bp[0x40], bp[0x41], bp[0x43], bp[0xF3], bp[0xF4], bp[0xF1],
                     fx(0x101A), fx(0x101B), fx(0x101C), fx(0x101D), fx(0x101E), fx(0x101F),
                     xf[0x1026], fx(0x1020), fx(0x1021), fx(0x1022), fx(0x1023), fx(0x1024), fx(0x1025),
                     v0.mtx[0], v0.pos[0], v0.pos[1], v0.pos[2], pos[0], pos[1], pos[2], c[0] / c[3], c[1] / c[3], c[3],
                     (bp[0x00] >> 10 & 15) + 1, xf[0x1009] & 3, wx);
    }
    size_t bytes = (size_t)n * sizeof(GVtx);
    // a draw never straddles two quarters; offsets stay whole vertices
    size_t q = vbo_off / VBO_QUARTER;
    if ((vbo_off + bytes - 1) / VBO_QUARTER != q) {          // on to the next quarter: fence this one
        vbo_fence[q] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        q = (q + 1) % 4;
        vbo_off = (q * VBO_QUARTER + sizeof(GVtx) - 1) / sizeof(GVtx) * sizeof(GVtx);
        if (vbo_fence[q]) {
            glClientWaitSync(vbo_fence[q], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            glDeleteSync(vbo_fence[q]);
            vbo_fence[q] = nullptr;
        }
    }
    GLint base = (GLint)(vbo_off / sizeof(GVtx));
    static std::vector<GLint> firsts;
    static std::vector<GLsizei> counts;
    static std::vector<const void*> offsets;
    firsts.clear();
    counts.clear();
    for (uint32_t i = 0, at = 0, k; i < npieces; ++i) {       // the pieces' vertices, one after another
        std::memcpy(&k, pieces, 4);
        std::memcpy(vbo_ptr + vbo_off + (size_t)at * sizeof(GVtx), pieces + 4, (size_t)k * sizeof(GVtx));
        firsts.push_back(base + (GLint)at);
        counts.push_back((GLsizei)k);
        pieces += 4 + (size_t)k * sizeof(GVtx);
        at += k;
    }
    vbo_off += bytes;
    GLenum mode;
    switch (prim) {
    case 0x80: case 0x88:                                      // quads: a static index buffer of their triangles
        for (GLsizei& k : counts) k = k / 4 * 6;
        offsets.assign(npieces, nullptr);
        if (npieces == 1) glDrawElementsBaseVertex(GL_TRIANGLES, counts[0], GL_UNSIGNED_INT, nullptr, base);
        else glMultiDrawElementsBaseVertex(GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(),
                                           (GLsizei)npieces, firsts.data());
        mode = 0;
        break;
    case 0x90: mode = GL_TRIANGLES; break;
    case 0x98: mode = GL_TRIANGLE_STRIP; break;
    case 0xA0: mode = GL_TRIANGLE_FAN; break;
    case 0xA8: mode = GL_LINES; break;
    case 0xB0: mode = GL_LINE_STRIP; break;
    default: mode = GL_POINTS; break;
    }
    if (mode && npieces == 1) glDrawArrays(mode, base, counts[0]);
    else if (mode) glMultiDrawArrays(mode, firsts.data(), counts.data(), (GLsizei)npieces);
    if (efb_dump_every && efb_dumping()) {
        static long k = 0;
        if (++k % efb_dump_every == 0) {
            char tag[32];
            std::snprintf(tag, sizeof tag, "draw%05ld", k);
            efb_dump(tag);
        }
    }
}

// ---- the record -----------------------------------------------------------------------------------
template <class T> T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }

// The EFB at its native size: the pixel at each native position's top-left
// sample of the scaled EFB (rows from the top, as the EFB copies read it).
void efb_readback() {
    int W = EFB_W * S, H = EFB_H * S;
    std::vector<uint8_t> px((size_t)W * H * 4);
    std::vector<float> dz((size_t)W * H);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, dz.data());
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_argb->resize((size_t)EFB_W * EFB_H);
    rb_z->resize((size_t)EFB_W * EFB_H);
    for (int y = 0; y < EFB_H; ++y)
        for (int x = 0; x < EFB_W; ++x) {
            size_t s = (size_t)y * S * W + (size_t)x * S, d = (size_t)y * EFB_W + x;
            const uint8_t* c = &px[s * 4];
            (*rb_argb)[d] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            (*rb_z)[d] = (uint32_t)(std::clamp(dz[s], 0.0f, 1.0f) * 16777215.0f);
        }
    rb_ready = true;
    rb_cv.notify_all();
}

// An EFB copy to texture at its native size: the top-left sample of each
// native pixel of the scaled copy (rows from the top, as it was copied).
void copy_readback(uint32_t addr) {
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_rgba->assign((size_t)rb_w * rb_h * 4, 0);
    auto it = efb_copies.find(addr);
    if (it != efb_copies.end() && it->second.name) {
        const Tex& t = it->second;
        std::vector<uint8_t> px((size_t)t.w * t.h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTextureImage(t.name, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
        for (int y = 0; y < rb_h && y * S < t.h; ++y)
            for (int x = 0; x < rb_w && x * S < t.w; ++x)
                std::memcpy(&(*rb_rgba)[((size_t)y * rb_w + x) * 4], &px[((size_t)y * S * t.w + (size_t)x * S) * 4], 4);
    }
    rb_ready = true;
    rb_cv.notify_all();
}

void exec(const std::vector<uint8_t>& data) {
    const uint8_t* p = data.data();
    const uint8_t* end = p + data.size();
    while (p < end) {
        switch (*p++) {
        case VC_BP: bp_set(rd<uint32_t>(p)); break;
        case VC_XF: {
            uint16_t a = rd<uint16_t>(p), n = rd<uint16_t>(p);
            std::memcpy(&xf[a], p, 4u * n);
            p += 4u * n;
            xf_lo = std::min<uint32_t>(xf_lo, a);
            xf_hi = std::max<uint32_t>(xf_hi, a + n);
            break;
        }
        case VC_DRAW: {
            uint8_t prim = rd<uint8_t>(p), fl = rd<uint8_t>(p);
            uint32_t pieces = rd<uint32_t>(p);
            draw(prim, fl, p, pieces);
            for (uint32_t i = 0; i < pieces; ++i) {
                uint32_t n = rd<uint32_t>(p);
                p += (size_t)n * sizeof(GVtx);
            }
            break;
        }
        case VC_TEXUP: {
            uint8_t m = rd<uint8_t>(p);
            uint32_t id = rd<uint32_t>(p);
            int w = rd<uint16_t>(p), h = rd<uint16_t>(p), levels = rd<uint8_t>(p);
            Tex& t = texs[id];
            ensure_tex(t, w, h, levels);
            for (int l = 0; l < levels; ++l) {
                int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
                glTextureSubImage2D(t.name, l, 0, 0, lw, lh, GL_RGBA, GL_UNSIGNED_BYTE, p);
                p += (size_t)lw * lh * 4;
            }
            map_src[m] = id;
            break;
        }
        case VC_TEXBIND: { uint8_t m = rd<uint8_t>(p); map_src[m] = rd<uint32_t>(p); break; }
        case VC_TEXEFB: { uint8_t m = rd<uint8_t>(p); map_src[m] = 1ull << 32 | rd<uint32_t>(p); break; }
        case VC_FRAME: break;
        case VC_DRAWDONE: gx_draw_done_reached(); break;
        default: rt_die("video: bad record byte %02X", p[-1]);
        }
    }
}

// ---- presenting -----------------------------------------------------------------------------------
uint32_t crc_table[256];
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t k = i;
            for (int j = 0; j < 8; ++j) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            crc_table[i] = k;
        }
    for (size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return c;
}

}  // namespace

// a PNG with stored (uncompressed) deflate blocks
void write_png(const std::string& path, int w, int h, const uint8_t* rgba) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + (size_t)y * w * 4, rgba + (size_t)(y + 1) * w * 4);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw.size() || off == 0;) {
        size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);
        z.push_back((uint8_t)n); z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)~n); z.push_back((uint8_t)(~n >> 8));
        z.insert(z.end(), raw.begin() + (ptrdiff_t)off, raw.begin() + (ptrdiff_t)(off + n));
        off += n;
        if (off == raw.size()) break;
    }
    uint32_t ad = b << 16 | a;
    for (int i = 3; i >= 0; --i) z.push_back((uint8_t)(ad >> (8 * i)));
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    auto be = [&](uint32_t v) { uint8_t t[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
                                std::fwrite(t, 1, 4, f); };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        be((uint32_t)d.size());
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), d.begin(), d.end());
        std::fwrite(td.data(), 1, td.size(), f);
        be(crc32(td.data(), td.size()) ^ 0xFFFFFFFFu);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ihdr = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                                 (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                                 8, 6, 0, 0, 0};
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    std::fclose(f);
}

namespace {

// Where the picture sits in a window of w x h (pixels or window units): the
// TV's screen, 4:3 or 16:9 as SYSCONF says, as large as the window allows (so
// the full window height whenever the window is wider than the picture) and
// centred. The XFB is stretched over all of it: a game that scans out fewer
// than 480 lines (letterboxed 16:9 on a 4:3 screen) gets no black bars of
// its own, they would only make the picture smaller.
struct Rect { float x, y, w, h; };
Rect picture_rect(float w, float h) {
    float aspect = opt.widescreen ? 16.0f / 9 : 4.0f / 3;
    float sw = w, sh = w / aspect;
    if (sh > h) { sh = h; sw = h * aspect; }
    return {(w - sw) / 2, (h - sh) / 2, sw, sh};
}
// A picture the game made as a finished 4:3 image (a movie the CPU decoded) sits in the middle 4:3 of a 16:9
// window, with black at the sides; the 3D scenes are drawn wide already and fill all of it.
Rect picture_rect(float w, float h, bool four_three) {
    Rect r = picture_rect(w, h);
    if (four_three && opt.widescreen) {
        float nw = r.h * 4.0f / 3;
        r.x += (r.w - nw) / 2; r.w = nw;
    }
    return r;
}

// The Wii Remote on the mouse and the keyboard. The mouse over the picture
// is the pointer; the buttons come from a key file (--keys, keys.txt next to
// the extracted disc by default), written with the defaults when there is
// none. Home has no key: Esc opens the port's own menu (video_run) instead
// of the Wii's; F11 and Alt+Enter switch fullscreen. The file's
// [Classic Controller] section does the same for the Classic Controller
// (video_classic); a file without one takes the defaults' for it.
// a key or a mouse button (mask); drag: only while the mouse moves fast with the button held;
// classic: bits are the Classic's (KPAD's bits, and the sticks' directions from kStick)
struct Binding { SDL_Scancode key; uint32_t mouse; uint32_t bits; bool shake; bool drag; bool classic; };
// not Remote buttons: the Remote raised, pointing up (PadState::tilt)
constexpr uint32_t kRaisePlus = 1u << 24, kRaiseMinus = 1u << 25;
constexpr uint32_t kWalk = 1u << 26;                // the Nunchuk's stick at half its travel
// the Classic's buttons (KPAD_CL_*), and its sticks pushed to the full by a key
enum : uint32_t { CL_UP = 0x0001, CL_LEFT = 0x0002, CL_ZR = 0x0004, CL_X = 0x0008, CL_A = 0x0010,
                  CL_Y = 0x0020, CL_B = 0x0040, CL_ZL = 0x0080, CL_R = 0x0200, CL_PLUS = 0x0400,
                  CL_HOME = 0x0800, CL_MINUS = 0x1000, CL_L = 0x2000, CL_DOWN = 0x4000, CL_RIGHT = 0x8000 };
constexpr uint32_t kStick = 1u << 16;               // L up, down, left, right, then R's: kStick << 0..7
std::vector<Binding> bindings;
int keys_input = INPUT_MODE_AUTO;                        // the key file's Input
bool face_by_label = false;                         // the key file's Face Buttons = Label
float dead_zone = 0.15f;                            // the key file's Dead Zone: of the sticks' travel, radial

const char* DEFAULT_KEYS =
    "# wiiboot's keys: each Wii Remote button, then the keys and mouse buttons that press it.\n"
    "# Keys by SDL's names (https://wiki.libsdl.org/SDL3/SDL_Scancode): A..Z, 0..9, Return,\n"
    "# Space, Tab, Backspace, Left Shift, Up, Down, Left, Right, Keypad Enter, F1..F10...\n"
    "# Mouse buttons: Mouse Left, Mouse Right, Mouse Middle, Mouse X1, Mouse X2; Drag Left, Drag Right,\n"
    "# Drag Middle: the button held and the mouse moving fast (a swing: Shake = Drag Left).\n"
    "# Fixed: F1 (the port's menu), F2 (fps), F11 and Alt+Enter (fullscreen), F12 (trace a frame's GX commands). Delete the file for the defaults.\n"
    "A     = Return, Keypad Enter, Mouse Left\n"
    "B     = Backspace, Mouse Right\n"
    "Up    = W, Up\n"
    "Down  = S, Down\n"
    "Left  = A, Left\n"
    "Right = D, Right\n"
    "Plus  = Tab\n"
    "Minus = Q\n"
    "1     = 1\n"
    "2     = 2\n"
    "Shake = Space, Mouse Middle\n"
    "\n"
    "[Classic Controller]\n"
    "# For a game that plays with the Classic Controller: its buttons and sticks on keys and mouse buttons.\n"
    "# A gamepad is a Classic Controller too, on the channels in the order the pads are plugged in. Channel 1\n"
    "# takes the keys, the mouse and the first pad at once (Input = Pad or Keyboard: only one of them;\n"
    "# wiiboot --input says the same).\n"
    "# The pad: its analog triggers are Z (swap Joe and Silvia), its shoulders L and R, Start +, its guide button Home.\n"
    "# Face Buttons = Position: the right one is A, the bottom one B, the top one X, the left one Y (the\n"
    "# Classic's own layout); Label: the button labelled A (Cross) is A, B (Circle) B, X (Square) X, Y (Triangle) Y.\n"
    "# Dead Zone: how far the pad's sticks move before they count, of their travel.\n"
    "Input        = Auto\n"
    "Face Buttons = Label\n"
    "Dead Zone    = 0.15\n"
    "# Viewtiful Joe 2: Space jumps, J / left click punch, K / right click kick, F or Tab swaps Joe and Silvia (the game's Z), Q / E the VFX slow and\n"
    "# Mach speed, Esc pauses and skips (the game's Start).\n"
    "A     = Space, Return, Keypad Enter\n"
    "B     = Backspace, C\n"
    "X     = K, Mouse Right\n"
    "Y     = J, Mouse Left\n"
    "L     = Q\n"
    "R     = E\n"
    "ZL    = F, Tab\n"
    "ZR    =\n"
    "Plus  = Escape\n"
    "Minus = F, Tab\n"
    "Home  = H\n"
    "Up    = Up\n"
    "Down  = Down\n"
    "Left  = Left\n"
    "Right = Right\n"
    "Left Stick Up    = W\n"
    "Left Stick Down  = S\n"
    "Left Stick Left  = A\n"
    "Left Stick Right = D\n"
    "Right Stick Up    =\n"
    "Right Stick Down  =\n"
    "Right Stick Left  =\n"
    "Right Stick Right =\n";

std::string trim(const std::string& t) {
    size_t a = t.find_first_not_of(" \t\r"), b = t.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

// The bindings of a key file's text: the Remote's lines (before any section,
// or under [Wii Remote]) if remote, the [Classic Controller] section's if
// classic. True if the text has a Classic section.
bool parse_keys(const std::string& text, const std::string& path, bool remote, bool classic) {
    struct Btn { const char* name; uint32_t bits; };
    static const Btn buttons[] = {{"A", 0x0800}, {"B", 0x0400}, {"Up", 0x0008}, {"Down", 0x0004},
                                  {"Left", 0x0001}, {"Right", 0x0002}, {"Plus", 0x0010}, {"Minus", 0x1000},
                                  {"1", 0x0200}, {"2", 0x0100}, {"Shake", 0},
                                  {"Raise", kRaisePlus}, {"Raise Alt", kRaiseMinus},
                                  {"C", 0x4000}, {"Z", 0x2000},                  // the Nunchuk's
                                  {"Stick Up", kStick << 0}, {"Stick Down", kStick << 1},
                                  {"Stick Left", kStick << 2}, {"Stick Right", kStick << 3}, {"Walk", kWalk}};
    static const Btn cl_buttons[] = {{"A", CL_A}, {"B", CL_B}, {"X", CL_X}, {"Y", CL_Y}, {"L", CL_L}, {"R", CL_R},
                                     {"ZL", CL_ZL}, {"ZR", CL_ZR}, {"Plus", CL_PLUS}, {"Minus", CL_MINUS},
                                     {"Home", CL_HOME}, {"Up", CL_UP}, {"Down", CL_DOWN}, {"Left", CL_LEFT},
                                     {"Right", CL_RIGHT},
                                     {"Left Stick Up", kStick << 0}, {"Left Stick Down", kStick << 1},
                                     {"Left Stick Left", kStick << 2}, {"Left Stick Right", kStick << 3},
                                     {"Right Stick Up", kStick << 4}, {"Right Stick Down", kStick << 5},
                                     {"Right Stick Left", kStick << 6}, {"Right Stick Right", kStick << 7}};
    static const Btn mice[] = {{"Mouse Left", SDL_BUTTON_LMASK}, {"Mouse Right", SDL_BUTTON_RMASK},
                               {"Mouse Middle", SDL_BUTTON_MMASK}, {"Mouse X1", SDL_BUTTON_X1MASK},
                               {"Mouse X2", SDL_BUTTON_X2MASK}};
    bool in_classic = false, has_classic = false;
    size_t start = 0;
    for (int line = 1; start < text.size(); ++line) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string l = trim(text.substr(start, end - start));
        start = end + 1;
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') {
            std::string sec = trim(l.substr(1, l.find(']') - 1));
            in_classic = SDL_strcasecmp(sec.c_str(), "Classic Controller") == 0 || SDL_strcasecmp(sec.c_str(), "Classic") == 0;
            has_classic |= in_classic;
            if (!in_classic && SDL_strcasecmp(sec.c_str(), "Wii Remote") != 0 && SDL_strcasecmp(sec.c_str(), "Remote") != 0)
                rt_log("video: %s:%d: no section [%s] ([Wii Remote], [Classic Controller])", rt_file(path.c_str()), line, sec.c_str());
            continue;
        }
        if (in_classic ? !classic : !remote) continue;
        size_t eq = l.find('=');
        std::string lhs = eq == std::string::npos ? l : trim(l.substr(0, eq));
        std::string rest = eq == std::string::npos ? std::string() : trim(l.substr(eq + 1));
        if (in_classic && eq != std::string::npos) {                   // the section's settings
            if (SDL_strcasecmp(lhs.c_str(), "Input") == 0) {
                static const char* names[] = {"Auto", "Pad", "Keyboard"};
                int v = -1;
                for (int i = 0; i < 3; ++i)
                    if (SDL_strcasecmp(rest.c_str(), names[i]) == 0) v = i;
                if (v < 0) rt_log("video: %s:%d: Input is Auto, Pad or Keyboard", rt_file(path.c_str()), line);
                else keys_input = v;
                continue;
            }
            if (SDL_strcasecmp(lhs.c_str(), "Face Buttons") == 0) {
                if (SDL_strcasecmp(rest.c_str(), "Label") == 0) face_by_label = true;
                else if (SDL_strcasecmp(rest.c_str(), "Position") == 0) face_by_label = false;
                else rt_log("video: %s:%d: Face Buttons is Position or Label", rt_file(path.c_str()), line);
                continue;
            }
            if (SDL_strcasecmp(lhs.c_str(), "Dead Zone") == 0) {
                dead_zone = std::clamp((float)std::atof(rest.c_str()), 0.0f, 0.9f);
                continue;
            }
        }
        const Btn* b = nullptr;
        if (eq != std::string::npos) {
            if (in_classic) {
                for (const Btn& c : cl_buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            } else {
                for (const Btn& c : buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            }
        }
        if (!b) {
            if (in_classic) rt_log("video: %s:%d: not a Classic Controller button (A B X Y L R ZL ZR Plus Minus Home Up Down Left Right, "
                                   "Left Stick Up..., Right Stick Up...) or setting (Input, Face Buttons, Dead Zone)", rt_file(path.c_str()), line);
            else rt_log("video: %s:%d: not a Remote button (A B Up Down Left Right Plus Minus 1 2 Shake Raise; the Nunchuk's "
                        "C Z Stick Up/Down/Left/Right Walk)", rt_file(path.c_str()), line);
            continue;
        }
        for (size_t p = 0; p <= rest.size();) {
            size_t q = rest.find(',', p);
            if (q == std::string::npos) q = rest.size();
            std::string name = trim(rest.substr(p, q - p));
            p = q + 1;
            if (name.empty()) continue;
            Binding k{SDL_SCANCODE_UNKNOWN, 0, b->bits, !in_classic && b->bits == 0, false, in_classic};
            for (const Btn& m : mice)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) k.mouse = m.bits;
            static const Btn drags[] = {{"Drag Left", SDL_BUTTON_LMASK}, {"Drag Right", SDL_BUTTON_RMASK},
                                        {"Drag Middle", SDL_BUTTON_MMASK}};
            for (const Btn& m : drags)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) { k.mouse = m.bits; k.drag = true; }
            if (!k.mouse) k.key = SDL_GetScancodeFromName(name.c_str());
            if (!k.mouse && k.key == SDL_SCANCODE_UNKNOWN) { rt_log("video: %s:%d: no key named \"%s\"", rt_file(path.c_str()), line, name.c_str()); continue; }
            bindings.push_back(k);
        }
    }
    return has_classic;
}

void load_keys(const std::string& path) {
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
        std::fclose(f);
    } else {
        text = DEFAULT_KEYS;
        if (FILE* out = std::fopen(path.c_str(), "wb")) {
            std::fputs(DEFAULT_KEYS, out);
            std::fclose(out);
            rt_log("video: wrote the default keys to %s", rt_file(path.c_str()));
        }
    }
    bindings.clear();
    if (!parse_keys(text, path, true, true)) parse_keys(DEFAULT_KEYS, "(the default keys)", false, true);
}

// ---- gamepads, as Classic Controllers ----------------------------------------------------------
// A pad keeps its channel while it stays plugged in; a new one takes the
// lowest free channel (from channel 2 with Input = Keyboard, channel 1 being
// the keyboard's alone).
SDL_Gamepad* chan_pad[4] = {};
std::atomic<bool> rumble_want[4];
int input_mode() { return opt.input >= 0 ? opt.input : keys_input; }

void pad_added(SDL_JoystickID id) {
    for (SDL_Gamepad* g : chan_pad)
        if (g && SDL_GetGamepadID(g) == id) return;
    int first = input_mode() == INPUT_MODE_KEYBOARD ? 1 : 0, chan = -1;
    for (int i = first; i < 4 && chan < 0; ++i)
        if (!chan_pad[i]) chan = i;
    if (chan < 0) { rt_log("video: a fifth pad (%s): no channel for it", SDL_GetGamepadNameForID(id)); return; }
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) { rt_log("video: pad %s: %s", SDL_GetGamepadNameForID(id), SDL_GetError()); return; }
    chan_pad[chan] = g;
    rt_fact("video: pad \"%s\" (%s) on channel %d%s", SDL_GetGamepadName(g),
           SDL_GetGamepadStringForType(SDL_GetGamepadType(g)), chan + 1,
           chan == 0 && input_mode() == INPUT_MODE_AUTO ? ", with the keyboard and the mouse" : "");
}

void pad_removed(SDL_JoystickID id) {
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && SDL_GetGamepadID(chan_pad[i]) == id) {
            rt_log("video: pad \"%s\" off channel %d", SDL_GetGamepadName(chan_pad[i]), i + 1);
            SDL_CloseGamepad(chan_pad[i]);
            chan_pad[i] = nullptr;
        }
}

float axis(SDL_Gamepad* g, SDL_GamepadAxis a) { return std::clamp(SDL_GetGamepadAxis(g, a) / 32767.0f, -1.0f, 1.0f); }

// a stick through the dead zone (radial, the rest of the travel rescaled to
// 0..1), y up
void stick(SDL_Gamepad* g, SDL_GamepadAxis ax, SDL_GamepadAxis ay, float& x, float& y) {
    x = axis(g, ax);
    y = -axis(g, ay);
    float m = std::hypot(x, y);
    float k = m <= dead_zone ? 0.0f : std::min(1.0f, (m - dead_zone) / (1 - dead_zone)) / m;
    x *= k;
    y *= k;
}

ClassicState classic_from_pad(SDL_Gamepad* g) {
    ClassicState s;
    s.connected = true;
    static const struct { SDL_GamepadButton b; uint32_t bit; } fixed[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, CL_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, CL_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, CL_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, CL_RIGHT},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, CL_L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CL_R},
        {SDL_GAMEPAD_BUTTON_GUIDE, CL_HOME}};
    // buttons the player moved (the overlay's menu): those buttons do only what they were given, and
    // each action leaves the button it had
    static const uint32_t act_bits[8] = {CL_A, CL_B, CL_Y, CL_X, CL_MINUS | CL_ZL, CL_PLUS, CL_L, CL_R};
    bool moved[SDL_GAMEPAD_BUTTON_COUNT] = {};
    uint32_t bound = 0;
    for (int i = 0; i < 8; ++i)
        if (pad_bind[i] >= 0 && pad_bind[i] < SDL_GAMEPAD_BUTTON_COUNT) { moved[pad_bind[i]] = true; bound |= act_bits[i]; }
    for (auto& f : fixed)
        if (!moved[f.b] && SDL_GetGamepadButton(g, f.b)) s.buttons |= f.bit;
    // the face buttons: by position, the Classic's own layout (A right, B
    // bottom, X top, Y left), or by the pad's labels
    static const struct { SDL_GamepadButton b; uint32_t pos; } face[] = {
        {SDL_GAMEPAD_BUTTON_EAST, CL_A}, {SDL_GAMEPAD_BUTTON_SOUTH, CL_B},
        {SDL_GAMEPAD_BUTTON_NORTH, CL_X}, {SDL_GAMEPAD_BUTTON_WEST, CL_Y}};
    for (auto& f : face) {
        if (moved[f.b] || !SDL_GetGamepadButton(g, f.b)) continue;
        uint32_t bit = f.pos;
        if (face_by_label) switch (SDL_GetGamepadButtonLabel(g, f.b)) {
            case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: bit = CL_A; break;
            case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: bit = CL_B; break;
            // X / Square (left) stays the Classic's Y = the game's punch; Y / Triangle (top) = X = kick
            default: break;
        }
        s.buttons |= bit;
    }
    s.buttons &= ~bound;
    for (int i = 0; i < 8; ++i)
        if (pad_bind[i] >= 0 && pad_bind[i] < SDL_GAMEPAD_BUTTON_COUNT && SDL_GetGamepadButton(g, (SDL_GamepadButton)pad_bind[i])) s.buttons |= act_bits[i];
    // the analog triggers (L2 / R2) are Z (Devil Trigger) unless the player gave Z another button; Back / Select
    // does nothing (Start skips a cutscene, see update_pad). L and R, digital on the Classic Controller Pro,
    // report their analog value full
    // Joe 2: Options / Start is the game's Start (pause, skip, leave a tutorial); the triggers (L2 / R2) are its Z (swap Joe and Silvia)
    if (!(bound & CL_PLUS) && !moved[SDL_GAMEPAD_BUTTON_START] && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START)) s.buttons |= CL_PLUS;
    if (!(bound & CL_MINUS) && (SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 12000 || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 12000)) s.buttons |= CL_MINUS | CL_ZL;
    s.lt = s.buttons & CL_L ? 1.0f : 0.0f;
    s.rt = s.buttons & CL_R ? 1.0f : 0.0f;
    stick(g, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, s.lx, s.ly);
    stick(g, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, s.rx, s.ry);
    return s;
}

// channel 1's two sources as one: buttons OR'd, each stick the one deflected
// more (never summed: WASD and the stick together are no faster)
void merge(ClassicState& a, const ClassicState& b) {
    a.connected |= b.connected;
    a.buttons |= b.buttons;
    if (std::hypot(b.lx, b.ly) > std::hypot(a.lx, a.ly)) { a.lx = b.lx; a.ly = b.ly; }
    if (std::hypot(b.rx, b.ry) > std::hypot(a.rx, a.ry)) { a.rx = b.rx; a.ry = b.ry; }
    a.lt = std::max(a.lt, b.lt);
    a.rt = std::max(a.rt, b.rt);
}

// the Remote's motor on the channel's pad: on and off as the game asks,
// renewed while it stays on (SDL's rumble lasts as long as it is told)
void update_rumble() {
    static bool on[4];
    static Clock::time_point renewed[4];
    auto now = Clock::now();
    for (int i = 0; i < 4; ++i) {
        bool want = rumble_enabled && rumble_want[i].load() && chan_pad[i];
        if (want && (!on[i] || now - renewed[i] > std::chrono::milliseconds(500))) {
            SDL_RumbleGamepad(chan_pad[i], 0x6000, 0xA000, 1000);
            renewed[i] = now;
        } else if (!want && on[i] && chan_pad[i]) {
            SDL_RumbleGamepad(chan_pad[i], 0, 0, 0);
        }
        on[i] = want;
    }
}

bool menu_was_open = false;
std::vector<int> swallow;

void update_pad() {
    if (ov_open) {   // the menu has the keys and the pad: the game sees nothing pressed
        std::lock_guard<std::mutex> lk(pad_mx);
        pad = PadState{};
        for (int i = 0; i < 4; ++i) { bool c = classic[i].connected; classic[i] = ClassicState{}; classic[i].connected = c; }
        menu_was_open = true;
        return;
    }
    const bool* ks = SDL_GetKeyboardState(nullptr);
    const bool menu_closed = menu_was_open;
    if (menu_was_open) {   // keys still held from closing the menu (Esc, Enter) do not reach the game until they are released
        menu_was_open = false;
        swallow.clear();
        for (const Binding& k : bindings) if (!k.mouse && ks[k.key]) swallow.push_back((int)k.key);
    }
    swallow.erase(std::remove_if(swallow.begin(), swallow.end(), [&](int sc) { return !ks[sc]; }), swallow.end());
    PadState p;
    bool alt = SDL_GetModState() & SDL_KMOD_ALT;           // Alt+Enter is fullscreen, nothing else
    float mx = 0, my = 0;
    SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
    // the mouse's speed, in window heights a second over the last 40 ms or so;
    // a drag counts from kDragSpeed, and lasts kDragHold after it slows
    // down, so that a quick flick still gives the game a few samples
    constexpr float kDragSpeed = 1.5f;
    constexpr double kDragHold = 0.12;
    static float lx = mx, ly = my, speed = 0;
    static Clock::time_point lt = Clock::now(), drag_until{};
    {
        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - lt).count();
        int ww0 = 0, wh0 = 0;
        SDL_GetWindowSize(win, &ww0, &wh0);
        if (dt > 0.002 && wh0 > 0) {
            float v = std::hypot(mx - lx, my - ly) / (float)wh0 / (float)dt;
            float a = (float)std::min(1.0, dt / 0.04);
            speed += (v - speed) * a;
            lx = mx; ly = my; lt = now;
            if (speed > kDragSpeed)
                drag_until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kDragHold));
        }
    }
    bool dragging = Clock::now() < drag_until;
    uint32_t cl = 0;                                          // the Classic's buttons and stick directions from keys
    for (const Binding& k : bindings) {
        bool down = k.mouse ? (mb & k.mouse) != 0 && (!k.drag || dragging)
                            : ks[k.key] && !(alt && (k.key == SDL_SCANCODE_RETURN || k.key == SDL_SCANCODE_KP_ENTER));
        if (!down) continue;
        if (!k.mouse && std::find(swallow.begin(), swallow.end(), (int)k.key) != swallow.end()) continue;
        if (k.classic) { cl |= k.bits; continue; }
        p.buttons |= k.bits;
        if (k.shake) p.shake = true;
        if (k.bits & kRaisePlus) p.tilt = 1;
        if (k.bits & kRaiseMinus) p.tilt = -1;
    }
    // the Nunchuk's stick from keys (kStick << 0..3 are free among the Remote's bits)
    {
        auto dir = [&](int i) { return p.buttons & (kStick << i) ? 1.0f : 0.0f; };
        p.sx = dir(3) - dir(2);
        p.sy = dir(0) - dir(1);
        if (p.sx && p.sy) { p.sx *= 0.7071f; p.sy *= 0.7071f; }
        if (p.buttons & kWalk) { p.sx *= 0.5f; p.sy *= 0.5f; }
    }
    p.buttons &= ~(kRaisePlus | kRaiseMinus | kWalk | (kStick * 0xF));
    int ww = 0, wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);                        // mouse coordinates are in window units
    if (ww > 0 && wh > 0 && (SDL_GetWindowFlags(win) & SDL_WINDOW_MOUSE_FOCUS)) {
        // -1..1 spans the picture as present() shows it, so that the game's
        // cursor lands under the mouse
        Rect r = picture_rect((float)ww, (float)wh);
        p.x = (mx - r.x) / r.w * 2 - 1;
        p.y = (my - r.y) / r.h * 2 - 1;
        p.pointer = p.x >= -1 && p.x <= 1 && p.y >= -1 && p.y <= 1;
    }
    // over the picture the game draws its own cursor, as on the Wii
    static bool hidden = false;
    if (p.pointer != hidden) {
        hidden = p.pointer;
        if (hidden) SDL_HideCursor(); else SDL_ShowCursor();
    }
    // WIIKIT_PAD="45:A 50.5:@0.2,-0.1 51:A": at each time (seconds from
    // start) press buttons for 150 ms (A B 1 2 + - H U D L R Z, X = shake), or
    // move the pointer, which stays: reproducible runs for debugging
    static const char* script = std::getenv("WIIKIT_PAD");
    uint32_t scripted = 0;
    static const Clock::time_point t0 = Clock::now();
    static float sx = 0, sy = 0;
    static bool spointer = false;
    if (script) {
        double t = std::chrono::duration<double>(Clock::now() - t0).count();
        for (const char* q = script; *q;) {
            char* e;
            double at = std::strtod(q, &e);
            if (e == q || *e != ':') break;
            q = e + 1;
            if (*q == '@') {
                float x = std::strtof(q + 1, &e), y = std::strtof(e + 1, &e);
                if (t >= at) { sx = x; sy = y; spointer = true; }
                q = e;
            } else {
                for (; *q && *q != ' '; ++q) {
                    static const char names[] = "AB12+-HUDLRZ";
                    static const uint32_t bits[] = {0x0800, 0x0400, 0x0200, 0x0100, 0x0010, 0x1000,
                                                    0x8000, 0x0008, 0x0004, 0x0001, 0x0002, 0x10000};
                    const char* n = std::strchr(names, *q);
                    if (n && t >= at && t < at + 0.15) scripted |= bits[n - names];
                    if (*q == 'X' && t >= at && t < at + 0.15) p.shake = true;
                }
            }
            while (*q == ' ') ++q;
        }
        if (spointer && !p.pointer) { p.x = sx; p.y = sy; p.pointer = true; }
    }
    p.buttons |= scripted;
    // the Classic Controllers: channel 1 the keys, the mouse's buttons and
    // the script (its Remote buttons as the Classic's: 1 is X, 2 is Y),
    // merged with its pad unless Input says one of them; the others their pads
    ClassicState c[4];
    int mode = input_mode();
    if (mode != INPUT_MODE_PAD) {
        static const uint32_t from_remote[][2] = {{0x0800, CL_A}, {0x0400, CL_B}, {0x0200, CL_X}, {0x0100, CL_Y},
                                                  {0x0010, CL_PLUS}, {0x1000, CL_MINUS}, {0x8000, CL_HOME},
                                                  {0x0008, CL_UP}, {0x0004, CL_DOWN}, {0x0001, CL_LEFT}, {0x0002, CL_RIGHT}, {0x10000, CL_ZL}};
        for (auto& m : from_remote)
            if (scripted & m[0]) cl |= m[1];
        ClassicState& k = c[0];
        k.connected = true;
        k.buttons = cl & 0xFFFF;
        auto dir = [&](int i) { return cl & (kStick << i) ? 1.0f : 0.0f; };
        k.lx = dir(3) - dir(2);
        k.ly = dir(0) - dir(1);
        k.rx = dir(7) - dir(6);
        k.ry = dir(4) - dir(5);
        if (k.buttons || k.lx || k.ly || k.rx || k.ry) glyphs_used(-1);   // the keyboard (or mouse) is the device in hand
        if (k.lx && k.ly) { k.lx *= 0.7071f; k.ly *= 0.7071f; }
        if (k.rx && k.ry) { k.rx *= 0.7071f; k.ry *= 0.7071f; }
        k.lt = k.buttons & CL_L ? 1.0f : 0.0f;
        k.rt = k.buttons & CL_R ? 1.0f : 0.0f;
    }
    glyphs_connected(chan_pad[0] ? (int)SDL_GetGamepadType(chan_pad[0]) : -1);
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && !(i == 0 && mode == INPUT_MODE_KEYBOARD)) {
            ClassicState ps = classic_from_pad(chan_pad[i]);
            if (i == 0 && (ps.buttons || ps.lx || ps.ly || ps.rx || ps.ry)) glyphs_used((int)SDL_GetGamepadType(chan_pad[i]));
            merge(c[i], ps);
        }
    {   // nor do pad buttons still held from the menu (A on Resume, B to close it)
        static uint32_t held[4] = {};
        for (int i = 0; i < 4; ++i) {
            held[i] = menu_closed ? c[i].buttons : held[i] & c[i].buttons;
            c[i].buttons &= ~held[i];
        }
    }
    if (savestate_wants_skip()) {   // a state to load during a movie: press Start (skip) for the player, on and off
        c[0].connected = true;
        if (SDL_GetTicks() % 500 < 150) c[0].buttons |= CL_PLUS;
    }
    update_rumble();
    std::lock_guard<std::mutex> lk(pad_mx);
    pad = p;
    for (int i = 0; i < 4; ++i) classic[i] = c[i];
}

void interp_reset();   // defined below with the interpolation
#include "overlay.inc"

static std::atomic<uint64_t> g_shown{0};   // pictures actually shown (after the frame limit)

// ---- frame interpolation --------------------------------------------------------------------------
// The game makes 60 pictures a second. With interpolation on, each new picture is kept with the one before it,
// the motion between the two is estimated on the GPU (block matching on 1/4, 1/2 and full-size luma), and the
// display shows in-between pictures made by moving pixels along that motion, at the display's rate (or the
// frame limit's). The price is one game frame of delay (about 17 ms). Where the match is poor (something
// appears, the scene cuts) the nearer of the two real pictures is shown instead of a blend.
const char* ME_CS = R"(#version 450 core
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba32f, binding = 0) writeonly uniform image2D outv;
layout(binding = 0) uniform sampler2D tprev;
layout(binding = 1) uniform sampler2D tcur;
layout(binding = 2) uniform sampler2D tvec;
layout(location = 0) uniform ivec4 u_d;     // analysis size, grid size
layout(location = 1) uniform ivec4 u_r;     // search range, 1 = start from the coarser level's vectors
layout(location = 2) uniform float u_lod;
float luma(sampler2D s, vec2 px) {
    vec3 c = textureLod(s, (px + 0.5) / vec2(u_d.xy), u_lod).rgb;
    return dot(c, vec3(0.299, 0.587, 0.114));
}
void main() {
    ivec2 g = ivec2(gl_GlobalInvocationID.xy);
    if (g.x >= u_d.z || g.y >= u_d.w) return;
    ivec2 b0 = g * 8;
    ivec2 base = ivec2(0);
    if (u_r.y != 0) base = ivec2(round(textureLod(tvec, (vec2(g) + 0.5) / vec2(u_d.zw), 0.0).xy * vec2(u_d.xy)));
    float cb[64];
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) cb[y * 8 + x] = luma(tcur, vec2(b0 + ivec2(x, y)));
    float best = 1e9;
    ivec2 bd = base;
    for (int dy = -u_r.x; dy <= u_r.x; ++dy)
        for (int dx = -u_r.x; dx <= u_r.x; ++dx) {
            ivec2 d = base + ivec2(dx, dy);
            float sad = 0.05 * length(vec2(dx, dy));
            for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x)
                sad += abs(cb[y * 8 + x] - luma(tprev, vec2(b0 + ivec2(x, y) + d)));
            if (sad < best) { best = sad; bd = d; }
        }
    imageStore(outv, g, vec4(vec2(bd) / vec2(u_d.xy), best / 64.0, 1.0));
}
)";

const char* MIX_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D tprev;
layout(binding = 1) uniform sampler2D tcur;
layout(binding = 2) uniform sampler2D tvec;
layout(location = 0) uniform vec4 u_rect;
layout(location = 1) uniform float u_t;
layout(location = 2) uniform float u_motion;
out vec4 o;
void main() {
    vec2 f = (gl_FragCoord.xy - u_rect.xy) / u_rect.zw;
    vec2 uv = vec2(f.x, 1.0 - f.y);
    vec3 a0 = textureLod(tprev, uv, 0.0).rgb, b0 = textureLod(tcur, uv, 0.0).rgb;
    // a flash (the whole picture changes brightness) is shown at once, not after half a picture's wait
    vec3 ma = textureLod(tprev, vec2(0.5), 20.0).rgb, mb = textureLod(tcur, vec2(0.5), 20.0).rgb;
    float jump = length(ma - mb);
    vec3 plain = (u_t < 0.5 && jump < 0.03) ? a0 : b0;
    if (u_motion < 0.5 || u_t <= 0.0) { o = vec4(u_t <= 0.0 && jump < 0.03 ? a0 : plain, 1.0); return; }
    if (u_t >= 1.0) { o = vec4(b0, 1.0); return; }
    vec4 v = texture(tvec, uv);
    vec3 a = textureLod(tprev, uv + v.xy * u_t, 0.0).rgb;
    vec3 b = textureLod(tcur, uv - v.xy * (1.0 - u_t), 0.0).rgb;
    float conf = 1.0 - smoothstep(0.03, 0.09, v.z);
    // the two warped pictures must agree (else it would be a double image), and the whole picture must not have
    // changed brightness (the game's flashes): then the nearer real picture is shown
    conf *= 1.0 - smoothstep(0.06, 0.16, length(a - b));
    conf *= 1.0 - smoothstep(0.03, 0.07, jump);
    o = vec4(mix(plain, mix(a, b, u_t), conf), 1.0);
}
)";

struct Interp {
    bool tried = false, ok = false, have_prev = false, have_cur = false, motion = false, dump_pending = false, pillar = false, hz_known = false;
    Tex frame[2], scratch;
    int cur = 0;
    GLuint vec[3] = {}, me = 0, mix = 0, samp = 0;
    Clock::time_point t_arrive, next_emit;
    double dt = 1.0 / 60, hz = 120;
} ip;

GLuint compute_program(const char* src) {
    GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(sh, sizeof log, nullptr, log); rt_log("video: interpolation shader: %s", log); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, sh);
    glLinkProgram(p);
    glDeleteShader(sh);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    return ok ? p : 0;
}

void interp_reset() { ip.have_prev = ip.have_cur = false; ip.motion = false; }

std::atomic<bool> interp_active{false};   // interpolation is running (the render loop's wait follows it)

bool interp_on() {
    if (!opt.interp) { interp_active = false; return false; }
    // Auto: only when the picture is shown faster than the game's 60 Hz
    if (!ip.hz_known) {
        const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
        ip.hz = dm && dm->refresh_rate >= 30 ? (double)dm->refresh_rate : 120;
        ip.hz_known = true;
    }
    double rate = opt.vsync ? ip.hz : (opt.fps_cap > 0 ? (double)opt.fps_cap : ip.hz);
    if (rate <= 61.0) {
        if (interp_active.exchange(false)) { ip.have_prev = ip.have_cur = false; ip.motion = false; }
        return false;
    }
    if (!ip.tried) {
        ip.tried = true;
        ip.me = compute_program(ME_CS);
        ip.mix = link(FULLSCREEN_VS, MIX_FS);
        if (ip.me && ip.mix) {
            const int gw[3] = {20, 40, 80}, gh[3] = {15, 30, 60};
            glCreateTextures(GL_TEXTURE_2D, 3, ip.vec);
            for (int i = 0; i < 3; ++i) {
                glTextureStorage2D(ip.vec[i], 1, GL_RGBA32F, gw[i], gh[i]);
                glTextureParameteri(ip.vec[i], GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTextureParameteri(ip.vec[i], GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTextureParameteri(ip.vec[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTextureParameteri(ip.vec[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
            ip.ok = true;
            rt_log("video: frame interpolation (auto, above 60 fps), display %.0f Hz", ip.hz);
        } else rt_log("video: frame interpolation needs OpenGL compute shaders: off");
    }
    interp_active = ip.ok;
    return ip.ok;
}

void interp_frame_tex(Tex& t, int w, int h) {
    if (t.name && t.w == w && t.h == h) return;
    if (t.name) glDeleteTextures(1, &t.name);
    int lv = 1;
    for (int m = std::max(w, h); m > 1; m >>= 1) ++lv;
    glCreateTextures(GL_TEXTURE_2D, 1, &t.name);
    glTextureStorage2D(t.name, lv, GL_RGBA8, w, h);
    glTextureParameteri(t.name, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTextureParameteri(t.name, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(t.name, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(t.name, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    t.w = w; t.h = h; t.levels = lv;
}

// a new picture from the game: keep it, find the motion from the one before
void interp_new_frame(const Tex& shown, bool pillar, bool crop) {
    const int cx0 = crop ? shown.w / 8 : 0, cw0 = shown.w - 2 * cx0;
    interp_frame_tex(ip.scratch, cw0, shown.h);
    glCopyImageSubData(shown.name, GL_TEXTURE_2D, 0, cx0, 0, 0, ip.scratch.name, GL_TEXTURE_2D, 0, 0, 0, 0, cw0, shown.h, 1);
    glGenerateTextureMipmap(ip.scratch.name);
    auto now = Clock::now();
    // Cutscenes are not interpolated: movies (CPU-drawn), and any scene whose pictures come slower than 25 fps (the
    // film-strip cutscenes update about 10 times a second). Those pictures are shown as they are.
    static double avg_gap = 1.0 / 60;
    bool slow = pillar || xfb_cine;
    if (ip.have_cur) {
        double d = std::chrono::duration<double>(now - ip.t_arrive).count();
        avg_gap = d < 0.5 ? avg_gap * 0.7 + d * 0.3 : d;
        slow = slow || avg_gap > 0.04 || d > 0.06;
        // Uneven gaps (the game alternating between 60 and 30 fps): the blend's length can't be guessed, so it
        // would freeze or jump every time. Show those pictures as they are until the last 8 gaps are even again.
        static double gaps[8]; static int gn = 0, gi = 0;
        gaps[gi] = d; gi = (gi + 1) & 7; gn = std::min(gn + 1, 8);
        if (gn == 8) {
            double lo = gaps[0], hi = gaps[0];
            for (double g : gaps) { lo = std::min(lo, g); hi = std::max(hi, g); }
            if (hi > lo * 1.35) slow = true;
        }
        ip.dt = d > 0.005 && d < 0.1 ? ip.dt * 0.8 + d * 0.2 : 1.0 / 60;
    }
    {
        static const bool alog = std::getenv("WIIKIT_INTERPLOG") != nullptr;   // when the game's pictures arrive, once a second
        if (alog && ip.have_cur) {
            static auto sec = Clock::now();
            static int n = 0, bad = 0; static double lo = 1e9, hi = 0, sum = 0, sq = 0;
            double d = std::chrono::duration<double, std::milli>(now - ip.t_arrive).count();
            ++n; sum += d; sq += d * d; lo = std::min(lo, d); hi = std::max(hi, d);
            if (d < 12.0 || d > 22.0) ++bad;
            if (std::chrono::duration<double>(now - sec).count() >= 1.0) {
                double m = sum / n;
                rt_log("pictures: %d new, gap mean %.2f ms, sd %.2f, min %.1f, max %.1f, %d outside 12-22 ms", n, m, std::sqrt(std::max(0.0, sq / n - m * m)), lo, hi, bad);
                sec = now; n = bad = 0; lo = 1e9; hi = sum = sq = 0;
            }
        }
    }
    ip.t_arrive = now;
    ip.pillar = pillar;
    const int cx = crop ? shown.w / 8 : 0, cw = shown.w - 2 * cx;
    bool same = ip.have_cur && ip.frame[ip.cur].w == cw && ip.frame[ip.cur].h == shown.h;
    int prev = ip.cur;
    ip.cur ^= 1;
    std::swap(ip.scratch, ip.frame[ip.cur]);                      // the picture copied above becomes the current one
    (void)cx;
    ip.have_prev = same && !slow;
    ip.have_cur = true;
    ip.motion = false;
    if (!same || slow) return;
    (void)prev;
    const int dw[3] = {160, 320, 640}, dh[3] = {120, 240, 480}, rng[3] = {8, 3, 2};
    glUseProgram(ip.me);
    glBindSampler(0, 0); glBindSampler(1, 0); glBindSampler(2, 0);
    glBindTextureUnit(0, ip.frame[prev].name);
    glBindTextureUnit(1, ip.frame[ip.cur].name);
    for (int l = 0; l < 3; ++l) {
        glBindTextureUnit(2, ip.vec[l > 0 ? l - 1 : 0]);
        glBindImageTexture(0, ip.vec[l], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
        int gx = dw[l] / 8, gy = dh[l] / 8;
        glProgramUniform4i(ip.me, 0, dw[l], dh[l], gx, gy);
        glProgramUniform4i(ip.me, 1, rng[l], l > 0 ? 1 : 0, 0, 0);
        glProgramUniform1f(ip.me, 2, std::log2((float)cw / dw[l]) < 0 ? 0.f : std::log2((float)cw / dw[l]));
        glDispatchCompute((gx + 7) / 8, (gy + 7) / 8, 1);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    }
    ip.motion = true;
}

void interp_emit() {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    double t = ip.have_cur ? std::clamp(std::chrono::duration<double>(Clock::now() - ip.t_arrive).count() / ip.dt, 0.0, 1.0) : 1.0;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (ip.have_cur) {
        Rect r = picture_rect((float)ww, (float)wh, ip.pillar);
        glViewport((int)std::lround(r.x), (int)std::lround(r.y), (int)std::lround(r.w), (int)std::lround(r.h));
        glUseProgram(ip.mix);
        glBindSampler(0, 0); glBindSampler(1, 0); glBindSampler(2, 0);
        glBindTextureUnit(0, ip.frame[ip.have_prev ? ip.cur ^ 1 : ip.cur].name);
        glBindTextureUnit(1, ip.frame[ip.cur].name);
        glBindTextureUnit(2, ip.vec[2]);
        glProgramUniform4f(ip.mix, 0, (float)std::lround(r.x), (float)std::lround(r.y), (float)std::lround(r.w), (float)std::lround(r.h));
        glProgramUniform1f(ip.mix, 1, ip.have_prev ? (float)t : 1.f);
        glProgramUniform1f(ip.mix, 2, ip.motion ? 1.f : 0.f);
        glBindVertexArray(empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(vao);
    }
    ov_draw(ww, wh);
    if (opt.dump_dir && ip.dump_pending && t >= 0.5) {
        ip.dump_pending = false;
        std::vector<uint8_t> px((size_t)ww * wh * 4), flip(px.size());
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < wh; ++y)
            std::memcpy(&flip[(size_t)y * ww * 4], &px[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        char name[64];
        std::snprintf(name, sizeof name, "/frame_%06llu.png", (unsigned long long)cnt.presents);
        write_png(std::string(opt.dump_dir) + name, ww, wh, flip.data());
    }
    ++g_shown;
    SDL_GL_SwapWindow(win);
    static const bool ilog = std::getenv("WIIKIT_INTERPLOG") != nullptr;   // pacing of the shown pictures, once a second
    if (ilog) {
        static auto last = Clock::now(), sec = Clock::now();
        static int n = 0, late = 0; static double worst = 0, sum = 0;
        auto now = Clock::now();
        double g = std::chrono::duration<double, std::milli>(now - last).count();
        last = now; ++n; sum += g; worst = std::max(worst, g);
        double want = 1000.0 / (opt.vsync ? ip.hz : (opt.fps_cap > 0 ? (double)opt.fps_cap : ip.hz));
        if (g > want * 1.6) ++late;
        if (std::chrono::duration<double>(now - sec).count() >= 1.0) {
            rt_log("interp: %d shown, mean gap %.2f ms (want %.2f), worst %.1f ms, %d late", n, sum / n, want, worst, late);
            sec = now; n = late = 0; sum = worst = 0;
        }
    }
}

// called by the renderer's loop: shows the next in-between picture when it is due
bool interp_pump() {
    if (!interp_active || !ip.ok || !ip.have_cur) return false;
    {   // paced here whatever the swap does: with vsync the swap waits for the monitor anyway, this only
        // catches a driver that does not wait (the counter would read thousands)
        auto now = Clock::now();
        double hz = opt.vsync ? ip.hz * 1.02 : (opt.fps_cap > 0 ? (double)opt.fps_cap : ip.hz);
        auto step = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz));
        if (now < ip.next_emit) return false;
        ip.next_emit = std::max(ip.next_emit + step, now - step);
    }
    interp_emit();
    return true;
}

// --dump: every N presents, from the present in WIIKIT_DUMPFROM (to catch one scene)
bool dump_due() {
    static const uint64_t from = std::getenv("WIIKIT_DUMPFROM") ? (uint64_t)std::atoll(std::getenv("WIIKIT_DUMPFROM")) : 0;
    return cnt.presents >= from && cnt.presents % (uint64_t)opt.dump_every == 0;
}

// ---- the picture to the window ------------------------------------------------------------------
// Normally a framebuffer blit. A player on integrated Intel graphics got an all-black screen with nothing wrong in the
// log, so the first pictures are read back: if the game's picture is not black but the window's is, the blit is not
// working on that driver and the picture is drawn with a shader from then on. The log says what was found.
// WIIKIT_PRESENT=draw forces the shader; WIIKIT_BLITBREAK=1 leaves the blit out, to test the fallback.
const char* SCREEN_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D u_pic;
layout(location = 0) uniform vec4 u_dst;   // the picture in the window
layout(location = 1) uniform vec2 u_src;   // left and right edge in the texture
out vec4 o;
void main() {
    vec2 p = (gl_FragCoord.xy - u_dst.xy) / u_dst.zw;
    o = vec4(texture(u_pic, vec2(mix(u_src.x, u_src.y, p.x), 1.0 - p.y)).rgb, 1.0);   // top row first
}
)";

bool screen_by_shader = std::getenv("WIIKIT_PRESENT") && std::string(std::getenv("WIIKIT_PRESENT")) == "draw";

void screen_draw(const Tex& t, int sx0, int sx1, int dx, int dy, int dw, int dh) {
    if (!screen_by_shader) {
        static const bool broken = std::getenv("WIIKIT_BLITBREAK") != nullptr;
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        if (!broken)
            glBlitNamedFramebuffer(copy_fbo, 0, sx0, 0, sx1, t.h, dx, dy + dh, dx + dw, dy,   // top row first
                                   GL_COLOR_BUFFER_BIT, GL_LINEAR);
        return;
    }
    static GLuint prog = 0, smp = 0;
    if (!prog) {
        prog = link(FULLSCREEN_VS, SCREEN_FS);
        glCreateSamplers(1, &smp);
        glSamplerParameteri(smp, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(smp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(smp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(smp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glViewport(dx, dy, dw, dh);
    glUseProgram(prog);
    glBindSampler(0, smp);
    glBindTextureUnit(0, t.name);
    glProgramUniform4f(prog, 0, (float)dx, (float)dy, (float)dw, (float)dh);
    glProgramUniform2f(prog, 1, (float)sx0 / t.w, (float)sx1 / t.w);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(vao);
}

int brightest(const std::vector<uint8_t>& px) {   // of RGBA pixels, the colours only
    int m = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 4) m = std::max({m, (int)px[i], (int)px[i + 1], (int)px[i + 2]});
    return m;
}

// after the picture is in the back buffer, before the overlay; every half second until it has been seen to arrive
void screen_check(const Tex& t, int sx0, int sx1, int dx, int dy, int dw, int dh) {
    static bool done = false, told_black = false;
    static int blacks = 0;
    if (done || cnt.presents % 30 != 0) return;
    std::vector<uint8_t> src((size_t)t.w * t.h * 4), dst((size_t)dw * dh * 4);
    glGetTextureImage(t.name, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)src.size(), src.data());
    const int in = brightest(src);
    if (in < 48) {   // nothing to compare with: the game's picture itself is (nearly) black
        if (++blacks == 20 && !told_black) { told_black = true; rt_fact("video: screen check: the game's picture is black (gl error %x)", glGetError()); }
        return;
    }
    glReadPixels(dx, dy, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, dst.data());
    const int out = brightest(dst);
    const unsigned err = glGetError();
    if (out >= 8) {
        done = true;
        rt_fact("video: screen check: ok by %s (picture %d, window %d, gl error %x)", screen_by_shader ? "shader" : "blit", in, out, err);
    } else if (!screen_by_shader) {
        screen_by_shader = true;
        rt_fact("video: screen check: the picture does not reach the window (picture %d, window %d, gl error %x): drawing it instead", in, out, err);
    } else {
        done = true;
        rt_fact("video: screen check: the window stays black (picture %d, window %d, gl error %x)", in, out, err);
    }
}

void present() {
    ++cnt.presents;
    const bool interp = interp_on();
    if (opt.fps_cap > 0 && !interp) {   // a cap below what the game makes: the in-between frames are not shown (the game keeps its speed)
        static auto last = Clock::now() - std::chrono::seconds(1);
        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - last).count();
        if (dt < 0.92 / opt.fps_cap) return;
        last = now;
    }
    if (!interp) ++g_shown;
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    uint32_t xa = xfb_addr.load();
    auto it = xfbs.find(xa);
    if (it == xfbs.end()) it = xfbs.find(last_xfb);
    // No EFB copy to the XFB VI shows for a while: the CPU draws it (a movie
    // decoder writes YCbCr into it): show the guest's memory
    const Tex* shown = it != xfbs.end() ? &it->second : nullptr;
    // an XFB the CPU drew (a movie decoder): its guest memory changed since the GPU last copied to it (the GPU's
    // copies stay on the GPU, so a game that only waits, loading or holding a frame, keeps the GPU picture and never
    // shows a stale movie frame from that memory)
    bool cpu_drawn = xa >= 0x1000 && xa < 0x01800000 &&
                     (!xfb_mem_sum.count(xa) || xfb_mem_hash(xa) != xfb_mem_sum[xa]);
    if (cpu_drawn) {   // memory the game never wrote is all zero, which YCbCr decodes to green: show black
        size_t nbytes = (size_t)(xfb_stride.load() / 2) * std::clamp<uint32_t>(vi_lines.load(), 240, 576) * 2;
        const uint64_t* q = (const uint64_t*)(g_mem + virt(xa));
        // (a buffer with only a few stray words, like the last line the European disc leaves in one at start-up, is
        // not a picture either: the GPU's last picture stays, as with a buffer that is all zero)
        size_t nz = 0;
        for (size_t i = 0; i < nbytes / 8; ++i) nz += q[i] != 0;
        if (nz * 32 < nbytes / 8) cpu_drawn = false;
    }
    {
        static const bool prlog = std::getenv("WIIKIT_PRLOG") != nullptr;
        if (prlog) {
            size_t nb = (size_t)(xfb_stride.load() / 2) * std::clamp<uint32_t>(vi_lines.load(), 240, 576) * 2, nz = 0, first = 0, last = 0;
            const uint32_t* q = xa >= 0x1000 && xa + nb <= 0x01800000 ? (const uint32_t*)(g_mem + virt(xa)) : nullptr;
            for (size_t i = 0; q && i < nb / 4; ++i) if (q[i]) { if (!nz) first = i; last = i; ++nz; }
            std::fprintf(stderr, "present %llu xa %08x cpu %d known %d hash %016llx stride %u lines %u nonzero %zu rows %zu-%zu\n", (unsigned long long)cnt.presents, xa,
                         (int)cpu_drawn, (int)xfb_mem_sum.count(xa), (unsigned long long)xfb_mem_hash(xa), xfb_stride.load(), vi_lines.load(),
                         nz, nz ? first * 4 / std::max<uint32_t>(xfb_stride.load(), 1) : 0, nz ? last * 4 / std::max<uint32_t>(xfb_stride.load(), 1) : 0);
        }
    }
    // a new picture, or the one shown last time again (a 30 fps movie or scene is shown for two retraces): the
    // converted movie frame is kept, and interpolation keeps going between the two real pictures instead of
    // restarting on the repeat (that made motion move for one retrace and stop for the next)
    static uint64_t l_serial = ~0ull, l_hash = 0;
    static uint32_t l_xa = 0;
    static bool l_cpu = false;
    const uint64_t h_now = cpu_drawn ? xfb_mem_hash(xa) : 0;
    const bool fresh = cpu_drawn != l_cpu || (cpu_drawn ? (h_now != l_hash || xa != l_xa) : (xfb_serial != l_serial || xa != l_xa));
    l_cpu = cpu_drawn; l_hash = h_now; l_serial = xfb_serial; l_xa = xa;
    if (fresh) rt_frame_shown();   // a NEW picture: a frozen game still has its last one redrawn
    if (cpu_drawn && fresh) {
        int w = (int)(xfb_stride.load() / 2), h = (int)std::clamp<uint32_t>(vi_lines.load(), 240, 576);
        static std::vector<uint8_t> rgba;
        rgba.resize((size_t)w * h * 4);
        const uint8_t* src = g_mem + virt(xa);
        auto clamp8 = [](float v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
        for (int i = 0; i < w * h / 2; ++i) {
            // a word the game never wrote (all zero) would decode to green, and the last line holds stray data on
            // some discs (the European one at start-up): both are shown black
            if ((src[4 * i] | src[4 * i + 1] | src[4 * i + 2] | src[4 * i + 3]) == 0 || i >= (h - 1) * w / 2) {
                uint8_t* o = &rgba[(size_t)i * 8];
                std::memset(o, 0, 8); o[3] = o[7] = 255;
                continue;
            }
            float y0 = src[4 * i] - 16.f, u = src[4 * i + 1] - 128.f, y1 = src[4 * i + 2] - 16.f, v = src[4 * i + 3] - 128.f;
            float rr = 1.596f * v, gg = -0.392f * u - 0.813f * v, bb = 2.017f * u;
            uint8_t* o = &rgba[(size_t)i * 8];
            o[0] = clamp8(1.164f * y0 + rr); o[1] = clamp8(1.164f * y0 + gg); o[2] = clamp8(1.164f * y0 + bb); o[3] = 255;
            o[4] = clamp8(1.164f * y1 + rr); o[5] = clamp8(1.164f * y1 + gg); o[6] = clamp8(1.164f * y1 + bb); o[7] = 255;
        }
        ensure_tex(cpu_xfb, w, h, 1);
        glTextureSubImage2D(cpu_xfb.name, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }
    if (cpu_drawn) shown = &cpu_xfb;
    if (interp) {   // the picture is kept; the renderer's loop shows the in-between ones
        if (shown && (fresh || !ip.have_cur)) { interp_new_frame(*shown, cpu_drawn || !shown->wide, !cpu_drawn && !shown->wide); ip.dump_pending = opt.dump_dir && dump_due(); }
        achieve_frame();
        return;
    }
    if (shown && ww > 0 && wh > 0) {
        const Tex& t = *shown;
        const bool crop = !cpu_drawn && !t.wide;                 // a 4:3 picture: the middle 3/4 of the EFB, pillarboxed
        Rect r = picture_rect((float)ww, (float)wh, cpu_drawn || crop);
        int sx0 = crop ? t.w / 8 : 0, sx1 = crop ? t.w - t.w / 8 : t.w;
        int dx = (int)std::lround(r.x), dy = (int)std::lround(r.y);
        int dw = (int)std::lround(r.w), dh = (int)std::lround(r.h);
        screen_draw(t, sx0, sx1, dx, dy, dw, dh);
        if (dw > 0 && dh > 0) screen_check(t, sx0, sx1, dx, dy, dw, dh);
    }
    achieve_frame();
    ov_draw(ww, wh);
    if (opt.dump_dir && dump_due() && ww > 0 && wh > 0) {
        std::vector<uint8_t> px((size_t)ww * wh * 4), flip(px.size());   // the window, as shown
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < wh; ++y)
            std::memcpy(&flip[(size_t)y * ww * 4], &px[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        char name[64];
        std::snprintf(name, sizeof name, "/frame_%06llu.png", (unsigned long long)cnt.presents);
        write_png(std::string(opt.dump_dir) + name, ww, wh, flip.data());
    }
    SDL_GL_SwapWindow(win);
}

void setup() {
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDisable(GL_DITHER);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glCreateTextures(GL_TEXTURE_2D, 1, &efb_col);
    glTextureStorage2D(efb_col, 1, GL_RGBA8, EFB_W * S, EFB_H * S);
    glCreateTextures(GL_TEXTURE_2D, 1, &efb_dep);
    glTextureStorage2D(efb_dep, 1, GL_DEPTH_COMPONENT32F, EFB_W * S, EFB_H * S);
    for (GLuint t : {efb_col, efb_dep}) {
        glTextureParameteri(t, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(t, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glCreateFramebuffers(1, &efb_fbo);
    glNamedFramebufferTexture(efb_fbo, GL_COLOR_ATTACHMENT0, efb_col, 0);
    glNamedFramebufferTexture(efb_fbo, GL_DEPTH_ATTACHMENT, efb_dep, 0);
    if (glCheckNamedFramebufferStatus(efb_fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        rt_die("video: the EFB framebuffer is incomplete");
    glCreateFramebuffers(1, &copy_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glCreateBuffers(1, &vbo);
    const GLbitfield map = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(vbo, VBO_CAP, nullptr, map);
    vbo_ptr = static_cast<uint8_t*>(glMapNamedBufferRange(vbo, 0, VBO_CAP, map));
    if (!vbo_ptr) rt_die("video: the vertex buffer cannot be mapped");
    std::vector<uint32_t> qi;
    for (uint32_t k = 0; k < 0x10000 / 4; ++k)
        for (uint32_t d : {0u, 1u, 2u, 0u, 2u, 3u}) qi.push_back(4 * k + d);
    glCreateBuffers(1, &quad_ibo);
    glNamedBufferStorage(quad_ibo, qi.size() * 4, qi.data(), 0);
    glCreateVertexArrays(1, &vao);
    glCreateVertexArrays(1, &empty_vao);
    glVertexArrayVertexBuffer(vao, 0, vbo, 0, sizeof(GVtx));
    glVertexArrayElementBuffer(vao, quad_ibo);
    struct A { GLuint loc; int n; GLenum type; bool norm, integer; size_t off; };
    const A attrs[] = {{0, 3, GL_FLOAT, false, false, offsetof(GVtx, pos)},
                       {1, 3, GL_FLOAT, false, false, offsetof(GVtx, nrm)},
                       {2, 3, GL_FLOAT, false, false, offsetof(GVtx, bin)},
                       {3, 3, GL_FLOAT, false, false, offsetof(GVtx, tan)},
                       {4, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col)},
                       {5, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col) + 4},
                       {6, 4, GL_FLOAT, false, false, offsetof(GVtx, tc)},
                       {7, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 16},
                       {8, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 32},
                       {9, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 48},
                       {10, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx)},
                       {11, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 4},
                       {12, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 8}};
    for (const A& a : attrs) {
        glEnableVertexArrayAttrib(vao, a.loc);
        if (a.integer) glVertexArrayAttribIFormat(vao, a.loc, a.n, a.type, (GLuint)a.off);
        else glVertexArrayAttribFormat(vao, a.loc, a.n, a.type, a.norm, (GLuint)a.off);
        glVertexArrayAttribBinding(vao, a.loc, 0);
    }
    glBindVertexArray(vao);

    glCreateBuffers(1, &xf_ubo);
    glNamedBufferStorage(xf_ubo, sizeof xf, nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, xf_ubo);
    glCreateBuffers(1, &ps_ubo);
    glNamedBufferStorage(ps_ubo, sizeof(PSUniforms), nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, ps_ubo);
    glCreateSamplers(8, samplers);

    copy_prog = link(FULLSCREEN_VS, COPY_FS);
    if (!copy_prog) rt_die("video: the EFB copy program does not build");
    copy_rect_loc = glGetUniformLocation(copy_prog, "u_rect");
    copy_mode_loc = glGetUniformLocation(copy_prog, "u_mode");
}

}  // namespace

// ---- the game's side ------------------------------------------------------------------------------
bool video_enabled() { return opt.enabled; }
void video_configure(const VideoOptions& o) { opt = o; S = std::max(1, o.scale); }

VideoPerf g_vperf;
bool g_vperf_on = std::getenv("WIIKIT_PERF") != nullptr;

bool video_submit(std::vector<uint8_t>& rec, int frames, int wait_ms) {
    auto t0 = Clock::now();
    std::unique_lock<std::mutex> lk(qmx);
    // frames in flight: each one queued is 33 ms more between what the game
    // decides and what is seen, and one less the game and the renderer can
    // work on side by side
    auto room = [] { return q_frames < opt.frames_ahead && q.size() < 256; };
    bool ok = true;
    if (wait_ms < 0) q_space.wait(lk, room);
    else ok = q_space.wait_for(lk, std::chrono::milliseconds(wait_ms), room);
    if (g_vperf_on) g_vperf.wait += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
    if (!ok) return false;
    q.push_back(Chunk{std::move(rec), frames});
    q_frames += frames;
    // a buffer the renderer is done with, capacity and pages kept: fresh
    // allocations of megabytes a frame cost page faults and copies as they grow
    if (!spare.empty()) {
        rec = std::move(spare.back());
        spare.pop_back();
    } else {
        rec = std::vector<uint8_t>();
        rec.reserve(2u << 20);
    }
    lk.unlock();
    if (wake) SDL_SignalSemaphore(wake);
    return true;
}

bool video_efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_argb = &argb;
    rb_z = &z;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        q.push_back(Chunk{{}, 0, true});
    }
    if (wake) SDL_SignalSemaphore(wake);
    // the console's CPU takes its interrupts while it waits: so does this wait
    while (!rb_ready) {
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

bool video_copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_rgba = &rgba;
    rb_w = w;
    rb_h = h;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        q.push_back(Chunk{{}, 0, true, addr});
    }
    if (wake) SDL_SignalSemaphore(wake);
    while (!rb_ready) {                              // taking interrupts meanwhile, as video_efb_read
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

void video_set_xfb(uint32_t a) { xfb_addr.store(a); }
void video_set_stride(uint32_t b) { if (b >= 64) xfb_stride.store(b); }
void video_set_lines(uint32_t n) { vi_lines.store(n); }
std::atomic<bool> want_relative{false};
std::mutex motion_mx;
float motion_x = 0, motion_y = 0;
void video_set_relative_mouse(bool on) { want_relative = on; }
void video_take_mouse_motion(float& dx, float& dy) {
    std::lock_guard<std::mutex> lk(motion_mx);
    dx = motion_x; dy = motion_y;
    motion_x = motion_y = 0;
}

PadState video_pad() {
    std::lock_guard<std::mutex> lk(pad_mx);
    return pad;
}
ClassicState video_classic(int chan) {
    std::lock_guard<std::mutex> lk(pad_mx);
    return chan >= 0 && chan < 4 ? classic[chan] : ClassicState{};
}
void video_set_rumble(int chan, bool on) {
    if (chan >= 0 && chan < 4) rumble_want[chan] = on;
}
void video_retrace() {
    retraces.fetch_add(1);
    if (wake) SDL_SignalSemaphore(wake);
}

// ---- the window --------------------------------------------------------------------------------
void video_run(const char* title) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) rt_die("video: SDL_Init: %s", SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    bool debug = std::getenv("WIIKIT_GLDEBUG") != nullptr;
    if (debug) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
    // 720 lines at the screen's shape unless --window says otherwise;
    // fullscreen is SDL's borderless one at the desktop's mode: the other
    // windows stay, and the picture keeps its shape with bars at the sides
    int w0 = opt.window_w ? opt.window_w : (opt.widescreen ? 1280 : 960), h0 = opt.window_h ? opt.window_h : 720;
    SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    if (opt.fullscreen) wflags |= SDL_WINDOW_FULLSCREEN;
    win = SDL_CreateWindow(title, w0, h0, wflags);
    if (!win) rt_die("video: SDL_CreateWindow: %s", SDL_GetError());
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) rt_die("video: no OpenGL 4.5 context: %s", SDL_GetError());
    SDL_GL_MakeCurrent(win, ctx);
    SDL_GL_SetSwapInterval(opt.vsync ? 1 : 0);   // else VI paces the presents
    if (!gl_load()) rt_die("video: OpenGL functions missing");
    rt_fact("video: %s, %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
    if (debug) glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    glDebugMessageCallback(gl_debug, nullptr);   // always: the driver's errors belong in a report (gl_debug limits them)
    if (debug) glEnable(GL_DEBUG_OUTPUT);
    log_window();
    rt_watch_start();
    wake = SDL_CreateSemaphore(0);
    load_keys(opt.keys.empty() ? std::string("keys.txt") : opt.keys);
    if (opt.face >= 0) face_by_label = opt.face != 0;
    glyphs_init(opt.button_icons, face_by_label);
    ov_load_binds();
    if (opt.scale <= 0) {
        // enough EFB lines for the screen's height at the window's first
        // size: 3 for 1080 or 1440 lines, 2 for 720
        int ww = 0, wh = 0;
        SDL_GetWindowSizeInPixels(win, &ww, &wh);
        float aspect = opt.widescreen ? 16.0f / 9 : 4.0f / 3;
        float sh = std::min((float)wh, (float)ww / aspect);
        S = std::clamp((int)std::ceil(sh / 480 - 0.01f), 1, 4);
        // an integrated Intel GPU (HD/UHD/Iris/Xe, Arc 130T-140V; not the discrete Arc A/B cards) shares memory with
        // the CPU: 3x or 4x is too much for it, so Auto stops at 2x (the F1 menu or the ini can still ask for more)
        std::string gpu = (const char*)glGetString(GL_RENDERER);
        bool intel = gpu.find("Intel") != std::string::npos;
        bool discrete = gpu.find("Arc(TM) A") != std::string::npos || gpu.find("Arc(TM) B") != std::string::npos;
        if (intel && !discrete && S > 2) { S = 2; rt_log("video: integrated Intel graphics: Auto resolution limited to 2x"); }
    }
    rt_fact("video: internal resolution x%d (EFB %d x %d)", S, EFB_W * S, EFB_H * S);
    setup();
    warm_start();

    auto t0 = Clock::now(), t_title = t0;
    uint64_t frames_then = 0, presents_then = 0, shown_then = 0;
    uint32_t seen = retraces.load();
    std::string base_title = title;
    for (;;) {
        SDL_Event e;
        bool quit = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) quit = true;
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) log_window();
            if (e.type == SDL_EVENT_WINDOW_MINIMIZED) rt_log("video: window minimised");
            if (e.type == SDL_EVENT_WINDOW_RESTORED) rt_log("video: window restored");
            if (ov_event(e)) continue;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) pad_removed(e.gdevice.which);
            // F11 or Alt+Enter: fullscreen and back
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.scancode == SDL_SCANCODE_F11 ||
                 ((e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) &&
                  (e.key.mod & SDL_KMOD_ALT))))
                SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
            // F12: the next frame's GX commands to a file (debugging, as WIIKIT_GXTRACE)
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F12 && !e.key.repeat)
                gx_trace_next_frame();
        }
        ov_poll();
        if (ov_quit) quit = true;
        auto now = Clock::now();
        if (opt.quit_after > 0 && std::chrono::duration<double>(now - t0).count() > opt.quit_after) quit = true;
        // closing: a state still being written is finished first
        static Clock::time_point closing{};
        if (quit && closing == Clock::time_point{}) closing = now;
        if (closing != Clock::time_point{} && (!savestate_busy() || now - closing > std::chrono::seconds(3))) {
            rt_log("video: %llu frames, %llu presents, %llu shown, %llu draws, %llu programs (%llu linked, %llu from the shader cache)",
                   (unsigned long long)cnt.frames, (unsigned long long)cnt.presents, (unsigned long long)g_shown.load(),
                   (unsigned long long)cnt.draws, (unsigned long long)cnt.programs,
                   (unsigned long long)cnt.linked, (unsigned long long)cnt.cached);
            gx_report();
            rt_end(ov_quit ? "quit from the menu" : "window closed (or test run time over)");
            std::fflush(stdout);
            std::_Exit(0);
        }
        update_pad();
        {
            bool rel = want_relative && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS);
            if (rel != SDL_GetWindowRelativeMouseMode(win)) SDL_SetWindowRelativeMouseMode(win, rel);
            float dx = 0, dy = 0;
            SDL_GetRelativeMouseState(&dx, &dy);
            if (rel) {
                std::lock_guard<std::mutex> lk(motion_mx);
                motion_x += dx; motion_y += dy;
            }
        }
        if (now - t_title >= std::chrono::seconds(1)) {
            double s = std::chrono::duration<double>(now - t_title).count();
            char buf[256];
            // the rate the picture changes at: presents, not GX frames (a movie is written into the XFB by the CPU and
            // makes no GX frames, which the counter used to show as 0 fps)
            ov_fps = (double)(g_shown.load() - shown_then) / s;
            std::snprintf(buf, sizeof buf, "%s  |  %.1f fps", base_title.c_str(), ov_fps);
            SDL_SetWindowTitle(win, buf);
            if (g_vperf_on && cnt.frames > frames_then) {
                double f = (double)(cnt.frames - frames_then);
                auto ms = [&](std::atomic<uint64_t>& a) { return (double)a.exchange(0) / 1e6 / f; };
                double vtx = ms(g_vperf.vtx), tex = ms(g_vperf.tex), wait = ms(g_vperf.wait), draw = ms(g_vperf.draw),
                       pres = ms(g_vperf.present);
                rt_log("perf: %.1f fps; frame %.1f ms; game thread: vertices %.1f, textures %.1f, waiting for the renderer %.1f; "
                       "renderer %.1f, presenting %.1f ms", f / s, 1000.0 * s / f, vtx, tex, wait, draw, pres);
            }
            frames_then = cnt.frames;
            presents_then = cnt.presents;
            shown_then = g_shown.load();
            t_title = now;
        }
        warm_poll();
        bool busy = false;
        for (int k = 0; k < 16; ++k) {
            Chunk c;
            {
                std::lock_guard<std::mutex> lk(qmx);
                if (q.empty()) break;
                c = std::move(q.front());
                q.pop_front();
            }
            if (c.readback) { if (c.copy) copy_readback(c.copy); else efb_readback(); busy = true; continue; }
            auto te = Clock::now();
            exec(c.data);
            if (g_vperf_on) g_vperf.draw += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - te).count();
            {
                std::lock_guard<std::mutex> lk(qmx);
                q_frames -= c.frames;
                c.data.clear();
                if (spare.size() < 16) spare.push_back(std::move(c.data));
            }
            q_space.notify_all();
            busy = true;
            if (retraces.load() != seen) break;
        }
        uint32_t r = retraces.load();
        if (r != seen) {
            seen = r;
            auto tp = Clock::now();
            present();
            if (g_vperf_on) g_vperf.present += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - tp).count();
            busy = true;
        }
        if (interp_pump()) busy = true;
        if (!busy) SDL_WaitSemaphoreTimeout(wake, interp_active ? 1 : 5);
    }
}
