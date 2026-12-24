// features/gpu_dlss_rcas.h - Optional post-DLSS FidelityFX RCAS + motion-adaptive sharpening compute pass.
// Pure COM vtable calls on ID3D11Device/ID3D11DeviceContext (zero static d3d11.lib import).
#pragma once
#include <d3d11.h>
#include <stdint.h>
#include "gpu_dlss_rcas_cs.h"

struct RcasCBData {
    uint32_t outW, outH, mvW, mvH;
    float    sharpness, motionBoost, mvScaleX, mvScaleY;
};

struct RcasState {
    SRWLOCK                   lock = SRWLOCK_INIT;
    ID3D11Device*             dev = nullptr;
    ID3D11ComputeShader*      cs = nullptr;
    ID3D11Buffer*             cb = nullptr;
    ID3D11Texture2D*          scratchTex = nullptr;
    ID3D11ShaderResourceView* scratchSrv = nullptr;
    uint32_t                  w = 0;
    uint32_t                  h = 0;
    DXGI_FORMAT               fmt = DXGI_FORMAT_UNKNOWN;
    std::atomic<bool>         hasRes{false};
};

static RcasState g_rcas;

static inline DXGI_FORMAT rcas_typed_color_fmt(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R11G11B10_FLOAT:       return DXGI_FORMAT_R11G11B10_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return DXGI_FORMAT_B8G8R8A8_UNORM;
    default:                                return DXGI_FORMAT_UNKNOWN;
    }
}

static inline DXGI_FORMAT rcas_typed_mv_fmt(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_TYPELESS:       return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_TYPELESS:       return DXGI_FORMAT_R32G32_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    default:                                return DXGI_FORMAT_UNKNOWN;
    }
}

template <class T>
static inline void rcas_rel(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

static inline void gpu_dlss_rcas_release_locked()
{
    rcas_rel(g_rcas.scratchSrv);
    rcas_rel(g_rcas.scratchTex);
    rcas_rel(g_rcas.cb);
    rcas_rel(g_rcas.cs);
    rcas_rel(g_rcas.dev);
    g_rcas.w = 0;
    g_rcas.h = 0;
    g_rcas.fmt = DXGI_FORMAT_UNKNOWN;
    g_rcas.hasRes.store(false, std::memory_order_release);
}

static inline void gpu_dlss_rcas_release()
{
    if (!g_rcas.hasRes.load(std::memory_order_acquire)) return;
    AcquireSRWLockExclusive(&g_rcas.lock);
    gpu_dlss_rcas_release_locked();
    ReleaseSRWLockExclusive(&g_rcas.lock);
}

static inline void gpu_dlss_rcas_shutdown()
{
    AcquireSRWLockExclusive(&g_rcas.lock);
    gpu_dlss_rcas_release_locked();
    ReleaseSRWLockExclusive(&g_rcas.lock);
}

static inline bool gpu_dlss_rcas_has_resources()
{
    return g_rcas.hasRes.load(std::memory_order_acquire);
}

static bool gpu_dlss_rcas_apply(ID3D11DeviceContext* ctx, ID3D11Resource* outRes, ID3D11Resource* mvRes,
                                float sharpness, float motionBoost, float mvScaleX, float mvScaleY)
{
    if (!ctx || !outRes) return false;
    if (sharpness < 0.0f) sharpness = 0.0f;
    if (sharpness > 1.0f) sharpness = 1.0f;
    if (motionBoost < 0.0f) motionBoost = 0.0f;
    if (motionBoost > 1.0f) motionBoost = 1.0f;
    if (sharpness <= 1e-4f && motionBoost <= 1e-4f) return false;

    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    outRes->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return false;

    ID3D11Texture2D* outTex = nullptr;
    if (FAILED(outRes->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&outTex)) || !outTex) return false;
    D3D11_TEXTURE2D_DESC td = {};
    outTex->GetDesc(&td);
    const DXGI_FORMAT typedFmt = rcas_typed_color_fmt(td.Format);
    if (typedFmt == DXGI_FORMAT_UNKNOWN || td.SampleDesc.Count != 1 ||
        td.Width == 0 || td.Height == 0 || (td.BindFlags & D3D11_BIND_UNORDERED_ACCESS) == 0) {
        outTex->Release();
        return false;
    }

    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) { outTex->Release(); return false; }

    AcquireSRWLockExclusive(&g_rcas.lock);
    if (g_rcas.dev != dev) {
        gpu_dlss_rcas_release_locked();
        dev->AddRef();
        g_rcas.dev = dev;
    }
    if (!g_rcas.cs) {
        if (FAILED(dev->CreateComputeShader(kRcasCsBytecode, sizeof(kRcasCsBytecode), nullptr, &g_rcas.cs)) || !g_rcas.cs) {
            gpu_dlss_rcas_release_locked();
            ReleaseSRWLockExclusive(&g_rcas.lock);
            dev->Release();
            outTex->Release();
            return false;
        }
        g_rcas.hasRes.store(true, std::memory_order_release);
    }
    if (!g_rcas.cb) {
        D3D11_BUFFER_DESC cbd = {};
        cbd.ByteWidth = sizeof(RcasCBData);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateBuffer(&cbd, nullptr, &g_rcas.cb)) || !g_rcas.cb) {
            gpu_dlss_rcas_release_locked();
            ReleaseSRWLockExclusive(&g_rcas.lock);
            dev->Release();
            outTex->Release();
            return false;
        }
    }
    if (!g_rcas.scratchTex || !g_rcas.scratchSrv ||
        g_rcas.w != td.Width || g_rcas.h != td.Height || g_rcas.fmt != td.Format) {
        rcas_rel(g_rcas.scratchSrv);
        rcas_rel(g_rcas.scratchTex);
        D3D11_TEXTURE2D_DESC sd = td;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Usage = D3D11_USAGE_DEFAULT;
        sd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        sd.CPUAccessFlags = 0;
        sd.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
        srvd.Format = typedFmt;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateTexture2D(&sd, nullptr, &g_rcas.scratchTex)) || !g_rcas.scratchTex ||
            FAILED(dev->CreateShaderResourceView(g_rcas.scratchTex, &srvd, &g_rcas.scratchSrv)) || !g_rcas.scratchSrv) {
            rcas_rel(g_rcas.scratchSrv);
            rcas_rel(g_rcas.scratchTex);
            ReleaseSRWLockExclusive(&g_rcas.lock);
            dev->Release();
            outTex->Release();
            return false;
        }
        g_rcas.w = td.Width;
        g_rcas.h = td.Height;
        g_rcas.fmt = td.Format;
    }

    // Transient UAV on game's DLSS output (released before returning)
    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd = {};
    uavd.Format = typedFmt;
    uavd.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    uavd.Texture2D.MipSlice = 0;
    ID3D11UnorderedAccessView* outUav = nullptr;
    if (FAILED(dev->CreateUnorderedAccessView(outTex, &uavd, &outUav)) || !outUav) {
        ReleaseSRWLockExclusive(&g_rcas.lock);
        dev->Release();
        outTex->Release();
        return false;
    }

    // Optional transient SRV on DLSS motion vector texture
    ID3D11ShaderResourceView* mvSrv = nullptr;
    uint32_t mvW = 0, mvH = 0;
    if (motionBoost > 1e-4f && mvRes) {
        D3D11_RESOURCE_DIMENSION mdim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        mvRes->GetType(&mdim);
        if (mdim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
            ID3D11Texture2D* mvTex = nullptr;
            if (SUCCEEDED(mvRes->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&mvTex)) && mvTex) {
                D3D11_TEXTURE2D_DESC md = {};
                mvTex->GetDesc(&md);
                const DXGI_FORMAT mvFmt = rcas_typed_mv_fmt(md.Format);
                if (mvFmt != DXGI_FORMAT_UNKNOWN && md.SampleDesc.Count == 1 && (md.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC msd = {};
                    msd.Format = mvFmt;
                    msd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    msd.Texture2D.MipLevels = 1;
                    if (SUCCEEDED(dev->CreateShaderResourceView(mvTex, &msd, &mvSrv)) && mvSrv) {
                        mvW = md.Width;
                        mvH = md.Height;
                    }
                }
                mvTex->Release();
            }
        }
    }

    // Snapshot minimal CS pipeline state and restore cleanly
    ID3D11ComputeShader* oldCs = nullptr;
    ID3D11ShaderResourceView* oldSrvs[2] = {};
    ID3D11UnorderedAccessView* oldUavs[1] = {};
    ID3D11Buffer* oldCbs[1] = {};
    ctx->CSGetShader(&oldCs, nullptr, nullptr);
    ctx->CSGetShaderResources(0, 2, oldSrvs);
    ctx->CSGetUnorderedAccessViews(0, 1, oldUavs);
    ctx->CSGetConstantBuffers(0, 1, oldCbs);

    ctx->CopySubresourceRegion(g_rcas.scratchTex, 0, 0, 0, 0, outTex, 0, nullptr);

    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(ctx->Map(g_rcas.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms)) && ms.pData) {
        RcasCBData* cb = (RcasCBData*)ms.pData;
        cb->outW = td.Width;
        cb->outH = td.Height;
        cb->mvW = mvW;
        cb->mvH = mvH;
        cb->sharpness = sharpness;
        cb->motionBoost = (mvSrv && mvW > 0 && mvH > 0) ? motionBoost : 0.0f;
        cb->mvScaleX = mvScaleX;
        cb->mvScaleY = mvScaleY;
        ctx->Unmap(g_rcas.cb, 0);
    }

    ID3D11UnorderedAccessView* nullUav[1] = {nullptr};
    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    ID3D11ShaderResourceView* bindSrvs[2] = {g_rcas.scratchSrv, mvSrv};
    ID3D11UnorderedAccessView* bindUavs[1] = {outUav};
    ID3D11Buffer* bindCbs[1] = {g_rcas.cb};

    ctx->CSSetShader(g_rcas.cs, nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, bindCbs);
    ctx->CSSetShaderResources(0, 2, bindSrvs);
    ctx->CSSetUnorderedAccessViews(0, 1, bindUavs, nullptr);
    ctx->Dispatch((td.Width + 15u) / 16u, (td.Height + 15u) / 16u, 1u);

    // Clear our transient bindings first, then restore the game's previous CS state
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
    ctx->CSSetShaderResources(0, 2, nullSrvs);
    ctx->CSSetShader(oldCs, nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, oldCbs);
    ctx->CSSetShaderResources(0, 2, oldSrvs);
    ctx->CSSetUnorderedAccessViews(0, 1, oldUavs, nullptr);

    rcas_rel(oldCs);
    rcas_rel(oldSrvs[0]);
    rcas_rel(oldSrvs[1]);
    rcas_rel(oldUavs[0]);
    rcas_rel(oldCbs[0]);
    rcas_rel(mvSrv);
    rcas_rel(outUav);

    ReleaseSRWLockExclusive(&g_rcas.lock);
    dev->Release();
    outTex->Release();
    return true;
}
