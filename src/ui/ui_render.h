#pragma once
#include <d2d1.h>
#include <dwrite.h>

namespace ui {

// ---------------------------------------------------------------- Direct2D (DC target + DIBSection, no SwapChain)
typedef HRESULT(WINAPI* PFN_D2D1CreateFactory)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
typedef HRESULT(WINAPI* PFN_DWriteCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);

struct Gfx {
    ID2D1Factory* d2d;
    IDWriteFactory* dw;
    ID2D1DCRenderTarget* rt;
    ID2D1SolidColorBrush* br;
    ID2D1DCRenderTarget* toastRt;
    ID2D1SolidColorBrush* toastBr;
    HDC memDC;
    HBITMAP dib;
    HGDIOBJ oldBm;
    int bw, bh;
    IDWriteTextFormat *title, *h2, *name, *tileName, *body, *bodyWrap, *sm, *btn;
    IDWriteInlineObject* ellipsis;
};
static Gfx g_gx;
static HMODULE g_d2dDll, g_dwDll;

template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

static bool family_exists(const wchar_t* fam)
{
    IDWriteFontCollection* fc = nullptr;
    if (!g_gx.dw || FAILED(g_gx.dw->GetSystemFontCollection(&fc, FALSE)) || !fc) return false;
    UINT32 i = 0; BOOL ex = FALSE;
    fc->FindFamilyName(fam, &i, &ex);
    fc->Release();
    return ex != FALSE;
}
static IDWriteTextFormat* fmt(const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, bool trim, bool wrap = false)
{
    IDWriteTextFormat* f = nullptr;
    if (FAILED(g_gx.dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"ko-kr", &f)) || !f) return nullptr;
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (trim && g_gx.ellipsis) {
        DWRITE_TRIMMING t = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        f->SetTrimming(&t, g_gx.ellipsis);
    }
    return f;
}
static void gfx_free();
static bool gfx_init()
{
    if (g_gx.d2d) return true;
    wchar_t p[MAX_PATH];
    const UINT n = GetSystemDirectoryW(p, MAX_PATH);
    if (!n || n > MAX_PATH - 16) return false;
    if (!g_d2dDll) { p[n] = 0; wcscat_s(p, L"\\d2d1.dll"); g_d2dDll = LoadLibraryW(p); }
    if (!g_dwDll) { p[n] = 0; wcscat_s(p, L"\\dwrite.dll"); g_dwDll = LoadLibraryW(p); }
    auto d2dCreate = g_d2dDll ? (PFN_D2D1CreateFactory)GetProcAddress(g_d2dDll, "D2D1CreateFactory") : nullptr;
    auto dwCreate = g_dwDll ? (PFN_DWriteCreateFactory)GetProcAddress(g_dwDll, "DWriteCreateFactory") : nullptr;
    if (!d2dCreate || !dwCreate) return false;
    D2D1_FACTORY_OPTIONS o = {D2D1_DEBUG_LEVEL_NONE};
    if (FAILED(d2dCreate(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &o, (void**)&g_gx.d2d))) return false;
    if (FAILED(dwCreate(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_gx.dw))) { rel(g_gx.d2d); return false; }
    const wchar_t* ui = family_exists(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    const wchar_t* disp = family_exists(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
    IDWriteTextFormat* base = fmt(ui, 12, DWRITE_FONT_WEIGHT_NORMAL, false);
    if (base) { g_gx.dw->CreateEllipsisTrimmingSign(base, &g_gx.ellipsis); base->Release(); }
    g_gx.title    = fmt(disp, 22, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    g_gx.h2       = fmt(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    g_gx.name     = fmt(ui, 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
    g_gx.tileName = fmt(ui, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
    g_gx.body     = fmt(ui, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
    g_gx.bodyWrap = fmt(ui, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, false, true);
    g_gx.sm       = fmt(ui, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, true);
    g_gx.btn      = fmt(ui, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    if (g_gx.btn) g_gx.btn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    const bool ok = g_gx.title && g_gx.h2 && g_gx.name && g_gx.tileName && g_gx.body && g_gx.bodyWrap && g_gx.sm && g_gx.btn;
    if (!ok) gfx_free();
    return ok;
}
static void gfx_buf_free()
{
    if (g_gx.memDC) {
        if (g_gx.oldBm) SelectObject(g_gx.memDC, g_gx.oldBm);
        if (g_gx.dib) DeleteObject(g_gx.dib);
        DeleteDC(g_gx.memDC);
    }
    g_gx.memDC = nullptr; g_gx.dib = nullptr; g_gx.oldBm = nullptr; g_gx.bw = 0; g_gx.bh = 0;
}
static bool gfx_buf_ensure(HWND h, int w, int hgt)
{
    if (w <= 0 || hgt <= 0) return false;
    if (g_gx.memDC && g_gx.bw == w && g_gx.bh == hgt) return true;
    gfx_buf_free();
    HDC wdc = GetDC(h);
    g_gx.memDC = CreateCompatibleDC(wdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -hgt;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    if (g_gx.memDC) g_gx.dib = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(h, wdc);
    if (!g_gx.memDC || !g_gx.dib) { gfx_buf_free(); return false; }
    g_gx.oldBm = SelectObject(g_gx.memDC, g_gx.dib);
    g_gx.bw = w; g_gx.bh = hgt;
    return true;
}
static void gfx_target_free() { gfx_buf_free(); rel(g_gx.br); rel(g_gx.rt); rel(g_gx.toastBr); rel(g_gx.toastRt); }
static void gfx_free()
{
    gfx_target_free();
    rel(g_gx.title); rel(g_gx.h2); rel(g_gx.name); rel(g_gx.tileName); rel(g_gx.body); rel(g_gx.bodyWrap); rel(g_gx.sm); rel(g_gx.btn); rel(g_gx.ellipsis);
    rel(g_gx.dw); rel(g_gx.d2d);
}
static bool gfx_target(HWND)
{
    if (g_gx.rt) return true;
    if (!g_gx.d2d) return false;
    const D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        (float)g_dpi, (float)g_dpi, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(g_gx.d2d->CreateDCRenderTarget(&rp, &g_gx.rt))) return false;
    g_gx.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(g_gx.rt->CreateSolidColorBrush(g_th.text, &g_gx.br))) { gfx_target_free(); return false; }
    return true;
}
static bool gfx_toast_target()
{
    if (g_gx.toastRt && g_gx.toastBr) return true;
    if (!g_gx.d2d) return false;
    const D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(g_gx.d2d->CreateDCRenderTarget(&rp, &g_gx.toastRt))) return false;
    g_gx.toastRt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(g_gx.toastRt->CreateSolidColorBrush(g_th.text, &g_gx.toastBr))) {
        rel(g_gx.toastBr); rel(g_gx.toastRt);
        return false;
    }
    return true;
}

// drawing helpers (DIP)
static ID2D1RenderTarget* RT() { return g_gx.rt; }
static void fill_rr(const RectF4& r, float rad, const D2D1_COLOR_F& c)
{
    g_gx.br->SetColor(c);
    RT()->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.l, r.t, r.r, r.b), rad, rad), g_gx.br);
}
static void stroke_rr(const RectF4& r, float rad, const D2D1_COLOR_F& c, float w = 1.0f)
{
    g_gx.br->SetColor(c);
    const float h = w / 2;
    RT()->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.l + h, r.t + h, r.r - h, r.b - h), rad, rad), g_gx.br, w);
}
static void circle(float x, float y, float rad, const D2D1_COLOR_F& c)
{
    g_gx.br->SetColor(c);
    RT()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rad, rad), g_gx.br);
}
static void text(IDWriteTextFormat* f, const wchar_t* s, float l, float t, float r, float b, const D2D1_COLOR_F& c)
{
    if (!f || !s || !*s) return;
    g_gx.br->SetColor(c);
    RT()->DrawText(s, (UINT32)wcslen(s), f, D2D1::RectF(l, t, r, b), g_gx.br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static float text_w(IDWriteTextFormat* f, const wchar_t* s)
{
    IDWriteTextLayout* lay = nullptr;
    float w = 0;
    if (f && s && g_gx.dw && SUCCEEDED(g_gx.dw->CreateTextLayout(s, (UINT32)wcslen(s), f, 4096, 64, &lay)) && lay) {
        DWRITE_TEXT_METRICS m; if (SUCCEEDED(lay->GetMetrics(&m))) w = m.widthIncludingTrailingWhitespace;
        lay->Release();
    }
    return w;
}
static float text_wrap_h(IDWriteTextFormat* f, const wchar_t* s, float maxW)
{
    IDWriteTextLayout* lay = nullptr;
    float h = 18.0f;
    if (f && s && g_gx.dw && maxW > 8.0f && SUCCEEDED(g_gx.dw->CreateTextLayout(s, (UINT32)wcslen(s), f, maxW, 256.0f, &lay)) && lay) {
        DWRITE_TEXT_METRICS m; if (SUCCEEDED(lay->GetMetrics(&m))) h = m.height;
        lay->Release();
    }
    return h;
}
static D2D1_COLOR_F tone(Tone t) { return t == T_OK ? g_th.ok : t == T_WARN ? g_th.warn : t == T_BAD ? g_th.bad : t == T_PENDING ? g_th.pending : g_th.text3; }
static float pill(float x, float y, const wchar_t* s, const D2D1_COLOR_F& c, IDWriteTextFormat* f, bool right, float h = 24.0f,
                  float fillAlpha = 0.16f, bool border = false, RectF4* outRect = nullptr)
{
    const float padX = h <= 20.0f ? 8.0f : 10.0f;
    const float w = text_w(f, s) + padX * 2.0f;
    if (right) x -= w;
    const RectF4 R = {x, y, x + w, y + h};
    fill_rr(R, h / 2, D2D1::ColorF(c.r, c.g, c.b, fillAlpha));
    if (border) stroke_rr(R, h / 2, D2D1::ColorF(c.r, c.g, c.b, 0.55f), 1.0f);
    text(f, s, x + padX, y, x + w - padX + 4.0f, y + h, c);
    if (outRect) *outRect = R;
    return w;
}
static void focus_ring(const RectF4& r, float rad)
{
    if (g_focusVisible) stroke_rr({r.l - 2.5f, r.t - 2.5f, r.r + 2.5f, r.b + 2.5f}, rad + 2.5f, g_th.text, 2.0f);
}
static void toggle(float x, float y, float w, float h, float knob, bool enabled)
{
    const float r = h / 2.0f;
    const D2D1_COLOR_F onC = enabled ? g_th.accent : mix(g_th.text3, g_th.bg, 0.4f);
    const D2D1_COLOR_F offC = enabled ? g_th.text2 : mix(g_th.text3, g_th.bg, 0.4f);
    if (knob > 0.5f) fill_rr({x, y, x + w, y + h}, r, onC);
    else stroke_rr({x, y, x + w, y + h}, r, offC);
    const float kr = knob > 0.5f ? r * 0.60f : r * 0.50f;
    const float kx = x + r + (w - 2 * r) * knob;
    circle(kx, y + r, kr, knob > 0.5f ? (enabled ? g_th.onAccent : g_th.bg) : offC);
}
static bool hit_is(int id) { return g_hot == id; }

static void paint_banner(bool compact)
{
    if (g_warnCount <= 0 || g_bannerR.r <= g_bannerR.l) return;
    const RectF4& B = g_bannerR;
    fill_rr(B, 8, D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.10f));
    stroke_rr(B, 8, D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.42f));
    fill_rr({B.l + 1.0f, B.t + 6.0f, B.l + 4.5f, B.b - 6.0f}, 2.0f, g_th.warn);

    const RectF4& R = g_btnR[B_RELEASE];
    const int id = H_BTN * 100 + B_RELEASE;
    const bool hot = hit_is(id);
    fill_rr(R, 6, hot ? D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.24f) : g_th.card);
    stroke_rr(R, 6, hot ? g_th.warn : D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.55f));
    if (g_focus == id) focus_ring(R, 6);
    text(g_gx.btn, S().btnCheckReleases, R.l, R.t, R.r, R.b, g_th.text);

    wchar_t msg[192];
    _snwprintf_s(msg, _countof(msg), _TRUNCATE, S().bannerMismatchFmt, g_warnCount);
    text(compact ? g_gx.sm : g_gx.body, msg, B.l + 14.0f, B.t, R.l - 12.0f, B.b, g_th.text);
}

static void paint_master()
{
    const RectF4& R = g_masterR;
    const MasterState ms = master_state();
    const int id = H_MASTER * 100;
    const bool enabled = ms.enabledCount > 0 || ms.wishEnabled > 0;
    const bool hot = enabled && hit_is(id);
    const bool compact = (R.b - R.t) < 81.0f;
    fill_rr(R, 8, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
    stroke_rr(R, 8, g_th.stroke);
    if (g_focus == id) focus_ring(R, 8);
    const float lx = R.l + 16.0f, rx = R.r - 16.0f;
    const float tw = 40.0f, th = 20.0f;
    const float togY = R.t + (compact ? 11.0f : 12.0f);
    toggle(rx - tw, togY, tw, th, enabled ? g_masterKnob : 0.0f, enabled);
    wchar_t pbuf[48] = {};
    D2D1_COLOR_F pcol = g_th.text2;
    if (ms.bad > 0) { _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, S().masterPillAttentionFmt, ms.bad); pcol = g_th.bad; }
    else if (ms.warn > 0) { _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, S().masterPillMismatchFmt, ms.warn); pcol = g_th.warn; }
    else if (ms.pending > 0) { wcsncpy_s(pbuf, _countof(pbuf), S().masterPillRestart, _TRUNCATE); pcol = g_th.pending; }
    else if (ms.instOn > 0 && ms.instOn < ms.instTotal) {
        _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, S().masterPillPartialFmt, ms.instOn, ms.instTotal);
        pcol = g_th.text2;
    }
    float titleRight = rx - tw - 12.0f;
    if (*pbuf) {
        const float pw = pill(rx - tw - 10.0f, togY - 1.0f, pbuf, pcol, g_gx.sm, true, 22.0f);
        titleRight -= pw + 8.0f;
    }
    text(g_gx.name, S().masterTitle, lx, R.t + 9.0f, titleRight, R.t + 33.0f, enabled ? g_th.text : g_th.text3);
    text(g_gx.body, S().masterDesc, lx, R.t + (compact ? 35.0f : 37.0f), rx, R.t + (compact ? 54.0f : 58.0f), g_th.text2);
    if (g_hk.valid && g_hk.label[0]) {
        wchar_t hb[80];
        _snwprintf_s(hb, _countof(hb), _TRUNCATE, S().masterHotkeyFmt, g_hk.label);
        text(g_gx.sm, hb, lx, R.t + (compact ? 54.0f : 58.0f), rx, R.b - 5.0f, g_th.text3);
    }
}

static void paint_basic_sections()
{
    const RectF4& C = g_basicSecCard;
    const bool compact = (g_warnCount > 0);
    fill_rr(C, 8, g_th.card);
    stroke_rr(C, 8, g_th.stroke);
    const float lx = C.l + 16.0f;
    const float tW = text_w(g_gx.name, S().basicSecTitle);
    const float hdrB = C.t + (compact ? 32.0f : 38.0f);
    text(g_gx.name, S().basicSecTitle, lx, C.t + 4.0f, lx + tW + 8.0f, hdrB, g_th.text);
    text(g_gx.sm, S().basicSecHint, lx + tW + 14.0f, C.t + 5.0f, g_basicGoDetailR.l - 10.0f, hdrB, g_th.text3);

    // Jump button to Details tab
    {
        const RectF4& B = g_basicGoDetailR;
        const int id = H_BASIC_GO * 100 + 0;
        fill_rr(B, 5, hit_is(id) ? g_th.cardHover : g_th.tabBg);
        stroke_rr(B, 5, hit_is(id) ? g_th.accent : g_th.stroke);
        if (g_focus == id) focus_ring(B, 5);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.sm, S().basicBtnDetails, B.l, B.t, B.r, B.b, g_th.text);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    for (int g = 0; g < GRP_COUNT; ++g) {
        if (!g_grpCount[g]) continue;
        const RectF4& R = g_basicGrpR[g];
        const GroupStats gs = group_stats(g);
        const int id = H_BASIC_GRP * 100 + g;
        const bool en = gs.enabled > 0;
        const bool hot = en && hit_is(id);
        fill_rr(R, 6, hot ? (g_press == id ? g_th.tabBg : g_th.cardHover) : g_th.tabBg);
        stroke_rr(R, 6, hot ? g_th.accent : g_th.stroke);
        if (g_focus == id) focus_ring(R, 6);

        const float tw = 26.0f, th = 13.0f;
        const float tx = R.r - 10.0f - tw;
        const float ty = R.t + (R.b - R.t - th) * 0.5f;
        toggle(tx, ty, tw, th, en ? g_grpKnob[g] : 0.0f, en);

        wchar_t cnt[32]; _snwprintf_s(cnt, _countof(cnt), _TRUNCATE, S().grpCountFmt, gs.wantOn, gs.total);
        const float cntW = text_w(g_gx.sm, cnt);
        const D2D1_COLOR_F cCol = gs.pending > 0 ? g_th.pending
                                : (en && gs.wantOn == gs.enabled) ? g_th.ok
                                : gs.wantOn > 0 ? g_th.text2 : g_th.text3;
        text(g_gx.sm, cnt, tx - 8.0f - cntW, R.t, tx - 6.0f, R.b, cCol);
        text(g_gx.tileName, grp_name(g), R.l + 10.0f, R.t, tx - 14.0f - cntW, R.b, en ? g_th.text : g_th.text3);
    }
}

static void paint_basic_dlss()
{
    using namespace dlss_bridge;
    const RectF4& C = g_basicDlssCard;
    const bool compact = (C.b - C.t) < 80.0f;
    const bool conflict = g_dlss.conflictOptiScaler.load();
    const bool resolved = g_dlss.resolved.load();
    const int ov = g_dlss.overrideOn.load();
    const int src = g_dlss.dllSource.load();
    const int drs = g_dlss.drsLock.load();
    const int rcas = g_dlss.rcasOn.load();
    const bool ctrlOn = !conflict && resolved;

    uint16_t lver[4] = {}, over[4] = {};
    wchar_t customPath[MAX_PATH] = {};
    bool otaFound = false;
    AcquireSRWLockShared(&g_dlss.statusLock);
    memcpy(lver, g_dlss.loadedVer, sizeof(lver));
    memcpy(over, g_dlss.otaVer, sizeof(over));
    otaFound = g_dlss.otaFound;
    ReleaseSRWLockShared(&g_dlss.statusLock);
    get_custom_dll(customPath, _countof(customPath));

    fill_rr(C, 8, g_th.card);
    stroke_rr(C, 8, conflict ? D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.55f) : g_th.stroke);

    const float lx = C.l + 16.0f, rx = C.r - 16.0f;
    const float tw = 40.0f, th = 20.0f;
    const float togY = g_basicDlssTogR.t + (g_basicDlssTogR.b - g_basicDlssTogR.t - th) * 0.5f;
    if (ctrlOn && hit_is(H_BASIC_DLSS * 100))
        fill_rr(g_basicDlssTogR, 6, D2D1::ColorF(g_th.accent.r, g_th.accent.g, g_th.accent.b, 0.12f));
    if (g_focus == H_BASIC_DLSS * 100) focus_ring(g_basicDlssTogR, 6);
    toggle(rx - tw, togY, tw, th, ctrlOn ? g_dlssKnob : 0.0f, ctrlOn);

    // Jump button to DLSS tab
    {
        const RectF4& B = g_basicGoDlssR;
        const int id = H_BASIC_GO * 100 + 1;
        fill_rr(B, 5, hit_is(id) ? g_th.cardHover : g_th.tabBg);
        stroke_rr(B, 5, hit_is(id) ? g_th.accent : g_th.stroke);
        if (g_focus == id) focus_ring(B, 5);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.sm, S().basicBtnDlss, B.l, B.t, B.r, B.b, g_th.text);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    const wchar_t* title = L"DLSS";
    const float titleW = text_w(g_gx.name, title);
    text(g_gx.name, title, lx, C.t + 9.0f, lx + titleW + 8.0f, C.t + 33.0f, ctrlOn ? g_th.text : g_th.text3);

    wchar_t pbuf[64] = {};
    D2D1_COLOR_F pcol = g_th.text3;
    const bool restart = ctrlOn && needs_dll_restart();
    if (conflict) { wcscpy_s(pbuf, S().dlssPillConflict); pcol = g_th.warn; }
    else if (!resolved) { wcscpy_s(pbuf, S().dlssPillMismatch); pcol = g_th.warn; }
    else if (!ov) { wcscpy_s(pbuf, S().dlssPillOff); pcol = g_th.text3; }
    else if (restart) { wcscpy_s(pbuf, S().dlssPillRestart); pcol = g_th.pending; }
    else if (lver[0] > 0) { _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, S().dlssPillActiveFmt, lver[0], lver[1], lver[2]); pcol = g_th.ok; }
    else { wcscpy_s(pbuf, S().dlssPillStandby); pcol = g_th.accent; }
    pill(lx + titleW + 10.0f, C.t + 10.0f, pbuf, pcol, g_gx.sm, false, 22.0f);

    wchar_t line1[192] = {}, line2[192] = {};
    if (conflict) {
        wcscpy_s(line1, S().dlssStatusConflict);
        wcscpy_s(line2, S().dlssHintConflict);
    } else if (!resolved) {
        wcscpy_s(line1, S().dlssHintMismatch);
        wcscpy_s(line2, S().dlssHintOff);
    } else if (!ov) {
        wcscpy_s(line1, S().dlssHintOff);
        wcscpy_s(line2, S().basicDlssOffSub);
    } else {
        if (lver[0] > 0) {
            const int lkind = g_dlss.loadedSourceKind.load();
            const wchar_t* kstr = lkind == 1 ? S().dlssSrcOta : lkind == 3 ? S().dlssSrcCustom : S().dlssSrcStock;
            const uint32_t ew = g_dlss.evalInW.load(), eh = g_dlss.evalInH.load();
            const uint32_t inW = ew > 0 ? ew : g_dlss.renderW.load();
            const uint32_t inH = eh > 0 ? eh : g_dlss.renderH.load();
            _snwprintf_s(line1, _countof(line1), _TRUNCATE, S().dlssStatusActiveFmt, lver[0], lver[1], lver[2], kstr,
                       inW, inH, g_dlss.outW.load(), g_dlss.outH.load(),
                       preset_label(g_dlss.activePreset.load()),
                       g_dlss.presetClamped.load() ? L"*" : L"");
        } else if (src == SRC_CUSTOM && customPath[0]) {
            const wchar_t* bn = wcsrchr(customPath, L'\\');
            bn = bn ? bn + 1 : customPath;
            _snwprintf_s(line1, _countof(line1), _TRUNCATE, S().dlssStatusCustomReadyFmt, bn);
        } else if (otaFound) {
            _snwprintf_s(line1, _countof(line1), _TRUNCATE, S().dlssStatusOtaReadyFmt, over[0], over[1], over[2]);
        } else {
            wcsncpy_s(line1, _countof(line1), S().dlssStatusNoOta, _TRUNCATE);
        }

        const wchar_t* drsStr = drs ? S().basicDlssDrsLocked : S().basicDlssDrsGame;
        if (rcas) {
            const int shPct = g_dlss.rcasSharpPct.load();
            const int mbPct = g_dlss.rcasMotionPct.load();
            if (mbPct > 0) _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().basicDlssSharpMotionFmt, shPct, mbPct, drsStr);
            else _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().basicDlssSharpOnFmt, shPct, drsStr);
        } else {
            _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().basicDlssSharpOffFmt, drsStr);
        }
    }

    text(g_gx.body, line1, lx, C.t + (compact ? 35.0f : 38.0f), rx, C.t + (compact ? 54.0f : 59.0f), g_th.text2);
    text(g_gx.sm, line2, lx, C.t + (compact ? 55.0f : 59.0f), rx, C.b - 6.0f, conflict ? g_th.warn : g_th.text3);
}

static void paint_tile(int f)
{
    const RectF4& R = g_tileR[f];
    const TileState st = tile_state(f);
    const int id = H_TILE * 100 + f;
    const bool hot = st.enabled && hit_is(id);
    const ULONGLONG now = GetTickCount64();
    const bool flashing = (f == g_flashTile && now < g_flashUntil);

    fill_rr(R, 6, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
    if (flashing) {
        const float frac = (float)(g_flashUntil - now) / (float)kFlashMs;
        const D2D1_COLOR_F fc = st.tone == T_BAD ? g_th.bad : g_th.warn;
        fill_rr(R, 6, D2D1::ColorF(fc.r, fc.g, fc.b, 0.20f * frac));
        stroke_rr(R, 6, D2D1::ColorF(fc.r, fc.g, fc.b, 0.40f + 0.60f * frac), 2.0f);
    } else {
        stroke_rr(R, 6, g_th.stroke);
    }
    if (g_focus == id) focus_ring(R, 6);

    const float lx = R.l + 12.0f, rx = R.r - 12.0f;
    const float tw = 34.0f, th = 18.0f;
    toggle(rx - tw, R.t + (R.b - R.t - th) * 0.5f, tw, th, st.enabled ? g_knob[f] : 0.0f, st.enabled);

    const wchar_t* badge = nullptr;
    D2D1_COLOR_F bcol = g_th.text3;
    if (st.tone == T_BAD) {
        badge = g_feat[f].installed ? S().badgeOverwritten : S().badgeFailed;
        bcol = g_th.bad;
    } else if (st.tone == T_WARN) { badge = S().badgeMismatch; bcol = g_th.warn; }
    else if (*st.tag) { badge = S().badgeRestart; bcol = g_th.pending; }
    else if (!g_feat[f].installed) { badge = S().badgeDisabled; bcol = g_th.text3; }

    float nameRight = rx - tw - 10.0f;
    if (badge) {
        const float pw = pill(rx - tw - 8.0f, R.t + (R.b - R.t - 20.0f) * 0.5f, badge, bcol, g_gx.sm, true, 20.0f);
        nameRight -= pw + 6.0f;
    }

    if (g_act[f] >= 0)
        circle(lx + 3.0f, (R.t + R.b) * 0.5f, 3.0f, g_act[f] > 0 ? g_th.ok : g_th.text3);
    text(g_gx.tileName, feat_text(f).name, lx + 12.0f, R.t, nameRight, R.b, st.enabled ? g_th.text : g_th.text3);
}

static int active_tooltip_tile()
{
    if (g_tab != TAB_DETAIL) return -1;
    if (g_hot >= H_TILE * 100 && g_hot < H_TILE * 100 + F_COUNT) return g_hot - H_TILE * 100;
    if (g_focusVisible && g_focus >= H_TILE * 100 && g_focus < H_TILE * 100 + F_COUNT) return g_focus - H_TILE * 100;
    return -1;
}

static void paint_tooltip(int f)
{
    const RectF4& T = g_tileR[f];
    const TileState st = tile_state(f);
    const FeatText& ft = feat_text(f);

    wchar_t stateBuf[128];
    if (st.tone == T_BAD && g_feat[f].installed) {
        wchar_t mod[64] = {};
        if (feat_overwriter(f, mod, ARRAYSIZE(mod)) && mod[0])
            _snwprintf_s(stateBuf, _countof(stateBuf), _TRUNCATE, S().tileOverwrittenByFmt, mod);
        else
            wcscpy_s(stateBuf, S().tileOverwritten);
    } else if (*st.tag) {
        wcscpy_s(stateBuf, st.tag);
    } else {
        wcscpy_s(stateBuf, st.label);
    }
    const D2D1_COLOR_F scol = st.tone == T_BAD ? g_th.bad : st.tone == T_WARN ? g_th.warn
                            : *st.tag ? g_th.pending : st.tone == T_OK ? g_th.ok : g_th.text3;

    const bool showAct = (g_act[f] >= 0);
    const wchar_t* actTxt = showAct ? (g_act[f] > 0 ? S().actSeen : S().actIdle) : L"";
    const float padX = 12.0f, padY = 10.0f;
    const float popW = 352.0f;
    const float innerW = popW - padX * 2.0f;

    const float stateW = text_w(g_gx.sm, stateBuf);
    const float actW = showAct ? (12.0f + text_w(g_gx.sm, actTxt)) : 0.0f;
    const bool actSameRow = showAct && (stateW + 14.0f + actW <= innerW);
    const float descH = text_wrap_h(g_gx.bodyWrap, ft.desc, innerW);

    const float rowNameH = 18.0f;
    const float rowStateH = 16.0f;
    const float rowActExtra = (showAct && !actSameRow) ? 18.0f : 0.0f;
    const float popH = padY + rowNameH + 3.0f + rowStateH + rowActExtra + 6.0f + descH + padY;

    const float margin = 12.0f, gap = 6.0f;
    float px = T.l;
    if (px + popW > g_curW - margin) px = g_curW - margin - popW;
    if (px < margin) px = margin;
    float py = T.b + gap;
    if (py + popH > g_curH - margin) py = T.t - gap - popH;
    if (py < margin) py = margin;
    if (py + popH > g_curH - margin) py = g_curH - margin - popH;

    const RectF4 P = {px, py, px + popW, py + popH};
    g_tooltipTile = f;
    g_tooltipR = P;

    // soft shadow + elevated popover surface
    fill_rr({P.l - 2.0f, P.t + 2.0f, P.r + 2.0f, P.b + 5.0f}, 10.0f, D2D1::ColorF(0, 0, 0, 0.34f));
    fill_rr({P.l - 1.0f, P.t + 1.0f, P.r + 1.0f, P.b + 2.5f}, 9.0f, D2D1::ColorF(0, 0, 0, 0.24f));
    fill_rr(P, 8.0f, rgb(0x242424));
    stroke_rr(P, 8.0f, rgb(0x4E4E4E));

    float y = P.t + padY;
    text(g_gx.tileName, ft.name, P.l + padX, y, P.r - padX, y + rowNameH, g_th.text);
    y += rowNameH + 3.0f;
    text(g_gx.sm, stateBuf, P.l + padX, y, P.r - padX, y + rowStateH, scol);
    if (showAct) {
        const D2D1_COLOR_F acol = g_act[f] > 0 ? g_th.ok : g_th.text3;
        if (actSameRow) {
            const float ax = P.l + padX + stateW + 14.0f;
            circle(ax + 3.0f, y + rowStateH * 0.5f, 3.0f, acol);
            text(g_gx.sm, actTxt, ax + 10.0f, y, P.r - padX, y + rowStateH, acol);
        } else {
            y += rowStateH + 2.0f;
            circle(P.l + padX + 3.0f, y + rowStateH * 0.5f, 3.0f, acol);
            text(g_gx.sm, actTxt, P.l + padX + 10.0f, y, P.r - padX, y + rowStateH, acol);
        }
    }
    y += rowStateH + 6.0f;
    text(g_gx.bodyWrap, ft.desc, P.l + padX, y, P.r - padX, P.b - padY + 2.0f, g_th.text2);
}

static void paint_dlss()
{
    using namespace dlss_bridge;
    const bool conflict = g_dlss.conflictOptiScaler.load();
    const bool resolved = g_dlss.resolved.load();
    const int ov = g_dlss.overrideOn.load();
    const int src = g_dlss.dllSource.load();
    const int drs = g_dlss.drsLock.load();
    const int mode = g_dlss.mode.load();
    const int scalePct = g_dlss.customScale.load();
    const int pre = g_dlss.preset.load();
    const int rcas = g_dlss.rcasOn.load();
    const int shPct = g_dlss.rcasSharpPct.load();
    const int mbPct = g_dlss.rcasMotionPct.load();
    const bool ctrlOn = !conflict && resolved;
    const bool subOn = ctrlOn && ov != 0;

    uint16_t lver[4] = {}, over[4] = {};
    bool otaFound = false;
    AcquireSRWLockShared(&g_dlss.statusLock);
    memcpy(lver, g_dlss.loadedVer, sizeof(lver));
    memcpy(over, g_dlss.otaVer, sizeof(over));
    otaFound = g_dlss.otaFound;
    ReleaseSRWLockShared(&g_dlss.statusLock);

    auto draw_seg = [&](const RectF4& r, int id, const wchar_t* lbl, bool sel, bool en, bool first, bool last, bool smallFont = false) {
        const bool hot = en && hit_is(id);
        const RectF4 bx = {r.l + (first ? 0.f : 1.f), r.t, r.r - (last ? 0.f : 1.f), r.b};
        D2D1_COLOR_F fill = sel ? (en ? (hot ? g_th.accentHover : g_th.accent) : mix(g_th.accent, g_th.tabBg, 0.65f))
                                : (hot ? g_th.cardHover : g_th.tabBg);
        fill_rr(bx, 5, fill);
        if (!sel) stroke_rr(bx, 5, g_th.stroke);
        if (g_focus == id) focus_ring(bx, 5);
        IDWriteTextFormat* tf = smallFont ? g_gx.sm : g_gx.btn;
        if (smallFont) tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        D2D1_COLOR_F tc = sel ? (en ? g_th.onAccent : g_th.text2) : (en ? g_th.text : g_th.text3);
        text(tf, lbl, bx.l, bx.t, bx.r, bx.b, tc);
        if (smallFont) tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };

    // Card 1: Master Override Toggle & Live Status
    {
        const RectF4& C = g_dlssCard[0];
        const int id = H_DLSS_MASTER * 100;
        const bool hot = ctrlOn && hit_is(id);
        fill_rr(C, 8, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
        stroke_rr(C, 8, conflict ? D2D1::ColorF(g_th.warn.r, g_th.warn.g, g_th.warn.b, 0.55f) : g_th.stroke);
        if (g_focus == id) focus_ring(C, 8);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        toggle(rx - 40.0f, C.t + 16.0f, 40.0f, 20.0f, ctrlOn ? g_dlssKnob : 0.0f, ctrlOn);

        wchar_t pbuf[64] = {};
        D2D1_COLOR_F pcol = g_th.text3;
        const bool restart = ctrlOn && needs_dll_restart();
        if (conflict) { wcscpy_s(pbuf, S().dlssPillConflict); pcol = g_th.warn; }
        else if (!resolved) { wcscpy_s(pbuf, S().dlssPillMismatch); pcol = g_th.warn; }
        else if (!ov) { wcscpy_s(pbuf, S().dlssPillOff); pcol = g_th.text3; }
        else if (restart) { wcscpy_s(pbuf, S().dlssPillRestart); pcol = g_th.pending; }
        else if (lver[0] > 0) { _snwprintf_s(pbuf, _countof(pbuf), _TRUNCATE, S().dlssPillActiveFmt, lver[0], lver[1], lver[2]); pcol = g_th.ok; }
        else { wcscpy_s(pbuf, S().dlssPillStandby); pcol = g_th.accent; }
        const float pw = pill(rx - 50.0f, C.t + 15.0f, pbuf, pcol, g_gx.sm, true, 22.0f);
        text(g_gx.name, S().dlssTitle, lx, C.t + 14.0f, rx - 58.0f - pw, C.t + 38.0f, ctrlOn ? g_th.text : g_th.text3);

        wchar_t line2[192] = {};
        const wchar_t* line3 = S().dlssHintOff;
        D2D1_COLOR_F l3col = g_th.text3;
        if (conflict) {
            wcscpy_s(line2, S().dlssStatusConflict);
            line3 = S().dlssHintConflict;
            l3col = g_th.warn;
        } else if (!resolved) {
            wcscpy_s(line2, S().dlssHintMismatch);
            line3 = S().dlssHintOff;
            l3col = g_th.warn;
        } else if (lver[0] > 0) {
            const int lkind = g_dlss.loadedSourceKind.load();
            const wchar_t* kstr = lkind == 1 ? S().dlssSrcOta : lkind == 3 ? S().dlssSrcCustom : S().dlssSrcStock;
            const uint32_t ew = g_dlss.evalInW.load(), eh = g_dlss.evalInH.load();
            const uint32_t inW = ew > 0 ? ew : g_dlss.renderW.load();
            const uint32_t inH = eh > 0 ? eh : g_dlss.renderH.load();
            _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().dlssStatusActiveFmt, lver[0], lver[1], lver[2], kstr,
                       inW, inH, g_dlss.outW.load(), g_dlss.outH.load(),
                       preset_label(g_dlss.activePreset.load()),
                       g_dlss.presetClamped.load() ? L"*" : L"");
            if (restart) { line3 = S().dlssHintRestart; l3col = g_th.pending; }
            else { line3 = ov ? S().dlssHintInstant : S().dlssHintOff; }
        } else if (src == SRC_CUSTOM && [&]() {
                wchar_t cp[MAX_PATH] = {}; get_custom_dll(cp, _countof(cp));
                if (!cp[0]) return false;
                const wchar_t* bn = wcsrchr(cp, L'\\'); bn = bn ? bn + 1 : cp;
                _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().dlssStatusCustomReadyFmt, bn);
                return true;
            }()) {
            line3 = ov ? S().dlssHintInstant : S().dlssHintOff;
        } else if (otaFound) {
            _snwprintf_s(line2, _countof(line2), _TRUNCATE, S().dlssStatusOtaReadyFmt, over[0], over[1], over[2]);
            line3 = ov ? S().dlssHintInstant : S().dlssHintOff;
        } else {
            wcscpy_s(line2, S().dlssStatusNoOta);
            line3 = ov ? S().dlssHintInstant : S().dlssHintOff;
        }
        text(g_gx.body, line2, lx, C.t + 42.0f, rx, C.t + 63.0f, g_th.text2);
        text(g_gx.sm, line3, lx, C.t + 65.0f, rx, C.b - 6.0f, l3col);
    }

    // Card 2: DLL Source + DRS Policy
    {
        const RectF4& C = g_dlssCard[1];
        fill_rr(C, 8, g_th.card);
        stroke_rr(C, 8, g_th.stroke);
        const float lx = C.l + 16.0f;
        text(g_gx.name, S().dlssSrcTitle, lx, g_dlssSrcR[0].t, g_dlssSrcR[0].l - 10.0f, g_dlssSrcR[0].b, subOn ? g_th.text : g_th.text3);
        const wchar_t* const sLbl[3] = {S().dlssSrcOta, S().dlssSrcStock, S().dlssSrcCustom};
        for (int i = 0; i < 3; ++i)
            draw_seg(g_dlssSrcR[i], H_DLSS_SRC * 100 + i, sLbl[i], src == i, subOn, i == 0, i == 2, true);
        const bool brEn = subOn && src == SRC_CUSTOM;
        const int brId = H_DLSS_BROWSE * 100;
        const bool brHot = brEn && hit_is(brId);
        fill_rr(g_dlssBrowseR, 5, brHot ? g_th.cardHover : g_th.tabBg);
        stroke_rr(g_dlssBrowseR, 5, g_th.stroke);
        if (g_focus == brId) focus_ring(g_dlssBrowseR, 5);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.sm, S().dlssBtnBrowse, g_dlssBrowseR.l, g_dlssBrowseR.t, g_dlssBrowseR.r, g_dlssBrowseR.b, brEn ? g_th.text : g_th.text3);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        text(g_gx.name, S().dlssDrsTitle, lx, g_dlssDrsR[0].t, g_dlssDrsR[0].l - 10.0f, g_dlssDrsR[0].b, subOn ? g_th.text : g_th.text3);
        draw_seg(g_dlssDrsR[0], H_DLSS_DRS * 100 + 0, S().dlssDrsLock, drs != 0, subOn, true, false, true);
        draw_seg(g_dlssDrsR[1], H_DLSS_DRS * 100 + 1, S().dlssDrsGame, drs == 0, subOn, false, true, true);
    }

    // Card 3: Upscaling Mode + Custom Scale + AI Render Preset
    {
        const RectF4& C = g_dlssCard[2];
        fill_rr(C, 8, g_th.card);
        stroke_rr(C, 8, g_th.stroke);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        text(g_gx.name, S().dlssModeTitle, lx, C.t + 8.0f, rx, C.t + 28.0f, subOn ? g_th.text : g_th.text3);
        for (int i = 0; i < 8; ++i)
            draw_seg(g_dlssModeR[i], H_DLSS_MODE * 100 + i, S().dlssModes[i], mode == i, subOn, i == 0, i == 7, true);

        const bool scEn = subOn && mode == MODE_CUSTOM;
        text(g_gx.body, S().dlssScaleTitle, lx, g_dlssScaleR[0].t, g_dlssScaleR[0].l - 12.0f, g_dlssScaleR[0].b, scEn ? g_th.text : g_th.text3);
        const wchar_t* const scLbl[4] = {L"-5", L"-1", L"+1", L"+5"};
        for (int i = 0; i < 4; ++i)
            draw_seg(g_dlssScaleR[i], H_DLSS_SCALE * 100 + i, scLbl[i], false, scEn, true, true, true);
        wchar_t scVal[16]; _snwprintf_s(scVal, _countof(scVal), _TRUNCATE, L"%d%%", scalePct);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.h2, scVal, g_dlssScaleR[1].r, g_dlssScaleR[0].t, g_dlssScaleR[2].l, g_dlssScaleR[0].b, scEn ? g_th.accent : g_th.text3);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        text(g_gx.body, S().dlssPresetTitle, lx, g_dlssPresetR[0].t, g_dlssPresetR[0].l - 12.0f, g_dlssPresetR[0].b, subOn ? g_th.text : g_th.text3);
        for (int i = 0; i < 7; ++i) {
            const wchar_t* pl = (i == 0) ? S().dlssPresetAuto : preset_label(kPresetVals[i]);
            draw_seg(g_dlssPresetR[i], H_DLSS_PRESET * 100 + i, pl, pre == kPresetVals[i], subOn, i == 0, i == 6, true);
        }
        text(g_gx.sm, S().dlssPresetGuide, lx, C.t + 137.0f, rx, C.b - 6.0f, g_th.text3);
    }

    // Card 4: Optional RCAS + Motion-Adaptive Sharpening
    {
        const RectF4& C = g_dlssCard[3];
        const int id = H_DLSS_RCAS * 100;
        const bool hot = subOn && hit_is(id);
        fill_rr(C, 8, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
        stroke_rr(C, 8, g_th.stroke);
        if (g_focus == id) focus_ring(C, 8);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        toggle(rx - 40.0f, C.t + 14.0f, 40.0f, 20.0f, subOn ? g_rcasKnob : 0.0f, subOn);
        text(g_gx.name, S().dlssRcasTitle, lx, C.t + 12.0f, rx - 52.0f, C.t + 36.0f, subOn ? g_th.text : g_th.text3);

        const bool rcEn = subOn && rcas != 0;
        text(g_gx.body, S().dlssRcasSharp, lx, g_dlssSharpR[0].t, g_dlssSharpR[0].l - 8.0f, g_dlssSharpR[0].b, rcEn ? g_th.text : g_th.text3);
        draw_seg(g_dlssSharpR[0], H_DLSS_SHARP * 100 + 0, L"-", false, rcEn, true, true, true);
        draw_seg(g_dlssSharpR[1], H_DLSS_SHARP * 100 + 1, L"+", false, rcEn, true, true, true);
        wchar_t sv[16]; _snwprintf_s(sv, _countof(sv), _TRUNCATE, L"%d%%", shPct);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.h2, sv, g_dlssSharpR[0].r, g_dlssSharpR[0].t, g_dlssSharpR[1].l, g_dlssSharpR[0].b, rcEn ? g_th.accent : g_th.text3);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        text(g_gx.body, S().dlssRcasMotion, C.l + 380.0f, g_dlssMotionR[0].t, g_dlssMotionR[0].l - 10.0f, g_dlssMotionR[0].b, rcEn ? g_th.text : g_th.text3);
        draw_seg(g_dlssMotionR[0], H_DLSS_MOTION * 100 + 0, L"-", false, rcEn, true, true, true);
        draw_seg(g_dlssMotionR[1], H_DLSS_MOTION * 100 + 1, L"+", false, rcEn, true, true, true);
        wchar_t mv[16]; _snwprintf_s(mv, _countof(mv), _TRUNCATE, L"%d%%", mbPct);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.h2, mv, g_dlssMotionR[0].r, g_dlssMotionR[0].t, g_dlssMotionR[1].l, g_dlssMotionR[0].b, rcEn ? g_th.accent : g_th.text3);
        g_gx.h2->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        text(g_gx.sm, S().dlssRcasDesc, lx, C.t + 76.0f, rx, C.b - 6.0f, g_th.text3);
    }
}

static void paint_boost()
{
    using namespace gpu_perceptual;
    const bool v28Res = g_p.v28Resolved;
    const bool v28Inst = g_p.v28Installed;
    const bool v28Int = v28Inst && v28_intact();
    const bool v28Ctrl = v28Res && (!v28Inst || v28Int);

    const bool csmRes = g_p.csmResolved;
    const bool csmInst = g_p.csmInstalled;
    const bool csmInt = csmInst && csm_intact() && gpu_exec_perceptual_intact();
    const bool csmCtrl = csmRes && (!csmInst || csmInt);

    const bool refractRes = g_p.refractResolved;
    const bool refractInst = g_p.refractInstalled;
    const bool refractInt = refractInst && gpu_exec_perceptual_intact();
    const bool refractCtrl = refractRes && (!refractInst || refractInt);

    const bool crowdRes = g_p.crowdResolved;
    const bool crowdInst = g_p.crowdInstalled;
    const bool crowdInt = crowdInst && crowd_anim_host_ready();
    const bool crowdCtrl = crowdRes && (!crowdInst || crowdInt);

    const uint32_t bMask = g_p.activeBypassMask.load(std::memory_order_relaxed);
    const bool anyBoostOn = (g_wantV28 != 0 && v28Ctrl) || (g_wantCsm != 0 && csmCtrl) ||
                            (g_wantRefract != 0 && refractCtrl) || (g_wantCrowd != 0 && crowdCtrl);
    const bool protNow = (anyBoostOn && bMask != 0);

    auto draw_seg = [&](const RectF4& r, int id, const wchar_t* lbl, bool sel, bool en, bool first, bool last) {
        const bool hot = en && hit_is(id);
        const RectF4 bx = {r.l + (first ? 0.f : 1.f), r.t, r.r - (last ? 0.f : 1.f), r.b};
        D2D1_COLOR_F fill = sel ? (en ? (hot ? g_th.accentHover : g_th.accent) : mix(g_th.accent, g_th.tabBg, 0.65f))
                                : (hot ? g_th.cardHover : g_th.tabBg);
        fill_rr(bx, 5, fill);
        if (!sel) stroke_rr(bx, 5, g_th.stroke);
        if (g_focus == id) focus_ring(bx, 5);
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(g_gx.sm, lbl, bx.l, bx.t, bx.r, bx.b, sel ? (en ? g_th.onAccent : g_th.text2) : (en ? g_th.text : g_th.text3));
        g_gx.sm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };

    auto state_pill = [&](bool res, bool inst, bool intact, int want, const wchar_t** outTxt, D2D1_COLOR_F* outCol) {
        if (!res) { *outTxt = S().boostStateSkipped; *outCol = g_th.warn; }
        else if (inst && !intact) { *outTxt = S().boostStateOverwritten; *outCol = g_th.bad; }
        else if (!inst) { *outTxt = want ? S().boostStateStandby : S().boostStateReady; *outCol = want ? g_th.pending : g_th.text3; }
        else if (want) { *outTxt = S().boostStateOn; *outCol = g_th.ok; }
        else { *outTxt = S().boostStateOff; *outCol = g_th.text3; }
    };

    auto draw_option_card = [&](const RectF4& C, int id, const wchar_t* title, const wchar_t* desc,
                                bool res, bool inst, bool intact, bool ctrl, int want, int8_t act, float knob) {
        const bool hot = ctrl && hit_is(id);
        fill_rr(C, 8, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
        stroke_rr(C, 8, g_th.stroke);
        if (g_focus == id) focus_ring(C, 8);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        toggle(rx - 40.0f, C.t + 12.0f, 40.0f, 20.0f, ctrl ? knob : 0.0f, ctrl);
        const wchar_t* sp = nullptr; D2D1_COLOR_F sc = g_th.text3;
        state_pill(res, inst, intact, want, &sp, &sc);
        const float pw = pill(rx - 50.0f, C.t + 11.0f, sp, sc, g_gx.sm, true, 22.0f);
        if (act >= 0)
            circle(lx + 4.0f, C.t + 22.0f, 3.0f, act > 0 ? g_th.ok : g_th.text3);
        const float txOff = (act >= 0) ? 14.0f : 0.0f;
        text(g_gx.name, title, lx + txOff, C.t + 10.0f, rx - 58.0f - pw, C.t + 34.0f, ctrl ? g_th.text : g_th.text3);
        text(g_gx.bodyWrap, desc, lx, C.t + 36.0f, rx, C.b - 6.0f, g_th.text2);
    };

    // Card 0: Overview (accent protection pill shown ONLY when anyBoostOn && bMask != 0)
    {
        const RectF4& C = g_boostCard[0];
        fill_rr(C, 8, g_th.card);
        stroke_rr(C, 8, protNow ? D2D1::ColorF(g_th.accent.r, g_th.accent.g, g_th.accent.b, 0.55f) : g_th.stroke);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        const float pw = protNow ? (pill(rx, C.t + 8.0f, S().boostPillProtected, g_th.accent, g_gx.sm, true, 20.0f) + 10.0f) : 0.0f;
        text(g_gx.name, S().boostTitle, lx, C.t + 7.0f, rx - pw, C.t + 29.0f, g_th.text);
        text(g_gx.bodyWrap, S().boostDesc, lx, C.t + 31.0f, rx, C.b - 4.0f, g_th.text2);
    }

    // Card 1: Option 1 - Smart Local Light Shadows (VIEW_28 + 2/3/4 frame interval)
    {
        const RectF4& C = g_boostCard[1];
        const int id = H_BOOST_V28 * 100;
        const bool hot = v28Ctrl && hit_is(id);
        fill_rr(C, 8, g_th.card);
        if (hot) fill_rr(g_boostV28TogR, 8, g_press == id ? g_th.card : g_th.cardHover);
        stroke_rr(C, 8, g_th.stroke);
        if (g_focus == id) focus_ring(g_boostV28TogR, 8);
        const float lx = C.l + 16.0f, rx = C.r - 16.0f;
        toggle(rx - 40.0f, C.t + 12.0f, 40.0f, 20.0f, v28Ctrl ? g_boostV28Knob : 0.0f, v28Ctrl);
        const wchar_t* sp = nullptr; D2D1_COLOR_F sc = g_th.text3;
        state_pill(v28Res, v28Inst, v28Int, g_wantV28, &sp, &sc);
        const float pw = pill(rx - 50.0f, C.t + 11.0f, sp, sc, g_gx.sm, true, 22.0f);
        if (g_boostV28Act >= 0)
            circle(lx + 4.0f, C.t + 22.0f, 3.0f, g_boostV28Act > 0 ? g_th.ok : g_th.text3);
        const float txOff = (g_boostV28Act >= 0) ? 14.0f : 0.0f;
        text(g_gx.name, S().boostV28Title, lx + txOff, C.t + 10.0f, rx - 58.0f - pw, C.t + 34.0f, v28Ctrl ? g_th.text : g_th.text3);
        text(g_gx.bodyWrap, S().boostV28Desc, lx, C.t + 37.0f, rx, g_boostV28TogR.b - 2.0f, g_th.text2);

        const bool ivEn = v28Ctrl && g_wantV28 != 0;
        text(g_gx.body, S().boostV28IvTitle, lx, g_boostIvR[0].t, g_boostIvR[0].l - 12.0f, g_boostIvR[0].b, ivEn ? g_th.text : g_th.text3);
        for (int i = 0; i < 3; ++i)
            draw_seg(g_boostIvR[i], H_BOOST_V28_IV * 100 + i, S().boostV28IvLabels[i], g_wantV28Iv == (i + 2), ivEn, i == 0, i == 2);
    }

    // Card 2: Option 2 - Distant Sun Shadow Pacing (CSM2+3)
    draw_option_card(g_boostCard[2], H_BOOST_CSM * 100, S().boostCsmTitle, S().boostCsmDesc,
                     csmRes, csmInst, csmInt, csmCtrl, g_wantCsm, g_boostCsmAct, g_boostCsmKnob);

    // Card 3: Option 3 - Refraction Copy Coalescing (CB.0)
    draw_option_card(g_boostCard[3], H_BOOST_REFRACT * 100, S().boostRefractTitle, S().boostRefractDesc,
                     refractRes, refractInst, refractInt, refractCtrl, g_wantRefract, g_boostRefractAct, g_boostRefractKnob);

    // Card 4: Option 4 - Distant Crowd Animation Pacing
    draw_option_card(g_boostCard[4], H_BOOST_CROWD * 100, S().boostCrowdTitle, S().boostCrowdDesc,
                     crowdRes, crowdInst, crowdInt, crowdCtrl, g_wantCrowd, g_boostCrowdAct, g_boostCrowdKnob);
}

static void paint(HWND h, HDC dstDC)
{
    if (warn_count() != g_warnCount) layout();
    RECT rc; GetClientRect(h, &rc);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    if (!gfx_buf_ensure(h, cw, ch)) { g_paintErrors.fetch_add(1); return; }
    RECT sub = {0, 0, cw, ch};
    if (FAILED(g_gx.rt->BindDC(g_gx.memDC, &sub))) { g_paintErrors.fetch_add(1); return; }
    g_gx.rt->SetDpi((float)g_dpi, (float)g_dpi);
    ID2D1DCRenderTarget* rt = g_gx.rt;
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Scale(g_scale, g_scale));
    rt->Clear(g_th.bg);
    wchar_t b[256];

    // header
    text(g_gx.title, L"Swiftcast", kPad, 16, kPad + 140, 50, g_th.text);
#ifdef VERIFY_EQUIVALENCE
    _snwprintf_s(b, _countof(b), _TRUNCATE, L"v%hs (verify)", SWIFTCAST_VERSION);
#else
    _snwprintf_s(b, _countof(b), _TRUNCATE, L"v%hs", SWIFTCAST_VERSION);
#endif
    pill(kPad + text_w(g_gx.title, L"Swiftcast") + 10.0f, 22.0f, b, g_th.text2, g_gx.sm, false, 22.0f);

    int on = 0, inst = 0, bad = 0, skipped = 0, lt = 0, lo = 0;
    for (int f = 0; f < F_COUNT; ++f) {
        const TileState s = tile_state(f);
        inst += g_feat[f].installed; on += g_feat[f].installed && g_feat[f].on.load();
        bad += s.tone == T_BAD; skipped += s.tone == T_WARN;
    }
    batch_counts(&lt, &lo);
    float pillRight = g_curW - kPad;
    if (g_tab == TAB_DETAIL) {
        const RectF4& A = g_btnR[B_ALL];
        const int id = H_BTN * 100 + B_ALL;
        const bool hot = lt > 0 && hit_is(id);
        fill_rr(A, 6, hot ? g_th.cardHover : g_th.card);
        stroke_rr(A, 6, g_th.stroke);
        if (g_focus == id) focus_ring(A, 6);
        text(g_gx.btn, (lt > 0 && lo == lt) ? S().btnTurnAllOff : S().btnTurnAllOn,
             A.l, A.t, A.r, A.b, lt > 0 ? g_th.text : g_th.text3);
        pillRight = A.l - 10.0f;
    }
    g_pillClickable = (bad > 0 || skipped > 0);
    const bool pillHot = g_pillClickable && hit_is(H_PILL * 100);
    const float pillAlpha = pillHot ? 0.28f : 0.16f;
    if (bad) {
        _snwprintf_s(b, _countof(b), _TRUNCATE, S().pillAttentionFmt, bad);
        pill(pillRight, 22.0f, b, g_th.bad, g_gx.h2, true, 24.0f, pillAlpha, pillHot, &g_pillR);
    } else if (skipped) {
        _snwprintf_s(b, _countof(b), _TRUNCATE, S().pillMismatchFmt, skipped);
        pill(pillRight, 22.0f, b, g_th.warn, g_gx.h2, true, 24.0f, pillAlpha, pillHot, &g_pillR);
    } else if (on > 0) {
        _snwprintf_s(b, _countof(b), _TRUNCATE, S().pillActiveFmt, on, inst);
        pill(pillRight, 22.0f, b, g_th.ok, g_gx.h2, true, 24.0f, 0.16f, false, &g_pillR);
    } else {
        pill(pillRight, 22.0f, S().pillAllOff, g_th.text3, g_gx.h2, true, 24.0f, 0.16f, false, &g_pillR);
    }
    if (g_pillClickable && g_focus == H_PILL * 100) focus_ring(g_pillR, 12.0f);

    // tab bar
    fill_rr(g_tabBar, 8, g_th.tabBg);
    stroke_rr(g_tabBar, 8, g_th.stroke);
    const wchar_t* const kTabName[TAB_COUNT] = {
        S().tabGeneral,
        S().tabDetails,
        S().tabBoost,
        S().tabDlss,
        S().tabInfo,
    };
    const float uPad = 22.0f;
    for (int i = 0; i < TAB_COUNT; ++i) {
        const RectF4& T = g_tabR[i];
        const int id = H_TAB * 100 + i;
        const bool sel = g_tab == i, hot = hit_is(id);
        if (sel) {
            fill_rr(T, 6, g_th.card);
            stroke_rr(T, 6, g_th.stroke);
            fill_rr({T.l + uPad, T.b - 2.5f, T.r - uPad, T.b - 0.5f}, 1.0f, g_th.accent);
        } else if (hot) {
            fill_rr(T, 6, g_th.cardHover);
        }
        if (g_focus == id) focus_ring(T, 6);
        IDWriteTextFormat* tf = sel ? g_gx.h2 : g_gx.body;
        tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        text(tf, kTabName[i], T.l, T.t, T.r, T.b, sel ? g_th.text : (hot ? g_th.text : g_th.text2));
        tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    g_tooltipTile = -1;
    g_tooltipR = {};

    // tab content
    if (g_tab == TAB_BASIC) {
        paint_banner(true);
        paint_master();

        const RectF4& D = g_dxCard;
        const bool compact = (D.b - D.t) < 81.0f;
        fill_rr(D, 8, g_th.card);
        stroke_rr(D, 8, g_th.stroke);
        const float lx = D.l + 16.0f;
        const wchar_t* latTitle = S().latTitle;
        const float latTitleW = text_w(g_gx.name, latTitle);
        text(g_gx.name, latTitle, lx, D.t + 9.0f, lx + latTitleW + 8.0f, D.t + 33.0f, g_th.text);
        Tone tn; dxgi_status(b, ARRAYSIZE(b), &tn);
        pill(lx + latTitleW + 10.0f, D.t + 10.0f, b, tone(tn), g_gx.sm, false, 22.0f);
        const bool latPending = g_wantLat != g_cfg.maxLatency;

        for (int k = 0; k < g_segN; ++k) {
            const RectF4& S_ = g_segR[k];
            const int val = k < 4 ? kSegVal[k] : g_wantLat;
            const bool sel = g_wantLat == val, hot = hit_is(H_SEG * 100 + k);
            wchar_t sl[16]; if (val == 0) wcsncpy_s(sl, _countof(sl), S().latDefault, _TRUNCATE); else _snwprintf_s(sl, _countof(sl), _TRUNCATE, L"%d", val);
            const bool first = k == 0, last = k == g_segN - 1;
            const RectF4 bx = {S_.l + (first ? 0.f : 1.f), S_.t, S_.r - (last ? 0.f : 1.f), S_.b};
            fill_rr(bx, 5, sel ? (hot ? g_th.accentHover : g_th.accent) : (hot ? g_th.cardHover : g_th.tabBg));
            if (!sel) stroke_rr(bx, 5, g_th.stroke);
            if (g_focus == H_SEG * 100 + k) focus_ring(bx, 5);
            text(g_gx.btn, sl, bx.l, bx.t, bx.r, bx.b, sel ? g_th.onAccent : g_th.text);
        }
        text(g_gx.body, S().latDesc, lx, D.t + (compact ? 37.0f : 40.0f), D.r - 16.0f, D.t + (compact ? 55.0f : 59.0f), g_th.text2);
        text(g_gx.sm,
             latPending ? S().latHintPending : S().latHintRec,
             lx, D.t + (compact ? 55.0f : 59.0f), D.r - 16.0f, D.b - 5.0f, latPending ? g_th.pending : g_th.text3);

        paint_basic_sections();
        paint_basic_dlss();
    } else if (g_tab == TAB_DETAIL) {
        paint_banner(true);

        // 5 clickable group headers (kFeat[].uiGroup): name left, count + mini toggle right
        for (int g = 0; g < GRP_COUNT; ++g) {
            if (!g_grpCount[g]) continue;
            const RectF4& H = g_grpHdrR[g];
            const GroupStats gs = group_stats(g);
            const int id = H_GRP * 100 + g;
            const bool en = gs.enabled > 0;
            const bool hot = en && hit_is(id);
            if (hot) fill_rr(H, 5, g_th.cardHover);
            if (g_focus == id) focus_ring(H, 5);

            const float tw = 26.0f, th = 13.0f;
            const float tx = H.r - 6.0f - tw;
            const float ty = H.t + (H.b - H.t - th) * 0.5f;
            toggle(tx, ty, tw, th, en ? g_grpKnob[g] : 0.0f, en);

            wchar_t cnt[32]; _snwprintf_s(cnt, _countof(cnt), _TRUNCATE, S().grpCountFmt, gs.wantOn, gs.total);
            const float cntW = text_w(g_gx.sm, cnt);
            const D2D1_COLOR_F cCol = gs.pending > 0 ? g_th.pending
                                    : (en && gs.wantOn == gs.enabled) ? g_th.ok
                                    : gs.wantOn > 0 ? g_th.text2 : g_th.text3;
            text(g_gx.sm, cnt, tx - 8.0f - cntW, H.t, tx - 6.0f, H.b, cCol);
            text(g_gx.h2, grp_name(g), H.l + 6.0f, H.t, tx - 14.0f - cntW, H.b, hot ? g_th.text : g_th.text2);
        }
        for (int c = 0; c < 2; ++c)
            for (int row = 0; row < g_colCount[c]; ++row) paint_tile(g_colFeat[c][row]);

        // single hint line at bottom of Details (full details appear in the hover/focus tooltip popover)
        text(g_gx.sm, S().detailHoverHint, kPad + 2.0f, g_detailHintY, g_curW - kPad, g_detailHintY + 20.0f, g_th.text3);
    } else if (g_tab == TAB_BOOST) {
        paint_boost();
    } else if (g_tab == TAB_DLSS) {
        paint_dlss();
    } else {
        // TAB_INFO: language card + troubleshooting card (3 buttons) + about card (with version + build hash)
        const RectF4& Lc = g_langCard;
        fill_rr(Lc, 8, g_th.card);
        stroke_rr(Lc, 8, g_th.stroke);
        text(g_gx.name, S().lblLanguage, Lc.l + 16.0f, Lc.t, g_langR[0].l - 12.0f, Lc.b, g_th.text);
        const wchar_t* const lnames[LANG_COUNT] = {S().langAuto, L"English", L"한국어"};
        for (int i = 0; i < LANG_COUNT; ++i) {
            const RectF4& R = g_langR[i];
            const bool sel = g_langMode == i, hot = hit_is(H_LANG * 100 + i);
            const bool first = i == 0, last = i == LANG_COUNT - 1;
            const RectF4 bx = {R.l + (first ? 0.f : 1.f), R.t, R.r - (last ? 0.f : 1.f), R.b};
            fill_rr(bx, 5, sel ? (hot ? g_th.accentHover : g_th.accent) : (hot ? g_th.cardHover : g_th.tabBg));
            if (!sel) stroke_rr(bx, 5, g_th.stroke);
            if (g_focus == H_LANG * 100 + i) focus_ring(bx, 5);
            text(g_gx.btn, lnames[i], bx.l, bx.t, bx.r, bx.b, sel ? g_th.onAccent : g_th.text);
        }

        // troubleshooting card
        const RectF4& A = g_actionCard;
        fill_rr(A, 8, g_th.card);
        stroke_rr(A, 8, g_th.stroke);
        text(g_gx.name, S().troubleTitle, A.l + 16.0f, A.t + 14.0f, A.r - 16.0f, A.t + 36.0f, g_th.text);
        text(g_gx.body, S().troubleDesc, A.l + 16.0f, A.t + 38.0f, A.r - 16.0f, A.t + 58.0f, g_th.text2);
        const int ab[3] = {B_LOG, B_COPY, B_RESET};
        const bool armed = g_resetArmUntil != 0;
        const wchar_t* const at[3] = {
            S().btnOpenLogs,
            S().btnCopyDiag,
            armed ? S().btnResetConfirm : S().btnResetDefaults,
        };
        for (int i = 0; i < 3; ++i) {
            const RectF4& B = g_btnR[ab[i]];
            const int id = H_BTN * 100 + ab[i];
            const bool hot = hit_is(id);
            const bool warnBtn = armed && ab[i] == B_RESET;
            fill_rr(B, 6, warnBtn ? D2D1::ColorF(g_th.bad.r, g_th.bad.g, g_th.bad.b, hot ? 0.30f : 0.20f) : (hot ? g_th.cardHover : g_th.tabBg));
            stroke_rr(B, 6, warnBtn ? g_th.bad : g_th.stroke);
            if (g_focus == id) focus_ring(B, 6);
            text(g_gx.btn, at[i], B.l, B.t, B.r, B.b, warnBtn ? g_th.bad : g_th.text);
        }

        // about card: version + source hash + non-affiliation notice + trademark / copyright + GitHub button
        const RectF4& Ab = g_aboutCard;
        fill_rr(Ab, 8, g_th.card);
        stroke_rr(Ab, 8, g_th.stroke);
        const RectF4& W = g_btnR[B_WEB];
        text(g_gx.name, S().aboutTitle, Ab.l + 16.0f, Ab.t + 12.0f, W.l - 12.0f, Ab.t + 36.0f, g_th.text);
        {
            const int id = H_BTN * 100 + B_WEB;
            fill_rr(W, 6, hit_is(id) ? g_th.cardHover : g_th.tabBg);
            stroke_rr(W, 6, g_th.stroke);
            if (g_focus == id) focus_ring(W, 6);
            text(g_gx.btn, S().btnGitHub, W.l, W.t, W.r, W.b, g_th.text);
        }
        wchar_t v0[48];
#ifdef VERIFY_EQUIVALENCE
        _snwprintf_s(v0, _countof(v0), _TRUNCATE, S().verVerifyFmt, SWIFTCAST_VERSION);
#else
        _snwprintf_s(v0, _countof(v0), _TRUNCATE, L"%hs", SWIFTCAST_VERSION);
#endif
        const float lblW = text_w(g_gx.body, S().lblVersion);
        text(g_gx.body, S().lblVersion, Ab.l + 16.0f, Ab.t + 40.0f, Ab.l + 16.0f + lblW + 8.0f, Ab.t + 60.0f, g_th.text3);
        text(g_gx.body, v0, Ab.l + 16.0f + lblW + 14.0f, Ab.t + 40.0f, Ab.r - 16.0f, Ab.t + 60.0f, g_th.text);

        text(g_gx.body, S().aboutDisclaimer, Ab.l + 16.0f, Ab.t + 66.0f, Ab.r - 16.0f, Ab.t + 84.0f, g_th.text2);
        text(g_gx.sm, S().aboutTrademark, Ab.l + 16.0f, Ab.t + 88.0f, Ab.r - 16.0f, Ab.t + 104.0f, g_th.text3);
        text(g_gx.sm, S().aboutCopyright, Ab.l + 16.0f, Ab.t + 105.0f, Ab.r - 16.0f, Ab.t + 121.0f, g_th.text3);

        text(g_gx.sm, S().infoTrayHint,
             kPad + 2.0f, g_aboutCard.b + 10.0f, g_curW - kPad, g_aboutCard.b + 28.0f, g_th.text3);
    }

    // footer (auto-save status message only; Esc and title bar X close the window)
    if (g_msg[0]) text(g_gx.body, g_msg, kPad, g_curH - 34.0f, g_curW - kPad, g_curH - 12.0f, g_th.text2);

    // floating tooltip popover drawn last so it overlays tiles cleanly
    const int tipTile = active_tooltip_tile();
    if (tipTile >= 0) paint_tooltip(tipTile);

    const HRESULT hr = rt->EndDraw();
    if (SUCCEEDED(hr)) { BitBlt(dstDC, 0, 0, cw, ch, g_gx.memDC, 0, 0, SRCCOPY); g_paints.fetch_add(1); }
    else {
        if (hr == (HRESULT)D2DERR_RECREATE_TARGET) { gfx_target_free(); if (g_win) InvalidateRect(g_win, nullptr, FALSE); }
        g_paintErrors.fetch_add(1);
    }
}

static bool render_toast_dib(const wchar_t* title, const wchar_t* body, ToastTone tn, UINT dpi,
                             HDC* outDC, HBITMAP* outDib, HGDIOBJ* outOld, void** outBits, int* outW, int* outH)
{
    if (!title || !body || !outDC || !outDib || !outOld || !outBits || !outW || !outH) return false;
    theme_load();
    if (!gfx_init() || !gfx_toast_target()) return false;
    if (dpi < 96) dpi = 96;

    const float padOut = 8.0f, padX = 14.0f, padY = 11.0f;
    const float titleW = text_w(g_gx.tileName, title);
    const float bodyLineW = text_w(g_gx.body, body);
    float cardW = (titleW + 14.0f > bodyLineW ? titleW + 14.0f : bodyLineW) + padX * 2.0f + 6.0f;
    if (cardW < 260.0f) cardW = 260.0f;
    if (cardW > 368.0f) cardW = 368.0f;
    const float innerW = cardW - padX * 2.0f - 4.0f;
    const float bodyH = text_wrap_h(g_gx.bodyWrap, body, innerW);
    const float cardH = padY + 18.0f + 4.0f + bodyH + padY;
    const float totW = cardW + padOut * 2.0f, totH = cardH + padOut * 2.0f;

    const float k = (float)dpi / 96.0f;
    const int pxW = (int)(totW * k + 0.5f), pxH = (int)(totH * k + 0.5f);
    if (pxW <= 0 || pxH <= 0) return false;

    HDC sdc = GetDC(nullptr);
    HDC mdc = sdc ? CreateCompatibleDC(sdc) : nullptr;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = pxW; bi.bmiHeader.biHeight = -pxH;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = mdc ? CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (sdc) ReleaseDC(nullptr, sdc);
    if (!mdc || !dib || !bits) {
        if (dib) DeleteObject(dib);
        if (mdc) DeleteDC(mdc);
        return false;
    }
    ZeroMemory(bits, (size_t)pxW * (size_t)pxH * 4);
    HGDIOBJ old = SelectObject(mdc, dib);

    RECT sub = {0, 0, pxW, pxH};
    if (FAILED(g_gx.toastRt->BindDC(mdc, &sub))) {
        SelectObject(mdc, old); DeleteObject(dib); DeleteDC(mdc);
        return false;
    }
    g_gx.toastRt->SetDpi((float)dpi, (float)dpi);
    ID2D1DCRenderTarget* rt = g_gx.toastRt;
    ID2D1SolidColorBrush* br = g_gx.toastBr;

    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    const D2D1_COLOR_F ac = (tn == TOAST_ON) ? g_th.ok
                          : (tn == TOAST_OFF) ? g_th.text3
                          : (tn == TOAST_WARN) ? g_th.warn
                          : g_th.accent;
    const RectF4 C = {padOut, padOut, padOut + cardW, padOut + cardH};
    auto rr = [](const RectF4& r, float rad) {
        return D2D1::RoundedRect(D2D1::RectF(r.l, r.t, r.r, r.b), rad, rad);
    };

    br->SetColor(D2D1::ColorF(0, 0, 0, 0.28f));
    rt->FillRoundedRectangle(rr({C.l - 2.0f, C.t + 2.0f, C.r + 2.0f, C.b + 5.0f}, 10.0f), br);
    br->SetColor(D2D1::ColorF(0, 0, 0, 0.18f));
    rt->FillRoundedRectangle(rr({C.l - 1.0f, C.t + 1.0f, C.r + 1.0f, C.b + 2.5f}, 9.0f), br);

    br->SetColor(D2D1::ColorF(g_th.bg.r, g_th.bg.g, g_th.bg.b, 0.96f));
    rt->FillRoundedRectangle(rr(C, 8.0f), br);
    br->SetColor(D2D1::ColorF(0.32f, 0.32f, 0.32f, 0.95f));
    rt->DrawRoundedRectangle(rr({C.l + 0.5f, C.t + 0.5f, C.r - 0.5f, C.b - 0.5f}, 8.0f), br, 1.0f);

    // left accent bar
    br->SetColor(ac);
    rt->FillRoundedRectangle(rr({C.l + 1.5f, C.t + 7.0f, C.l + 4.5f, C.b - 7.0f}, 1.5f), br);

    // status dot + title
    const float tx = C.l + padX + 2.0f;
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + 3.5f, C.t + padY + 9.0f), 3.5f, 3.5f), br);
    br->SetColor(g_th.text);
    rt->DrawText(title, (UINT32)wcslen(title), g_gx.tileName,
                 D2D1::RectF(tx + 12.0f, C.t + padY, C.r - padX, C.t + padY + 18.0f), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);

    // wrapped body text
    br->SetColor(rgb(0xD4D4D4));
    rt->DrawText(body, (UINT32)wcslen(body), g_gx.bodyWrap,
                 D2D1::RectF(tx, C.t + padY + 22.0f, C.r - padX, C.b - padY + 2.0f), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);

    const HRESULT hr = rt->EndDraw();
    if (FAILED(hr)) {
        if (hr == (HRESULT)D2DERR_RECREATE_TARGET) { rel(g_gx.toastBr); rel(g_gx.toastRt); }
        SelectObject(mdc, old); DeleteObject(dib); DeleteDC(mdc);
        return false;
    }

    *outDC = mdc; *outDib = dib; *outOld = old; *outBits = bits; *outW = pxW; *outH = pxH;
    return true;
}

} // namespace ui
