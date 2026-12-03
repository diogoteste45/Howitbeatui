"""Maps a component's notification dispatcher (switch on notification id) to the TDF class each
id decodes: id -> ctor -> vtable -> member visitor -> members (tag:type).
Usage: python tools_dispatch.py <dispatcher hex addr>"""
import glob, re, struct, sys, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
t = glob.glob(os.path.join(ROOT, 'dump', '82300000_.text_*.bin'))[0]
tva = int(t.rsplit('_', 1)[1][:-4], 16); td = open(t, 'rb').read()
r = glob.glob(os.path.join(ROOT, 'dump', '82300000_.rdata_*.bin'))[0]
rva = int(r.rsplit('_', 1)[1][:-4], 16); rd = open(r, 'rb').read()
W = lambda a: struct.unpack('>I', td[a - tva:a - tva + 4])[0]
R = lambda a: struct.unpack('>I', rd[a - rva:a - rva + 4])[0]
starts = sorted(set(int(m, 16) for f in glob.glob(os.path.join(ROOT, 'game/generated/fifadllzf/*_funcs.h'))
                    for m in re.findall(r"DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)", open(f, errors='replace').read())))
SLOT = {2: 'union', 3: 'struct', 4: 'blob', 5: 'string', 6: 'enum', 7: 'uint64', 8: 'int64', 9: 'uint32', 10: 'int32',
        11: 'uint16', 12: 'int16', 13: 'uint8', 14: 'int8', 15: 'bool', 16: 'map', 17: 'list'}
def untag(v):
    v >>= 8; return ''.join(chr(((v >> (18 - 6 * i)) & 0x3F) + 0x20) for i in range(4)).rstrip()
def end(fs): return starts[starts.index(fs) + 1]
def members(fs):
    if fs not in starts: return []
    regs = {}; out = []; slot = None
    for a in range(fs, end(fs), 4):
        x = W(a); op = x >> 26; rdg = (x >> 21) & 31; ra = (x >> 16) & 31
        if op == 32 and rdg == 11 and ra == 11: slot = (x & 0xFFFF) // 4
        if op == 15 and ra == 0: regs[rdg] = (x & 0xFFFF) << 16
        elif op in (24, 14) and ra in regs:
            lo = x & 0xFFFF
            regs[rdg] = (regs[ra] | lo) if op == 24 else (regs[ra] + (lo - 0x10000 if lo & 0x8000 else lo)) & 0xFFFFFFFF
        if x in (0x4E800421, 0x4E800420):
            v = regs.get(6, 0)
            out.append('%s:%s' % (untag(v) if v >= 0x80000000 else '?', SLOT.get(slot, slot)))
    return out
def vtables_from_ctor(fs):
    regs = {}; out = []
    for a in range(fs, min(end(fs), fs + 0x400), 4):
        x = W(a); op = x >> 26; rdg = (x >> 21) & 31; ra = (x >> 16) & 31
        if op == 15 and ra == 0: regs[rdg] = (x & 0xFFFF) << 16
        elif op == 14 and ra in regs:
            imm = x & 0xFFFF; imm = imm - 0x10000 if imm & 0x8000 else imm
            v = (regs[ra] + imm) & 0xFFFFFFFF
            if rva <= v < rva + len(rd) - 8 and 0x82660000 <= R(v + 4) < 0x83944000: out.append(v)
    return out
def classify(ctor):
    for vt in vtables_from_ctor(ctor):
        m = members(R(vt + 4))
        if m: return 'vt %08X visit sub_%08X: %s' % (vt, R(vt + 4), ' '.join(m))
    return '(no TDF found for ctor sub_%08X)' % ctor
if sys.argv[1] == '--members':
    for a in sys.argv[2:]:
        print('sub_%s' % a.upper(), ' '.join(members(int(a, 16))))
    sys.exit(0)
disp = int(sys.argv[1], 16)
# walk compare chain: cmpwi cr6,r11,N ; beq target
for a in range(disp, end(disp), 4):
    x = W(a)
    if x >> 26 == 11 and ((x >> 16) & 31) == 11:  # cmpwi rX=r11
        n = x & 0xFFFF; n = n - 0x10000 if n & 0x8000 else n
        y = W(a + 4)
        if y >> 26 == 16 and ((y >> 21) & 31) == 12:  # beq
            bd = y & 0xFFFC; bd = bd - 0x10000 if bd & 0x8000 else bd
            tgt = a + 4 + bd
            ctor = None
            for k in range(0, 40):
                z = W(tgt + 4 * k)
                if z >> 26 == 18 and z & 1:
                    c = (tgt + 4 * k + (((z & 0x03FFFFFC) ^ 0x02000000) - 0x02000000)) & 0xFFFFFFFF
                    if c not in (0x82D2F510, 0x82D30C80, 0x82D2F980) and 0x82D80000 <= c < 0x82E00000:
                        ctor = c; break
            print('notify %3d (0x%02X): %s' % (n, n, classify(ctor) if ctor else '?'))
