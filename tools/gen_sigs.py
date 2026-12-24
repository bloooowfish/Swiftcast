# gen_sigs.py - verifies (and provides a Capstone fallback generator for) per-module IDA-style
# signatures (src/sigs/*.h + umbrella src/aob_sigs.h) against both BENCH and RETAIL exes.
# Primary extraction is via tools/ida_gen_sigs.py inside IDA Pro; --verify is the CI/patch check.
# Both exes are only READ ('rb'); nothing is ever written to the game folders.
#
#   python tools/gen_sigs.py --verify   -> read-only check of existing src/sigs/*.h against both exes
#   python tools/gen_sigs.py            -> Capstone fallback: writes src/sigs/*.h, src/aob_sigs.h, sigs_summary.txt
import os, sys, re, glob, argparse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from aob_lib import *

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

MODULE_ORDER = [
    'sst', 'icm', 'posttick', 'q40', 'q32', 'occl', 'pcb', 'raysphere',
    'pose', 'cmd_sort', 'raytri', 'alloc_lock', 'chain_wake', 'staging_pool',
    'frustum', 'cull_opt', 'skinning', 'gpu_opt', 'dlss',
]

# (module, name, bench VA, retail VA, spec, expectHits, comment)
# spec:
#   ('auto', max_len)            -> shortest unique insn-aligned prefix >= 16 B + 2 insns margin (capped at max_len)
#   ('min', min_len, max_len, m) -> shortest unique insn-aligned prefix >= min_len + m insns margin
#   ('exact', length)            -> exact byte span (for mid-fn patch spans or match_at-only sigs)
SIGS = [
    ('sst', 'SST2', 0x141DCA8D0, 0x141D15380, ('auto', 1960), 1, 'IntersectSweptSphereTriangle entry (X/Z early-out constants at +0xF7/+0x119/+0x14D/+0x190)'),

    ('icm', 'ICM',       0x14213AA80, 0x1420805A0, ('auto', 411), 2, 'IntersectCheckMaterial entry; 2 hits (disambiguated by fn_calls -> SST2 vs RT_TRI)'),
    ('icm', 'ICM_THUNK', 0x14213BB90, 0x1420816B0, ('exact', 24), 1, 'delegate thunk + "xor al,al; ret" neighbour'),
    ('icm', 'ICM_CB0',   0x14213BE80, 0x1420819A0, ('auto',  44), 1, 'ICM callback 0 (leaf)'),
    ('icm', 'ICM_CB1',   0x14213BEB0, 0x1420819D0, ('auto', 135), 1, 'ICM callback 1 (leaf)'),
    ('icm', 'ICM_CB2',   0x14213BD30, 0x142081850, ('auto', 102), 1, 'ICM callback 2'),
    ('icm', 'ICM_CB3',   0x14213BDA0, 0x1420818C0, ('auto', 213), 1, 'ICM callback 3'),

    ('posttick', 'PT_LOOP_A',    0x1402280E8, 0x140227108, ('exact',  30), 1, 'DeviceDX11.PostTick notifier loop A (vtbl+0x10); exact patch span'),
    ('posttick', 'PT_LOOP_C',    0x14022816C, 0x14022718C, ('exact',  38), 1, 'DeviceDX11.PostTick notifier loop C (vtbl+0x10); exact patch span'),
    ('posttick', 'PT_LOOP_B',    0x140228502, 0x140227522, ('exact',  32), 1, 'DeviceDX11.PostTick notifier loop B (vtbl+0x08); exact patch span'),
    ('posttick', 'NOTIF_LINK',   0x140216FF0, 0x140216890, ('auto',   87), 1, 'Notifier.Link entry (CS at +0x09, head at +0x16)'),
    ('posttick', 'NOTIF_UNLINK', 0x140217050, 0x1402168F0, ('auto',  117), 1, 'Notifier.Unlink entry (CS at +0x09, head at +0x30)'),
    ('posttick', 'TEX_MAP',      0x14021AEA0, 0x14021A740, ('auto',  264), 1, 'Texture Notifier[1] Map callback'),
    ('posttick', 'BUF_MAP',      0x14021F334, 0x14021E904, ('auto',   98), 2, 'DynBuf/VB Notifier[1] Map body (+0x14 of function); 2 hits'),
    ('posttick', 'IB_MAP',       0x14021FA50, 0x14021F020, ('auto',  136), 1, 'IndexBuffer Notifier[1] Map callback'),
    ('posttick', 'CB_UPLOAD',    0x140220330, 0x14021F900, ('auto',  164), 1, 'ConstantBuffer Notifier[2] Upload callback'),

    ('q40', 'Q40', 0x141FF5B80, 0x141F43D70, ('auto', 510), 1, 'unpackQuaternion40 entry'),

    ('q32', 'Q32K', 0x141FF5840, 0x141F43A30, ('auto', 825), 1, 'unpackQuaternion32 kernel entry (21 constant operands decoded from fn)'),
    ('q32', 'Q32C', 0x141FE4760, 0x141F30D80, ('auto', 149), 1, 'q32 B-spline caller entry (verified to call Q32K)'),

    ('occl', 'OCCL', 0x140258BF0, 0x140250240, ('auto',  570), 1, 'SoftwareOcclusionInner entry'),
    ('occl', 'PREP', 0x14025BA30, 0x140253080, ('auto', 1065), 1, 'PrepareOcclusion entry'),

    ('pcb', 'PCB_WRAP', 0x14213A3E0, 0x14207FF00, ('auto',  104), 3, 'MeshPCB intersect wrapper (3 sibling hits; disambiguated via fn_calls -> PCB_HEAD)'),
    ('pcb', 'PCB_HEAD', 0x1421390F0, 0x14207EC10, ('auto', 283), 1, 'MeshPCB.IntersectImpl entry'),
    ('pcb', 'PCB_DEC',  0x14213920B, 0x14207ED2B, ('min', 36, 56, 1), 1, 'IntersectImpl leaf decode window (memcpy call + loop head + jae exit)'),

    ('raysphere', 'RS_CALLER', 0x14213859E, 0x14207E0BE, ('min', 20, 48, 1), 1, 'ColliderMesh.Raycast call IntersectRaySphere site (+0xCE inside fn)'),
    ('raysphere', 'RS_FN',     0x14213E0C0, 0x142083BE0, ('exact', 48),       0, 'IntersectRaySphere entry prefix (match_at-only; never scanned across .text)'),

    ('pose', 'POSE',          0x141FC0320, 0x141F0C940, ('auto',  91), 1, 'hkaPose::setPoseLocalSpace entry'),
    ('pose', 'POSE_MODEL',    0x141FC0390, 0x141F0C9B0, ('auto',  91), 1, 'hkaPose::setPoseModelSpace entry'),
    ('pose', 'POSE_CALCBONE', 0x141FC1780, 0x141F0DDA0, ('auto', 497), 1, 'hkaPose::calculateBoneModelSpace entry (0.5f const at +0x11F)'),

    ('cmd_sort', 'GATHER',   0x14023D027, 0x14023BFF7, ('min', 26, 48, 1), 1, 'Context.GatherCommands two-sort-call window (+0x147 / +0x15C inside fn)'),
    ('cmd_sort', 'CMD_SORT', 0x140216DF0, 0x140216690, ('auto', 442),       2, 'stable merge sort of 16-byte render commands entry (2 hits: caller-verified)'),

    ('raytri', 'RT_TRI',  0x14213D3A0, 0x142082EC0, ('auto', 713), 1, 'IntersectRayTriangleWithNormal entry (0.001f const at +0xFE)'),
    ('raytri', 'RT_LOOP', 0x14213B300, 0x142080E20, ('auto', 352), 2, 'ray-vs-leaf loop without material filter entry (2 hits; disambiguated via fn_calls)'),

    ('alloc_lock', 'ALLOC_POOL_REALLOC', 0x14034ECA0, 0x140335F80, ('auto', 183), 1, 'AllocatorPool.Reallocate entry'),
    ('alloc_lock', 'ALLOC_POOL_FREE',    0x14034ED60, 0x140336040, ('auto', 448), 1, 'AllocatorPool.Free entry (test rdx,rdx + je rel32)'),
    ('alloc_lock', 'ALLOC_HEAP_ALLOC',   0x14034FCC0, 0x140336FA0, ('auto', 459), 1, 'AllocatorHeap.Allocate entry'),
    ('alloc_lock', 'ALLOC_HEAP_REALLOC', 0x14034FEA0, 0x140337180, ('auto', 166), 1, 'AllocatorHeap.Reallocate entry'),
    ('alloc_lock', 'ALLOC_HEAP_FREE',    0x14034FF50, 0x140337230, ('auto', 491), 1, 'AllocatorHeap.Free entry (test rdx,rdx + je rel32)'),

    ('chain_wake', 'WAKE_ALL',  0x14005F980, 0x140060B70, ('auto', 102), 1, 'TaskManager::JobPool.WakeAllThreads entry'),
    ('chain_wake', 'INNER_RUN', 0x14005EA70, 0x14005FC60, ('auto', 561), 1, 'TaskManager::JobPool::InnerThread.Run entry'),

    ('staging_pool', 'DYNBUF_MAP',    0x14021E610, 0x14021DCB0, ('auto', 186), 1, 'DynamicBuffer.Map entry'),
    ('staging_pool', 'DYNBUF_UPLOAD', 0x14021E6E0, 0x14021DD80, ('auto', 120), 1, 'DynamicBuffer.Upload entry (staging +0x0F masked)'),
    ('staging_pool', 'VTXBUF_MAP',    0x14021EF40, 0x14021E520, ('auto', 170), 1, 'VertexBuffer.Map entry'),
    ('staging_pool', 'IDXBUF_MAP',    0x14021F6D0, 0x14021ECA0, ('auto', 205), 1, 'IndexBuffer.Map entry'),
    ('staging_pool', 'UPLOAD_DRAW',   0x1402330E0, 0x1402320E0, ('auto', 463), 1, 'ImmediateContextDX11.UploadDrawBuffers entry'),
    ('staging_pool', 'UPLOAD_SRB',    0x140233300, 0x140232300, ('auto', 217), 1, 'ImmediateContextDX11.UploadShaderResourceBuffers entry'),

    ('frustum', 'FRUSTUM_B',      0x140257D90, 0x14024F3E0, ('auto',  276), 1, 'Culling.FrustumBatch entry'),
    ('frustum', 'FRUSTUM_SPHERE', 0x140257CE0, 0x14024F330, ('auto',  169), 1, 'Culling.FrustumSphereSingle entry'),
    ('frustum', 'FRUSTUM_AABB',   0x140257EB0, 0x14024F500, ('auto',  371), 1, 'Culling.FrustumAABBSingle entry'),
    ('frustum', 'FRUSTUM_CHUNK',  0x140256C20, 0x14024E290, ('auto', 1013), 1, 'Culling.FrustumCullChunk entry'),

    ('cull_opt', 'CULL_TRIM', 0x140254230, 0x14024B8E0, ('exact', 26), 1, 'CullingManager 40960x16B vis buffer clear loop + test dl,dl; je; call'),
    ('cull_opt', 'CULL_SCAN', 0x140254BD0, 0x14024C270, ('exact', 16), 1, 'Culling bucket-scan pre-loop zero-init (bx/si/di/r15d = 0; nop)'),

    ('skinning', 'QS_TO_MAT4', 0x142004930, 0x141F50F50, ('auto', 188), 1, 'hkQsTransformf::get4x4ColumnMajor entry'),
    ('skinning', 'SKIN_LOOP',  0x140271753, 0x140268E30, ('exact', 87), 1, 'Skinning bone transform loop body (through call get4x4ColumnMajor)'),

    ('gpu_opt', 'GPU_RT_FRAME',   0x1402358A0, 0x1402348A0, ('auto', 120), 1, 'RenderThread_Frame entry (calls ExecuteCommands at +0x10C)'),
    ('gpu_opt', 'GPU_EXEC_CMD',   0x140235B10, 0x140234B10, ('auto', 120), 1, 'ImmediateContextDX11.ExecuteCommands entry'),
    ('gpu_opt', 'GPU_QUERY_RING', 0x14023B5D0, 0x14023A5A0, ('auto', 120), 1, 'QueryRingPoll entry (GetData flags=0)'),
    ('gpu_opt', 'GPU_SET_RT',     0x14022C660, 0x14022B680, ('auto', 120), 1, 'ImmediateContextDX11.CommandSetRenderTarget entry'),

    ('dlss', 'DLSS_UPDATE',    0x14038E610, 0x1403758A0, ('auto', 120), 1, 'Client::Graphics::PostEffect::Dlss.UpdateSettings entry'),
    ('dlss', 'DLSS_INIT',      0x14038EA90, 0x140375D20, ('auto', 120), 1, 'Dlss.Init entry (calls NGX_Init at +0x32)'),
    ('dlss', 'DLSS_OPT_SET',   0x14038F360, 0x1403765F0, ('auto', 120), 1, 'Dlss.QueryOptimalSettings entry'),
    ('dlss', 'DLSS_QUEUE_CRT', 0x14038ED30, 0x140375FC0, ('auto', 120), 1, 'Dlss.QueueCreateFeature entry'),
    ('dlss', 'DLSS_CRT_CB',    0x14038F530, 0x1403767C0, ('auto', 120), 1, 'Dlss CreateFeature render callback entry'),
    ('dlss', 'NGX_INIT',       0x142128440, 0x14206DFD0, ('auto', 120), 1, 'NVSDK_NGX_D3D11_Init static wrapper entry'),
    ('dlss', 'NGX_EVAL_EXT',   0x140392850, 0x140379AE0, ('auto', 120), 1, 'NGX_D3D11_EVALUATE_DLSS_EXT static wrapper entry'),
]

# Known struct-offset / register-allocation displacements inside the chosen window that shift between Bench and Retail:
EXTRA_MASK = {
    'DYNBUF_UPLOAD': [15],          # staging (+0x0F)
    'SKIN_LOOP':     [2, 23, 35],   # register allocation diffs: [rdi/rsi], [r14/r15+rax], r12/r13
}

# Constants our kernels embed or read by value (resolved relative to function/site start; verified bit for bit):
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


def choose_window(B, R, name, bva, rva_, spec, expHits):
    kind = spec[0]
    if kind == 'exact':
        n = spec[1]
        code, mask, insns = masked_pattern(B, B.rva(bva), n)
        for mo in EXTRA_MASK.get(name, ()):
            if mo < n: mask[mo] = False
        assert sum(i.size for i in insns) == n, f'{name}: exact window {n} does not end on insn boundary'
        return code, mask, insns
    min_len = 16 if kind == 'auto' else spec[1]
    max_len = spec[1] if kind == 'auto' else spec[2]
    margin = 2 if kind == 'auto' else spec[3]
    code, mask, insns = masked_pattern(B, B.rva(bva), max_len)
    for mo in EXTRA_MASK.get(name, ()):
        if mo < max_len: mask[mo] = False
    cur = 0
    for idx, ins in enumerate(insns):
        cur += ins.size
        if cur < min_len: continue
        bad, _ = diffs(B, B.rva(bva), R, R.rva(rva_), cur, mask[:cur])
        if bad: continue
        hb = scan_text(B, code[:cur], mask[:cur], expHits + 2)
        if len(hb) != expHits or B.rva(bva) not in hb: continue
        hr = scan_text(R, code[:cur], mask[:cur], expHits + 2)
        if len(hr) != expHits or R.rva(rva_) not in hr: continue
        chosen = cur
        for j in range(1, margin + 1):
            if idx + j < len(insns):
                cand = chosen + insns[idx + j].size
                bad2, _ = diffs(B, B.rva(bva), R, R.rva(rva_), cand, mask[:cand])
                if not bad2:
                    chosen = cand
        return code[:chosen], mask[:chosen], insns[:idx + margin + 1]
    raise RuntimeError(f'{name}: no unique IDA window found within {max_len} B')


def write_sigs(bench_path=BENCH, retail_path=RETAIL):
    B = Img(bench_path); R = Img(retail_path)
    print(f'bench  {bench_path} TimeDateStamp {B.tds:#x} SizeOfImage {B.size:#x}')
    print(f'retail {retail_path} TimeDateStamp {R.tds:#x} SizeOfImage {R.size:#x}')
    mod_lines = {m: [] for m in MODULE_ORDER}
    summary = []
    ok_all = True
    total_bytes = 0
    consts = {}
    for mod, name, bva, rva_, spec, expHits, cmt in SIGS:
        code, mask, _ = choose_window(B, R, name, bva, rva_, spec, expHits)
        n = len(code)
        total_bytes += n
        bad, raw = diffs(B, B.rva(bva), R, R.rva(rva_), n, mask)
        if expHits == 0:
            ok = (not bad) and match_at(B, B.rva(bva), code, mask) and match_at(R, R.rva(rva_), code, mask)
            hb_n = hr_n = 0
        else:
            hb = scan_text(B, code, mask, expHits + 2)
            hr = scan_text(R, code, mask, expHits + 2)
            hb_n = len(hb); hr_n = len(hr)
            ok = (not bad) and hb_n == expHits and hr_n == expHits and B.rva(bva) in hb and R.rva(rva_) in hr
        ok_all &= ok
        summary.append(f'{name:18s} len {n:4d} wild {mask.count(False):2d} | bench {bva:#x} hits {hb_n} | retail {rva_:#x} hits {hr_n} '
                       f'raw diffs {len(raw):2d} unmasked {len(bad)} -> {"OK" if ok else "FAIL"}')
        print(summary[-1])
        pat = pat_str(code, mask).split(' ')
        chunks = [' '.join(pat[i:i + 24]) for i in range(0, len(pat), 24)]
        sym = c_ident(name)
        mod_lines[mod].append(f'// {cmt} (bench {bva:#x} / retail {rva_:#x}, {n} B, expectHits={expHits})')
        if len(chunks) == 1:
            mod_lines[mod].append(f'static const Sig {sym} = {{"{name}", {expHits}, "{chunks[0]}"}};')
        else:
            body = '\n'.join(f'    "{c}{" " if j + 1 < len(chunks) else ""}"' for j, c in enumerate(chunks))
            mod_lines[mod].append(f'static const Sig {sym} = {{"{name}", {expHits},\n{body}}};')
        if name in CONST_SIGS:
            cmod, offs = CONST_SIGS[name]
            span = max(offs) + 16
            rb = {x[1]: x for x in refs(B, B.rva(bva), span) if x[0] == 'rip'}
            rr = {x[1]: x for x in refs(R, R.rva(rva_), span) if x[0] == 'rip'}
            items = []
            for off in offs:
                x = rb[off]; y = rr[off]
                size = x[5] if x[5] and 'lea' not in x[6] else 16
                bb = B.b(x[4], size); rbb = R.b(y[4], size)
                assert bb == rbb, f'{name}+{off:#x}: constant differs between bench and retail'
                items.append((off, x[2], x[3], size, bb, x[6], sec_of(B, x[4])))
            consts[name] = (cmod, items)
            mod_lines[cmod].append(f'static const ConstCheck {sym}Consts[] = {{')
            for off, do, end, size, bb, txt, sec in items:
                hexs = ''.join(f'\\x{c:02x}' for c in bb)
                mod_lines[cmod].append(f'    {{{off:#06x}, {do}, {end}, {size}, "{hexs}"}}, // {txt} ({sec})')
            mod_lines[cmod].append('};')
        mod_lines[mod].append('')

    sigs_dir = os.path.join(ROOT, 'src', 'sigs')
    os.makedirs(sigs_dir, exist_ok=True)
    for mod in MODULE_ORDER:
        p = os.path.join(sigs_dir, f'{mod}.h')
        with open(p, 'w', newline='\n') as f:
            f.write(f'// src/sigs/{mod}.h - IDA-style signatures for {mod} (auto-generated by tools/gen_sigs.py; safe to hand-edit on patches).\n')
            f.write('#pragma once\n#include "sig_types.h"\n\nnamespace aobsig {\n\n')
            f.write('\n'.join(mod_lines[mod]))
            f.write('} // namespace aobsig\n')

    aob_sigs_path = os.path.join(ROOT, 'src', 'aob_sigs.h')
    with open(aob_sigs_path, 'w', newline='\n') as f:
        f.write('// aob_sigs.h - umbrella header including per-module IDA-style signatures under src/sigs/.\n')
        f.write(f'// Bench TimeDateStamp {B.tds:#010x} SizeOfImage {B.size:#x} | Retail TimeDateStamp {R.tds:#010x} SizeOfImage {R.size:#x}\n')
        f.write('#pragma once\n#include "sigs/sig_types.h"\n')
        for mod in MODULE_ORDER:
            f.write(f'#include "sigs/{mod}.h"\n')

    rep = os.path.join(ROOT, 'out', 'reports', 'retail_port')
    os.makedirs(rep, exist_ok=True)
    with open(os.path.join(rep, 'sigs_summary.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(summary) + '\n')
        for name, (cmod, items) in consts.items():
            for off, do, end, size, bb, txt, sec in items:
                f.write(f'const {name}+{off:#x} {txt} ({sec}) {size} B = {bb.hex()} (bench == retail)\n')
    print(f'wrote {len(MODULE_ORDER)} files under src/sigs/ ({total_bytes} total pattern bytes) - all signatures', 'OK' if ok_all else 'FAILED')
    return 0 if ok_all else 1


def parse_pat(pat):
    code, mask = [], []
    for tok in pat.split():
        if tok in ('?', '??'):
            code.append(0); mask.append(False)
        else:
            code.append(int(tok, 16)); mask.append(True)
    return bytes(code), mask


def verify_sigs(bench_path=BENCH, retail_path=RETAIL):
    B = Img(bench_path); R = Img(retail_path)
    va_map = {name: (bva, rva_) for _, name, bva, rva_, _, _, _ in SIGS}
    sigs_dir = os.path.join(ROOT, 'src', 'sigs')
    text = ''
    for p in sorted(glob.glob(os.path.join(sigs_dir, '*.h'))):
        if os.path.basename(p) == 'sig_types.h': continue
        with open(p, 'r') as f: text += f.read() + '\n'

    sig_rx = re.compile(r'static\s+const\s+Sig\s+(\w+)\s*=\s*\{\s*"([^"]+)"\s*,\s*(\d+)\s*,\s*((?:"[^"]*"\s*)+)\};', re.S)
    str_rx = re.compile(r'"([^"]*)"')
    ok_all = True
    seen_names = set()
    for m in sig_rx.finditer(text):
        sym, name, expHits, body = m.group(1), m.group(2), int(m.group(3)), m.group(4)
        pat = ' '.join(str_rx.findall(body))
        code, mask = parse_pat(pat)
        if name not in va_map:
            ok_all = False
            print(f'verify FAIL: unknown sig {name}')
            continue
        bva, rva_ = va_map[name]
        if expHits == 0:
            ok = match_at(B, B.rva(bva), code, mask) and match_at(R, R.rva(rva_), code, mask)
            hb_n = hr_n = 0
        else:
            hb = scan_text(B, code, mask, expHits + 2)
            hr = scan_text(R, code, mask, expHits + 2)
            hb_n = len(hb); hr_n = len(hr)
            ok = hb_n == expHits and hr_n == expHits and B.rva(bva) in hb and R.rva(rva_) in hr
        ok_all &= ok; seen_names.add(name)
        print(f'verify {name:18s} len={len(code):3d} wild={mask.count(False):2d} B={hb_n} R={hr_n} exp={expHits} -> {"OK" if ok else "FAIL"}')

    missing_sigs = {n for _, n, *_ in SIGS} - seen_names
    if missing_sigs:
        ok_all = False
        print(f'verify FAIL: missing signatures in src/sigs/*.h: {sorted(missing_sigs)}')

    const_rx = re.compile(r'static\s+const\s+ConstCheck\s+(\w+)Consts\[\]\s*=\s*\{(.*?)\};', re.S)
    item_rx = re.compile(r'\{\s*(0x[0-9a-fA-F]+|\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*"([^"]+)"\s*\}')
    seen_consts = set()
    for m in const_rx.finditer(text):
        sym, body = m.group(1), m.group(2)
        name = next((n for _, n, *_ in SIGS if c_ident(n) == sym), None)
        if not name or name not in CONST_SIGS:
            ok_all = False
            print(f'verify FAIL: unexpected ConstCheck {sym}Consts')
            continue
        seen_consts.add(name)
        bva, rva_ = va_map[name]
        for it in item_rx.finditer(body):
            at = int(it.group(1), 0); disp = int(it.group(2)); end = int(it.group(3)); size = int(it.group(4))
            expected = bytes(int(h, 16) for h in it.group(5).split('\\x')[1:])
            assert len(expected) == size
            for tag, img, va in (('B', B, bva), ('R', R, rva_)):
                fn = img.rva(va)
                rel = int.from_bytes(img.b(fn + at + disp, 4), 'little', signed=True)
                tgt = fn + at + end + rel
                got = img.b(tgt, size)
                if got != expected:
                    ok_all = False
                    print(f'verify CONST FAIL {name}+{at:#x} ({tag}): got {got.hex()} != {expected.hex()}')

    missing_consts = set(CONST_SIGS.keys()) - seen_consts
    if missing_consts:
        ok_all = False
        print(f'verify FAIL: missing ConstCheck tables: {sorted(missing_consts)}')

    aob_sigs_path = os.path.join(ROOT, 'src', 'aob_sigs.h')
    with open(aob_sigs_path, 'r') as f:
        aob_sigs_txt = f.read()
    missing_mods = [mod for mod in MODULE_ORDER if f'#include "sigs/{mod}.h"' not in aob_sigs_txt]
    if missing_mods:
        ok_all = False
        print(f'verify FAIL: src/aob_sigs.h missing includes: {missing_mods}')

    all_ok = ok_all and len(seen_names) == len(SIGS) and seen_consts == set(CONST_SIGS.keys()) and not missing_mods
    print(f'--verify checked {len(seen_names)} signatures and CONST_SIGS ({len(seen_consts)}/{len(CONST_SIGS)}) ->', 'OK' if all_ok else 'FAILED')
    return 0 if all_ok else 1


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description='Verify or generate Swiftcast AOB signatures.')
    ap.add_argument('--verify', action='store_true', help='Verify src/sigs/*.h and src/aob_sigs.h read-only')
    ap.add_argument('--bench', default=BENCH, help='Path to Bench ffxiv_dx11.exe')
    ap.add_argument('--retail', default=RETAIL, help='Path to Retail ffxiv_dx11.exe')
    args = ap.parse_args()
    if args.verify:
        sys.exit(verify_sigs(args.bench, args.retail))
    sys.exit(write_sigs(args.bench, args.retail))
