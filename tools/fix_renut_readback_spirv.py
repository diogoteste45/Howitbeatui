#!/usr/bin/env python3
"""Repair stale target_readback_cs SPIR-V to match BuildTargetReadbackPipeline.

The HLSL already declares [[vk::push_constant]] for Vulkan, but the shipped
binary uses a Uniform at set 2/binding 0. The pipeline has only sets 0 and 1
and a 32-byte push constant range. Preserve all calculations and offsets.
"""
import hashlib
import struct
from pathlib import Path
import sys

OFFSET = 0x8a75f
SIZE = 5312
SHA = '7fd2aa4a8baf116dc7c59b6f3801faf1a2c77a4dd5fd7dfef1c65377b8d80e2f'

def instructions(w):
    i = 5
    while i < len(w):
        n, op = w[i] >> 16, w[i] & 65535
        assert 0 < n <= len(w)-i
        yield i,n,op,tuple(w[i+1:i+n])
        i += n
    assert i == len(w)

def repair(blob):
    assert hashlib.sha256(blob).hexdigest() == SHA
    w = list(struct.unpack('<1328I', blob))
    assert w[0] == 0x07230203 and w[1] == 0x10300
    ins = list(instructions(w))
    assert {a for _,_,op,a in ins if op==32 and a[1]==2} == {(20,2,19),(24,2,6)}
    assert {a for _,_,op,a in ins if op==59 and a[2]==2} == {(20,21,2)}
    assert {a for _,_,op,a in ins if op==71 and a[0]==21} == {(21,33,0),(21,34,2)}
    assert (19,2) in [a for _,_,op,a in ins if op==71]
    assert {(a[1],a[3]) for _,_,op,a in ins if op==72 and a[0]==19 and a[2]==35} == {(i,4*i) for i in range(8)}
    # All Uniform access chains belong to this single parameter block.
    assert all(a[2]==21 for _,_,op,a in ins if op in (65,66,67,70) and a[0]==24)
    removed = set()
    for i,n,op,a in ins:
        if op==32 and a[0] in (20,24):
            w[i+2]=9 # PushConstant storage class
        elif op==59 and a[1]==21:
            w[i+3]=9
        elif op==71 and a[0]==21:
            removed.update(range(i,i+n))
    # OpNop is legal inside a function block, not in the annotation section.
    # Move padding to the first entry block after its local declarations.
    assert len(removed)==8
    label_index=next(k for k,(_,_,op,_) in enumerate(ins) if op==248)
    k=label_index+1
    while ins[k][2] in (59,245,8,317):
        k+=1
    insertion=ins[k][0]
    assert not any(i>=insertion for i in removed)
    w=[v for i,v in enumerate(w[:insertion]) if i not in removed]+[0x00010000]*len(removed)+w[insertion:]
    assert len(w)==1328
    patched=struct.pack('<1328I',*w)
    verify(patched)
    return patched

def verify(blob):
    w=struct.unpack('<1328I',blob)
    ins=list(instructions(w))
    assert (20,21,9) in [a for _,_,op,a in ins if op==59]
    assert {(20,9,19),(24,9,6)} <= {a for _,_,op,a in ins if op==32}
    assert not any(op==71 and a[0]==21 for _,_,op,a in ins)
    assert {(a[0],a[2]) for _,_,op,a in ins if op==71 and len(a)==3 and a[1]==34} == {(65,0),(235,1)}

if __name__=='__main__':
    p=Path(sys.argv[1])
    b=bytearray(p.read_bytes())
    original=b[OFFSET:OFFSET+SIZE]
    if '--verify' in sys.argv:
        verify(original)
        patched=original
    else:
        patched=repair(original)
        b[OFFSET:OFFSET+SIZE]=patched
        p.write_bytes(b)
    if '--export' in sys.argv:
        Path(sys.argv[sys.argv.index('--export')+1]).write_bytes(patched)
    print('ReNUT readback: g_Push uses 32-byte push constants; descriptor sets 0/1 verified')
