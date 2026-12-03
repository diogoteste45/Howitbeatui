#!/usr/bin/env python3
"""Patch the exact original ARM64 ReNUT library at vkCreateDevice.
Build the position-independent payload from renut_dispatch.S. Preserve all
existing segment virtual addresses, dynamic relocations and symbols.
"""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ORIGINAL_SHA = 'cd23437a270f13b37190b9c670c771c808d5f8b5bbc9a8e91f54255f992e0a9d'
CALL = 0x20053c
STUB = 0x23ccb0
SHIFT = 0x4000

def build_payload():
    # Assembled from renut_dispatch.S with clang --target=aarch64-linux-gnu
    # and ld.lld at 0x23ccb0; load_device=0x1cc014, other symbols below.
    # Validated with llvm-objdump against the original SHA-pinned ELF.
    return bytes.fromhex('fd7bbda9fd030091f35301a9f51300f9f30303aac90500b4280440f90abd9652ca73a772480500b40b0140b97f010a6b60000054080540f9fbffff170b1140b96b04003420013fd6e0040035750240f9f50300b4140d00d0881a42f9c80200b4e00315aac03cfe97080d00d0001d43f9c00000b5881a42f9e00315aac103001000013fd6800100b4080d00d0001d03f9e30300aa68020090047146f98000805281030010c20300300af2ff97000080520d000014080d00d008a941f9880000b4e00315aae1031faa00013fd67f0200f9c0008052e101001082030070fdf1ff97e0008012f51340f9f35341a9fd7bc3a8c0035fd6766b476574427566666572446576696365416464726573734b4852004649464131302d52454e555400566f6c6b20646576696365206469737061746368206c6f616465643a204244413d257020637573746f6d3d25700052654e555420726571756972657320656e61626c6564206275666665724465766963654164647265737320616e642056756c6b616e2064657669636520646973706174636800')

def patch(original: bytes, payload: bytes) -> bytes:
    assert hashlib.sha256(original).hexdigest() == ORIGINAL_SHA, 'unexpected ReNUT input'
    assert original[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', original, 18)[0] == 183
    assert original[CALL:CALL+4] == bytes.fromhex('20013fd6'), 'unexpected vkCreateDevice call'
    assert 0 < len(payload) < 0x1000
    phoff, shoff = struct.unpack_from('<QQ', original, 32)
    phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from('<HHHHH', original, 54)
    assert (phentsize, shentsize) == (56, 64)
    phdrs = [list(struct.unpack_from('<II6Q', original, phoff+i*phentsize)) for i in range(phnum)]
    shdrs = [list(struct.unpack_from('<II4QII2Q', original, shoff+i*shentsize)) for i in range(shnum)]
    rx = [p for p in phdrs if p[0] == 1 and p[1] == 5]
    assert len(rx) == 1 and rx[0][2:7] == [0,0,0,STUB,STUB]
    assert all(p[3] >= STUB + len(payload) for p in phdrs if p[0] == 1 and p is not rx[0])
    out = bytearray(original[:STUB] + payload + b'\0'*(SHIFT-len(payload)) + original[STUB:])
    delta = STUB-CALL
    assert delta % 4 == 0 and -(1<<27) <= delta < (1<<27)
    struct.pack_into('<I', out, CALL, 0x94000000 | ((delta//4)&0x3ffffff))
    for i,p in enumerate(phdrs):
        if p is rx[0]:
            p[5] += len(payload); p[6] += len(payload)
        elif p[2] >= STUB:
            p[2] += SHIFT
        if p[0] == 1: assert p[2] % p[7] == p[3] % p[7]
        struct.pack_into('<II6Q',out,phoff+i*phentsize,*p)
    oldstr = shdrs[shstrndx]
    strings = original[oldstr[4]:oldstr[4]+oldstr[5]]
    newname = len(strings)
    strings += b'.renutfix\0'
    for s in shdrs:
        if s[4] >= STUB: s[4] += SHIFT
    oldstr[4] = len(out); oldstr[5] = len(strings)
    out.extend(strings)
    out.extend(b'\0'*(-len(out)%8))
    newshoff = len(out)
    shdrs.append([newname,1,6,STUB,STUB,len(payload),0,0,4,0])
    for s in shdrs: out.extend(struct.pack('<II4QII2Q',*s))
    struct.pack_into('<Q',out,40,newshoff)
    struct.pack_into('<H',out,60,len(shdrs))
    assert out[STUB:STUB+len(payload)] == payload
    return bytes(out)

def verify(path):
    b = Path(path).read_bytes()
    branch = struct.unpack_from('<I',b,CALL)[0]
    assert branch == 0x94000000 | (((STUB-CALL)//4)&0x3ffffff), 'ReNUT call patch missing'
    phoff = struct.unpack_from('<Q',b,32)[0]
    phnum = struct.unpack_from('<H',b,56)[0]
    for i in range(phnum):
        p=struct.unpack_from('<II6Q',b,phoff+56*i)
        if p[0]==1 and p[1]==5 and p[3]<=STUB<p[3]+p[5]:
            assert b[STUB:STUB+4]==bytes.fromhex('fd7bbda9')
            print('ReNUT patched executable segment verified')
            return
    raise AssertionError('Patch not in executable LOAD segment')

if __name__ == '__main__':
    path=Path(sys.argv[1])
    if len(sys.argv)>2 and sys.argv[2]=='--verify':
        verify(path)
    else:
        path.write_bytes(patch(path.read_bytes(),build_payload()))
        verify(path)
        print('ReNUT: device-specific BDA resolution; SHA256',hashlib.sha256(path.read_bytes()).hexdigest())
