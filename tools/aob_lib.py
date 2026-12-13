# aob_lib.py - masked-pattern generation / scanning on read-only mapped copies of the two exes.
import os, sys, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe_ro import *
import capstone
from capstone import x86

def masked_pattern(img, rva, n, mask_internal_rel=False, extra_mask=()):
    """bytes + mask over [rva, rva+n): RIP-relative disp32 and external rel32 branch targets masked."""
    code = img.b(rva, n)
    mask = [True] * n
    insns = []
    for ins in img.md.disasm(code, img.base + rva):
        off = ins.address - img.base - rva
        if off + ins.size > n: break
        insns.append(ins)
        for op in ins.operands:
            if op.type == x86.X86_OP_MEM and op.mem.base == x86.X86_REG_RIP:
                do = ins.disp_offset   # capstone's disp_size is unreliable for some SSE forms; rip-rel disp is always 4 bytes
                assert int.from_bytes(code[off + do:off + do + 4], 'little', signed=True) == op.mem.disp, (hex(ins.address), ins.mnemonic)
                for k in range(do, do + 4): mask[off + k] = False
        if ins.imm_size == 4 and (capstone.CS_GRP_JUMP in ins.groups or capstone.CS_GRP_CALL in ins.groups):
            tgt = ins.operands[0].imm if ins.operands and ins.operands[0].type == x86.X86_OP_IMM else None
            ext = tgt is None or not (img.base + rva <= tgt < img.base + rva + n)
            if ext or mask_internal_rel:
                for k in range(ins.imm_offset, ins.imm_offset + 4): mask[off + k] = False
    for a, b in extra_mask:
        for k in range(a, b): mask[k] = False
    return code, mask, insns

def pat_str(code, mask):
    return ' '.join(('%02X' % c) if m else '??' for c, m in zip(code, mask))

def match_at(img, rva, code, mask):
    blk = img.b(rva, len(code))
    return all((not m) or a == b for a, b, m in zip(code, blk, mask))

def compile_re(code, mask):
    parts = []
    for c, m in zip(code, mask):
        parts.append(re.escape(bytes([c])) if m else b'.')
    return re.compile(b''.join(parts), re.S)

def scan_text(img, code, mask, limit=10):
    t = img.text
    hay = bytes(img.mem[t[1]:t[1] + t[2]])
    rx = compile_re(code, mask)
    hits = []
    pos = 0
    while len(hits) < limit:
        m = rx.search(hay, pos)
        if not m: break
        hits.append(t[1] + m.start())
        pos = m.start() + 1
    return hits

def diffs(img1, rva1, img2, rva2, n, mask):
    a = img1.b(rva1, n); b = img2.b(rva2, n)
    return [i for i in range(n) if a[i] != b[i] and mask[i]], [i for i in range(n) if a[i] != b[i]]

def primary_of(img, rva):
    """primary function start of the pdata entry containing rva (follows UNW_FLAG_CHAININFO)."""
    f = img.func_at(rva)
    seen = 0
    while f and seen < 16:
        e = _entry(img, f[0])
        if not e: return f[0]
        uw = e[2]
        if not uw or uw + 4 > len(img.mem): return f[0]
        flags = img.mem[uw] >> 3
        if not (flags & 4): return f[0]
        ncodes = img.mem[uw + 2]
        off = uw + 4 + ((ncodes + 1) & ~1) * 2
        if off + 4 > len(img.mem): return f[0]
        beg = int.from_bytes(img.mem[off:off+4], 'little')
        f = img.func_at(beg); seen += 1
    return f[0] if f else None

def _entry(img, begin):
    if not hasattr(img, '_ents'):
        img._ents = {}
        if len(img.pe.OPTIONAL_HEADER.DATA_DIRECTORY) > 3:
            d = img.pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
            if d.VirtualAddress and d.Size >= 12 and d.VirtualAddress + d.Size <= len(img.mem):
                for i in range(d.Size // 12):
                    a, b, u = struct.unpack_from('<III', img.mem, d.VirtualAddress + 12 * i)
                    img._ents[a] = (a, b, u)
    return img._ents.get(begin)

def extent(img, start):
    """all pdata ranges whose primary is 'start' -> (lo, hi) hull."""
    if not img.funcs:
        return None
    if not hasattr(img, '_prim'):
        _entry(img, img.funcs[0][0])
        img._prim = {}
        for a, (aa, b, u) in img._ents.items():
            p = primary_of(img, a)
            lo, hi = img._prim.get(p, (a, b))
            img._prim[p] = (min(lo, a), max(hi, b))
    return img._prim.get(start)

def refs(img, rva, n):
    """rip-relative operands and rel32 calls/jumps leaving [rva, rva+n)."""
    out = []
    for ins in img.md.disasm(img.b(rva, n), img.base + rva):
        off = ins.address - img.base - rva
        if off + ins.size > n: break
        for op in ins.operands:
            if op.type == x86.X86_OP_MEM and op.mem.base == x86.X86_REG_RIP:
                tgt = ins.address + ins.size + op.mem.disp
                out.append(('rip', off, ins.disp_offset, ins.size, tgt - img.base, op.size, ins.mnemonic + ' ' + ins.op_str))
        if ins.imm_size == 4 and (capstone.CS_GRP_JUMP in ins.groups or capstone.CS_GRP_CALL in ins.groups) and ins.operands[0].type == x86.X86_OP_IMM:
            tgt = ins.operands[0].imm
            if not (img.base + rva <= tgt < img.base + rva + n):
                out.append(('rel', off, ins.imm_offset, ins.size, tgt - img.base, 0, ins.mnemonic))
    return out

def sec_of(img, rva):
    for s in img.secs:
        if s[1] <= rva < s[1] + max(s[2], 1): return s[0]
    return '?'
