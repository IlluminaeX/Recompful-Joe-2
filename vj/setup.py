"""First-run setup: turn the player's own disc into the playable game, on their PC.
  python vj/setup.py --iso DISC --data DIR [--check]
Steps: extract the disc, check it is Viewtiful Joe 2 (US), name the functions, recompile main.dol to C++,
compile that into recompful.dll with the bundled clang. Nothing from the game is shipped with the program.
Prints "STEP name" and "PROGRESS 0..100" lines for the launcher; exit code 0 = ready."""
import argparse, glob, hashlib, os, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DISCS = {b"G2VE08": "US", b"G2VP08": "Europe"}   # the game ids this port builds from

def say(*a): print(*a, flush=True)

def find(*cands):
    for c in cands:
        for p in glob.glob(c):
            if os.path.exists(p): return p
    return None

ap = argparse.ArgumentParser()
ap.add_argument("--iso"); ap.add_argument("--data", required=True); ap.add_argument("--check", action="store_true"); ap.add_argument("--force", action="store_true")
a = ap.parse_args()

dtk = find(os.path.join(ROOT, "tools", "dtk.exe"))
toolchain = find(os.path.join(ROOT, "tools", "llvm"), os.path.join(ROOT, "tools", "llvm-mingw-*"))
implib = find(os.path.join(ROOT, "libwiiboot.dll.a"), os.path.join(ROOT, "build", "native", "libwiiboot.dll.a"))
dsy = find(os.path.join(ROOT, "tools", "dolphin-sys", "totaldb.dsy"))
inc = os.path.join(ROOT, "wiikit", "runtime")
data = os.path.abspath(a.data)
orig = os.path.join(data, "orig")
work = os.path.join(data, "work")
dll = os.path.join(data, "recompful.dll")
stampf = os.path.join(data, "recompful.stamp")

def disc_id():   # the game id of the extracted disc (orig/sys/boot.bin)
    try: return open(os.path.join(orig, "sys", "boot.bin"), "rb").read(6)
    except OSError: return b""

def from_disc(inner):
    # dtk reads "C:\x.iso:inner" as "\x.iso" on the current drive: the drive letter is lost, so a disc on another drive
    # than ours is "not found". Run it in the disc's folder and name the file alone (this also keeps folders out of logs).
    folder, name = os.path.split(os.path.abspath(a.iso))
    return name + ":" + inner, folder

def iso_id():   # the game id of the disc image the player chose, read without extracting the whole disc
    tmp = os.path.join(data, "disc-id.tmp")
    try:
        os.makedirs(data, exist_ok=True)
        src, folder = from_disc("sys/boot.bin")
        subprocess.run([dtk, "vfs", "cp", src, tmp], cwd=folder, capture_output=True)
        return open(tmp, "rb").read(6)
    except OSError: return b""
    finally:
        try: os.remove(tmp)
        except OSError: pass

def stamp():
    # everything that ends up in recompful.dll: a change to any of these must rebuild it after an update
    h = hashlib.sha256()
    here = os.path.dirname(os.path.abspath(__file__))
    files = [implib, os.path.join(inc, "ppc.h"), os.path.join(inc, "hooks.txt")]
    for n in ("vj-hooks.txt", "module.cpp", "build_module.py", "names.py", "names-manual.tsv", "names-manual-eu.tsv", "sigmatch.py", "setup.py"):
        files.append(os.path.join(here, n))
    for p in files:
        if p and os.path.exists(p): h.update(os.path.basename(p).encode() + open(p, "rb").read())
    return h.hexdigest()[:16] + ":" + disc_id().decode("ascii", "replace")

def ready():
    return (os.path.exists(os.path.join(orig, "sys", "boot.bin")) and os.path.exists(dll) and
            os.path.exists(stampf) and open(stampf).read().strip() == stamp())

if a.check:
    say("ready" if ready() else "needs-setup"); sys.exit(0 if ready() else 3)
if a.iso and os.path.exists(a.iso) and dtk and ready():
    w = iso_id()   # a disc of the other region than the one built: build again from this one
    if w in DISCS and w != disc_id(): a.force = True
if ready() and not a.force:
    say("PROGRESS 100"); sys.exit(0)
if a.force:
    for p in (dll, stampf): 
        try: os.remove(p)
        except OSError: pass

for name, p in (("dtk.exe", dtk), ("the compiler", toolchain), ("libwiiboot.dll.a", implib), ("totaldb.dsy", dsy)):
    if not p: say(f"ERROR missing {name} in {ROOT}"); sys.exit(2)

# 1. extract
want = iso_id() if a.iso and os.path.exists(a.iso) else b""
if disc_id() not in DISCS or (want in DISCS and want != disc_id()):
    if not a.iso or not os.path.exists(a.iso): say("WRONG choose your game disc first"); sys.exit(2)
    say("STEP Extracting the game files from your disc"); say("PROGRESS 2")
    shutil.rmtree(orig, ignore_errors=True)
    src, folder = from_disc("")
    p = subprocess.Popen([dtk, "vfs", "cp", src, orig], cwd=folder, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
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
        shutil.rmtree(orig, ignore_errors=True); say("WRONG that file is not a readable GameCube disc image" if "not an archive" in err else "ERROR extraction failed: " + err[-4000:]); sys.exit(2)
    gid = disc_id()
    if gid not in DISCS:
        shutil.rmtree(orig, ignore_errors=True)
        say(f"WRONG that disc is {gid.decode('ascii','replace')}, not Viewtiful Joe 2 (US G2VE08 or Europe G2VP08)"); sys.exit(2)
say("PROGRESS 60")

py = sys.executable
os.makedirs(work, exist_ok=True)
def run(args, what):
    r = subprocess.run([py, "-X", "utf8", "-B"] + args, cwd=ROOT, capture_output=True, text=True)
    if r.returncode: say(f"ERROR {what} failed: " + (r.stdout + r.stderr)[-4000:]); sys.exit(2)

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
       "--module-cpp", os.path.join(ROOT, "vj", "module.cpp"), "--implib", implib, "--out", dll, "--toolchain", toolchain]
p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
for line in p.stdout:
    if line.startswith("PROGRESS"):
        d, t = line.split()[1:3]; say("PROGRESS", 72 + int(26 * int(d) / int(t)))
err = p.stderr.read()
if p.wait() or not os.path.exists(dll):
    say("ERROR compiling failed: " + err[-4000:]); sys.exit(2)
shutil.rmtree(work, ignore_errors=True)       # the generated C++ is not kept
open(stampf, "w").write(stamp())
say("PROGRESS 100"); say("DONE")
