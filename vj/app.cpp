// Recompful Joe 2.exe: the program the player starts.
//   (no arguments)        play; if the game is not built yet, open the launcher
//   --prepare --game=DISC build the game from the player's disc (RecompLauncher / launcher): prints
//                         "progress 0..1 text" lines, "wrong-input game why" for a wrong disc
//   --check               exit 0 when the game is built for this version, 3 when it is not
//   --launcher            open the launcher
//   --data DIR            data folder (else RECOMPLAUNCHER_DATA, else the "data" folder next to the exe)
//   anything else         passed to the runtime (--fullscreen, --scale N, ...)
// A first argument that is a folder runs the runtime directly (development).
// Windows subsystem: no console window ever; the runtime's log goes to <data>/run.log.
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int wiiboot_main(int argc, char** argv);
#include "achieve.h"

#define RECOMPFUL_VERSION "1.1"

// Laptops with two GPUs: these two names, exported by the exe, tell the NVIDIA and AMD drivers to run the game on
// the fast one. Without them Windows starts an OpenGL program on the integrated GPU.
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
extern "C" __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

namespace {

// ---- reports: what a player attaches to a GitHub issue (RecompLauncher sends the newest .log in the data folder) ----
// No user names or folders go into the log: modules are printed by file name only.
std::string where(void* a) {   // "recompful.dll+0x1234": which module, and where in it
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    char out[MAX_PATH + 32];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m)) {
        GetModuleFileNameA(m, path, MAX_PATH);
        const char* b = std::strrchr(path, '\\');
        std::snprintf(out, sizeof out, "%s+0x%llx", b ? b + 1 : path, (unsigned long long)((char*)a - (char*)m));
    } else std::snprintf(out, sizeof out, "%p", a);
    return out;
}

LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    std::fprintf(stderr, "\n==== CRASH ====\nRecompful Joe 2 " RECOMPFUL_VERSION ": exception 0x%08lX at %s\n", r->ExceptionCode, where(r->ExceptionAddress).c_str());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        std::fprintf(stderr, "%s address 0x%llx\n", r->ExceptionInformation[0] == 0 ? "read of" : r->ExceptionInformation[0] == 1 ? "write to" : "execute of",
                     (unsigned long long)r->ExceptionInformation[1]);
    void* st[48];
    USHORT n = CaptureStackBackTrace(0, 48, st, nullptr);
    for (USHORT i = 0; i < n; ++i) std::fprintf(stderr, "  #%u %s\n", (unsigned)i, where(st[i]).c_str());
    std::fprintf(stderr, "==== END CRASH (attach this file to the issue) ====\n");
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;   // the process ends with the exception code; the launcher shows the crash report
}

void write_header(const std::wstring& data) {   // first lines of run.log: what a developer asks for first
    OSVERSIONINFOW v = {sizeof v};
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
    if (auto f = (RtlGetVersionFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    MEMORYSTATUSEX ms = {sizeof ms};
    GlobalMemoryStatusEx(&ms);
    std::fprintf(stderr, "Recompful Joe 2 " RECOMPFUL_VERSION " | Windows %lu.%lu build %lu | %lu logical CPUs | %llu MB RAM\n",
                 v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, si.dwNumberOfProcessors, (unsigned long long)(ms.ullTotalPhys >> 20));
    FILE* f = nullptr;   // the settings (no paths in them), so a report shows what the player had
    _wfopen_s(&f, (data + L"\\recompful.ini").c_str(), L"rb");
    if (f) {
        char line[256];
        std::fprintf(stderr, "settings:");
        while (std::fgets(line, sizeof line, f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (!l.empty() && l.find('\\') == std::string::npos) std::fprintf(stderr, " [%s]", l.c_str());
        }
        std::fprintf(stderr, "\n");
        std::fclose(f);
    }
    std::fflush(stderr);
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring exe_dir() {
    wchar_t b[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 2);
    std::wstring p(b, n);
    return p.substr(0, p.find_last_of(L"\\/"));
}
std::wstring env(const wchar_t* k) {
    wchar_t b[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(k, b, MAX_PATH * 2);
    return n && n < MAX_PATH * 2 ? std::wstring(b, n) : L"";
}
std::wstring data_dir(const std::wstring& inst, const std::wstring& arg) {
    if (!arg.empty()) return arg;
    std::wstring e = env(L"RECOMPLAUNCHER_DATA");
    if (!e.empty()) return e;
    return inst + L"\\data";
}
void make_dirs(const std::wstring& p) {
    for (size_t i = 3; i <= p.size(); ++i)
        if (i == p.size() || p[i] == L'\\' || p[i] == L'/') CreateDirectoryW(p.substr(0, i).c_str(), nullptr);
}

// Runs a hidden child, handing each line of its output to on_line; returns its exit code.
template <class F>
int run_hidden(std::wstring cmd, const std::wstring& cwd, F on_line) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul; si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    CloseHandle(wr); CloseHandle(nul);
    if (!ok) { CloseHandle(rd); return -1; }
    std::string buf;
    char tmp[4096];
    DWORD n;
    while (ReadFile(rd, tmp, sizeof tmp, &n, nullptr) && n) {
        buf.append(tmp, n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string ln = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            while (!ln.empty() && (ln.back() == '\r')) ln.pop_back();
            on_line(ln);
        }
    }
    if (!buf.empty()) on_line(buf);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
    return (int)code;
}

std::wstring python_cmd(const std::wstring& inst, const std::wstring& data, const std::wstring& extra) {
    return L"\"" + inst + L"\\python\\python.exe\" -X utf8 -B \"" + inst + L"\\vj\\setup.py\" --data \"" + data + L"\" " + extra;
}

bool is_ready(const std::wstring& inst, const std::wstring& data) {
    return run_hidden(python_cmd(inst, data, L"--check"), inst, [](const std::string&) {}) == 0;
}

void out(const std::string& s) { std::fputs((s + "\n").c_str(), stdout); std::fflush(stdout); }

int prepare(const std::wstring& inst, const std::wstring& data, const std::wstring& game, bool force) {
    make_dirs(data);
    std::string step = "Starting", log;
    double frac = 0;
    int bad = 0;
    std::string why;
    auto emit = [&] { char b[32]; std::snprintf(b, sizeof b, "%.3f", frac); out(std::string("progress ") + b + " " + step); };
    emit();
    std::wstring extra = (game.empty() || game == L"none" ? L"" : L"--iso \"" + game + L"\"") + (force ? L" --force" : L"");
    int rc = run_hidden(python_cmd(inst, data, extra), inst, [&](const std::string& ln) {
        log += ln + "\n";
        if (ln.rfind("STEP ", 0) == 0) { step = ln.substr(5); emit(); }
        else if (ln.rfind("PROGRESS ", 0) == 0) { frac = std::atoi(ln.c_str() + 9) / 100.0; if (ln == "PROGRESS 100" && step == "Starting") step = "Already built"; emit(); }
        else if (ln.rfind("WRONG ", 0) == 0) { bad = 1; why = ln.substr(6); }
        else if (ln.rfind("ERROR ", 0) == 0) why = ln.substr(6);
    });
    {   // keep the setup's text for support
        FILE* f = _wfopen((data + L"\\setup.log").c_str(), L"wb");
        if (f) { std::fwrite(log.data(), 1, log.size(), f); std::fclose(f); }
    }
    if (rc == 0) { frac = 1; out("progress 1 " + std::string(step == "Starting" ? "Done" : step == "Already built" ? "Already built" : "Ready to play")); return 0; }
    if (bad) { out("wrong-input game " + why); return 2; }
    // the player sees the last lines printed: the reason goes last
    std::string m = why.empty() ? "Setup failed. See setup.log in the data folder." : why;
    out(m);
    std::fprintf(stderr, "%s\n", m.c_str());
    return 1;
}

bool start_launcher(const std::wstring& inst) {
    std::wstring l = inst + L"\\Recompful Joe 2 Launcher.exe";
    if (!exists(l)) return false;
    return (INT_PTR)ShellExecuteW(nullptr, L"open", l.c_str(), nullptr, inst.c_str(), SW_SHOWNORMAL) > 32;
}

}  // namespace

int main(int, char**) {
    int wargc = 0;
    wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::wstring> a(wargv, wargv + wargc);
    LocalFree(wargv);
    // development: the first argument is the extracted game folder
    if (a.size() >= 2 && a[1][0] != L'-') {
        std::vector<std::string> u;
        for (auto& w : a) u.push_back(utf8(w));
        std::vector<char*> av;
        for (auto& s : u) av.push_back(s.data());
        return wiiboot_main((int)av.size(), av.data());
    }
    const std::wstring inst = exe_dir();
    std::wstring dataArg, game;
    bool doPrepare = false, doCheck = false, doLauncher = false, force = false, dumpTex = false;
    std::vector<std::wstring> rest;
    for (size_t i = 1; i < a.size(); ++i) {
        const std::wstring& s = a[i];
        if (s == L"--prepare") doPrepare = true;
        else if (s == L"--check") doCheck = true;
        else if (s == L"--launcher") doLauncher = true;
        else if (s == L"--force") force = true;
        else if (s == L"--dump-textures") dumpTex = true;
        else if (s.rfind(L"--game=", 0) == 0) game = s.substr(7);
        else if (s == L"--game" && i + 1 < a.size()) game = a[++i];
        else if (s.rfind(L"--data=", 0) == 0) dataArg = s.substr(7);
        else if (s == L"--data" && i + 1 < a.size()) dataArg = a[++i];
        else rest.push_back(s);
    }
    const std::wstring data = data_dir(inst, dataArg);
    g_app_version = RECOMPFUL_VERSION;
    if (doLauncher) return start_launcher(inst) ? 0 : 1;
    if (doCheck) return is_ready(inst, data) ? 0 : 3;
    if (doPrepare) {
        return prepare(inst, data, game, force);
    }
    if (!is_ready(inst, data)) {
        if (!start_launcher(inst))
            MessageBoxW(nullptr, L"The game is not built yet. Open \"Recompful Joe 2 Launcher\" and choose your disc.", L"Recompful Joe 2", MB_ICONINFORMATION);
        return 0;
    }
    make_dirs(data);
    if (dumpTex) {   // development: every texture the game uploads, as PNGs named by content hash
        make_dirs(data + L"\\texdump");
        _wputenv_s(L"WIIKIT_TEXDUMP", (data + L"\\texdump").c_str());
        _wputenv_s(L"WIIKIT_TEXDUMP_MIN", L"256");
    }
    {   // a keys.txt from before the current default map (no version line) is kept as keys.old.txt and replaced
        std::wstring kp = data + L"\\keys.txt";
        if (FILE* kf = _wfopen(kp.c_str(), L"rb")) {
            char head[256] = {};
            size_t n = fread(head, 1, sizeof head - 1, kf);
            fclose(kf);
            if (!strstr(std::string(head, n).c_str(), "keys-version: 5"))
                MoveFileExW(kp.c_str(), (data + L"\\keys.old.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    CopyFileW((inst + L"\\keys.txt").c_str(), (data + L"\\keys.txt").c_str(), TRUE);   // default key map; never overwrites
    SetCurrentDirectoryW(data.c_str());
    {   // a program with no console: its log goes to a file
        // always, even when a launcher gave us a pipe: crash reports need the file
        // emptied first, then BOTH streams append: two handles with their own positions would write over each other
        if (FILE* f = _wfopen((data + L"\\run.log").c_str(), L"wb")) std::fclose(f);
        _wfreopen((data + L"\\run.log").c_str(), L"ab", stdout);
        _wfreopen((data + L"\\run.log").c_str(), L"ab", stderr);
    }
    SetUnhandledExceptionFilter(crash_filter);
    write_header(data);
    if (std::getenv("RECOMPFUL_CRASHTEST")) *(volatile int*)nullptr = 1;   // test of the crash report
    std::vector<std::string> u = {utf8(inst + L"\\Recompful Joe 2.exe"), utf8(data + L"\\orig"),
                                  "--module", utf8(data + L"\\recompful.dll"), "--symbols", utf8(data + L"\\symbols.tsv"),
                                  "--fonts", utf8(inst + L"\\tools\\dolphin-sys")};
    for (auto& w : rest) u.push_back(utf8(w));
    std::vector<char*> av;
    for (auto& s : u) av.push_back(s.data());
    return wiiboot_main((int)av.size(), av.data());
}
