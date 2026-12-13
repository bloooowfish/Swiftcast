# ida_gen_sigs.py - IDAPython script to extract and verify IDA SigMaker-style patterns directly inside IDA Pro 9.x
# (works in IDA GUI via File -> Script file..., or via ida-mcp execute_python).
#
# Usage inside IDA GUI / execute_python:
#   import ida_gen_sigs
#   ida_gen_sigs.generate_all(r"C:\path\to\Swiftcast")         # regenerates src/sigs/*.h & src/aob_sigs.h from the open DB
#   ida_gen_sigs.gen_sig_at(0x141DCA8D0)                       # prints a minimal unique IDA sig at cursor/address
import os
import ida_ua
import ida_bytes
import ida_segment
import ida_name
import ida_funcs
import idaapi

MODULE_ORDER = [
    'sst', 'icm', 'posttick', 'q40', 'q32', 'occl', 'pcb', 'raysphere',
    'pose', 'cmd_sort', 'raytri', 'alloc_lock', 'chain_wake', 'staging_pool',
    'frustum', 'cull_opt', 'skinning',
]

# Known entry/site targets (Bench baseline VAs; update VAs or rebase DB when porting a major patch).
TARGETS = [
    ('sst',          'SST2',               0x141DCA8D0, 'auto',        1, 'IntersectSweptSphereTriangle entry (X/Z consts checked by ConstCheck)'),
    ('icm',          'ICM',                0x14213AA80, 'auto',        2, 'IntersectCheckMaterial entry (2 hits; disambiguated via fn_calls)'),
    ('icm',          'ICM_THUNK',          0x14213BB90, ('exact', 24), 1, 'delegate thunk + xor al,al; ret neighbour'),
    ('icm',          'ICM_CB0',            0x14213BE80, 'auto',        1, 'ICM callback 0 (leaf)'),
    ('icm',          'ICM_CB1',            0x14213BEB0, 'auto',        1, 'ICM callback 1 (leaf)'),
    ('icm',          'ICM_CB2',            0x14213BD30, 'auto',        1, 'ICM callback 2'),
    ('icm',          'ICM_CB3',            0x14213BDA0, 'auto',        1, 'ICM callback 3'),
    ('posttick',     'PT_LOOP_A',          0x1402280E8, ('exact', 30), 1, 'DeviceDX11.PostTick notifier loop A (vtbl+0x10; exact patch span)'),
    ('posttick',     'PT_LOOP_C',          0x14022816C, ('exact', 38), 1, 'DeviceDX11.PostTick notifier loop C (vtbl+0x10; exact patch span)'),
    ('posttick',     'PT_LOOP_B',          0x140228502, ('exact', 32), 1, 'DeviceDX11.PostTick notifier loop B (vtbl+0x08; exact patch span)'),
    ('posttick',     'NOTIF_LINK',         0x140216FF0, 'auto',        1, 'Notifier.Link entry'),
    ('posttick',     'NOTIF_UNLINK',       0x140217050, 'auto',        1, 'Notifier.Unlink entry'),
    ('posttick',     'TEX_MAP',            0x14021AEA0, 'auto',        1, 'Texture Notifier[1] Map callback'),
    ('posttick',     'BUF_MAP',            0x14021F334, 'auto',        2, 'DynBuf/VB Notifier[1] Map body (+0x14 of function; 2 hits)'),
    ('posttick',     'IB_MAP',             0x14021FA50, 'auto',        1, 'IndexBuffer Notifier[1] Map callback'),
    ('posttick',     'CB_UPLOAD',          0x140220330, 'auto',        1, 'ConstantBuffer Notifier[2] Upload callback'),
    ('q40',          'Q40',                0x141FF5B80, 'auto',        1, 'unpackQuaternion40 entry'),
    ('q32',          'Q32K',               0x141FF5840, 'auto',        1, 'unpackQuaternion32 kernel entry'),
    ('q32',          'Q32C',               0x141FE4760, 'auto',        1, 'q32 B-spline caller entry'),
    ('occl',         'OCCL',               0x140258BF0, 'auto',        1, 'SoftwareOcclusionInner entry'),
    ('occl',         'PREP',               0x14025BA30, 'auto',        1, 'PrepareOcclusion entry'),
    ('pcb',          'PCB_WRAP',           0x14213A3E0, 'auto',        3, 'MeshPCB intersect wrapper (3 sibling hits)'),
    ('pcb',          'PCB_HEAD',           0x1421390F0, 'auto',        1, 'MeshPCB.IntersectImpl entry'),
    ('pcb',          'PCB_DEC',            0x14213920B, ('min', 36),   1, 'IntersectImpl leaf decode window (memcpy call + loop head + jae exit)'),
    ('raysphere',    'RS_CALLER',          0x14213859E, ('min', 20),   1, 'ColliderMesh.Raycast call IntersectRaySphere site'),
    ('raysphere',    'RS_FN',              0x14213E0C0, ('exact', 48), 0, 'IntersectRaySphere entry prefix (match_at-only; never scanned)'),
    ('pose',         'POSE',               0x141FC0320, 'auto',        1, 'hkaPose::setPoseLocalSpace entry'),
    ('pose',         'POSE_MODEL',         0x141FC0390, 'auto',        1, 'hkaPose::setPoseModelSpace entry'),
    ('pose',         'POSE_CALCBONE',      0x141FC1780, 'auto',        1, 'hkaPose::calculateBoneModelSpace entry'),
    ('cmd_sort',     'GATHER',             0x14023D027, ('min', 26),   1, 'Context.GatherCommands two-sort-call window'),
    ('cmd_sort',     'CMD_SORT',           0x140216DF0, 'auto',        2, 'stable merge sort of 16-byte render commands (2 hits)'),
    ('raytri',       'RT_TRI',             0x14213D3A0, 'auto',        1, 'IntersectRayTriangleWithNormal entry'),
    ('raytri',       'RT_LOOP',            0x14213B300, 'auto',        2, 'ray-vs-leaf loop without material filter (2 hits)'),
    ('alloc_lock',   'ALLOC_POOL_REALLOC', 0x14034ECA0, 'auto',        1, 'AllocatorPool.Reallocate entry'),
    ('alloc_lock',   'ALLOC_POOL_FREE',    0x14034ED60, 'auto',        1, 'AllocatorPool.Free entry'),
    ('alloc_lock',   'ALLOC_HEAP_ALLOC',   0x14034FCC0, 'auto',        1, 'AllocatorHeap.Allocate entry'),
    ('alloc_lock',   'ALLOC_HEAP_REALLOC', 0x14034FEA0, 'auto',        1, 'AllocatorHeap.Reallocate entry'),
    ('alloc_lock',   'ALLOC_HEAP_FREE',    0x14034FF50, 'auto',        1, 'AllocatorHeap.Free entry'),
    ('chain_wake',   'WAKE_ALL',           0x14005F980, 'auto',        1, 'TaskManager::JobPool.WakeAllThreads entry'),
    ('chain_wake',   'INNER_RUN',          0x14005EA70, 'auto',        1, 'TaskManager::JobPool::InnerThread.Run entry'),
    ('staging_pool', 'DYNBUF_MAP',         0x14021E610, 'auto',        1, 'DynamicBuffer.Map entry'),
    ('staging_pool', 'DYNBUF_UPLOAD',      0x14021E6E0, 'auto',        1, 'DynamicBuffer.Upload entry'),
    ('staging_pool', 'VTXBUF_MAP',         0x14021EF40, 'auto',        1, 'VertexBuffer.Map entry'),
    ('staging_pool', 'IDXBUF_MAP',         0x14021F6D0, 'auto',        1, 'IndexBuffer.Map entry'),
    ('staging_pool', 'UPLOAD_DRAW',        0x1402330E0, 'auto',        1, 'ImmediateContextDX11.UploadDrawBuffers entry'),
    ('staging_pool', 'UPLOAD_SRB',         0x140233300, 'auto',        1, 'ImmediateContextDX11.UploadShaderResourceBuffers entry'),
    ('frustum',      'FRUSTUM_B',          0x140257D90, 'auto',        1, 'Culling.FrustumBatch entry'),
    ('frustum',      'FRUSTUM_SPHERE',     0x140257CE0, 'auto',        1, 'Culling.FrustumSphereSingle entry'),
    ('frustum',      'FRUSTUM_AABB',       0x140257EB0, 'auto',        1, 'Culling.FrustumAABBSingle entry'),
    ('frustum',      'FRUSTUM_CHUNK',      0x140256C20, 'auto',        1, 'Culling.FrustumCullChunk entry'),
    ('cull_opt',     'CULL_TRIM',          0x140254230, ('exact', 26), 1, 'CullingManager 40960x16B vis clear loop + test dl,dl; je; call'),
    ('cull_opt',     'CULL_SCAN',          0x140254BD0, ('exact', 16), 1, 'Culling bucket-scan pre-loop zero-init'),
    ('skinning',     'QS_TO_MAT4',         0x142004930, 'auto',        1, 'hkQsTransformf::get4x4ColumnMajor entry'),
    ('skinning',     'SKIN_LOOP',          0x140271753, ('exact', 87), 1, 'Skinning bone transform loop body'),
]

EXTRA_MASK = {
    'DYNBUF_UPLOAD': (15,),       # staging offset (+0x90 Bench vs +0x88 Retail)
    'SKIN_LOOP':     (2, 23, 35), # register-allocation differences across builds
}

CONST_SIGS = {
    'SST2':          ('sst',      [0xF7, 0x119, 0x14D, 0x190]),
    'Q40':           ('q40',      [0x04, 0x0C, 0x25, 0xA7, 0xC9, 0xD1, 0xF7]),
    'OCCL':          ('occl',     [0x64, 0x21B]),
    'PCB_HEAD':      ('pcb',      [0x9C]),
    'RT_TRI':        ('raytri',   [0xFE]),
    'FRUSTUM_AABB':  ('frustum',  [0xB6]),
    'FRUSTUM_CHUNK': ('frustum',  [0x95]),
    'POSE_CALCBONE': ('pose',     [0x11F]),
}


def c_ident(name):
    return 'k' + name.title().replace('_', '')


def ida_insn_mask(ea, mask_displ32=True, mask_internal_rel=True):
    insn = ida_ua.insn_t()
    n = ida_ua.decode_insn(insn, ea)
    if n <= 0:
        return None, None
    raw = ida_bytes.get_bytes(ea, n)
    mask = [True] * n
    flags = ida_bytes.get_flags(ea)
    for op in insn.ops:
        if op.type == ida_ua.o_void:
            break
        off = op.offb
        end = n
        for op2 in insn.ops:
            if op2.type != ida_ua.o_void and op2.offb > off and op2.offb < end:
                end = op2.offb
        op_len = end - off if off > 0 else 0
        wc = False
        if op.type in (ida_ua.o_near, ida_ua.o_far):
            if mask_internal_rel or op_len >= 4:
                wc = True
        elif op.type == ida_ua.o_mem:
            wc = True
        elif op.type == ida_ua.o_displ and mask_displ32 and op_len >= 4:
            wc = True
        elif op.type == ida_ua.o_imm and ida_bytes.is_off(flags, op.n):
            wc = True
        if wc:
            if off == 0:
                off = max(1, min(end, n) - 4)
            end = min(end, n)
            for k in range(off, end):
                mask[k] = False
    return raw, mask


def ida_find_hits(pat_str, limit=10):
    seg = ida_segment.get_segm_by_name('.text')
    pats = ida_bytes.compiled_binpat_vec_t()
    err = ida_bytes.parse_binpat_str(pats, seg.start_ea, pat_str, 16)
    if err:
        raise RuntimeError(f'parse_binpat_str error: {err}')
    hits = []
    ea = seg.start_ea
    while len(hits) < limit:
        res = ida_bytes.bin_search(ea, seg.end_ea, pats, ida_bytes.BIN_SEARCH_FORWARD | ida_bytes.BIN_SEARCH_NOSHOW)
        found = res[0] if isinstance(res, tuple) else res
        if found == idaapi.BADADDR:
            break
        hits.append(found)
        ea = found + 1
    return hits


def extract_sig(ea, spec='auto', expect_hits=1, extra_mask=()):
    bs = bytearray()
    ms = []
    cur = ea
    keep_exact = isinstance(spec, tuple) and spec[0] == 'exact'
    exact_n = spec[1] if keep_exact else 0
    min_n = spec[1] if (isinstance(spec, tuple) and spec[0] == 'min') else 16
    while True:
        r, m = ida_insn_mask(cur, mask_displ32=(not keep_exact), mask_internal_rel=(not keep_exact))
        if not r:
            raise RuntimeError(f'decode failed at {cur:#x}')
        bs.extend(r)
        ms.extend(m)
        cur += len(r)
        if keep_exact:
            if len(bs) >= exact_n:
                break
        elif len(bs) >= min_n:
            p = ' '.join(f'{b:02X}' if ok else '?' for b, ok in zip(bs, ms))
            hits = ida_find_hits(p, expect_hits + 2)
            if len(hits) == expect_hits and ea in hits:
                r2, m2 = ida_insn_mask(cur, mask_displ32=True, mask_internal_rel=True)
                if r2:
                    bs.extend(r2)
                    ms.extend(m2)
                break
        if len(bs) > 1024:
            raise RuntimeError(f'exceeded 1024 B without hitting expect_hits={expect_hits} at {ea:#x}')
    for mo in extra_mask:
        if mo < len(ms):
            ms[mo] = False
    return ' '.join(f'{b:02X}' if ok else '?' for b, ok in zip(bs, ms)), len(bs)


def gen_sig_at(ea, expect_hits=1, min_len=16):
    pat, n = extract_sig(ea, ('min', min_len), expect_hits)
    fn = ida_funcs.get_func(ea)
    fname = ida_name.get_name(fn.start_ea) if fn else '(none)'
    print(f'// {fname} ({ea:#x}, {n} B, expectHits={expect_hits})')
    print(f'static const Sig kSig = {{"NAME", {expect_hits}, "{pat}"}};')
    return pat


def _const_checks(ea, offs):
    out = []
    for off in offs:
        insn = ida_ua.insn_t()
        n = ida_ua.decode_insn(insn, ea + off)
        if n <= 0:
            raise RuntimeError(f'const decode failed at {ea + off:#x}')
        rip_op = next((op for op in insn.ops if op.type == ida_ua.o_mem), None)
        if not rip_op:
            raise RuntimeError(f'no RIP-rel memory operand at {ea + off:#x}')
        disp = rip_op.offb if rip_op.offb > 0 else max(1, n - 4)
        tgt = rip_op.addr
        # Match gen_sigs.py: lea -> 16 bytes, else operand size from IDA dtype
        mnem = insn.get_canon_mnem()
        size = 16 if mnem == 'lea' else max(4, ida_ua.get_dtype_size(rip_op.dtype))
        bb = ida_bytes.get_bytes(tgt, size)
        seg = ida_segment.getseg(tgt)
        sec = ida_segment.get_segm_name(seg) if seg else '?'
        hexs = ''.join(f'\\x{c:02x}' for c in bb)
        out.append(f'    {{{off:#06x}, {disp}, {n}, {size}, "{hexs}"}}, // {mnem} ({sec})')
    return out


def generate_all(root_dir):
    mod_lines = {m: [] for m in MODULE_ORDER}
    total = 0
    for mod, name, ea, spec, exp, cmt in TARGETS:
        pat, n = extract_sig(ea, spec, exp, EXTRA_MASK.get(name, ()))
        total += n
        fn = ida_funcs.get_func(ea)
        fname = ida_name.get_name(fn.start_ea) if fn else ''
        sym = c_ident(name)
        mod_lines[mod].append(f'// {cmt} | IDA: {fname} @ {ea:#x} ({n} B, expectHits={exp})')
        mod_lines[mod].append(f'static const Sig {sym} = {{"{name}", {exp}, "{pat}"}};')
        if name in CONST_SIGS:
            cmod, offs = CONST_SIGS[name]
            c_lines = _const_checks(ea, offs)
            mod_lines[cmod].append(f'static const ConstCheck {sym}Consts[] = {{')
            mod_lines[cmod].extend(c_lines)
            mod_lines[cmod].append('};')
        mod_lines[mod].append('')
    sigs_dir = os.path.join(root_dir, 'src', 'sigs')
    os.makedirs(sigs_dir, exist_ok=True)
    for mod in MODULE_ORDER:
        p = os.path.join(sigs_dir, f'{mod}.h')
        with open(p, 'w', newline='\n') as f:
            f.write(f'// src/sigs/{mod}.h - IDA-extracted signatures for {mod} (tools/ida_gen_sigs.py).\n')
            f.write('#pragma once\n#include "sig_types.h"\n\nnamespace aobsig {\n\n')
            f.write('\n'.join(mod_lines[mod]))
            f.write('} // namespace aobsig\n')
    aob_sigs_path = os.path.join(root_dir, 'src', 'aob_sigs.h')
    with open(aob_sigs_path, 'w', newline='\n') as f:
        f.write('// aob_sigs.h - umbrella header including per-module IDA-style signatures under src/sigs/.\n')
        f.write('#pragma once\n#include "sigs/sig_types.h"\n')
        for mod in MODULE_ORDER:
            f.write(f'#include "sigs/{mod}.h"\n')
    print(f'wrote {len(MODULE_ORDER)} files under {sigs_dir} and src/aob_sigs.h ({total} total pattern bytes)')


if __name__ == '__main__':
    print('ida_gen_sigs.py loaded. Call generate_all(root_dir) or gen_sig_at(here()).')
