// Recompful Joe 2 (Linux): the program the player starts. Same command line as the Windows app.cpp:
//   (no arguments)        play; if the game is not built yet, say so
//   --prepare --game=DISC build the game from the player's disc: prints "progress 0..1 text" lines,
//                         "wrong-input game why" for a wrong disc
//   --check               exit 0 when the game is built for this version, 3 when it is not
//   --data DIR            data folder (else RECOMPLAUNCHER_DATA, else $XDG_DATA_HOME/recompful-joe-2, else ./data next to the exe)
//   anything else         passed to the runtime (--fullscreen, --scale N, ...)
// A first argument that is a folder runs the runtime directly (development).
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>
#include <execinfo.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int wiiboot_main(int argc, char** argv);

#define RECOMPFUL_VERSION "1.0"

namespace {

typedef std::string S;

S where(void* a) {   // "recompful.so+0x1234": which module, and where in it (file names only, no folders)
    Dl_info di;
    char out[512];
    if (dladdr(a, &di) && di.dli_fname) {
        const char* b = std::strrchr(di.dli_fname, '/');
        std::snprintf(out, sizeof out, "%s+0x%llx", b ? b + 1 : di.dli_fname, (unsigned long long)((char*)a - (char*)di.dli_fbase));
    } else std::snprintf(out, sizeof out, "%p", a);
    return out;
}

void crash_handler(int sig, siginfo_t* si, void*) {
    static volatile sig_atomic_t once = 0;
    if (once) _exit(128 + sig);
    once = 1;
    std::fprintf(stderr, "\n==== CRASH ====\nRecompful Joe 2 " RECOMPFUL_VERSION ": signal %d (%s)", sig, strsignal(sig));
    if (sig == SIGSEGV || sig == SIGBUS) std::fprintf(stderr, " at address %p", si->si_addr);
    std::fprintf(stderr, "\n");
    void* st[48];
    int n = backtrace(st, 48);
    for (int i = 0; i < n; ++i) std::fprintf(stderr, "  #%d %s\n", i, where(st[i]).c_str());
    std::fprintf(stderr, "==== END CRASH (attach this file to the issue) ====\n");
    std::fflush(stderr);
    signal(sig, SIG_DFL);
    raise(sig);
}
void install_crash_handler() {
    struct sigaction sa{};
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(s, &sa, nullptr);
}

void write_header(const S& data) {   // first lines of run.log: what a developer asks for first
    struct sysinfo si{};
    sysinfo(&si);
    char kern[256] = "Linux";
    if (FILE* f = std::fopen("/proc/sys/kernel/osrelease", "r")) { if (std::fgets(kern, sizeof kern, f)) kern[std::strcspn(kern, "\n")] = 0; std::fclose(f); }
    std::fprintf(stderr, "Recompful Joe 2 " RECOMPFUL_VERSION " | Linux %s | %ld logical CPUs | %llu MB RAM\n", kern, sysconf(_SC_NPROCESSORS_ONLN),
                 (unsigned long long)((uint64_t)si.totalram * si.mem_unit >> 20));
    if (FILE* f = std::fopen((data + "/recompful.ini").c_str(), "rb")) {   // the settings (no paths in them)
        char line[256];
        std::fprintf(stderr, "settings:");
        while (std::fgets(line, sizeof line, f)) {
            S l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (!l.empty() && l.find('/') == S::npos) std::fprintf(stderr, " [%s]", l.c_str());
        }
        std::fprintf(stderr, "\n");
        std::fclose(f);
    }
    std::fflush(stderr);
}

bool exists(const S& p) { return access(p.c_str(), F_OK) == 0; }

S exe_dir() {
    char b[4096];
    ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    S p(b, n > 0 ? n : 0);
    return p.substr(0, p.find_last_of('/'));
}
// the folder holding vj/setup.py: next to the exe when installed, or up the tree when run from build/linux in a checkout
S find_root(const S& inst) {
    S d = inst;
    for (int i = 0; i < 4 && !d.empty(); ++i) {
        if (exists(d + "/vj/setup.py")) return d;
        d = d.substr(0, d.find_last_of('/'));
    }
    return inst;
}
S env(const char* k) { const char* v = std::getenv(k); return v ? v : ""; }
S data_dir(const S& inst, const S& arg) {
    if (!arg.empty()) return arg;
    S e = env("RECOMPLAUNCHER_DATA");
    if (!e.empty()) return e;
    return inst + "/data";
}
void make_dirs(const S& p) {
    for (size_t i = 1; i <= p.size(); ++i)
        if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0777);
}

// Runs a child with stdout+stderr merged, handing each line to on_line; returns its exit code.
template <class F>
int run_hidden(const std::vector<S>& argv, const S& cwd, F on_line) {
    int pp[2];
    if (pipe(pp)) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pp[0]); close(pp[1]); return -1; }
    if (pid == 0) {
        int nul = open("/dev/null", O_RDONLY);
        dup2(nul, 0); dup2(pp[1], 1); dup2(pp[1], 2);
        close(pp[0]); close(pp[1]);
        if (!cwd.empty() && chdir(cwd.c_str())) _exit(127);
        std::vector<char*> av;
        for (auto& s : argv) av.push_back(const_cast<char*>(s.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    close(pp[1]);
    S buf;
    char tmp[4096];
    ssize_t n;
    while ((n = read(pp[0], tmp, sizeof tmp)) > 0) {
        buf.append(tmp, n);
        size_t nl;
        while ((nl = buf.find('\n')) != S::npos) {
            S ln = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            while (!ln.empty() && ln.back() == '\r') ln.pop_back();
            on_line(ln);
        }
    }
    if (!buf.empty()) on_line(buf);
    close(pp[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

std::vector<S> python_cmd(const S& inst, const S& data, const std::vector<S>& extra) {
    std::vector<S> v = {"python3", "-X", "utf8", "-B", inst + "/vj/setup.py", "--data", data};
    v.insert(v.end(), extra.begin(), extra.end());
    return v;
}

bool is_ready(const S& inst, const S& data) {
    return run_hidden(python_cmd(inst, data, {"--check"}), inst, [](const S&) {}) == 0;
}

void out(const S& s) { std::fputs((s + "\n").c_str(), stdout); std::fflush(stdout); }

int prepare(const S& inst, const S& data, const S& game, bool force) {
    make_dirs(data);
    S step = "Starting", log, why;
    double frac = 0;
    int bad = 0;
    auto emit = [&] { char b[32]; std::snprintf(b, sizeof b, "%.3f", frac); out(S("progress ") + b + " " + step); };
    emit();
    std::vector<S> extra;
    if (!(game.empty() || game == "none")) { extra.push_back("--iso"); extra.push_back(game); }
    if (force) extra.push_back("--force");
    int rc = run_hidden(python_cmd(inst, data, extra), inst, [&](const S& ln) {
        log += ln + "\n";
        if (ln.rfind("STEP ", 0) == 0) { step = ln.substr(5); emit(); }
        else if (ln.rfind("PROGRESS ", 0) == 0) { frac = std::atoi(ln.c_str() + 9) / 100.0; if (ln == "PROGRESS 100" && step == "Starting") step = "Already built"; emit(); }
        else if (ln.rfind("WRONG ", 0) == 0) { bad = 1; why = ln.substr(6); }
        else if (ln.rfind("ERROR ", 0) == 0) why = ln.substr(6);
    });
    if (FILE* f = std::fopen((data + "/setup.log").c_str(), "wb")) { std::fwrite(log.data(), 1, log.size(), f); std::fclose(f); }
    if (rc == 0) { frac = 1; out("progress 1 " + S(step == "Starting" ? "Done" : step == "Already built" ? "Already built" : "Ready to play")); return 0; }
    if (bad) { out("wrong-input game " + why); return 2; }
    S m = why.empty() ? "Setup failed. See setup.log in the data folder." : why;
    out(m);
    std::fprintf(stderr, "%s\n", m.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<S> a(argv, argv + argc);
    if (a.size() >= 2 && a[1][0] != '-') return wiiboot_main(argc, argv);   // development: the first argument is the extracted game folder
    const S exeDir = exe_dir(), inst = find_root(exeDir);   // inst: where vj/, wiikit/ and tools/ live
    S dataArg, game;
    bool doPrepare = false, doCheck = false, force = false, dumpTex = false;
    std::vector<S> rest;
    for (size_t i = 1; i < a.size(); ++i) {
        const S& s = a[i];
        if (s == "--prepare") doPrepare = true;
        else if (s == "--check") doCheck = true;
        else if (s == "--launcher") { std::fprintf(stderr, "There is no graphical launcher on Linux: use --prepare --game=DISC, then run without arguments.\n"); return 1; }
        else if (s == "--force") force = true;
        else if (s == "--dump-textures") dumpTex = true;
        else if (s.rfind("--game=", 0) == 0) game = s.substr(7);
        else if (s == "--game" && i + 1 < a.size()) game = a[++i];
        else if (s.rfind("--data=", 0) == 0) dataArg = s.substr(7);
        else if (s == "--data" && i + 1 < a.size()) dataArg = a[++i];
        else rest.push_back(s);
    }
    const S data = data_dir(exeDir, dataArg);
    if (doCheck) return is_ready(inst, data) ? 0 : 3;
    if (doPrepare) return prepare(inst, data, game, force);
    if (!is_ready(inst, data)) {
        std::fprintf(stderr, "The game is not built yet. Run: \"%s/recompful-joe-2\" --prepare --game=<your disc image>\n", inst.c_str());
        return 1;
    }
    make_dirs(data);
    if (dumpTex) {
        make_dirs(data + "/texdump");
        setenv("WIIKIT_TEXDUMP", (data + "/texdump").c_str(), 1);
        setenv("WIIKIT_TEXDUMP_MIN", "256", 1);
    }
    {   // a keys.txt from before the current default map (no version line) is kept as keys.old.txt and replaced
        S kp = data + "/keys.txt";
        if (FILE* kf = std::fopen(kp.c_str(), "rb")) {
            char head[256] = {};
            size_t n = fread(head, 1, sizeof head - 1, kf);
            fclose(kf);
            if (!strstr(S(head, n).c_str(), "keys-version: 3")) rename(kp.c_str(), (data + "/keys.old.txt").c_str());
        }
    }
    if (!exists(data + "/keys.txt") && exists(inst + "/keys.txt")) {   // default key map; never overwrites
        if (FILE* in = std::fopen((inst + "/keys.txt").c_str(), "rb")) {
            if (FILE* o = std::fopen((data + "/keys.txt").c_str(), "wb")) {
                char b[4096]; size_t n;
                while ((n = fread(b, 1, sizeof b, in)) > 0) fwrite(b, 1, n, o);
                fclose(o);
            }
            fclose(in);
        }
    }
    if (chdir(data.c_str())) return 1;
    // like the Windows build: the log always goes to a file, crash reports need it
    if (!freopen((data + "/run.log").c_str(), "wb", stdout)) return 1;
    if (!freopen((data + "/run.log").c_str(), "ab", stderr)) return 1;
    setvbuf(stdout, nullptr, _IOLBF, 0);   // a log on a file is block-buffered by default: a crash or kill would lose the end of it
    setvbuf(stderr, nullptr, _IOLBF, 0);
    install_crash_handler();
    write_header(data);
    if (std::getenv("RECOMPFUL_CRASHTEST")) *(volatile int*)nullptr = 1;
    std::vector<S> u = {exeDir + "/recompful-joe-2", data + "/orig", "--module", data + "/recompful.so", "--symbols", data + "/symbols.tsv",
                        "--fonts", inst + "/tools/dolphin-sys"};
    for (auto& w : rest) u.push_back(w);
    std::vector<char*> av;
    for (auto& s : u) av.push_back(s.data());
    return wiiboot_main((int)av.size(), av.data());
}
