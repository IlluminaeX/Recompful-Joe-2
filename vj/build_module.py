"""Compile the recompiled game code (the generated C++ in --src) into the game module, recompful.dll.
Uses clang + lld directly, no CMake or Ninja, so a player's PC only needs the small bundled compiler.
  python build_module.py --src DIR --runtime-include DIR --implib FILE --out FILE.dll [--toolchain DIR] [--jobs N]
Prints "PROGRESS done total" lines for a launcher to show."""
import argparse, concurrent.futures, os, subprocess, sys, tempfile, glob, time

ap = argparse.ArgumentParser()
ap.add_argument("--src", required=True)
ap.add_argument("--runtime-include", required=True)
ap.add_argument("--module-cpp", required=True)
ap.add_argument("--implib", default=None)   # Windows only: the exe's import library
ap.add_argument("--out", required=True)
ap.add_argument("--toolchain", default=None)
ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
ap.add_argument("--opt", default="-O3")
a = ap.parse_args()

tc = a.toolchain
env = dict(os.environ)
if tc:
    env["PATH"] = os.path.join(os.path.abspath(tc), "bin") + os.pathsep + env["PATH"]
WIN = sys.platform == "win32"
clang = os.path.join(os.path.abspath(tc), "bin", "clang++" + (".exe" if WIN else "")) if tc else "clang++"
srcs = sorted(glob.glob(os.path.join(a.src, "recomp_*.cpp"))) + [os.path.join(a.src, n) for n in ("table.cpp", "hooks.cpp", "rso.cpp")] + [a.module_cpp]
objdir = tempfile.mkdtemp(prefix="vjmod_")
flags = [a.opt, "-DNDEBUG", "-std=gnu++20", "-DPPC_BUILD_MODULE", "-Wno-unused-label", "-Wno-unused-variable",
         "-I", a.runtime_include, "-I", a.src, "-fno-exceptions", "-fno-rtti"] + ([] if WIN else ["-fPIC", "-fvisibility=hidden"])
done = 0
def comp(s):
    o = os.path.join(objdir, os.path.basename(s) + ".o")
    r = subprocess.run([clang] + flags + ["-c", s, "-o", o], env=env, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr, file=sys.stderr); sys.exit(1)
    return o
objs = []
t0 = time.time()
with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
    for o in ex.map(comp, srcs):
        objs.append(o); done += 1
        print(f"PROGRESS {done} {len(srcs) + 1}", flush=True)
link = ["-shared", "-static", "-fuse-ld=lld", "-nostdlib++", "-o", a.out] + objs + [a.implib] if WIN else \
       ["-shared", "-fuse-ld=lld", "-o", a.out] + objs      # ELF: the runtime's symbols resolve against the exe at dlopen
r = subprocess.run([clang] + link,
                   env=env, capture_output=True, text=True)
if r.returncode:
    print(r.stdout + r.stderr, file=sys.stderr); sys.exit(1)
print(f"PROGRESS {len(srcs) + 1} {len(srcs) + 1}", flush=True)
print(f"built {a.out} in {time.time() - t0:.1f}s")
