"""First-run setup: turn the player's own disc into the playable game, on their PC.
  python vj/setup.py --iso DISC --data DIR [--check]
Steps: extract the disc, check it is Viewtiful Joe 2 (US), name the functions, recompile main.dol to C++,
compile that into recompful.dll with the bundled clang. Nothing from the game is shipped with the program.
Prints "STEP name" and "PROGRESS 0..100" lines for the launcher; exit code 0 = ready."""
import argparse, glob, hashlib, os, shutil, subprocess, sys, time

WIN = sys.platform == "win32"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME_ID = b"G2VE08"

def say(*a): print(*a, flush=True)

def find(*cands):
    for c in cands:
        for p in glob.glob(c):
            if os.path.exists(p): return p
    return None

ap = argparse.ArgumentParser()
ap.add_argument("--iso"); ap.add_argument("--data", required=True); ap.add_argument("--check", action="store_true"); ap.add_argument("--force", action="store_true")
a = ap.parse_args()

if WIN:
    dtk = find(os.path.join(ROOT, "tools", "dtk.exe"))
    toolchain = find(os.path.join(ROOT, "tools", "llvm"), os.path.join(ROOT, "tools", "llvm-mingw-*"))
    implib = find(os.path.join(ROOT, "libwiiboot.dll.a"), os.path.join(ROOT, "build", "native", "libwiiboot.dll.a"))
else:   # Linux: dtk and clang come from tools/ if bundled, else the system; the exe itself is the "import library"
    dtk = find(os.path.join(ROOT, "tools", "dtk")) or shutil.which("dtk")
    toolchain = find(os.path.join(ROOT, "tools", "llvm"))
    implib = find(os.path.join(ROOT, "recompful-joe-2"), os.path.join(ROOT, "build", "linux", "recompful-joe-2"))
dsy = find(os.path.join(ROOT, "tools", "dolphin-sys", "totaldb.dsy"))
inc = os.path.join(ROOT, "wiikit", "runtime")
data = os.path.abspath(a.data)
orig = os.path.join(data, "orig")
work = os.path.join(data, "work")
dll = os.path.join(data, "recompful.dll" if WIN else "recompful.so")
stampf = os.path.join(data, "recompful.stamp")

def stamp():
    h = hashlib.sha256()
    for p in (implib if WIN else None, os.path.join(inc, "ppc.h")):
        if p: h.update(open(p, "rb").read())
    return h.hexdigest()[:16] + ":" + GAME_ID.decode()

def ready():
    return (os.path.exists(os.path.join(orig, "sys", "boot.bin")) and os.path.exists(dll) and
            os.path.exists(stampf) and open(stampf).read().strip() == stamp())

if a.check:
    say("ready" if ready() else "needs-setup"); sys.exit(0 if ready() else 3)
if ready() and not a.force:
    say("PROGRESS 100"); sys.exit(0)
if a.force:
    for p in (dll, stampf): 
        try: os.remove(p)
        except OSError: pass

for name, p in (("dtk", dtk), ("the compiler", toolchain if WIN else (toolchain or shutil.which("clang++"))), ("the runtime exe", implib), ("totaldb.dsy", dsy)):
    if not p: say(f"ERROR missing {name} in {ROOT}"); sys.exit(2)

def disc_id():
    try: return open(os.path.join(orig, "sys", "boot.bin"), "rb").read(6)
    except OSError: return b""

# 1. extract
if disc_id() != GAME_ID:
    if not a.iso or not os.path.exists(a.iso): say("WRONG choose your game disc first"); sys.exit(2)
    say("STEP Extracting the game files from your disc"); say("PROGRESS 2")
    shutil.rmtree(orig, ignore_errors=True)
    p = subprocess.Popen([dtk, "vfs", "cp", a.iso + ":", orig], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    while p.poll() is None:
        time.sleep(0.5)
        sz = 0
        for r, _, fs in os.walk(orig):
            for f in fs:
                try: sz += os.path.getsize(os.path.join(r, f))
                except OSError: pass
        say("PROGRESS", 2 + min(58, int(sz / 1.36e9 * 58)))
    err = p.stderr.read().decode("utf-8", "replace")
    if p.returncode or not os.path.exists(os.path.join(orig, "sys", "boot.bin")):
        shutil.rmtree(orig, ignore_errors=True); say("WRONG that file is not a readable GameCube disc image" if "not an archive" in err else "ERROR extraction failed: " + err[-300:]); sys.exit(2)
    gid = disc_id()
    if gid != GAME_ID:
        shutil.rmtree(orig, ignore_errors=True)
        say(f"WRONG that disc is {gid.decode('ascii','replace')}, not Viewtiful Joe 2 (US, {GAME_ID.decode()})"); sys.exit(2)
say("PROGRESS 60")

py = sys.executable
os.makedirs(work, exist_ok=True)
def run(args, what):
    r = subprocess.run([py, "-X", "utf8", "-B"] + args, cwd=ROOT, capture_output=True, text=True)
    if r.returncode: say(f"ERROR {what} failed: " + (r.stdout + r.stderr)[-500:]); sys.exit(2)

# 2. names, 3. recompile
say("STEP Analysing the game code")
dol = os.path.join(orig, "sys", "main.dol")
run([os.path.join(ROOT, "vj", "sigmatch.py"), dol, "--dsy", dsy, "--out", os.path.join(work, "sig_guess.tsv")], "naming functions")
run([os.path.join(ROOT, "vj", "names.py"), "--dol", dol, "--build-dir", work], "naming functions")
say("PROGRESS 66")
say("STEP Translating the game code")
src = os.path.join(work, "recomp")
run(["-m", "wiikit.recomp", dol, "--symbols", os.path.join(work, "names.tsv"), "--hooks", os.path.join(ROOT, "vj", "vj-hooks.txt"),
     "--no-comments", "--out", src], "recompiling")
shutil.copy(os.path.join(src, "symbols.tsv"), os.path.join(data, "symbols.tsv"))
say("PROGRESS 72")

# 4. compile
say("STEP Compiling the game for your PC (about a minute)")
cmd = [py, "-X", "utf8", "-B", os.path.join(ROOT, "vj", "build_module.py"), "--src", src, "--runtime-include", inc,
       "--module-cpp", os.path.join(ROOT, "vj", "module.cpp"), "--implib", implib, "--out", dll] + (["--toolchain", toolchain] if toolchain else [])
p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
for line in p.stdout:
    if line.startswith("PROGRESS"):
        d, t = line.split()[1:3]; say("PROGRESS", 72 + int(26 * int(d) / int(t)))
err = p.stderr.read()
if p.wait() or not os.path.exists(dll):
    say("ERROR compiling failed: " + err[-500:]); sys.exit(2)
shutil.rmtree(work, ignore_errors=True)       # the generated C++ is not kept
open(stampf, "w").write(stamp())
say("PROGRESS 100"); say("DONE")
