// gpu_opt_selftest.cpp - Offline + Live-Hardware D3D11 verification for Swiftcast Step 2-B GPU optimizations:
//   1) gpu_query_dnf   (QueryRingPoll DONOTFLUSH, bit-exact EVENT/OCCLUSION/TIMESTAMP_DISJOINT, VERIFY bit 262144)
//   2) gpu_cmd_batch   (CommandSetRenderTarget bitmask batched SRV unbind + ExecuteCommands +0x4E9/+0x5F2 UAV batch, VERIFY bit 524288)
//   3) gpu_copy_dedup  (ExecuteCommands op 0xB dirty tracking & elision, RTV/DSV/UAV/0xE invalidation, VERIFY bit 1048576)
//   4) gpu_shadow_cache(ExecuteCommands C3.0->C5.0 VIEW_32..63 zero-copy & lazy-save/restore, VERIFY bit 2097152)
//   5) status_json     (24 resolved, all 4 GPU features)
// Argument: bench (default) | retail
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <vector>
#include <cstring>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

__declspec(thread) static char g_tlsPad[0x40000];

static int g_fail = 0;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-112s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

// ---------------------------------------------------------------- Synthetic engine structs
struct FakeTex {
    uint8_t raw[0xA0] = {};
    void* views[4] = {};
    void init(uint32_t w, uint32_t h, uint32_t fmt, uint32_t flags, ID3D11Resource* res, void* rtvOrDsv)
    {
        memset(raw, 0, sizeof(raw));
        memset(views, 0, sizeof(views));
        views[0] = rtvOrDsv;
        *(uint32_t*)(raw + 56) = w;
        *(uint32_t*)(raw + 60) = h;
        *(uint32_t*)(raw + 64) = w;
        *(uint32_t*)(raw + 68) = h;
        *(uint32_t*)(raw + 72) = w;
        *(uint32_t*)(raw + 76) = h;
        *(uint32_t*)(raw + 88) = fmt;
        *(uint32_t*)(raw + 92) = flags;
        *(uint8_t*)(raw + 96) = 1;
        *(ID3D11Resource**)(raw + 104) = res;
        *(void***)(raw + 128) = views;
    }
};

struct FakeCmdRt {
    uint32_t op = 0;
    uint32_t numRtv = 1;
    void* rtv[5] = {};
    void* dsv = nullptr;
    uint16_t rtvMip = 0, dsvMip = 0, rtvSlice = 0, dsvSlice = 0;
};

struct FakeCmdClear {
    uint32_t op = 4;
    uint32_t flags = 0;
    float color[4] = {};
    float depth = 1.0f;
    uint8_t stencil = 0;
    uint8_t stencilMask = 0xFF;
    uint16_t pad = 0;
    uint64_t rectPtr = 0;
};

struct FakeCmdDraw {
    uint32_t op = 6;
    uint32_t pad[7] = {};
    uint32_t dsLo = 0;
    uint32_t dsHi = 0;
    uint32_t pad2[6] = {};
    uint64_t vs = 1;
    uint64_t ps = 1;
    uint64_t pad3[2] = {};
    uint32_t testSubViewId = 0;
};

struct FakeCmdViewports {
    uint32_t op = 2;
    uint32_t payload[31] = {};
};

struct FakeCmdCopy {
    uint32_t op = 0xB;
    uint32_t pad = 0;
    void* dstTex = nullptr;
    uint32_t dstSub = 0;
    uint32_t dstX = 0;
    uint32_t dstY = 0;
    uint32_t pad2 = 0;
    void* srcTex = nullptr;
    uint32_t srcSub = 0;
    uint32_t pad3 = 0;
    uint64_t boxPtr = 0;
    uint64_t pad4[2] = {};
    uint64_t extraPtr = 0;
};

struct FakeCmdSubView {
    uint32_t op = 0x13;
    uint32_t subViewId = 0;
};

struct FakeCmdCb {
    uint32_t op = 0xE;
    uint32_t pad = 0;
    void (*fn)(void*) = nullptr;
    void* arg = nullptr;
    uint32_t flags = 0;
    uint32_t pad2 = 0;
};

// Minimal fake Device + ImmediateContextDX11 for executing our real hooks cleanly
static uint8_t* g_fakeDev = nullptr;
static uint8_t* g_fakeImm = nullptr;
static ID3D11Device* g_d3dDev = nullptr;
static ID3D11DeviceContext* g_d3dCtx = nullptr;
static int g_extCbCalls = 0;
static void dummy_ext_cb(void*) { g_extCbCalls++; }

// Minimal helper to read back subresource 0 of a Texture2D into a byte vector
static bool read_tex2d(ID3D11Texture2D* tex, std::vector<uint8_t>& out, UINT rowBytes)
{
    D3D11_TEXTURE2D_DESC d = {};
    tex->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Texture2D* stg = nullptr;
    if (FAILED(g_d3dDev->CreateTexture2D(&sd, nullptr, &stg)) || !stg) return false;
    g_d3dCtx->CopySubresourceRegion(stg, 0, 0, 0, 0, tex, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m = {};
    bool ok = false;
    if (SUCCEEDED(g_d3dCtx->Map(stg, 0, D3D11_MAP_READ, 0, &m))) {
        out.resize((size_t)d.Height * rowBytes);
        for (UINT y = 0; y < d.Height; ++y)
            memcpy(out.data() + (size_t)y * rowBytes, (const uint8_t*)m.pData + (size_t)y * m.RowPitch, rowBytes);
        g_d3dCtx->Unmap(stg, 0);
        ok = true;
    }
    stg->Release();
    return ok;
}

// Helper: execute a real command list through our hooked hk_GpuExecCmd using a fake original executor
// that actually runs the D3D11 clears/copies/subview callbacks on g_d3dCtx.
static int g_origExecCopyCount = 0;
static int g_origExecClearCount = 0;
static int g_origExecSubViewCount = 0;
static std::vector<int> g_subViewLog;
static void (*g_subViewRenderFn)(uint32_t subViewId, ID3D11DeviceContext* ctx) = nullptr;

static int64_t __fastcall fake_orig_rt_frame(void* immCtx, const GpuCmdEntry* entries, uint32_t count)
{
    int ctr = 0;
    return hk_GpuExecCmd(immCtx, 30u, &ctr, entries, count);
}

static int64_t __fastcall fake_orig_exec_cmd(void* immCtxPtr, uint32_t viewId, int* cmdCounter,
                                             const GpuCmdEntry* entries, uint32_t count)
{
    uint8_t* imm = (uint8_t*)immCtxPtr;
    ID3D11DeviceContext* ctx = *(ID3D11DeviceContext**)(imm + 6072);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* cmd = (const uint8_t*)entries[i].cmd;
        if (!cmd) continue;
        const uint32_t op = *(const uint32_t*)cmd;
        if (op == 0) {
            for (int r = 0; r < 5; ++r) *(uint64_t*)(imm + 40 + r * 8) = *(const uint64_t*)(cmd + 8 + r * 8);
            *(uint64_t*)(imm + 80) = *(const uint64_t*)(cmd + 48);
            ID3D11RenderTargetView* rtvs[5] = {};
            for (int r = 0; r < 5; ++r) {
                const uint8_t* t = *(const uint8_t* const*)(cmd + 8 + r * 8);
                if (t) rtvs[r] = *(ID3D11RenderTargetView* const*)(*(const uint64_t*)(t + 128));
            }
            const uint8_t* d = *(const uint8_t* const*)(cmd + 48);
            ID3D11DepthStencilView* dsv = d ? *(ID3D11DepthStencilView* const*)(*(const uint64_t*)(d + 128)) : nullptr;
            ctx->OMSetRenderTargets(*(const UINT*)(cmd + 4), rtvs, dsv);
        } else if (op == 4) {
            g_origExecClearCount++;
            const uint32_t flags = *(const uint32_t*)(cmd + 4);
            if (flags & 1u) {
                const uint8_t* t = *(const uint8_t* const*)(imm + 40);
                if (t) {
                    auto* rtv = *(ID3D11RenderTargetView* const*)(*(const uint64_t*)(t + 128));
                    if (rtv) ctx->ClearRenderTargetView(rtv, (const float*)(cmd + 8));
                }
            }
            if (flags & 6u) {
                const uint8_t* t = *(const uint8_t* const*)(imm + 80);
                if (t) {
                    auto* dsv = *(ID3D11DepthStencilView* const*)(*(const uint64_t*)(t + 128));
                    if (dsv) ctx->ClearDepthStencilView(dsv, (flags >> 1) & 3u, *(const float*)(cmd + 24), *(const uint8_t*)(cmd + 28));
                }
            }
        } else if (op == 6) {
            const uint32_t sv = *(const uint32_t*)(cmd + 96);
            if (sv && g_subViewRenderFn) {
                g_subViewLog.push_back((int)sv);
                g_subViewRenderFn(sv, ctx);
            }
        } else if (op == 0xB) {
            g_origExecCopyCount++;
            const uint8_t* dstT = *(const uint8_t* const*)(cmd + 8);
            const uint8_t* srcT = *(const uint8_t* const*)(cmd + 32);
            ID3D11Resource* dRes = *(ID3D11Resource* const*)(dstT + 104);
            ID3D11Resource* sRes = *(ID3D11Resource* const*)(srcT + 104);
            ctx->CopySubresourceRegion(dRes, *(const UINT*)(cmd + 16), *(const UINT*)(cmd + 20), *(const UINT*)(cmd + 24), 0,
                                       sRes, *(const UINT*)(cmd + 40), nullptr);
        } else if (op == 0xE) {
            auto fn = *(void (* const*)(void*))(cmd + 8);
            if (fn) fn(*(void* const*)(cmd + 16));
        } else if (op == 0x13) {
            g_origExecSubViewCount++;
            const uint32_t sv = *(const uint32_t*)(cmd + 4);
            g_subViewLog.push_back((int)sv);
            if (g_subViewRenderFn) g_subViewRenderFn(sv, ctx);
        }
        if (cmdCounter) *cmdCounter += 1;
    }
    return 0;
}

// ---------------------------------------------------------------- Test 1: gpu_query_dnf
static void test_gpu_query(uint8_t* base)
{
    printf("\n[gpu_query_dnf]\n");
    g_feat[F_GPU_QUERY].requested = 1;
    *(uint8_t**)(base + g_res.gpuQueryDevPtr) = g_fakeDev;
    check(gpu_query_install(base, {true, true, true, true}) && o_QueryRingPoll != nullptr,
          "gpu_query_install hooked QueryRingPoll (+0x%X)", g_res.gpuQueryRing);

    struct FakeQueryObj {
        uint8_t pad[0x38] = {};
        uint32_t qType = 0;
        uint32_t pad2 = 0;
        ID3D11Asynchronous* d3dQ = nullptr;
        uint64_t value = 0;
        uint32_t state = 0;
    };
    static_assert(offsetof(FakeQueryObj, qType) == 0x38);
    static_assert(offsetof(FakeQueryObj, d3dQ) == 0x40);
    static_assert(offsetof(FakeQueryObj, value) == 0x48);
    static_assert(offsetof(FakeQueryObj, state) == 0x50);

    D3D11_QUERY_DESC qdTs = {D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC qdDj = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    ID3D11Query* qTs = nullptr;
    ID3D11Query* qDj = nullptr;
    g_d3dDev->CreateQuery(&qdTs, &qTs);
    g_d3dDev->CreateQuery(&qdDj, &qDj);
    check(qTs && qDj, "created live D3D11 TIMESTAMP + TIMESTAMP_DISJOINT queries");

    FakeQueryObj fq0, fq1;
    fq0.qType = 1; fq0.d3dQ = qTs; fq0.state = 3;
    fq1.qType = 4; fq1.d3dQ = qDj; fq1.state = 3;

    g_d3dCtx->Begin(qDj);
    g_d3dCtx->End(qTs);
    g_d3dCtx->End(qDj);
    g_d3dCtx->Flush();
    Sleep(5);

    std::vector<uint8_t> ring(0x10040, 0);
    *(FakeQueryObj**)(ring.data() + 0x10 + 0) = &fq0;
    *(FakeQueryObj**)(ring.data() + 0x10 + 8) = &fq1;
    *(uint32_t*)(ring.data() + 0x10010) = 2; // write head
    *(uint32_t*)(ring.data() + 0x10014) = 0; // cur slot
    *(uint32_t*)(ring.data() + 0x10018 + 0) = 0;
    *(uint32_t*)(ring.data() + 0x10018 + 4) = 2;

    auto fn = (PFN_QueryRingPoll)(base + g_res.gpuQueryRing);
    long long r0 = g_gpuQueryReady.load();
    fn(ring.data());
    // Wait once more if GPU was still retiring
    for (int retry = 0; retry < 10 && (fq0.state != 0 || fq1.state != 0); ++retry) {
        Sleep(2);
        *(uint32_t*)(ring.data() + 0x10014) = 0;
        *(uint32_t*)(ring.data() + 0x10018 + 0) = 0;
        *(uint32_t*)(ring.data() + 0x10018 + 4) = 2;
        fn(ring.data());
    }
    check(fq0.state == 0 && fq1.state == 0 && g_gpuQueryReady.load() >= r0 + 2,
          "QueryRingPoll completed TIMESTAMP + DISJOINT queries via DONOTFLUSH (ready=%lld)", g_gpuQueryReady.load() - r0);

    // Anti-starvation fallback: stuck streak >= kGpuQueryMaxDeferStreak forces one flush (flags=0)
    fq0.state = 3;
    g_d3dCtx->End(qTs);
    g_gpuQueryStuckIdx = 0;
    g_gpuQueryStuckStreak = kGpuQueryMaxDeferStreak;
    *(uint32_t*)(ring.data() + 0x10014) = 0;
    *(uint32_t*)(ring.data() + 0x10018 + 0) = 0;
    *(uint32_t*)(ring.data() + 0x10018 + 4) = 1;
    const long long fl0 = g_gpuQueryFlushes.load();
    fn(ring.data());
    const bool forcedFlush = (g_gpuQueryFlushes.load() == fl0 + 1);
    for (int retry = 0; retry < 10 && fq0.state != 0; ++retry) {
        Sleep(2);
        *(uint32_t*)(ring.data() + 0x10014) = 0;
        *(uint32_t*)(ring.data() + 0x10018 + 0) = 0;
        *(uint32_t*)(ring.data() + 0x10018 + 4) = 1;
        fn(ring.data());
    }
    check(forcedFlush && fq0.state == 0 && g_gpuQueryStuckStreak == 0,
          "gpu_query_dnf anti-starvation forced 1 flush after stuck streak (flushes=%lld)", g_gpuQueryFlushes.load() - fl0);

    // Runtime OFF -> ON
    feature_set(F_GPU_QUERY, false);
    check(g_feat[F_GPU_QUERY].on.load() == 0, "gpu_query_dnf runtime OFF");
    feature_set(F_GPU_QUERY, true);
    check(g_feat[F_GPU_QUERY].on.load() == 1, "gpu_query_dnf runtime ON");

#ifdef VERIFY_EQUIVALENCE
    const long long v0 = g_vGpuQuery.verified.load(), ok0 = g_vGpuQuery.ok.load(), mm0 = g_vGpuQuery.mismatches.load();
    fq0.state = 3;
    *(uint32_t*)(ring.data() + 0x10014) = 0;
    *(uint32_t*)(ring.data() + 0x10018 + 0) = 0;
    *(uint32_t*)(ring.data() + 0x10018 + 4) = 1;
    g_finTestCorrupt = 262144u;
    fn(ring.data());
    g_finTestCorrupt = 0;
    check(v0 >= 2 && ok0 == v0 && mm0 == 0 && g_vGpuQuery.mismatches.load() >= 1,
          "VERIFY gpu_query_dnf: clean %lld/%lld mm=%lld, negative corrupt caught (%lld)",
          ok0, v0, mm0, g_vGpuQuery.mismatches.load());
    g_vGpuQuery.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Patch integrity check
    uint8_t* pAt = g_feat[F_GPU_QUERY].patchAt[0];
    uint8_t sv = *pAt;
    DWORD op = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &op); *pAt ^= 0x5A;
    bool det = !feat_intact(F_GPU_QUERY) && strcmp(feat_state(F_GPU_QUERY), "OVERWRITTEN") == 0;
    *pAt = sv; VirtualProtect(pAt, 1, op, &op);
    check(det && feat_intact(F_GPU_QUERY), "gpu_query_dnf patch integrity detects overwrite -> OVERWRITTEN, restores");

    qTs->Release();
    qDj->Release();
}

// ---------------------------------------------------------------- Test 2: gpu_cmd_batch
static void test_gpu_batch(uint8_t* base)
{
    printf("\n[gpu_cmd_batch]\n");
    g_feat[F_GPU_BATCH].requested = 1;
    check(gpu_batch_install(base, {true, true, true, true}) && g_gpuBatchInstalled,
          "gpu_batch_install hooked SetRT (+0x%X) + UAV8 (+0x%X) + UAV9 (+0x%X)",
          g_res.gpuSetRt, g_res.gpuUavLoop8, g_res.gpuUavLoop9);

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 16; td.Height = 16; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* tex = nullptr;
    g_d3dDev->CreateTexture2D(&td, nullptr, &tex);
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    g_d3dDev->CreateRenderTargetView(tex, nullptr, &rtv);
    g_d3dDev->CreateShaderResourceView(tex, nullptr, &srv);
    g_d3dDev->CreateUnorderedAccessView(tex, nullptr, &uav);

    FakeTex fTex;
    fTex.init(16, 16, 28, 0, tex, rtv);
    memset(g_fakeImm, 0, 0x2000);
    *(ID3D11DeviceContext**)(g_fakeImm + 6072) = g_d3dCtx;

    // Bind SRV on PS slots 0, 1, 2 (contiguous), 5 (isolated), CS slot 3, VS slot 1
    ID3D11ShaderResourceView* srvs[6] = {srv, srv, srv, nullptr, nullptr, srv};
    g_d3dCtx->PSSetShaderResources(0, 6, srvs);
    g_d3dCtx->CSSetShaderResources(3, 1, &srv);
    g_d3dCtx->VSSetShaderResources(1, 1, &srv);
    *(uint64_t*)(g_fakeImm + 808 + 1 * 24) = (uint64_t)&fTex;
    *(uint32_t*)(g_fakeImm + 992) = (1u << 1);
    for (int s : {0, 1, 2, 5}) *(uint64_t*)(g_fakeImm + 1008 + s * 24) = (uint64_t)&fTex;
    *(uint32_t*)(g_fakeImm + 1768) = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 5);
    *(uint64_t*)(g_fakeImm + 5104 + 3 * 24) = (uint64_t)&fTex;
    *(uint32_t*)(g_fakeImm + 6056) = (1u << 3);

    FakeCmdRt rtCmd;
    rtCmd.rtv[0] = &fTex;
    auto fnSetRt = (PFN_CommandSetRenderTarget)(base + g_res.gpuSetRt);
    fnSetRt(g_fakeImm, &rtCmd);

    ID3D11ShaderResourceView* psOut[6] = {};
    ID3D11ShaderResourceView* vsOut[2] = {};
    ID3D11ShaderResourceView* csOut[4] = {};
    g_d3dCtx->PSGetShaderResources(0, 6, psOut);
    g_d3dCtx->VSGetShaderResources(0, 2, vsOut);
    g_d3dCtx->CSGetShaderResources(0, 4, csOut);
    bool srvCleared = (*(uint32_t*)(g_fakeImm + 992) == 0) && (*(uint32_t*)(g_fakeImm + 1768) == 0) &&
                      (*(uint32_t*)(g_fakeImm + 6056) == 0) &&
                      !vsOut[1] && !psOut[0] && !psOut[1] && !psOut[2] && !psOut[5] && !csOut[3];
    for (auto* p : psOut) if (p) p->Release();
    for (auto* p : vsOut) if (p) p->Release();
    for (auto* p : csOut) if (p) p->Release();
    check(srvCleared, "CommandSetRenderTarget batched SRV unbind cleared VS/PS/CS caches and D3D11 bindings");

    // Test hk_GpuBatchUnbindUavs directly on sparse + contiguous masks (0x3D = slots 0,2,3,4,5)
    ID3D11UnorderedAccessView* uavArr[8] = {uav, nullptr, uav, uav, uav, uav, nullptr, nullptr};
    g_d3dCtx->CSSetUnorderedAccessViews(0, 8, uavArr, nullptr);
    const uint32_t testMask = 0x3Du;
    *(uint32_t*)(g_fakeImm + 0x17AC) = testMask;
    for (uint32_t s = 0; s < 8; ++s) {
        if (testMask & (1u << s)) {
            *(uint64_t*)(g_fakeImm + 0x16E8 + s * 24) = (uint64_t)&fTex;
            *(uint64_t*)(g_fakeImm + 0x16E8 + s * 24 + 8) = 1;
        }
    }
    long long savedBefore = g_gpuBatchUavSaved.load();
    hk_GpuBatchUnbindUavs(g_fakeImm);
    ID3D11UnorderedAccessView* uavOut[8] = {};
    g_d3dCtx->CSGetUnorderedAccessViews(0, 8, uavOut);
    bool uavOk = (*(uint32_t*)(g_fakeImm + 0x17AC) == 0) && (g_gpuBatchUavSaved.load() == savedBefore + 3);
    for (uint32_t s = 0; s < 8; ++s) {
        if (uavOut[s]) { uavOk = false; uavOut[s]->Release(); }
        if (*(uint64_t*)(g_fakeImm + 0x16E8 + s * 24) != 0) uavOk = false;
    }
    check(uavOk, "hk_GpuBatchUnbindUavs cleared 5 UAVs (mask 0x3D) in 2 batched calls (3 saved)");

    // Execute real patched ExecuteCommands +0x4E9 / +0x5F2 stub via small trampoline caller (rcx=immCtx)
    // Verify stack alignment and register preservation across the real patched jump!
    auto call_patched_uav = [](uint8_t* site, uint8_t* immCtx, uint8_t* exitAddr) -> bool {
        // Save rbx, call into site with rsp 0 mod 16; temporarily patch exitAddr[0] = 0xC3 (ret)
        DWORD old = 0;
        VirtualProtect(exitAddr, 1, PAGE_EXECUTE_READWRITE, &old);
        const uint8_t savedByte = exitAddr[0];
        // Stub: push rbx; sub rsp, 0x08 (wait: on entry rsp=8 mod 16, push rbx -> 0 mod 16);
        //       mov rbx, rcx; mov rax, site; lea r10, [rip+after]; push r10 -> rsp=8 mod 16 (wait!)
        // Inside ExecuteCommands rsp is 0 mod 16 right before `cmp [rbx+17AC], 0`, so we push r10 AFTER aligning to 8 mod 16,
        // meaning we want `rsp` at `site` == 0 mod 16.
        // Entry to call_stub: rsp % 16 == 8.
        // push rbx (rsp % 16 == 0); lea r10, [after]; push r10 (rsp % 16 == 8); sub rsp, 8 (no, leave 0 mod 16):
        // Better: patch exitAddr with `mov rax, retSlot; jmp rax` (not needed; just ret + sub rsp, 8 cleanup!).
        static uint8_t stub[48];
        uint8_t* ex = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        memcpy(ex, "\x48\xB8\x00\x00\x00\x00\x00\x00\x00\x00\xFF\xE0", 12);
        // We save original 12 bytes of exitAddr
        uint8_t savedExit[12];
        memcpy(savedExit, exitAddr, 12);
        DWORD opE = 0; VirtualProtect(exitAddr, 12, PAGE_EXECUTE_READWRITE, &opE);
        // Entry to sc (via call): rsp % 16 == 8.
        // push rbx -> rsp % 16 == 0, matching ExecuteCommands at +0x4E9 / +0x5F2!
        memcpy(stub, "\x53\x48\x89\xCB\x48\xB8", 6); // push rbx; mov rbx,rcx; mov rax,site
        memcpy(stub + 6, &site, 8);
        memcpy(stub + 14, "\xFF\xE0", 2); // jmp rax (rsp % 16 == 0!)
        // after label in ex: pop rbx; ret
        memcpy(ex, "\x5B\xC3", 2);
        uint8_t jmpEx[12] = {0x48, 0xB8, 0,0,0,0,0,0,0,0, 0xFF, 0xE0};
        void* exPtr = ex;
        memcpy(jmpEx + 2, &exPtr, 8);
        memcpy(exitAddr, jmpEx, 12);
        FlushInstructionCache(GetCurrentProcess(), exitAddr, 12);
        FlushInstructionCache(GetCurrentProcess(), ex, 2);
        uint8_t* sc = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        memcpy(sc, stub, 16);
        FlushInstructionCache(GetCurrentProcess(), sc, 16);
        auto caller = (void(*)(void*))sc;
        caller(immCtx);
        memcpy(exitAddr, savedExit, 12);
        VirtualProtect(exitAddr, 12, opE, &opE);
        FlushInstructionCache(GetCurrentProcess(), exitAddr, 12);
        VirtualFree(sc, 0, MEM_RELEASE);
        VirtualFree(ex, 0, MEM_RELEASE);
        (void)savedByte;
        VirtualProtect(exitAddr, 1, old, &old);
        return true;
    };
    // Verify case 8 patch site (+0x4E9)
    *(uint32_t*)(g_fakeImm + 0x17AC) = 0x05u;
    *(uint8_t*)(g_fakeImm + 0x17B0) = 0;
    call_patched_uav(base + g_res.gpuUavLoop8, g_fakeImm, base + g_res.gpuUavExit);
    bool stub8Ok = (*(uint32_t*)(g_fakeImm + 0x17AC) == 0);
    // Verify case 9 patch site (+0x5F2)
    *(uint32_t*)(g_fakeImm + 0x17AC) = 0x82u;
    call_patched_uav(base + g_res.gpuUavLoop9, g_fakeImm, base + g_res.gpuUavExit);
    bool stub9Ok = (*(uint32_t*)(g_fakeImm + 0x17AC) == 0);
    check(stub8Ok && stub9Ok, "real patched ExecuteCommands +0x4E9 (case 8) and +0x5F2 (case 9) UAV stubs executed cleanly");

    // G-P2 quick subset: Viewport & Scissor dirty filtering, external mutation, multi-VP reset, and +0x17B0 flag
    {
        auto fnSetVp = (PFN_CommandSetViewport)(base + g_res.gpuSetVp);
        auto fnSetSc = (PFN_CommandSetScissorRects)(base + g_res.gpuSetScissor);
        const long long vp0 = g_gpuBatchVpSaved.load();
        const long long sc0 = g_gpuBatchScissorSaved.load();
        const int32_t r1[4] = {0, 0, 16, 16};
        fnSetVp(g_fakeImm, r1, 0.0f, 1.0f);
        fnSetVp(g_fakeImm, r1, 0.0f, 1.0f); // redundant -> saved
        // External mutation (simulating Dalamud ImGui) must NOT stay stale
        D3D11_VIEWPORT extVp = {1.5f, 1.5f, 8.0f, 8.0f, 0.0f, 1.0f};
        g_d3dCtx->RSSetViewports(1, &extVp);
        fnSetVp(g_fakeImm, r1, 0.0f, 1.0f); // must re-apply r1!
        UINT nVp = 2; D3D11_VIEWPORT gotVp[2] = {};
        g_d3dCtx->RSGetViewports(&nVp, gotVp);
        // Multi-viewport (nVp == 2) must re-apply single VP cleanly
        D3D11_VIEWPORT twoVp[2] = {{0.5f, 0.5f, 16.0f, 16.0f, 0.0f, 1.0f}, {0.5f, 0.5f, 8.0f, 8.0f, 0.0f, 1.0f}};
        g_d3dCtx->RSSetViewports(2, twoVp);
        fnSetVp(g_fakeImm, r1, 0.0f, 1.0f);
        struct ScCmd { uint32_t op; int32_t l, t, r, b; } scNeg = {3u, -5, -3, 100, 100};
        fnSetSc(g_fakeImm, &scNeg);
        fnSetSc(g_fakeImm, &scNeg); // redundant after clamp -> saved
        D3D11_RECT clamped = *(D3D11_RECT*)(g_fakeImm + 8);
        // All-null SetRT sets immCtx+0x17B0 = 1
        FakeCmdRt nullRt; nullRt.numRtv = 0;
        fnSetRt(g_fakeImm, &nullRt);
        // Note: preceding SetRT already applied {0,0,16,16} VP & scissor, so both calls match and are deduped.
        const bool nullFlag = (*(uint8_t*)(g_fakeImm + 0x17B0) == 1u);
        check(g_gpuBatchVpSaved.load() == vp0 + 2 && nVp == 1 && gotVp[0].TopLeftX == 0.5f && gotVp[0].Width == 16.0f &&
              g_gpuBatchScissorSaved.load() == sc0 + 2 && clamped.left == 0 && clamped.top == 0 && clamped.right == 16 && clamped.bottom == 16 &&
              nullFlag,
              "G-P2 quick subset: VP/scissor dedup (vp+%lld sc+%lld), external/multi-VP safe, clamp ok, +0x17B0=%d",
              g_gpuBatchVpSaved.load() - vp0, g_gpuBatchScissorSaved.load() - sc0, nullFlag ? 1 : 0);
    }

#ifdef VERIFY_EQUIVALENCE
    const long long bv0 = g_vGpuBatch.verified.load(), bo0 = g_vGpuBatch.ok.load(), bm0 = g_vGpuBatch.mismatches.load();
    *(uint32_t*)(g_fakeImm + 0x17AC) = 0x01u;
    g_finTestCorrupt = 524288u;
    hk_GpuBatchUnbindUavs(g_fakeImm);
    g_finTestCorrupt = 0;
    check(bv0 >= 2 && bo0 == bv0 && bm0 == 0 && g_vGpuBatch.mismatches.load() >= 1,
          "VERIFY gpu_cmd_batch: clean %lld/%lld mm=%lld, negative corrupt caught (%lld)",
          bo0, bv0, bm0, g_vGpuBatch.mismatches.load());
    g_vGpuBatch.mismatches.store(0);
    g_verifyFail.store(false);

    // M-4 regression: colliding SRV in cache slot 2 with bitmask bit 2 == 0 MUST trigger VERIFY MISMATCH
    {
        const long long mm0 = g_vGpuBatch.mismatches.load();
        *(uint64_t*)(g_fakeImm + 1008 + 2 * 24) = (uint64_t)&fTex;
        *(uint32_t*)(g_fakeImm + 1768) = 0u; // bit 2 deliberately cleared
        FakeTex fOther; fOther.init(16, 16, 28, 0, tex, rtv);
        FakeCmdRt rtOther; rtOther.rtv[0] = &fTex; rtOther.rtv[1] = &fOther; // force anyChanged
        fnSetRt(g_fakeImm, &rtOther);
        check(g_vGpuBatch.mismatches.load() >= mm0 + 1,
              "M-4 VERIFY gpu_cmd_batch catches colliding SRV outside active bitmask");
        *(uint64_t*)(g_fakeImm + 1008 + 2 * 24) = 0;
        *(uint64_t*)(g_fakeImm + 40 + 1 * 8) = 0;
        g_vGpuBatch.mismatches.store(0);
        g_verifyFail.store(false);
    }
#endif

    // Patch integrity across all 5 sites
    bool allDet = (g_feat[F_GPU_BATCH].npatch == 5);
    for (int pi = 0; pi < g_feat[F_GPU_BATCH].npatch; ++pi) {
        uint8_t* pAt = g_feat[F_GPU_BATCH].patchAt[pi];
        uint8_t sv = *pAt;
        DWORD op = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &op); *pAt ^= 0x5A;
        if (feat_intact(F_GPU_BATCH) || strcmp(feat_state(F_GPU_BATCH), "OVERWRITTEN") != 0) allDet = false;
        *pAt = sv; VirtualProtect(pAt, 1, op, &op);
    }
    check(allDet && feat_intact(F_GPU_BATCH), "gpu_cmd_batch all 5 patch sites detect overwrite -> OVERWRITTEN, restore");

    uav->Release();
    srv->Release();
    rtv->Release();
    tex->Release();
}

// ---------------------------------------------------------------- Test 3: gpu_copy_dedup
static void test_gpu_copy(uint8_t* base)
{
    printf("\n[gpu_copy_dedup]\n");
    g_feat[F_GPU_COPY].requested = 1;
    check(gpu_copy_install(base, {true, true, true, true}) && g_gpuExecHooksInstalled,
          "gpu_copy_install hooked RtFrame (+0x%X) + ExecCmd (+0x%X)", g_res.gpuRtFrame, g_res.gpuExecCmd);

    // Swap trampolines to our live-D3D11 fake executor for functional & pixel-exact testing
    PFN_GpuRtFrame savedRt = o_GpuRtFrame;
    PFN_GpuExecCmd savedEx = o_GpuExecCmd;
    o_GpuRtFrame = &fake_orig_rt_frame;
    o_GpuExecCmd = &fake_orig_exec_cmd;

    *(uint8_t**)(base + g_res.gpuDevicePtr) = g_fakeDev;
    memset(g_fakeDev, 0, 0x1000);
    memset(g_fakeImm, 0, 0x2000);
    *(ID3D11DeviceContext**)(g_fakeImm + 6072) = g_d3dCtx;

    D3D11_TEXTURE2D_DESC cd = {};
    cd.Width = 16; cd.Height = 16; cd.MipLevels = 1; cd.ArraySize = 1;
    cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; cd.SampleDesc.Count = 1;
    cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *cSrc = nullptr, *cDst = nullptr;
    ID3D11RenderTargetView *rtSrc = nullptr, *rtDst = nullptr;
    g_d3dDev->CreateTexture2D(&cd, nullptr, &cSrc);
    g_d3dDev->CreateTexture2D(&cd, nullptr, &cDst);
    g_d3dDev->CreateRenderTargetView(cSrc, nullptr, &rtSrc);
    g_d3dDev->CreateRenderTargetView(cDst, nullptr, &rtDst);

    D3D11_TEXTURE2D_DESC dd = cd;
    dd.Format = DXGI_FORMAT_R24G8_TYPELESS; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {};
    dsvd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ID3D11Texture2D *dSrc = nullptr, *dDst = nullptr;
    ID3D11DepthStencilView *dvSrc = nullptr, *dvDst = nullptr;
    g_d3dDev->CreateTexture2D(&dd, nullptr, &dSrc);
    g_d3dDev->CreateTexture2D(&dd, nullptr, &dDst);
    g_d3dDev->CreateDepthStencilView(dSrc, &dsvd, &dvSrc);
    g_d3dDev->CreateDepthStencilView(dDst, &dsvd, &dvDst);

    FakeTex fCSrc, fCDst, fDSrc, fDDst;
    fCSrc.init(16, 16, 28, 0, cSrc, rtSrc);
    fCDst.init(16, 16, 28, 0, cDst, rtDst);
    fDSrc.init(16, 16, 33360, 0, dSrc, dvSrc);
    fDDst.init(16, 16, 33360, 0, dDst, dvDst);

    FakeCmdRt bindCSrc; bindCSrc.rtv[0] = &fCSrc;
    FakeCmdClear clrRed; clrRed.flags = 1; clrRed.color[0] = 1.0f; clrRed.color[3] = 1.0f;
    FakeCmdCopy copyColor; copyColor.dstTex = &fCDst; copyColor.srcTex = &fCSrc;
    FakeCmdClear clrGreen; clrGreen.flags = 1; clrGreen.color[1] = 1.0f; clrGreen.color[3] = 1.0f;
    FakeCmdRt bindDSrc; bindDSrc.rtv[0] = nullptr; bindDSrc.numRtv = 0; bindDSrc.dsv = &fDSrc;
    FakeCmdClear clrDepth; clrDepth.flags = 2; clrDepth.depth = 0.5f;
    FakeCmdDraw drawReadOnlyDepth; drawReadOnlyDepth.dsLo = 0; drawReadOnlyDepth.dsHi = 0; // no depth/stencil write
    FakeCmdDraw drawWriteDepth; drawWriteDepth.dsLo = 2; drawWriteDepth.dsHi = 0; // DepthWriteMask=1
    FakeCmdCopy copyDepth; copyDepth.dstTex = &fDDst; copyDepth.srcTex = &fDSrc;
    FakeCmdCb extCb; extCb.fn = &dummy_ext_cb;

    // 6 back-to-back color copies -> 5 elided in perf mode, 0 byte mismatch
    g_origExecCopyCount = 0;
    long long elided0 = g_gpuCopyElided.load();
    GpuCmdEntry list1[] = {
        {0xC2000000u, 0, &bindCSrc},
        {0xC2000001u, 0, &clrRed},
        {0xCB000000u, 0, &copyColor},
        {0xCB000001u, 0, &copyColor},
        {0xCB000002u, 0, &copyColor},
        {0xCB000003u, 0, &copyColor},
        {0xCB000004u, 0, &copyColor},
        {0xCB000005u, 0, &copyColor},
    };
    hk_GpuRtFrame(g_fakeImm, list1, _countof(list1));
    std::vector<uint8_t> pxSrc, pxDst;
    read_tex2d(cSrc, pxSrc, 16 * 4);
    read_tex2d(cDst, pxDst, 16 * 4);
#ifdef VERIFY_EQUIVALENCE
    check(g_gpuCopyElided.load() - elided0 == 5 && pxSrc == pxDst,
          "gpu_copy_dedup (VERIFY): detected 5/6 redundant color copies, pixels bit-exact");
#else
    check(g_gpuCopyElided.load() - elided0 == 5 && g_origExecCopyCount == 1 && pxSrc == pxDst,
          "gpu_copy_dedup (perf): elided 5/6 color copies (exec=%d), pixels bit-exact", g_origExecCopyCount);
#endif

    // Clear invalidates color copy; read-only depth draw does NOT invalidate depth copy; depth-write draw & op 0xE DO invalidate
    g_origExecCopyCount = 0;
    elided0 = g_gpuCopyElided.load();
    GpuCmdEntry list2[] = {
        {0xC2000000u, 0, &bindDSrc},
        {0xC2000001u, 0, &clrDepth},
        {0xC2A00000u, 0, &copyDepth},          // executed (depth copy #1)
        {0xC2B00000u, 0, &drawReadOnlyDepth},  // does NOT write depth -> keep valid
        {0xC2FFFFFFu, 0, &copyDepth},          // ELIDED!
        {0xC3000000u, 0, &drawWriteDepth},     // writes depth -> invalidate
        {0xC4000000u, 0, &copyDepth},          // executed (depth copy #2)
        {0xC5000000u, 0, &extCb},              // op 0xE -> invalidate all
        {0xC6000000u, 0, &copyDepth},          // executed (depth copy #3)
    };
    hk_GpuRtFrame(g_fakeImm, list2, _countof(list2));
#ifdef VERIFY_EQUIVALENCE
    check(g_gpuCopyElided.load() - elided0 == 1,
          "gpu_copy_dedup invalidation (VERIFY): read-only depth kept, depth-write & op 0xE invalidated (elided=%lld)",
          g_gpuCopyElided.load() - elided0);
#else
    check(g_gpuCopyElided.load() - elided0 == 1 && g_origExecCopyCount == 3,
          "gpu_copy_dedup invalidation (perf): exec=3 elided=1 (read-only depth kept, write & 0xE invalidated)");
#endif

    // Empty sub-views (local shadow & non-shadow) preserve copy-dedup cache; draws==0 with op 0xE invalidates it
    {
        const int prevShOn = g_feat[F_GPU_SHADOW].on.load(std::memory_order_relaxed);
        g_feat[F_GPU_SHADOW].on.store(1, std::memory_order_relaxed);
        static GpuCmdEntry subCb33[1] = {{0x00000001u, 0, &extCb}};
        *(uint32_t*)(g_fakeDev + 0x900) = 0;
        *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 32) = nullptr;
        *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 32) = 0;
        *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 5) = nullptr;
        *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 5) = 0;
        *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 33) = subCb33;
        *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 33) = 1;
        FakeCmdSubView sv32; sv32.subViewId = 32;
        FakeCmdSubView sv5;  sv5.subViewId = 5;
        FakeCmdSubView sv33; sv33.subViewId = 33;
        GpuCmdEntry list3[] = {
            {0xC2000000u, 0, &bindCSrc},
            {0xC2000001u, 0, &clrRed},
            {0xC2A00000u, 0, &copyColor}, // copy #1
            {0xC3000000u, 0, &bindDSrc},
            {0xC3000001u, 0, &sv32},      // empty local shadow -> preserved
            {0xC3000002u, 0, &copyColor}, // ELIDED #1
            {0xC3000003u, 0, &sv5},       // empty non-shadow -> preserved
            {0xC3000004u, 0, &copyColor}, // ELIDED #2
            {0xC3000005u, 0, &sv33},      // draws==0 with op 0xE -> invalidated
            {0xC3000006u, 0, &copyColor}, // copy #2
        };
        g_origExecCopyCount = 0;
        elided0 = g_gpuCopyElided.load();
        const long long tiny0 = g_gpuShadowSkippedTiny.load();
        hk_GpuRtFrame(g_fakeImm, list3, _countof(list3));
        *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 33) = nullptr;
        *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 33) = 0;
        g_feat[F_GPU_SHADOW].on.store(prevShOn, std::memory_order_relaxed);
#ifdef VERIFY_EQUIVALENCE
        check(g_gpuCopyElided.load() - elided0 == 2 && g_gpuShadowSkippedTiny.load() >= tiny0 + 1,
              "gpu_copy_dedup empty sub-views (VERIFY): preserved across empty 32/5, invalidated by op 0xE in 33");
#else
        check(g_gpuCopyElided.load() - elided0 == 2 && g_origExecCopyCount == 2 &&
              g_gpuShadowSkippedTiny.load() >= tiny0 + 1,
              "gpu_copy_dedup empty sub-views (perf): exec=2 elided=2 skippedTiny=%lld",
              g_gpuShadowSkippedTiny.load() - tiny0);
#endif
    }

#ifdef VERIFY_EQUIVALENCE
    const long long cv0 = g_vGpuCopy.verified.load(), co0 = g_vGpuCopy.ok.load(), cm0 = g_vGpuCopy.mismatches.load();
    g_finTestCorrupt = 1048576u;
    hk_GpuRtFrame(g_fakeImm, list1, _countof(list1));
    g_finTestCorrupt = 0;
    check(cv0 >= 6 && co0 == cv0 && cm0 == 0 && g_vGpuCopy.mismatches.load() >= 1,
          "VERIFY gpu_copy_dedup: clean %lld/%lld mm=%lld, negative corrupt caught (%lld)",
          co0, cv0, cm0, g_vGpuCopy.mismatches.load());
    g_vGpuCopy.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Runtime toggle OFF -> ON
    feature_set(F_GPU_COPY, false);
    elided0 = g_gpuCopyElided.load();
    hk_GpuRtFrame(g_fakeImm, list1, _countof(list1));
    check(g_gpuCopyElided.load() == elided0, "gpu_copy_dedup runtime OFF skips elision");
    feature_set(F_GPU_COPY, true);

    o_GpuRtFrame = savedRt;
    o_GpuExecCmd = savedEx;

    dvDst->Release(); dvSrc->Release(); dDst->Release(); dSrc->Release();
    rtDst->Release(); rtSrc->Release(); cDst->Release(); cSrc->Release();
}

// ---------------------------------------------------------------- Test 4: gpu_shadow_cache
static ID3D11DepthStencilView* g_shTestDsv = nullptr;
static void render_fake_shadow_subview(uint32_t subViewId, ID3D11DeviceContext* ctx)
{
    const float depthVal = (subViewId == 32u) ? 0.25f : 0.75f;
    if (g_shTestDsv) ctx->ClearDepthStencilView(g_shTestDsv, D3D11_CLEAR_DEPTH, depthVal, 0);
}

static void test_gpu_shadow(uint8_t* base)
{
    printf("\n[gpu_shadow_cache]\n");
    g_feat[F_GPU_SHADOW].requested = 1;
    check(gpu_shadow_install(base, {true, true, true, true}) && g_feat[F_GPU_SHADOW].installed,
          "gpu_shadow_install enabled on shared hooks");

    PFN_GpuRtFrame savedRt = o_GpuRtFrame;
    PFN_GpuExecCmd savedEx = o_GpuExecCmd;
    o_GpuRtFrame = &fake_orig_rt_frame;
    o_GpuExecCmd = &fake_orig_exec_cmd;

    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = 16; dd.Height = 16; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_R24G8_TYPELESS; dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {};
    dsvd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ID3D11Texture2D* shTex = nullptr;
    ID3D11DepthStencilView* shDsv = nullptr;
    g_d3dDev->CreateTexture2D(&dd, nullptr, &shTex);
    g_d3dDev->CreateDepthStencilView(shTex, &dsvd, &shDsv);
    g_shTestDsv = shDsv;
    g_subViewRenderFn = &render_fake_shadow_subview;

    FakeTex fShDsv, fDummyRtv;
    fShDsv.init(16, 16, 33360, 0, shTex, shDsv);
    fDummyRtv.init(16, 16, 28, 0, nullptr, nullptr);

    FakeCmdRt bindSh; bindSh.numRtv = 1; bindSh.rtv[0] = &fDummyRtv; bindSh.dsv = &fShDsv;
    FakeCmdClear clrD1; clrD1.flags = 2; clrD1.depth = 1.0f; clrD1.stencilMask = 0xFF; clrD1.rectPtr = 0;
    FakeCmdSubView sv32; sv32.subViewId = 32;
    FakeCmdSubView sv33; sv33.subViewId = 33;

    // Populate Device sub-view entry table for frame 0, views 32 & 33 with pure op=6 draw commands
    static FakeCmdDraw drawSv32; drawSv32.op = 6; drawSv32.vs = 0; drawSv32.ps = 0; drawSv32.testSubViewId = 32;
    static FakeCmdDraw drawSv33; drawSv33.op = 6; drawSv33.vs = 0; drawSv33.ps = 0; drawSv33.testSubViewId = 33;
    static FakeCmdDraw dummyDrawNoSh; dummyDrawNoSh.op = 6; dummyDrawNoSh.vs = 0; dummyDrawNoSh.ps = 0;
    static FakeCmdCb cbSv32; cbSv32.fn = [](void*){ g_subViewLog.push_back(32); if (g_subViewRenderFn) g_subViewRenderFn(32u, g_d3dCtx); };
    static GpuCmdEntry subEmpty0[1] = {};
    static GpuCmdEntry subMixed32[3] = {
        {0x00000001u, 0, &cbSv32},
        {0x00000002u, 0, &dummyDrawNoSh},
        {0x00000003u, 0, &dummyDrawNoSh},
    };
    static GpuCmdEntry subSmall32[2] = {
        {0x00000001u, 0, &drawSv32},
        {0x00000002u, 0, &dummyDrawNoSh},
    };
    static GpuCmdEntry subSmall33[2] = {
        {0x00000001u, 0, &drawSv33},
        {0x00000002u, 0, &dummyDrawNoSh},
    };
    static GpuCmdEntry subHeavy32[16];
    static GpuCmdEntry subHeavy33[16];
    subHeavy32[0] = {0x00000001u, 0, &drawSv32};
    subHeavy33[0] = {0x00000001u, 0, &drawSv33};
    for (int k = 1; k < 16; ++k) {
        subHeavy32[k] = {0x00000001u + (uint32_t)k, 0, &dummyDrawNoSh};
        subHeavy33[k] = {0x00000001u + (uint32_t)k, 0, &dummyDrawNoSh};
    }

    *(uint32_t*)(g_fakeDev + 0x900) = 0;
    GpuCmdEntry listSingle[] = {
        {0xC3000032u, 0, &bindSh},
        {0xC3000033u, 0, &clrD1},
        {0xC3000034u, 0, &sv32},
        {0xC5000032u, 0, &bindSh},
        {0xC5000033u, 0, &clrD1},
        {0xC5000034u, 0, &sv32},
    };
    GpuCmdEntry listTwo[] = {
        {0xC3000032u, 0, &bindSh}, {0xC3000033u, 0, &clrD1}, {0xC3000034u, 0, &sv32},
        {0xC3000040u, 0, &bindSh}, {0xC3000041u, 0, &clrD1}, {0xC3000042u, 0, &sv33},
        {0xC5000032u, 0, &bindSh}, {0xC5000033u, 0, &clrD1}, {0xC5000034u, 0, &sv32},
        {0xC5000040u, 0, &bindSh}, {0xC5000041u, 0, &clrD1}, {0xC5000042u, 0, &sv33},
    };

    // Case 0: Empty (draws == 0) sub-view -> skipped without tracking or allocating
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 32) = subEmpty0;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 32) = 0;
    g_subViewLog.clear();
    const long long tiny0 = g_gpuShadowSkippedTiny.load();
    const long long hit0 = g_gpuShadowHits.load();
    const long long al0 = g_gpuShadowAllocs.load();
    hk_GpuRtFrame(g_fakeImm, listSingle, _countof(listSingle));
    check(g_gpuShadowSkippedTiny.load() >= tiny0 + 2 && g_gpuShadowHits.load() == hit0 && g_gpuShadowAllocs.load() == al0,
          "gpu_shadow_cache empty (draws=0): skipped without cache tracking or alloc");

    // Case 0b (D-1): sub-view containing op 0xE external callback is NOT cached
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 32) = subMixed32;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 32) = 3;
    const long long hitD1 = g_gpuShadowHits.load();
    hk_GpuRtFrame(g_fakeImm, listSingle, _countof(listSingle));
    check(g_gpuShadowHits.load() == hitD1, "D-1: gpu_shadow_cache rejects sub-view with op 0xE callback");

    // Case A: Small (draws = 2 < 16) -> single-light zero-copy works, 2-light does NOT alloc or lazy-restore
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 32) = subSmall32;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 32) = 2;
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 33) = subSmall33;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 33) = 2;
    g_subViewLog.clear();
    [[maybe_unused]] long long zc0 = g_gpuShadowZeroCopy.load(), rs0 = g_gpuShadowRestores.load();
    const long long alSmall0 = g_gpuShadowAllocs.load();
    hk_GpuRtFrame(g_fakeImm, listSingle, _countof(listSingle));
#ifdef VERIFY_EQUIVALENCE
    check(g_gpuShadowHits.load() >= 1 && g_vGpuShadow.mismatches.load() == 0 && g_gpuShadowAllocs.load() == alSmall0,
          "gpu_shadow_cache small single-light (VERIFY): hit recorded, 0 allocs, 0 depth mismatches");
#else
    check(g_gpuShadowZeroCopy.load() == zc0 + 1 && g_subViewLog.size() == 1 && g_gpuShadowAllocs.load() == alSmall0,
          "gpu_shadow_cache small single-light (perf): zero-copy hit, 0 allocs, 2nd VIEW_32 render skipped");
#endif
    rs0 = g_gpuShadowRestores.load();
    hk_GpuRtFrame(g_fakeImm, listTwo, _countof(listTwo));
    check(g_gpuShadowRestores.load() == rs0 && g_gpuShadowAllocs.load() == alSmall0,
          "gpu_shadow_cache small 2-light (draws<16): 0 pool allocs, 0 lazy restores");

    // Case D-2: op 2 (CommandSetViewports) change invalidates vpHash -> no false cache hit
    {
        FakeCmdViewports vpA, vpB;
        vpA.payload[0] = 0x11111111u;
        vpB.payload[0] = 0x22222222u;
        GpuCmdEntry listVpDiff[] = {
            {0xC3000031u, 0, &bindSh}, {0xC3000032u, 0, &vpA}, {0xC3000033u, 0, &clrD1}, {0xC3000034u, 0, &sv32},
            {0xC5000031u, 0, &bindSh}, {0xC5000032u, 0, &vpB}, {0xC5000033u, 0, &clrD1}, {0xC5000034u, 0, &sv32},
        };
        const long long hitD2 = g_gpuShadowHits.load();
        hk_GpuRtFrame(g_fakeImm, listVpDiff, _countof(listVpDiff));
        check(g_gpuShadowHits.load() == hitD2, "D-2: gpu_shadow_cache tracks op 2 (SetViewports) hash change");
    }

    // Case B: Heavy (draws = 16 >= 16) -> 2-light lazy save + restore via texture pool!
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 32) = subHeavy32;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 32) = 16;
    *(const GpuCmdEntry**)(g_fakeDev + 0xD8 + 8ull * 33) = subHeavy33;
    *(uint32_t*)(g_fakeDev + 0x648 + 4ull * 33) = 16;
    g_subViewLog.clear();
    zc0 = g_gpuShadowZeroCopy.load();
    rs0 = g_gpuShadowRestores.load();
    const long long alHeavy0 = g_gpuShadowAllocs.load();
    hk_GpuRtFrame(g_fakeImm, listTwo, _countof(listTwo));
#ifdef VERIFY_EQUIVALENCE
    check(g_vGpuShadow.verified.load() >= 3 && g_vGpuShadow.ok.load() == g_vGpuShadow.verified.load() &&
          g_gpuShadowAllocs.load() - alHeavy0 <= 2,
          "gpu_shadow_cache heavy 2-light (VERIFY): bit-exact (%lld/%lld), pool allocs=%lld",
          g_vGpuShadow.ok.load(), g_vGpuShadow.verified.load(), g_gpuShadowAllocs.load() - alHeavy0);
    // Negative corrupt test
    const long long sm0 = g_vGpuShadow.mismatches.load();
    g_finTestCorrupt = 2097152u;
    hk_GpuRtFrame(g_fakeImm, listSingle, _countof(listSingle));
    g_finTestCorrupt = 0;
    check(sm0 == 0 && g_vGpuShadow.mismatches.load() >= 1,
          "VERIFY gpu_shadow_cache: negative corrupt caught (%lld)", g_vGpuShadow.mismatches.load());
    g_vGpuShadow.mismatches.store(0);
    g_verifyFail.store(false);
#else
    std::vector<uint8_t> dAfter, dRef;
    read_tex2d(shTex, dAfter, 16 * 4);
    g_d3dCtx->ClearDepthStencilView(shDsv, D3D11_CLEAR_DEPTH, 0.75f, 0);
    read_tex2d(shTex, dRef, 16 * 4);
    check(g_gpuShadowRestores.load() == rs0 + 2 && g_subViewLog.size() == 2 && dAfter == dRef &&
          g_gpuShadowAllocs.load() - alHeavy0 <= 2,
          "gpu_shadow_cache heavy 2-light (perf): 2 lazy restores, pool allocs=%lld, final depth bit-exact",
          g_gpuShadowAllocs.load() - alHeavy0);
#endif

    // G-P4: 2-light shared-DSV with live SRV on texWrap+0x70 -> zero CopyResource restores, 2 SRV-swaps, origSrv restored!
#ifndef VERIFY_EQUIVALENCE
    {
        D3D11_TEXTURE2D_DESC ddSrv = dd;
        ddSrv.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* shTexSrv = nullptr;
        ID3D11DepthStencilView* shDsvSrv = nullptr;
        ID3D11ShaderResourceView* shOrigSrv = nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
        srvd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        g_d3dDev->CreateTexture2D(&ddSrv, nullptr, &shTexSrv);
        g_d3dDev->CreateDepthStencilView(shTexSrv, &dsvd, &shDsvSrv);
        g_d3dDev->CreateShaderResourceView(shTexSrv, &srvd, &shOrigSrv);
        g_shTestDsv = shDsvSrv;
        FakeTex fShSrv;
        fShSrv.init(16, 16, 33360, 0, shTexSrv, shDsvSrv);
        *(ID3D11ShaderResourceView**)(fShSrv.raw + 0x70) = shOrigSrv;
        FakeCmdRt bindSrv; bindSrv.numRtv = 1; bindSrv.rtv[0] = &fDummyRtv; bindSrv.dsv = &fShSrv;
        FakeCmdCb dummyCb; dummyCb.fn = &dummy_ext_cb;
        GpuCmdEntry listTwoSrv[] = {
            {0xC3000032u, 0, &bindSrv}, {0xC3000033u, 0, &clrD1}, {0xC3000034u, 0, &sv32},
            {0xC3000040u, 0, &bindSrv}, {0xC3000041u, 0, &clrD1}, {0xC3000042u, 0, &sv33},
            {0xC5000032u, 0, &bindSrv}, {0xC5000033u, 0, &clrD1}, {0xC5000034u, 0, &sv32},
            {0xC5000040u, 0, &bindSrv}, {0xC5000041u, 0, &clrD1}, {0xC5000042u, 0, &sv33},
        };
        GpuCmdEntry listTwoSrvCb[] = {
            {0xC3000032u, 0, &bindSrv}, {0xC3000033u, 0, &clrD1}, {0xC3000034u, 0, &sv32},
            {0xC3000040u, 0, &bindSrv}, {0xC3000041u, 0, &clrD1}, {0xC3000042u, 0, &sv33},
            {0xC5000032u, 0, &bindSrv}, {0xC5000033u, 0, &clrD1}, {0xC5000034u, 0, &sv32},
            {0xC5000040u, 0, &bindSrv}, {0xC5000041u, 0, &clrD1}, {0xC5000042u, 0, &sv33},
            {0xC5000050u, 0, &dummyCb},
        };
        gpu_release_shadow_textures();
        const long long alSrv0 = g_gpuShadowAllocs.load();
        const long long sw0 = g_gpuShadowSrvSwaps.load();
        const long long zcSrv0 = g_gpuShadowZeroCopy.load();
        const long long rsSrv0 = g_gpuShadowRestores.load();
        g_subViewLog.clear();
        *(uint64_t*)(g_fakeImm + 1008 + 2 * 24) = (uint64_t)&fShSrv;
        *(uint32_t*)(g_fakeImm + 1768) |= (1u << 2);
        g_d3dCtx->PSSetShaderResources(2, 1, &shOrigSrv);
        hk_GpuRtFrame(g_fakeImm, listTwoSrv, _countof(listTwoSrv));
        const bool restoredPtr = (*(ID3D11ShaderResourceView**)(fShSrv.raw + 0x70) == shOrigSrv);
        const bool cacheCleared = (*(uint64_t*)(g_fakeImm + 1008 + 2 * 24) == 0) &&
                                  ((*(uint32_t*)(g_fakeImm + 1768) & (1u << 2)) == 0);
        check(g_gpuShadowAllocs.load() == alSrv0 + 1 &&
              g_gpuShadowSrvSwaps.load() == sw0 + 1 &&
              g_gpuShadowZeroCopy.load() == zcSrv0 + 2 &&
              g_gpuShadowRestores.load() == rsSrv0 &&
              g_subViewLog.size() == 2 && restoredPtr && cacheCleared && !g_shSrvSwap.active,
              "G-P4 SRV-swap 2-light shared DSV: allocs=%lld swaps=%lld zeroCopy=%lld restores=%lld origSrv=%d cacheCleared=%d",
              g_gpuShadowAllocs.load() - alSrv0, g_gpuShadowSrvSwaps.load() - sw0,
              g_gpuShadowZeroCopy.load() - zcSrv0, g_gpuShadowRestores.load() - rsSrv0,
              restoredPtr ? 1 : 0, cacheCleared ? 1 : 0);
        const long long sw1 = g_gpuShadowSrvSwaps.load();
        const long long zcSrv1 = g_gpuShadowZeroCopy.load();
        const long long rsSrv1 = g_gpuShadowRestores.load();
        const int cb0 = g_extCbCalls;
        hk_GpuRtFrame(g_fakeImm, listTwoSrvCb, _countof(listTwoSrvCb));
        check(g_gpuShadowSrvSwaps.load() == sw1 + 1 &&
              g_gpuShadowZeroCopy.load() == zcSrv1 + 2 &&
              g_gpuShadowRestores.load() == rsSrv1 &&
              g_extCbCalls == cb0 + 1 && !g_shSrvSwap.active,
              "G-P4 SRV-swap 2-light + trailing op 0xE: swaps=%lld zeroCopy=%lld restores=%lld cb=%d",
              g_gpuShadowSrvSwaps.load() - sw1, g_gpuShadowZeroCopy.load() - zcSrv1,
              g_gpuShadowRestores.load() - rsSrv1, g_extCbCalls - cb0);
        g_shTestDsv = shDsv;
        shOrigSrv->Release();
        shDsvSrv->Release();
        shTexSrv->Release();
    }
#endif

    // M-3: Runtime OFF of BOTH copy & shadow keeps RtFrame relay active for 1 cleanup frame, frees pool, then detaches
    feature_set(F_GPU_COPY, false);
    feature_set(F_GPU_SHADOW, false);
    const bool relayKept = (g_gpuShadowNeedRelease.load() == 1) && (*g_gpuRtRelaySlot == g_gpuRtDetourPtr);
    ((PFN_GpuRtFrame)*g_gpuRtRelaySlot)(g_fakeImm, listSingle, _countof(listSingle));
    const bool relayDetached = (g_shPoolCount == 0) && (g_gpuShadowNeedRelease.load() == 0) &&
                               (*g_gpuRtRelaySlot == (void*)o_GpuRtFrame);
    check(relayKept && relayDetached,
          "M-3: GPU both-OFF keeps RtFrame relay 1 frame, frees pool, then detaches (kept=%d det=%d)",
          relayKept, relayDetached);
    feature_set(F_GPU_COPY, true);
    feature_set(F_GPU_SHADOW, true);

    gpu_exec_shutdown();
    o_GpuRtFrame = savedRt;
    o_GpuExecCmd = savedEx;
    g_subViewRenderFn = nullptr;
    g_shTestDsv = nullptr;
    shDsv->Release();
    shTex->Release();
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t* path = argc > 1 && _stricmp(argv[1], "retail") == 0 ? swiftcast_retail_exe() : swiftcast_bench_exe();
    uint8_t* base = test_map_and_resolve(path, false, g_tlsPad, sizeof(g_tlsPad));
    if (!base) return 2;

    const D3D_FEATURE_LEVEL req = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &req, 1,
                                   D3D11_SDK_VERSION, &g_d3dDev, &got, &g_d3dCtx);
    if (FAILED(hr) || !g_d3dDev || !g_d3dCtx) {
        printf("FAIL: D3D11CreateDevice failed hr=0x%08X\n", (unsigned)hr);
        return 1;
    }

    g_fakeDev = (uint8_t*)VirtualAlloc(nullptr, 0x100000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_fakeImm = (uint8_t*)VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    *(ID3D11DeviceContext**)(g_fakeDev + 0xE0AB0) = g_d3dCtx;

    test_gpu_query(base);
    test_gpu_batch(base);
    test_gpu_copy(base);
    test_gpu_shadow(base);

    char js[12288]; status_json(js, sizeof(js));
    char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
    check(strstr(js, wantRes) && strstr(js, "gpu_copy_dedup") &&
          strstr(js, "gpu_shadow_cache") && strstr(js, "gpu_query_dnf") && strstr(js, "gpu_cmd_batch"),
          "status_json reports resolved=%d and all 4 GPU features", (int)aob::T_COUNT);

    gpu_exec_shutdown();
    g_d3dCtx->Release();
    g_d3dDev->Release();
    VirtualFree(g_fakeImm, 0, MEM_RELEASE);
    VirtualFree(g_fakeDev, 0, MEM_RELEASE);

    printf("\ngpu_opt_selftest (%s %s): %s (%d failed checks)\n",
           argc > 1 && _stricmp(argv[1], "retail") == 0 ? "retail" : "bench", BUILD_KIND, g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
