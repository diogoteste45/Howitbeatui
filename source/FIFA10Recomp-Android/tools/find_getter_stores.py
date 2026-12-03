"""Finds `bl <getter>` followed (before the next call/branch) by `stw rS,<off>(rA)` where rA holds the getter's result."""
import argparse, glob, os, struct

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--base", required=True)
ap.add_argument("--offset", type=int, required=True)
ap.add_argument("--getter", required=True, help="hex address of the accessor function")
args = ap.parse_args()

path = glob.glob(os.path.join(args.dump, args.base.upper() + "_.text_*.bin"))[0]
va0 = int(path.rsplit("_", 1)[1][:-4], 16)
data = open(path, "rb").read()
words = struct.unpack(">%dI" % (len(data) // 4), data[: len(data) // 4 * 4])
getter = int(args.getter, 16)

for i, w in enumerate(words):
    addr = va0 + i * 4
    if not ((w >> 26) == 18 and (w & 1) and (((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000 + addr) & 0xFFFFFFFF == getter):
        continue
    holders = {3}
    for j in range(i + 1, min(i + 14, len(words))):
        x = words[j]
        op = x >> 26
        if op in (18, 16, 19):  # branch / call ends the window
            break
        if op == 31 and ((x >> 1) & 0x3FF) == 444 and ((x >> 21) & 0x1F) in holders and ((x >> 11) & 0x1F) == ((x >> 21) & 0x1F):
            holders.add((x >> 16) & 0x1F)  # mr rA,rS
        if op in (36, 37) and (x & 0xFFFF) == args.offset and ((x >> 16) & 0x1F) in holders:
            print(f"store at 0x{va0 + j * 4:08X} (getter call at 0x{addr:08X}), source r{(x >> 21) & 0x1F}")
