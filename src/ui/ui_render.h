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
    HDC memDC;
    HBITMAP dib;
    HGDIOBJ oldBm;
    int bw, bh;
    IDWriteTextFormat *title, *h2, *name, *tileName, *body, *sm, *btn;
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
static IDWriteTextFormat* fmt(const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, bool trim)
{
    IDWriteTextFormat* f = nullptr;
    if (FAILED(g_gx.dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"ko-kr", &f)) || !f) return nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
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
    g_gx.sm       = fmt(ui, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, true);
    g_gx.btn      = fmt(ui, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    if (g_gx.btn) g_gx.btn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    const bool ok = g_gx.title && g_gx.h2 && g_gx.name && g_gx.tileName && g_gx.body && g_gx.sm && g_gx.btn;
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
static void gfx_target_free() { gfx_buf_free(); rel(g_gx.br); rel(g_gx.rt); }
static void gfx_free()
{
    gfx_target_free();
    rel(g_gx.title); rel(g_gx.h2); rel(g_gx.name); rel(g_gx.tileName); rel(g_gx.body); rel(g_gx.sm); rel(g_gx.btn); rel(g_gx.ellipsis);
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
    if (f && s && SUCCEEDED(g_gx.dw->CreateTextLayout(s, (UINT32)wcslen(s), f, 4096, 64, &lay)) && lay) {
        DWRITE_TEXT_METRICS m; if (SUCCEEDED(lay->GetMetrics(&m))) w = m.widthIncludingTrailingWhitespace;
        lay->Release();
    }
    return w;
}
static D2D1_COLOR_F tone(Tone t) { return t == T_OK ? g_th.ok : t == T_WARN ? g_th.warn : t == T_BAD ? g_th.bad : g_th.text3; }
static float pill(float x, float y, const wchar_t* s, const D2D1_COLOR_F& c, IDWriteTextFormat* f, bool right, float h = 24.0f)
{
    const float padX = h <= 20.0f ? 8.0f : 10.0f;
    const float w = text_w(f, s) + padX * 2.0f;
    if (right) x -= w;
    fill_rr({x, y, x + w, y + h}, h / 2, D2D1::ColorF(c.r, c.g, c.b, 0.16f));
    text(f, s, x + padX, y, x + w - padX + 4.0f, y + h, c);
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

static void paint_master()
{
    const RectF4& R = g_masterR;
    const MasterState ms = master_state();
    const int id = H_MASTER * 100;
    const bool enabled = ms.enabledCount > 0;
    const bool hot = enabled && hit_is(id);
    fill_rr(R, 8, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
    stroke_rr(R, 8, g_th.stroke);
    if (g_focus == id) focus_ring(R, 8);
    const float lx = R.l + 16.0f, rx = R.r - 16.0f;
    const float tw = 40.0f, th = 20.0f;
    toggle(rx - tw, R.t + 16.0f, tw, th, enabled ? g_masterKnob : 0.0f, enabled);
    wchar_t pbuf[48] = {};
    D2D1_COLOR_F pcol = g_th.text2;
    if (ms.bad > 0) { swprintf_s(pbuf, S().masterPillAttentionFmt, ms.bad); pcol = g_th.bad; }
    else if (ms.warn > 0) { swprintf_s(pbuf, S().masterPillMismatchFmt, ms.warn); pcol = g_th.warn; }
    else if (ms.pending > 0) { wcscpy_s(pbuf, S().masterPillRestart); pcol = g_th.accent; }
    else if (ms.instOn > 0 && ms.instOn < ms.instTotal) {
        swprintf_s(pbuf, S().masterPillPartialFmt, ms.instOn, ms.instTotal);
        pcol = g_th.text2;
    }
    float titleRight = rx - tw - 12.0f;
    if (*pbuf) {
        const float pw = pill(rx - tw - 10.0f, R.t + 15.0f, pbuf, pcol, g_gx.sm, true, 22.0f);
        titleRight -= pw + 8.0f;
    }
    text(g_gx.name, S().masterTitle, lx, R.t + 14.0f, titleRight, R.t + 38.0f, enabled ? g_th.text : g_th.text3);
    text(g_gx.body, S().masterDesc,
         lx, R.t + 44.0f, rx, R.t + 68.0f, g_th.text2);
}

static void paint_tile(int f)
{
    const RectF4& R = g_tileR[f];
    const TileState st = tile_state(f);
    const int id = H_TILE * 100 + f;
    const bool hot = st.enabled && hit_is(id);
    fill_rr(R, 6, hot ? (g_press == id ? g_th.card : g_th.cardHover) : g_th.card);
    stroke_rr(R, 6, g_th.stroke);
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
    else if (*st.tag) { badge = S().badgeRestart; bcol = g_th.accent; }
    else if (!g_feat[f].installed) { badge = S().badgeDisabled; bcol = g_th.text3; }
    float nameRight = rx - tw - 10.0f;
    if (badge) {
        const float pw = pill(rx - tw - 8.0f, R.t + (R.b - R.t - 20.0f) * 0.5f, badge, bcol, g_gx.sm, true, 20.0f);
        nameRight -= pw + 6.0f;
    }
    text(g_gx.tileName, feat_text(f).name, lx, R.t, nameRight, R.b, st.enabled ? g_th.text : g_th.text3);
}

static void paint(HWND h, HDC dstDC)
{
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
    swprintf_s(b, L"v%hs (verify)", SWIFTCAST_VERSION);
#else
    swprintf_s(b, L"v%hs", SWIFTCAST_VERSION);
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
        text(g_gx.btn, lo > 0 ? S().btnTurnAllOff : S().btnTurnAllOn,
             A.l, A.t, A.r, A.b, lt > 0 ? g_th.text : g_th.text3);
        pillRight = A.l - 10.0f;
    }
    if (bad) { swprintf_s(b, S().pillAttentionFmt, bad); pill(pillRight, 22.0f, b, g_th.bad, g_gx.h2, true, 24.0f); }
    else if (skipped) { swprintf_s(b, S().pillMismatchFmt, skipped); pill(pillRight, 22.0f, b, g_th.warn, g_gx.h2, true, 24.0f); }
    else if (on > 0) { swprintf_s(b, S().pillActiveFmt, on, inst); pill(pillRight, 22.0f, b, g_th.ok, g_gx.h2, true, 24.0f); }
    else { pill(pillRight, 22.0f, S().pillAllOff, g_th.text3, g_gx.h2, true, 24.0f); }

    // tab bar
    fill_rr(g_tabBar, 8, g_th.tabBg);
    stroke_rr(g_tabBar, 8, g_th.stroke);
    const wchar_t* const kTabName[TAB_COUNT] = {
        S().tabGeneral,
        S().tabDetails,
        S().tabInfo,
    };
    const float uPad = g_curW > 600.0f ? 44.0f : 32.0f;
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

    // tab content
    if (g_tab == TAB_BASIC) {
        paint_master();

        const RectF4& D = g_dxCard;
        fill_rr(D, 8, g_th.card);
        stroke_rr(D, 8, g_th.stroke);
        const float lx = D.l + 16.0f;
        const wchar_t* latTitle = S().latTitle;
        text(g_gx.name, latTitle, lx, D.t + 14.0f, lx + 110.0f, D.t + 38.0f, g_th.text);
        Tone tn; dxgi_status(b, ARRAYSIZE(b), &tn);
        const float px = lx + text_w(g_gx.name, latTitle) + 8.0f;
        pill(px, D.t + 15.0f, b, tone(tn), g_gx.sm, false, 22.0f);
        const bool latPending = g_wantLat != g_cfg.maxLatency;   // spelled out once, in the accent hint line below

        for (int k = 0; k < g_segN; ++k) {
            const RectF4& S_ = g_segR[k];
            const int val = k < 4 ? kSegVal[k] : g_wantLat;
            const bool sel = g_wantLat == val, hot = hit_is(H_SEG * 100 + k);
            wchar_t sl[16]; if (val == 0) wcscpy_s(sl, S().latDefault); else swprintf_s(sl, L"%d", val);
            const bool first = k == 0, last = k == g_segN - 1;
            const RectF4 bx = {S_.l + (first ? 0.f : 1.f), S_.t, S_.r - (last ? 0.f : 1.f), S_.b};
            fill_rr(bx, 5, sel ? (hot ? g_th.accentHover : g_th.accent) : (hot ? g_th.cardHover : g_th.tabBg));
            if (!sel) stroke_rr(bx, 5, g_th.stroke);
            if (g_focus == H_SEG * 100 + k) focus_ring(bx, 5);
            text(g_gx.btn, sl, bx.l, bx.t, bx.r, bx.b, sel ? g_th.onAccent : g_th.text);
        }
        text(g_gx.body, S().latDesc,
             lx, D.t + 46.0f, D.r - 16.0f, D.t + 66.0f, g_th.text2);
        text(g_gx.sm,
             latPending ? S().latHintPending : S().latHintRec,
             lx, D.t + 68.0f, D.r - 16.0f, D.b - 8.0f, latPending ? g_th.accent : g_th.text3);
    } else if (g_tab == TAB_DETAIL) {
        // group headers (kFeat[].uiCol): name left, "n/m on" right, over each column
        for (int c = 0; c < 2; ++c) {
            if (!g_colCount[c]) continue;
            const RectF4& T0 = g_tileR[g_colFeat[c][0]];
            int con = 0;
            for (int r = 0; r < g_colCount[c]; ++r) {
                const int f = g_colFeat[c][r];
                con += g_feat[f].installed && g_feat[f].on.load();
            }
            wchar_t cnt[32]; swprintf_s(cnt, S().grpCountFmt, con, g_colCount[c]);
            const float cy0 = kDetailTop - 26.0f, cy1 = kDetailTop - 4.0f;
            const float cntW = text_w(g_gx.sm, cnt);
            text(g_gx.h2, c == 0 ? S().grpRender : S().grpAnim, T0.l + 4.0f, cy0, T0.r - cntW - 16.0f, cy1, g_th.text2);
            text(g_gx.sm, cnt, T0.r - 4.0f - cntW, cy0, T0.r, cy1, g_th.text3);
        }
        for (int c = 0; c < 2; ++c)
            for (int row = 0; row < g_colCount[c]; ++row) paint_tile(g_colFeat[c][row]);

        // 2-line description area: line 1 = name + state, line 2 = description
        const float hy = kDetailTop + g_detailRows * 36.0f + 4.0f;
        int active = -1;
        if (g_hot >= H_TILE * 100 && g_hot < H_TILE * 100 + F_COUNT) active = g_hot - H_TILE * 100;
        else if (g_focus >= H_TILE * 100 && g_focus < H_TILE * 100 + F_COUNT) active = g_focus - H_TILE * 100;
        if (active >= 0) {
            const TileState st = tile_state(active);
            const FeatText& ft = feat_text(active);
            const float nameW = text_w(g_gx.tileName, ft.name);
            text(g_gx.tileName, ft.name, kPad + 2.0f, hy, g_curW - kPad, hy + 20.0f, g_th.text);
            const wchar_t* stateTxt = *st.tag ? st.tag : st.label;
            const D2D1_COLOR_F scol = st.tone == T_BAD ? g_th.bad : st.tone == T_WARN ? g_th.warn : *st.tag ? g_th.accent
                                    : st.tone == T_OK ? g_th.ok : g_th.text3;
            text(g_gx.body, stateTxt, kPad + 2.0f + nameW + 10.0f, hy, g_curW - kPad, hy + 20.0f, scol);
            text(g_gx.body, ft.desc, kPad + 2.0f, hy + 21.0f, g_curW - kPad, hy + 41.0f, g_th.text2);
        } else {
            text(g_gx.body, S().detailHoverHint, kPad + 2.0f, hy, g_curW - kPad, hy + 20.0f, g_th.text3);
        }
    } else {
        // TAB_INFO: 3-row status card + language card + troubleshooting card (3 buttons)
        const RectF4& I = g_infoCard;
        fill_rr(I, 8, g_th.card);
        stroke_rr(I, 8, g_th.stroke);
        const float lx = I.l + 16.0f, vx = I.l + 132.0f, rx = I.r - 16.0f;
        text(g_gx.name, S().statusTitle, lx, I.t + 12.0f, rx, I.t + 34.0f, g_th.text);

        wchar_t v0[48], v1[96], v2[96], v3[64];
#ifdef VERIFY_EQUIVALENCE
        swprintf_s(v0, S().verVerifyFmt, SWIFTCAST_VERSION);
#else
        swprintf_s(v0, L"%hs", SWIFTCAST_VERSION);
#endif
        swprintf_s(v1, L"%s  (%hs)", v0, SOURCE_HASH);
        if (bad && skipped) swprintf_s(v2, S().optAttMisFmt, on, inst, bad, skipped);
        else if (bad) swprintf_s(v2, S().optAttFmt, on, inst, bad);
        else if (skipped) swprintf_s(v2, S().optMisFmt, on, inst, skipped);
        else swprintf_s(v2, S().optActiveFmt, on, inst);
        Tone dtn; dxgi_status(v3, ARRAYSIZE(v3), &dtn);

        const wchar_t* const labels[3] = {
            S().lblVersion,
            S().lblOptimization,
            S().lblLatency,
        };
        const wchar_t* const vals[3] = {v1, v2, v3};
        const D2D1_COLOR_F vcols[3] = {
            g_th.text,
            bad ? g_th.bad : (skipped ? g_th.warn : (on > 0 ? g_th.ok : g_th.text2)),
            dtn == T_OK ? g_th.ok : g_th.text2,
        };
        for (int i = 0; i < 3; ++i) {
            const float y = I.t + 40.0f + i * 26.0f;
            text(g_gx.body, labels[i], lx, y, vx - 8.0f, y + 24.0f, g_th.text3);
            text(g_gx.body, vals[i], vx, y, rx, y + 24.0f, vcols[i]);
        }

        // language card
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
        text(g_gx.name, S().troubleTitle, A.l + 16.0f, A.t + 10.0f, A.r - 16.0f, A.t + 32.0f, g_th.text);
        text(g_gx.body, S().troubleDesc,
             A.l + 16.0f, A.t + 31.0f, A.r - 16.0f, A.t + 50.0f, g_th.text2);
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

        // about card: non-affiliation notice + trademark / copyright lines + GitHub button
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
        text(g_gx.body, S().aboutDisclaimer, Ab.l + 16.0f, Ab.t + 42.0f, Ab.r - 16.0f, Ab.t + 60.0f, g_th.text2);
        text(g_gx.sm, S().aboutTrademark, Ab.l + 16.0f, Ab.t + 62.0f, Ab.r - 16.0f, Ab.t + 78.0f, g_th.text3);
        text(g_gx.sm, S().aboutCopyright, Ab.l + 16.0f, Ab.t + 79.0f, Ab.r - 16.0f, Ab.t + 95.0f, g_th.text3);

        text(g_gx.sm, S().infoTrayHint,
             kPad + 2.0f, g_aboutCard.b + 6.0f, g_curW - kPad, g_aboutCard.b + 24.0f, g_th.text3);
    }

    // footer (auto-save status left, Close button right)
    if (g_msg[0]) text(g_gx.body, g_msg, kPad, g_btnR[B_CLOSE].t, g_btnR[B_CLOSE].l - 12.0f, g_btnR[B_CLOSE].b, g_th.text2);
    {
        const RectF4& B = g_btnR[B_CLOSE];
        const int id = H_BTN * 100 + B_CLOSE;
        const bool hot = hit_is(id);
        fill_rr(B, 6, hot ? g_th.cardHover : g_th.card);
        stroke_rr(B, 6, g_th.stroke);
        if (g_focus == id) focus_ring(B, 6);
        text(g_gx.btn, S().btnClose, B.l, B.t, B.r, B.b, g_th.text);
    }

    const HRESULT hr = rt->EndDraw();
    if (SUCCEEDED(hr)) { BitBlt(dstDC, 0, 0, cw, ch, g_gx.memDC, 0, 0, SRCCOPY); g_paints.fetch_add(1); }
    else {
        if (hr == (HRESULT)D2DERR_RECREATE_TARGET) { gfx_target_free(); if (g_win) InvalidateRect(g_win, nullptr, FALSE); }
        g_paintErrors.fetch_add(1);
    }
}

} // namespace ui
