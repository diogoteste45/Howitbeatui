"""Lists functions that store to offset <off> and also call a given function (e.g. the app accessor)."""
import argparse, bisect, glob, os, re, struct

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--generated", required=True)
ap.add_argument("--base", required=True)
ap.add_argument("--offset", type=int, default=100)
ap.add_argument("--callee", required=True, help="hex address of function that must be called")
args = ap.parse_args()

path = glob.glob(os.path.join(args.dump, args.base.upper() + "_.text_*.bin"))[0]
va0 = int(path.rsplit("_", 1)[1][:-4], 16)
data = open(path, "rb").read()
words = struct.unpack(">%dI" % (len(data) // 4), data[: len(data) // 4 * 4])

starts = set()
for p in glob.glob(os.path.join(args.generated, "*_funcs.h")):
    starts.update(int(m, 16) for m in re.findall(r"DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)", open(p, errors="replace").read()))
starts = sorted(starts)

callee = int(args.callee, 16)
hits = {}
for i, w in enumerate(words):
    addr = va0 + i * 4
    store = (w >> 26) in (36, 37) and (w & 0xFFFF) == args.offset  # stw / stwu with displacement
    call = (w >> 26) == 18 and (w & 1) and (((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000 + addr) & 0xFFFFFFFF == callee
    if store or call:
        f = starts[bisect.bisect_right(starts, addr) - 1]
        e = hits.setdefault(f, {"store": [], "call": []})
        e["store" if store else "call"].append(addr)

for f, e in sorted(hits.items()):
    if e["store"] and e["call"]:
        print(f"sub_{f:08X}: stores at {[hex(a) for a in e['store']]}, calls callee at {[hex(a) for a in e['call']][:3]}")
