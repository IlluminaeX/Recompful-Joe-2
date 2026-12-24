"""Build build/names.tsv, the names the recompiler gives Viewtiful Joe 2's stripped DOL.

Three sources, most trusted first:

  vj/names-manual.tsv   hand-identified functions the runtime hooks, each
                        with its evidence (US disc, G2VE08); names-manual-eu.tsv
                        is the same list at the European disc's (G2VP08) addresses
  debug strings         a function that loads the string "Name()" or
                        "Name(): ..." names itself (the SDK prints its own)
  signatures            build/sig_guess.tsv from vj/sigmatch.py (Dolphin's
                        totaldb.dsy)

A name that lands on two addresses, or an address with two names from one
source, is dropped. A lower source never overrides a higher one.

    python vj/sigmatch.py orig/sys/main.dol --dsy tools/dolphin-sys/totaldb.dsy \\
        --out build/sig_guess.tsv
    python vj/names.py
"""
import argparse
import bisect
import collections
import os
import re
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, ROOT)  # wiikit/

from wiikit import ppc  # noqa: E402
from wiikit.dol import Image  # noqa: E402
from wiikit.recomp.discover import symbolise  # noqa: E402

DOL_SHA256 = None  # set once the US DOL's hash is recorded (vj/regions.py later)
NAME_RE = re.compile(r"^\s*(_*[A-Z][A-Za-z0-9_]*)\s*\(\s*\)?")


def unique(pairs):
    """{addr: name}, keeping only one-to-one pairs."""
    by_name, by_addr = collections.defaultdict(set), collections.defaultdict(set)
    for a, n in pairs:
        by_name[n].add(a)
        by_addr[a].add(n)
    return {a: next(iter(ns)) for a, ns in by_addr.items()
            if len(ns) == 1 and len(by_name[next(iter(ns))]) == 1}


def string_names(img, starts):
    """Functions that load the address of a string beginning "Name(" name themselves."""
    strs = {}
    for s in img.segments:
        if not s.text:
            for m in re.finditer(rb"[\x20-\x7e\n\t]{3,}\x00", s.data):
                strs[s.vaddr + m.start()] = m.group()[:-1].decode()
    starts_set = set(starts)
    pairs = []
    for seg in img.text_segments():
        regs = {}
        for k in range(0, len(seg.data), 4):
            a = seg.vaddr + k
            if a in starts_set:
                regs = {}
            i = ppc.decode(struct.unpack_from(">I", seg.data, k)[0])
            f, v = i.f, None
            if i.op == "addis" and f["A"] == 0:
                regs[f["D"]] = (f["simm"] << 16) & 0xFFFFFFFF
                continue
            if i.op == "addi" and f["A"] in regs:
                v, dst = (regs[f["A"]] + f["simm"]) & 0xFFFFFFFF, f["D"]
            elif i.op == "ori" and f["S"] in regs:
                v, dst = regs[f["S"]] | f["uimm"], f["A"]
            if v is not None:
                regs[dst] = v
                m = NAME_RE.match(strs.get(v, ""))
                if m:
                    pairs.append((starts[bisect.bisect_right(starts, a) - 1], m.group(1)))
            elif "D" in f and f["D"] in regs and not i.op.startswith("st"):
                del regs[f["D"]]
    return unique(pairs)


def read_tsv(path, name_col):
    out = []
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            next(f)
            for line in f:
                p = line.rstrip("\n").split("\t")
                if len(p) > name_col and p[0].strip():
                    out.append((int(p[0], 16), p[name_col]))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dol", default=os.path.join(ROOT, "orig", "sys", "main.dol"))
    ap.add_argument("--build-dir", default=os.path.join(ROOT, "build"))
    a = ap.parse_args()
    img = Image(a.dol)
    units, _ = symbolise(img, log=lambda m: None)
    starts = sorted(s for s, _ in units)
    try:   # the disc's game id is next to the DOL (orig/sys/boot.bin): the European disc has its own addresses
        gid = open(os.path.join(os.path.dirname(os.path.abspath(a.dol)), "boot.bin"), "rb").read(6)
    except OSError:
        gid = b"G2VE08"
    manual_file = {b"G2VE08": "names-manual.tsv", b"G2VP08": "names-manual-eu.tsv"}.get(gid, "names-manual.tsv")
    manual = dict(read_tsv(os.path.join(ROOT, "vj", manual_file), 1))
    strings = string_names(img, starts)
    sig = unique((x, n.split("(")[0].replace(" ", "_").replace("::", "__"))
                 for x, n in read_tsv(os.path.join(a.build_dir, "sig_guess.tsv"), 2))
    names, source, taken = {}, {}, set()
    for src, table in (("manual", manual), ("string", strings), ("signature", sig)):
        for x, n in table.items():
            if x in names or n in taken:
                continue
            names[x], source[x] = n, src
            taken.add(n)
    out = os.path.join(a.build_dir, "names.tsv")
    with open(out, "w", encoding="utf-8") as f:
        f.write("addr\tname\tsource\n")
        for x in sorted(names):
            f.write(f"{x:08X}\t{names[x]}\t{source[x]}\n")
    print(f"{len(names)} names -> {out}: {dict(collections.Counter(source.values()))}")


if __name__ == "__main__":
    main()
