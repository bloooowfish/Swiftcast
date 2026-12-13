// dxgi_selftest.cpp - exercises the rank-2 DXGI code of swiftcast.cpp in a small D3D11 window:
// IAT hooks on this exe's own CreateDXGIFactory / D3D11CreateDevice imports, a legacy windowed BLT
// swap chain (DISCARD, 1 buffer, like the bench) that must come back FLIP_DISCARD, Present with the
// tearing flag, RTV re-binding after Present, and ResizeBuffers with the game's original arguments.
// Argument = dxgi_max_latency (default 0): 0 must leave IDXGIDevice1's maximum frame latency at the driver default,
// N > 0 must set it to N at D3D11CreateDevice and keep it through swap chain creation, Present and ResizeBuffers.
// "noflip N" = the retail configuration (dxgi_flip=0, dxgi_max_latency=N) through the DLL's own dxgi_install(): only the
// D3D11CreateDevice import may be hooked; CreateDXGIFactory, the factory / swap chain vtables, Present and ResizeBuffers
// must stay untouched (the swap chain keeps the game's DISCARD model), and the frame latency must still be N.
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

static int fail(const char* what, HRESULT hr)
{
    printf("FAIL: %s hr=0x%08X\n", what, (unsigned)hr);
    return 1;
}

static UINT frame_latency(ID3D11Device* dev)
{
    IDXGIDevice1* d1 = nullptr; UINT v = 0;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&d1)) && d1) { d1->GetMaximumFrameLatency(&v); d1->Release(); }
    return v;
}

int wmain(int argc, wchar_t** argv)
{
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool noflip = argc > 1 && _wcsicmp(argv[1], L"noflip") == 0;
    g_cfg.flip = noflip ? 0 : 1; g_cfg.flipTearing = 1; g_cfg.flipBuffers = 2; g_cfg.flipRebind = 1;
    g_cfg.maxLatency = argc > 1 + noflip ? _wtoi(argv[1 + noflip]) : 0;
    printf("dxgi_flip=%d dxgi_max_latency=%d\n", g_cfg.flip, g_cfg.maxLatency);
    uint8_t* self = (uint8_t*)GetModuleHandleW(nullptr);
    void** facSlot = find_iat_slot(self, "dxgi.dll", "CreateDXGIFactory");
    void* const facBefore = facSlot ? *facSlot : nullptr;
    dxgi_install(self);   // what startup() does
    if (!noflip && (!o_CreateDXGIFactory || !o_D3D11CreateDevice)) return fail("iat hooks (flip)", 0);
    if (noflip) {
        if (o_CreateDXGIFactory || !facSlot || *facSlot != facBefore) return fail("dxgi_flip=0 hooked CreateDXGIFactory", 0);
        if ((g_cfg.maxLatency > 0) != (o_D3D11CreateDevice != nullptr)) return fail("dxgi_flip=0: D3D11CreateDevice hook state", 0);
        if (!o_D3D11CreateDevice) o_D3D11CreateDevice = &D3D11CreateDevice;
    }

    WNDCLASSW wc = {}; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"swiftcast_dxgi_selftest";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"swiftcast dxgi self-test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 336, 279, nullptr, nullptr,
                              wc.hInstance, nullptr);
    if (!hwnd) return fail("CreateWindow", HRESULT_FROM_WIN32(GetLastError()));

    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    D3D_DRIVER_TYPE drvType = D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = D3D11CreateDevice(nullptr, drvType, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        drvType = D3D_DRIVER_TYPE_WARP;
        hr = D3D11CreateDevice(nullptr, drvType, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) printf("using D3D_DRIVER_TYPE_WARP fallback\n");
    }
    if (FAILED(hr)) return fail("D3D11CreateDevice", hr);
    // reference: the driver default of an untouched device (created through the real import, not the hooked IAT slot)
    UINT defLat = 0;
    {
        ID3D11Device* d2 = nullptr;
        if (SUCCEEDED(o_D3D11CreateDevice(nullptr, drvType, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d2, nullptr, nullptr)) && d2) {
            defLat = frame_latency(d2); d2->Release();
        }
    }
    const UINT wantLat = g_cfg.maxLatency > 0 ? (UINT)g_cfg.maxLatency : defLat;
    auto lat_ok = [&](const char* when) {
        const UINT v = frame_latency(dev);
        printf("maximum frame latency %s: %u (default %u, expected %u)\n", when, v, defLat, wantLat);
        return v == wantLat && defLat != 0;
    };
    if (!lat_ok("after D3D11CreateDevice")) return fail("frame latency after D3D11CreateDevice", 0);
    if (g_cfg.maxLatency <= 0 && g_latApplied.load() != -1) return fail("dxgi_max_latency=0 touched the device", 0);
    IDXGIFactory* fac = nullptr;
    hr = CreateDXGIFactory(__uuidof(IDXGIFactory), (void**)&fac);
    if (FAILED(hr)) return fail("CreateDXGIFactory", hr);

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferDesc.Width = 320; sd.BufferDesc.Height = 240; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 1;
    sd.OutputWindow = hwnd; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    IDXGISwapChain* sc = nullptr;
    hr = fac->CreateSwapChain(dev, &sd, &sc);
    if (FAILED(hr)) return fail("CreateSwapChain", hr);
    DXGI_SWAP_CHAIN_DESC got = {};
    sc->GetDesc(&got);
    printf("swap chain after hook: effect=%d buffers=%u flags=0x%X\n", (int)got.SwapEffect, got.BufferCount, got.Flags);
    if (!noflip && got.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD) return fail("swap chain not upgraded", 0);
    if (noflip && (got.SwapEffect != DXGI_SWAP_EFFECT_DISCARD || got.BufferCount != 1 || g_vtCount != 0 || g_swap.sc))
        return fail("dxgi_flip=0 touched the swap chain (effect / buffers / vtable hooks)", 0);
    if (!lat_ok("after CreateSwapChain")) return fail("frame latency after CreateSwapChain", 0);

    auto frame = [&](int i, ID3D11RenderTargetView* rtv) -> HRESULT {
        MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        const float col[4] = {0.1f, 0.2f + 0.002f * (i % 300), 0.4f, 1.0f};
        ctx->ClearRenderTargetView(rtv, col);
        HRESULT h = sc->Present(0, 0);
        ID3D11RenderTargetView* bound = nullptr;
        ctx->OMGetRenderTargets(1, &bound, nullptr);
        const bool ok = bound == rtv;
        if (bound) bound->Release();
        return ok ? h : E_UNEXPECTED;
    };

    ID3D11Texture2D* bb = nullptr;
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateRenderTargetView(bb, nullptr, &rtv);
    bb->Release();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);   // bound once, like a BLT-model game may do
    for (int i = 0; i < 180; ++i) {
        hr = frame(i, rtv);
        if (hr == E_UNEXPECTED && !noflip) return fail("RTV not re-bound after Present", hr);
        if (hr == E_UNEXPECTED) hr = S_OK;   // BLT model: the RTV stays bound by itself
        if (FAILED(hr)) return fail("Present", hr);
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    rtv->Release();
    hr = sc->ResizeBuffers(1, 400, 300, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH);   // the game's BLT-style arguments
    if (FAILED(hr)) return fail("ResizeBuffers", hr);
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    dev->CreateRenderTargetView(bb, nullptr, &rtv);
    bb->Release();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    for (int i = 0; i < 60; ++i) {
        hr = frame(i, rtv);
        if (FAILED(hr)) return fail("Present after resize", hr);
    }
    log_stats();
    if (!lat_ok("after Present / ResizeBuffers")) return fail("frame latency after Present / ResizeBuffers", 0);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    rtv->Release();

    // Flip-mode extended coverage: multi-RTV + DSV rebind, sync=1, PRESENT_TEST, SetFullscreenState,
    // MSAA skip, CreateSwapChainForHwnd, non-default flip settings, and Release clearing g_swap.sc.
    if (!noflip) {
        // Multi-RTV + DSV rebinding across Present(0,0), Present(1,0), and Present(0, DXGI_PRESENT_TEST)
        D3D11_TEXTURE2D_DESC rtd = {};
        rtd.Width = 400; rtd.Height = 300; rtd.MipLevels = 1; rtd.ArraySize = 1;
        rtd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; rtd.SampleDesc.Count = 1;
        rtd.Usage = D3D11_USAGE_DEFAULT; rtd.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D* tex2 = nullptr; ID3D11RenderTargetView* rtv2 = nullptr;
        if (FAILED(dev->CreateTexture2D(&rtd, nullptr, &tex2)) || FAILED(dev->CreateRenderTargetView(tex2, nullptr, &rtv2)))
            return fail("CreateTexture2D/RTV2", E_FAIL);
        tex2->Release();
        D3D11_TEXTURE2D_DESC dsd = rtd; dsd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dsd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D* dsTex = nullptr; ID3D11DepthStencilView* dsv = nullptr;
        if (FAILED(dev->CreateTexture2D(&dsd, nullptr, &dsTex)) || FAILED(dev->CreateDepthStencilView(dsTex, nullptr, &dsv)))
            return fail("CreateTexture2D/DSV", E_FAIL);
        dsTex->Release();
        sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        dev->CreateRenderTargetView(bb, nullptr, &rtv);
        bb->Release();
        ID3D11RenderTargetView* rtvs[2] = {rtv, rtv2};
        ctx->OMSetRenderTargets(2, rtvs, dsv);

        const long long tfBefore = g_swap.tearingFrames.load();
        hr = sc->Present(0, DXGI_PRESENT_TEST);
        if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) return fail("Present(0, DXGI_PRESENT_TEST)", hr);
        if (g_swap.tearingFrames.load() != tfBefore) return fail("DXGI_PRESENT_TEST incremented tearingFrames", 0);
        hr = sc->Present(1, 0);
        if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) return fail("Present(1, 0)", hr);
        if (g_swap.tearingFrames.load() != tfBefore) return fail("Present(sync=1) incremented tearingFrames", 0);

        ID3D11RenderTargetView* gotRtvs[2] = {}; ID3D11DepthStencilView* gotDsv = nullptr;
        ctx->OMGetRenderTargets(2, gotRtvs, &gotDsv);
        const bool omOk = gotRtvs[0] == rtv && gotRtvs[1] == rtv2 && gotDsv == dsv;
        if (gotRtvs[0]) gotRtvs[0]->Release();
        if (gotRtvs[1]) gotRtvs[1]->Release();
        if (gotDsv) gotDsv->Release();
        if (!omOk) return fail("multi-RTV + DSV not rebound after Present", 0);

        // flipRebind = 0 + flipTearing = 0 check
        g_cfg.flipRebind = 0;
        const bool savedTear = g_swap.tearing;
        g_swap.tearing = false;
        const long long tf2 = g_swap.tearingFrames.load();
        hr = sc->Present(0, 0);
        if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) return fail("Present(flipRebind=0)", hr);
        if (g_swap.tearingFrames.load() != tf2) return fail("tearing=false incremented tearingFrames", 0);
        ID3D11RenderTargetView* b0 = nullptr; ID3D11DepthStencilView* d0 = nullptr;
        ctx->OMGetRenderTargets(1, &b0, &d0);
        const bool unboundOk = (b0 == nullptr);
        if (b0) b0->Release();
        if (d0) d0->Release();
        if (!unboundOk) return fail("flipRebind=0 unexpectedly rebound RTV", 0);
        g_swap.tearing = savedTear;
        g_cfg.flipRebind = 1;

        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        rtv->Release(); rtv2->Release(); dsv->Release();

        // SetFullscreenState(FALSE, nullptr) hook
        hr = sc->SetFullscreenState(FALSE, nullptr);
        if (FAILED(hr)) return fail("SetFullscreenState(FALSE)", hr);

        // Final Release() clears g_swap.sc
        const ULONG rc = sc->Release();
        sc = nullptr;
        if (rc == 0 && g_swap.sc.load() != nullptr) return fail("final sc->Release() did not clear g_swap.sc", 0);

        // MSAA skip (SampleDesc.Count = 4 stays DISCARD, if supported by adapter)
        UINT msaaQ = 0;
        if (SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &msaaQ)) && msaaQ > 0) {
            DXGI_SWAP_CHAIN_DESC md = sd;
            md.SampleDesc.Count = 4; md.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; md.BufferCount = 1;
            IDXGISwapChain* msc = nullptr;
            if (SUCCEEDED(fac->CreateSwapChain(dev, &md, &msc)) && msc) {
                DXGI_SWAP_CHAIN_DESC mgot = {};
                msc->GetDesc(&mgot);
                msc->Release();
                if (mgot.SwapEffect != DXGI_SWAP_EFFECT_DISCARD) return fail("MSAA swap chain was unexpectedly upgraded", 0);
            }
        }

        // IDXGIFactory2::CreateSwapChainForHwnd with flipBuffers=3, flipTearing=0
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(fac->QueryInterface(__uuidof(IDXGIFactory2), (void**)&f2)) || !f2) return fail("QI IDXGIFactory2", E_NOINTERFACE);
        g_cfg.flipTearing = 0; g_cfg.flipBuffers = 3;
        DXGI_SWAP_CHAIN_DESC1 d1 = {};
        d1.Width = 320; d1.Height = 240; d1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d1.SampleDesc.Count = 1; d1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d1.BufferCount = 1; d1.Scaling = DXGI_SCALING_NONE; d1.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        IDXGISwapChain1* sc1 = nullptr;
        hr = f2->CreateSwapChainForHwnd(dev, hwnd, &d1, nullptr, nullptr, &sc1);
        f2->Release();
        if (FAILED(hr)) return fail("CreateSwapChainForHwnd", hr);
        DXGI_SWAP_CHAIN_DESC1 g1 = {};
        sc1->GetDesc1(&g1);
        if (g1.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD || g1.BufferCount != 3 || (g1.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0 ||
            g1.Scaling != DXGI_SCALING_STRETCH)
            return fail("CreateSwapChainForHwnd upgrade/config mismatch", 0);
        const ULONG rc1 = sc1->Release();
        if (rc1 == 0 && g_swap.sc.load() != nullptr) return fail("CreateSwapChainForHwnd Release() did not clear g_swap.sc", 0);
        g_cfg.flipTearing = 1; g_cfg.flipBuffers = 2;
    }
    if (sc) sc->Release();
    fac->Release(); ctx->Release(); dev->Release();
    DestroyWindow(hwnd);
    if (noflip && (g_swap.frames.load() != 0 || g_vtCount != 0)) return fail("dxgi_flip=0: Present / vtable hooks ran", 0);
    printf("dxgi self-test (dxgi_flip=%d, dxgi_max_latency=%d): PASS (frames through hooks=%lld, tearing-flag frames=%lld, frame latency %u, default %u, "
           "vtable hooks %d)\n", g_cfg.flip, g_cfg.maxLatency, g_swap.frames.load(), g_swap.tearingFrames.load(), wantLat, defLat, g_vtCount);
    return 0;
}
