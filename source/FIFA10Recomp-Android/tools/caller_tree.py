"""Prints the static caller tree (bl callers and data/code address references) of a guest function."""
import argparse, bisect, glob, os, re, struct

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--generated", required=True)
ap.add_argument("--base", required=True)
ap.add_argument("--target", required=True)
ap.add_argument("--depth", type=int, default=4)
args = ap.parse_args()

path = glob.glob(os.path.join(args.dump, args.base.upper() + "_.text_*.bin"))[0]
va0 = int(path.rsplit("_", 1)[1][:-4], 16)
data = open(path, "rb").read()
n = len(data) // 4
words = struct.unpack(">%dI" % n, data[: n * 4])
starts = set()
for p in glob.glob(os.path.join(args.generated, "*_funcs.h")):
    starts.update(int(m, 16) for m in re.findall(r"DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)", open(p, errors="replace").read()))
starts = sorted(starts)
func_of = lambda a: starts[bisect.bisect_right(starts, a) - 1]

callers = {}  # callee -> set(caller function)
for i, w in enumerate(words):
    if (w >> 26) == 18 and (w & 1):  # bl
        addr = va0 + i * 4
        tgt = (((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000 + addr) & 0xFFFFFFFF
        callers.setdefault(tgt, set()).add(func_of(addr))
    elif (w >> 26) == 18 and not (w & 1):  # plain b (tail call) to a function start
        addr = va0 + i * 4
        tgt = (((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000 + addr) & 0xFFFFFFFF
        if tgt in starts and func_of(addr) != tgt:
            callers.setdefault(tgt, set()).add(func_of(addr))

def show(f, depth, indent):
    cs = sorted(callers.get(f, ()))
    print("  " * indent + f"sub_{f:08X}  <- " + (", ".join(f"sub_{c:08X}" for c in cs[:8]) + (" ..." if len(cs) > 8 else "") if cs else "(no direct callers)"))
    if depth > 0:
        for c in cs[:4]:
            show(c, depth - 1, indent + 1)

show(int(args.target, 16), args.depth, 0)
