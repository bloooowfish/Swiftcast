// features/dxgi.h - Rank 2: DXGI flip-model swap chain upgrade, ALLOW_TEARING, RTV rebind, and SetMaximumFrameLatency.
#pragma once

static std::atomic<int> g_latApplied{-1}, g_latBefore{-1};

typedef HRESULT(WINAPI* PFN_CreateDXGIFactory)(REFIID, void**);
typedef HRESULT(WINAPI* PFN_D3D11CreateDevice)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                               ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateSwapChain)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateSwapChainForHwnd)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                               const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Present)(IDXGISwapChain*, UINT, UINT);
typedef ULONG(STDMETHODCALLTYPE* PFN_Release)(IDXGISwapChain*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetFullscreenState)(IDXGISwapChain*, BOOL, IDXGIOutput*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_ResizeBuffers)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static PFN_CreateDXGIFactory o_CreateDXGIFactory, o_CreateDXGIFactory1;
static PFN_D3D11CreateDevice o_D3D11CreateDevice;

// vtable slot registry: several COM classes may be involved (overlays, wrappers).
struct VtEntry { void** vtbl; int slot; void* orig; };
static VtEntry g_vt[32];
static int g_vtCount;
static SRWLOCK g_vtLock = SRWLOCK_INIT;

static void* vt_orig(void* obj, int slot)
{
    void** vt = *(void***)obj;
    AcquireSRWLockShared(&g_vtLock);
    void* r = nullptr;
    for (int i = 0; i < g_vtCount; ++i) if (g_vt[i].vtbl == vt && g_vt[i].slot == slot) { r = g_vt[i].orig; break; }
    ReleaseSRWLockShared(&g_vtLock);
    return r;
}

static void vt_hook(void* obj, int slot, void* fn, const char* what)
{
    void** vt = *(void***)obj;
    AcquireSRWLockExclusive(&g_vtLock);
    for (int i = 0; i < g_vtCount; ++i)
        if (g_vt[i].vtbl == vt && g_vt[i].slot == slot) { ReleaseSRWLockExclusive(&g_vtLock); return; }
    if (vt[slot] == fn || g_vtCount >= 32) { ReleaseSRWLockExclusive(&g_vtLock); return; }
    DWORD old;
    if (VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old)) {
        g_vt[g_vtCount++] = {vt, slot, vt[slot]};
        vt[slot] = fn;
        VirtualProtect(&vt[slot], sizeof(void*), old, &old);
        logf("dxgi: vtable hook %s (vtbl %p slot %d)", what, vt, slot);
    }
    ReleaseSRWLockExclusive(&g_vtLock);
}

struct SwapState {
    std::atomic<IDXGISwapChain*> sc{nullptr};
    ID3D11DeviceContext* ctx;
    UINT buffers, addedFlags;
    bool tearing, fullscreen;
    std::atomic<long long> frames{0}, tearingFrames{0}, failed{0};
};
static SwapState g_swap;
static SRWLOCK g_swapLock = SRWLOCK_INIT;

static const char* fmt_name(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_UNKNOWN: return "UNKNOWN";
    default: return "other";
    }
}
static bool flip_format_ok(DXGI_FORMAT f)
{
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_R10G10B10A2_UNORM ||
           f == DXGI_FORMAT_R16G16B16A16_FLOAT;
}
static bool is_flip_effect(DXGI_SWAP_EFFECT e) { return e == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL || e == DXGI_SWAP_EFFECT_FLIP_DISCARD; }

static bool tearing_supported(IUnknown* factory)
{
    IDXGIFactory5* f5 = nullptr;
    if (FAILED(factory->QueryInterface(__uuidof(IDXGIFactory5), (void**)&f5)) || !f5) return false;
    BOOL allow = FALSE;
    HRESULT hr = f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow));
    f5->Release();
    return SUCCEEDED(hr) && allow;
}

static void apply_max_latency(IUnknown* dev, const char* where);
static ULONG STDMETHODCALLTYPE hk_Release(IDXGISwapChain* sc);
static HRESULT STDMETHODCALLTYPE hk_Present(IDXGISwapChain* sc, UINT sync, UINT flags);
static HRESULT STDMETHODCALLTYPE hk_SetFullscreenState(IDXGISwapChain* sc, BOOL fs, IDXGIOutput* out);
static HRESULT STDMETHODCALLTYPE hk_ResizeBuffers(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags);

static void register_swapchain(IDXGISwapChain* sc, IUnknown* dev, UINT buffers, UINT added, bool tearing)
{
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Device* d3d = nullptr;
    if (dev && SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device), (void**)&d3d)) && d3d) {
        d3d->GetImmediateContext(&ctx);
        d3d->Release();
    }
    ID3D11DeviceContext* oldCtx = nullptr;
    AcquireSRWLockExclusive(&g_swapLock);
    oldCtx = g_swap.ctx;
    g_swap.ctx = ctx;
    g_swap.buffers = buffers;
    g_swap.addedFlags = added;
    g_swap.tearing = tearing;
    g_swap.fullscreen = false;
    g_swap.sc.store(sc, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_swapLock);
    if (oldCtx) oldCtx->Release();
    vt_hook(sc, 2, (void*)&hk_Release, "IDXGISwapChain::Release");
    vt_hook(sc, 8, (void*)&hk_Present, "IDXGISwapChain::Present");
    vt_hook(sc, 10, (void*)&hk_SetFullscreenState, "IDXGISwapChain::SetFullscreenState");
    vt_hook(sc, 13, (void*)&hk_ResizeBuffers, "IDXGISwapChain::ResizeBuffers");
}

static HRESULT STDMETHODCALLTYPE hk_CreateSwapChain(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out)
{
    auto orig = (PFN_CreateSwapChain)vt_orig(f, 10);
    if (!orig) return E_FAIL;
    if (!desc || !out) return orig(f, dev, desc, out);
    apply_max_latency(dev, "CreateSwapChain device");
    logf("dxgi: CreateSwapChain game desc: %ux%u %s refresh %u/%u buffers=%u effect=%d flags=0x%X windowed=%d msaa=%u usage=0x%X",
         desc->BufferDesc.Width, desc->BufferDesc.Height, fmt_name(desc->BufferDesc.Format), desc->BufferDesc.RefreshRate.Numerator,
         desc->BufferDesc.RefreshRate.Denominator, desc->BufferCount, (int)desc->SwapEffect, desc->Flags, desc->Windowed,
         desc->SampleDesc.Count, desc->BufferUsage);
    const char* why = nullptr;
    if (!g_cfg.flip) why = "dxgi_flip=0";
    else if (!desc->Windowed) why = "created fullscreen (spec: windowed only)";
    else if (desc->SampleDesc.Count != 1) why = "MSAA back buffer";
    else if (!flip_format_ok(desc->BufferDesc.Format)) why = "back buffer format not flip-compatible";
    else if (is_flip_effect(desc->SwapEffect)) why = "already flip model";
    if (why) {
        HRESULT hr = orig(f, dev, desc, out);
        logf("dxgi: swap chain kept as created (%s) hr=0x%08X sc=%p", why, (unsigned)hr, SUCCEEDED(hr) ? *out : nullptr);
        return hr;
    }
    DXGI_SWAP_CHAIN_DESC nd = *desc;
    nd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    UINT want = g_cfg.flipBuffers < 2 ? 2 : (g_cfg.flipBuffers > 16 ? 16 : (UINT)g_cfg.flipBuffers);
    nd.BufferCount = desc->BufferCount > want ? (desc->BufferCount > 16 ? 16 : desc->BufferCount) : want;
    UINT added = 0;
    const bool tear = g_cfg.flipTearing && tearing_supported(f);
    if (tear && !(nd.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) { nd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING; added |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING; }
    HRESULT hr = orig(f, dev, &nd, out);
    if (FAILED(hr)) {
        logf("dxgi: FLIP_DISCARD CreateSwapChain failed hr=0x%08X -> fallback to the game's own desc", (unsigned)hr);
        hr = orig(f, dev, desc, out);
        logf("dxgi: fallback CreateSwapChain hr=0x%08X", (unsigned)hr);
        return hr;
    }
    logf("dxgi: swap chain %p UPGRADED: effect %d -> FLIP_DISCARD, buffers %u -> %u, flags 0x%X -> 0x%X, tearing=%d", *out,
         (int)desc->SwapEffect, desc->BufferCount, nd.BufferCount, desc->Flags, nd.Flags, (int)tear);
    register_swapchain(*out, dev, nd.BufferCount, added, tear);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hk_CreateSwapChainForHwnd(IDXGIFactory2* f, IUnknown* dev, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                          const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* output, IDXGISwapChain1** out)
{
    auto orig = (PFN_CreateSwapChainForHwnd)vt_orig(f, 15);
    if (!orig) return E_FAIL;
    if (!desc || !out) return orig(f, dev, hwnd, desc, fs, output, out);
    apply_max_latency(dev, "CreateSwapChainForHwnd device");
    const bool windowed = !fs || fs->Windowed;
    logf("dxgi: CreateSwapChainForHwnd desc: %ux%u %s buffers=%u effect=%d flags=0x%X windowed=%d msaa=%u", desc->Width, desc->Height,
         fmt_name(desc->Format), desc->BufferCount, (int)desc->SwapEffect, desc->Flags, (int)windowed, desc->SampleDesc.Count);
    const char* why = nullptr;
    if (!g_cfg.flip) why = "dxgi_flip=0";
    else if (!windowed) why = "created fullscreen (spec: windowed only)";
    else if (desc->SampleDesc.Count != 1) why = "MSAA back buffer";
    else if (!flip_format_ok(desc->Format)) why = "back buffer format not flip-compatible";
    else if (is_flip_effect(desc->SwapEffect)) why = "already flip model";
    if (why) {
        HRESULT hr = orig(f, dev, hwnd, desc, fs, output, out);
        logf("dxgi: swap chain (ForHwnd) kept as created (%s) hr=0x%08X", why, (unsigned)hr);
        return hr;
    }
    DXGI_SWAP_CHAIN_DESC1 nd = *desc;
    nd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    UINT want = g_cfg.flipBuffers < 2 ? 2 : (g_cfg.flipBuffers > 16 ? 16 : (UINT)g_cfg.flipBuffers);
    nd.BufferCount = desc->BufferCount > want ? (desc->BufferCount > 16 ? 16 : desc->BufferCount) : want;
    if (nd.Scaling == DXGI_SCALING_NONE) nd.Scaling = DXGI_SCALING_STRETCH;
    UINT added = 0;
    const bool tear = g_cfg.flipTearing && tearing_supported(f);
    if (tear && !(nd.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) { nd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING; added |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING; }
    HRESULT hr = orig(f, dev, hwnd, &nd, fs, output, out);
    if (FAILED(hr)) {
        logf("dxgi: FLIP_DISCARD CreateSwapChainForHwnd failed hr=0x%08X -> fallback", (unsigned)hr);
        return orig(f, dev, hwnd, desc, fs, output, out);
    }
    logf("dxgi: swap chain %p (ForHwnd) UPGRADED: buffers %u -> %u, flags 0x%X -> 0x%X, tearing=%d", *out, desc->BufferCount,
         nd.BufferCount, desc->Flags, nd.Flags, (int)tear);
    register_swapchain(*out, dev, nd.BufferCount, added, tear);
    return hr;
}

static ULONG STDMETHODCALLTYPE hk_Release(IDXGISwapChain* sc)
{
    auto orig = (PFN_Release)vt_orig(sc, 2);
    if (!orig) return 0;
    const ULONG rc = orig(sc);
    if (rc == 0) {
        ID3D11DeviceContext* oldCtx = nullptr;
        AcquireSRWLockExclusive(&g_swapLock);
        if (g_swap.sc.load(std::memory_order_acquire) == sc) {
            g_swap.sc.store(nullptr, std::memory_order_release);
            oldCtx = g_swap.ctx;
            g_swap.ctx = nullptr;
        }
        ReleaseSRWLockExclusive(&g_swapLock);
        if (oldCtx) oldCtx->Release();
    }
    return rc;
}

static HRESULT STDMETHODCALLTYPE hk_Present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    auto orig = (PFN_Present)vt_orig(sc, 8);
    if (!orig) return E_FAIL;
    ID3D11DeviceContext* ctx = nullptr;
    bool useTearing = false;
    bool matched = false;
    const bool wantRebind = g_cfg.flipRebind != 0;
    AcquireSRWLockShared(&g_swapLock);
    if (sc == g_swap.sc.load(std::memory_order_acquire)) {
        matched = true;
        useTearing = g_swap.tearing && sync == 0 && !g_swap.fullscreen && !(flags & DXGI_PRESENT_TEST);
        if (wantRebind && g_swap.ctx) {
            ctx = g_swap.ctx;
            ctx->AddRef();
        }
    }
    ReleaseSRWLockShared(&g_swapLock);
    if (!matched) return orig(sc, sync, flags);
    if (useTearing) {
        flags |= DXGI_PRESENT_ALLOW_TEARING;
        g_swap.tearingFrames.fetch_add(1, std::memory_order_relaxed);
    }
    // Flip model unbinds back buffer 0 from the pipeline on Present; BLT model did not. Restore the
    // game's output-merger binding so the game sees the same state it had with the BLT swap chain.
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    if (ctx) ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
    HRESULT hr = orig(sc, sync, flags);
    if (hr == DXGI_ERROR_INVALID_CALL && (flags & DXGI_PRESENT_ALLOW_TEARING)) {
        BOOL fs = FALSE;
        if (SUCCEEDED(sc->GetFullscreenState(&fs, nullptr))) {
            AcquireSRWLockExclusive(&g_swapLock);
            if (sc == g_swap.sc.load(std::memory_order_acquire)) g_swap.fullscreen = (fs != FALSE);
            ReleaseSRWLockExclusive(&g_swapLock);
        }
        flags &= ~(UINT)DXGI_PRESENT_ALLOW_TEARING;
        hr = orig(sc, sync, flags);
    }
    if (ctx) {
        UINT n = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
        while (n && !rtv[n - 1]) --n;
        if (n || dsv) ctx->OMSetRenderTargets(n, rtv, dsv);
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) if (rtv[i]) rtv[i]->Release();
        if (dsv) dsv->Release();
        ctx->Release();
    }
    const long long fr = g_swap.frames.fetch_add(1, std::memory_order_relaxed);
    if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) {
        if (g_swap.failed.fetch_add(1) < 10) logf("dxgi: Present(sync=%u flags=0x%X) failed hr=0x%08X", sync, flags, (unsigned)hr);
    }
    if (fr == 0) logf("dxgi: first Present on upgraded swap chain: sync=%u flags=0x%X hr=0x%08X", sync, flags, (unsigned)hr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hk_SetFullscreenState(IDXGISwapChain* sc, BOOL fs, IDXGIOutput* output)
{
    auto orig = (PFN_SetFullscreenState)vt_orig(sc, 10);
    if (!orig) return E_FAIL;
    HRESULT hr = orig(sc, fs, output);
    if (sc == g_swap.sc.load(std::memory_order_acquire)) {
        if (SUCCEEDED(hr)) {
            AcquireSRWLockExclusive(&g_swapLock);
            if (sc == g_swap.sc.load(std::memory_order_acquire)) g_swap.fullscreen = fs != FALSE;
            ReleaseSRWLockExclusive(&g_swapLock);
        }
        logf("dxgi: SetFullscreenState(%d) hr=0x%08X", (int)fs, (unsigned)hr);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE hk_ResizeBuffers(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
{
    auto orig = (PFN_ResizeBuffers)vt_orig(sc, 13);
    if (!orig) return E_FAIL;
    bool matched = false;
    UINT minBuffers = 0, addedFlags = 0;
    AcquireSRWLockShared(&g_swapLock);
    if (sc == g_swap.sc.load(std::memory_order_acquire)) {
        matched = true;
        minBuffers = g_swap.buffers;
        addedFlags = g_swap.addedFlags;
    }
    ReleaseSRWLockShared(&g_swapLock);
    if (!matched) return orig(sc, count, w, h, fmt, flags);
    const UINT gameCount = count, gameFlags = flags;
    if (count != 0 && count < minBuffers) count = minBuffers;   // flip model needs >= 2
    flags |= addedFlags;                                         // ALLOW_TEARING must stay consistent
    HRESULT hr = orig(sc, count, w, h, fmt, flags);
    logf("dxgi: ResizeBuffers(%u->%u, %ux%u, %s, flags 0x%X->0x%X) hr=0x%08X", gameCount, count, w, h, fmt_name(fmt), gameFlags, flags,
         (unsigned)hr);
    return hr;
}

// dxgi_max_latency > 0: IDXGIDevice1::SetMaximumFrameLatency on the game's device (default 3 frames queued).
// Applied when the device is created and again for the device a swap chain is created with (idempotent).
static void apply_max_latency(IUnknown* dev, const char* where)
{
    if (g_cfg.maxLatency <= 0 || !dev) return;
    IDXGIDevice1* d1 = nullptr;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&d1)) || !d1) { logf("dxgi: %s: no IDXGIDevice1 - frame latency not set", where); return; }
    const UINT want = (UINT)(g_cfg.maxLatency > 16 ? 16 : g_cfg.maxLatency);
    UINT before = 0, after = 0;
    d1->GetMaximumFrameLatency(&before);
    HRESULT hr = S_OK;
    if (before != want) hr = d1->SetMaximumFrameLatency(want);
    d1->GetMaximumFrameLatency(&after);
    d1->Release();
    int expected = -1;
    g_latBefore.compare_exchange_strong(expected, (int)before);
    g_latApplied.store((int)after);
    if (before != want) logf("dxgi: %s: IDXGIDevice1::SetMaximumFrameLatency(%u) hr=0x%08X, latency %u -> %u", where, want, (unsigned)hr, before, after);
    else logf("dxgi: %s: maximum frame latency already %u - not set again", where, after);
}

static void hook_factory(IUnknown* unk, const char* src)
{
    IDXGIFactory* f = nullptr;
    if (!unk || FAILED(unk->QueryInterface(__uuidof(IDXGIFactory), (void**)&f)) || !f) return;
    vt_hook(f, 10, (void*)&hk_CreateSwapChain, src);
    IDXGIFactory2* f2 = nullptr;
    if (SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory2), (void**)&f2)) && f2) {
        vt_hook(f2, 15, (void*)&hk_CreateSwapChainForHwnd, "IDXGIFactory2::CreateSwapChainForHwnd");
        f2->Release();
    }
    f->Release();
}

static HRESULT WINAPI hk_CreateDXGIFactory(REFIID riid, void** pp)
{
    HRESULT hr = o_CreateDXGIFactory(riid, pp);
    if (SUCCEEDED(hr) && pp && *pp) hook_factory((IUnknown*)*pp, "IDXGIFactory::CreateSwapChain (CreateDXGIFactory)");
    return hr;
}

static HRESULT WINAPI hk_CreateDXGIFactory1(REFIID riid, void** pp)
{
    HRESULT hr = o_CreateDXGIFactory1(riid, pp);
    if (SUCCEEDED(hr) && pp && *pp) hook_factory((IUnknown*)*pp, "IDXGIFactory::CreateSwapChain (CreateDXGIFactory1)");
    return hr;
}

static HRESULT WINAPI hk_D3D11CreateDevice(IDXGIAdapter* ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* fls, UINT nfl,
                                           UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* outFl, ID3D11DeviceContext** ctx)
{
    HRESULT hr = o_D3D11CreateDevice(ad, dt, sw, fl, fls, nfl, sdk, dev, outFl, ctx);
    logf("d3d11: D3D11CreateDevice flags=0x%X hr=0x%08X", fl, (unsigned)hr);
    if (SUCCEEDED(hr) && dev && *dev) {
        apply_max_latency(*dev, "D3D11CreateDevice");
        IDXGIDevice* dd = nullptr;
        if (g_cfg.flip && SUCCEEDED((*dev)->QueryInterface(__uuidof(IDXGIDevice), (void**)&dd)) && dd) {
            IDXGIAdapter* a = nullptr;
            if (SUCCEEDED(dd->GetAdapter(&a)) && a) {
                IDXGIFactory* f = nullptr;
                if (SUCCEEDED(a->GetParent(__uuidof(IDXGIFactory), (void**)&f)) && f) {
                    hook_factory(f, "IDXGIFactory::CreateSwapChain (device parent)");
                    f->Release();
                }
                a->Release();
            }
            dd->Release();
        }
    }
    return hr;
}

static void** find_iat_slot(uint8_t* base, const char* dll, const char* fn)
{
    auto dos = (IMAGE_DOS_HEADER*)base;
    auto nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        if (!imp->OriginalFirstThunk) return nullptr;
        auto names = (IMAGE_THUNK_DATA64*)(base + imp->OriginalFirstThunk);
        auto iat = (IMAGE_THUNK_DATA64*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            auto ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, fn) == 0) return (void**)&iat->u1.Function;
        }
    }
    return nullptr;
}

static bool patch_iat(uint8_t* base, const char* dll, const char* fn, void* hook, void** orig)
{
    void** slot = find_iat_slot(base, dll, fn);
    if (!slot) { logf("iat: %s!%s not found", dll, fn); return false; }
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *orig = *slot;
    *slot = hook;
    VirtualProtect(slot, sizeof(void*), old, &old);
    logf("iat: %s!%s hooked (orig %p)", dll, fn, *orig);
    return true;
}

// dxgi_flip=1: factory + swap chain hooks (bench profiling). dxgi_flip=0 with dxgi_max_latency>0 (retail default):
// only the D3D11CreateDevice import, SetMaximumFrameLatency on the new device; no factory, Present or ResizeBuffers hook.
static void dxgi_install(uint8_t* base)
{
    if (g_cfg.flip) {
        patch_iat(base, "dxgi.dll", "CreateDXGIFactory", (void*)&hk_CreateDXGIFactory, (void**)&o_CreateDXGIFactory);
        patch_iat(base, "dxgi.dll", "CreateDXGIFactory1", (void*)&hk_CreateDXGIFactory1, (void**)&o_CreateDXGIFactory1);
    }
    if (g_cfg.flip || g_cfg.maxLatency > 0)
        patch_iat(base, "d3d11.dll", "D3D11CreateDevice", (void*)&hk_D3D11CreateDevice, (void**)&o_D3D11CreateDevice);
}
