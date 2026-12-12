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
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) return fail("D3D11CreateDevice", hr);
    // reference: the driver default of an untouched device (created through the real import, not the hooked IAT slot)
    UINT defLat = 0;
    {
        ID3D11Device* d2 = nullptr;
        if (SUCCEEDED(o_D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d2, nullptr, nullptr)) && d2) {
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
    rtv->Release(); sc->Release(); fac->Release(); ctx->Release(); dev->Release();
    DestroyWindow(hwnd);
    if (noflip && (g_swap.frames.load() != 0 || g_vtCount != 0)) return fail("dxgi_flip=0: Present / vtable hooks ran", 0);
    printf("dxgi self-test (dxgi_flip=%d, dxgi_max_latency=%d): PASS (frames through hooks=%lld, tearing-flag frames=%lld, frame latency %u, default %u, "
           "vtable hooks %d)\n", g_cfg.flip, g_cfg.maxLatency, g_swap.frames.load(), g_swap.tearingFrames.load(), wantLat, defLat, g_vtCount);
    return 0;
}
