/* Minimalist Modern Professional Dashboard UI (Light / Dark / System Theme).
 * Clean flat surfaces, restrained 1px hairline borders, crisp Segoe UI Variable typography,
 * left navigation rail (Home, Devices, Studio, Recording, Streaming, Audio, Privacy, Settings),
 * real-time Audio Mixer meters, measured telemetry, and zero decorative clutter. */

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include "ui.h"
#include "app/resource.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shlwapi.lib")

#define AIRSCREEN_WIDEN2(s) L##s
#define AIRSCREEN_WIDEN(s) AIRSCREEN_WIDEN2(s)
#define AIRSCREEN_VERSION_W AIRSCREEN_WIDEN(AIRSCREEN_VERSION)

using Gdiplus::Bitmap;
using Gdiplus::Color;
using Gdiplus::Font;
using Gdiplus::FontFamily;
using Gdiplus::FontStyleRegular;
using Gdiplus::Graphics;
using Gdiplus::GraphicsPath;
using Gdiplus::LineCapRound;
using Gdiplus::LineJoinRound;
using Gdiplus::Pen;
using Gdiplus::PointF;
using Gdiplus::RectF;
using Gdiplus::SmoothingModeAntiAlias;
using Gdiplus::SolidBrush;
using Gdiplus::StringFormat;
using Gdiplus::TextRenderingHintClearTypeGridFit;
using Gdiplus::UnitPixel;

namespace airscreen {
namespace {

struct Palette {
    Color bg;          // main canvas
    Color sidebar;     // left nav rail
    Color card;        // elevated panel
    Color card_hover;  // interactive tile hover
    Color border;      // 1px subtle border
    Color text;        // primary ink
    Color subtext;     // secondary ink
    Color muted;       // labels / hints
    Color accent;      // primary brand cobalt
    Color accent_soft; // subtle active pill fill
    Color accent_text; // text on accent
    Color ok;          // connected / live emerald
    Color warn;        // amber warning
    Color danger;      // recording / clipping / error crimson
};

Palette palette_for(bool dark) {
    if (dark) {
        return {
            Color(255, 14, 17, 23),    // bg #0E1117
            Color(255, 19, 23, 31),    // sidebar #13171F
            Color(255, 22, 27, 34),    // card #161B22
            Color(255, 30, 36, 46),    // card_hover
            Color(255, 38, 45, 56),    // border #262D38
            Color(255, 241, 245, 249), // text #F1F5F9
            Color(255, 148, 163, 184), // subtext #94A3B8
            Color(255, 100, 116, 139), // muted #64748B
            Color(255, 59, 130, 246),  // accent #3B82F6
            Color(38, 59, 130, 246),   // accent_soft
            Color(255, 255, 255, 255), // accent_text
            Color(255, 34, 197, 94),   // ok #22C55E
            Color(255, 245, 158, 11),  // warn #F59E0B
            Color(255, 239, 68, 68),   // danger #EF4444
        };
    }
    return {
        Color(255, 248, 249, 251), // bg #F8F9FB
        Color(255, 255, 255, 255), // sidebar #FFFFFF
        Color(255, 255, 255, 255), // card #FFFFFF
        Color(255, 241, 245, 249), // card_hover #F1F5F9
        Color(255, 226, 232, 240), // border #E2E8F0
        Color(255, 15, 23, 42),    // text #0F172A
        Color(255, 71, 85, 105),   // subtext #475569
        Color(255, 148, 163, 184), // muted #94A3B8
        Color(255, 37, 99, 235),   // accent #2563EB
        Color(24, 37, 99, 235),    // accent_soft
        Color(255, 255, 255, 255), // accent_text
        Color(255, 22, 163, 74),   // ok #16A34A
        Color(255, 217, 119, 6),   // warn #D97706
        Color(255, 220, 38, 38),   // danger #DC2626
    };
}

const wchar_t *pick_face(std::initializer_list<const wchar_t *> faces) {
    for (auto *name : faces) {
        FontFamily fam(name);
        if (fam.GetLastStatus() == Gdiplus::Ok) {
            return name;
        }
    }
    return L"Segoe UI";
}

const wchar_t *face_reg() {
    static const wchar_t *f = pick_face({L"Segoe UI Variable Text", L"Segoe UI"});
    return f;
}

const wchar_t *face_semi() {
    static const wchar_t *f = pick_face({L"Segoe UI Variable Text Semibold", L"Segoe UI Semibold", L"Segoe UI"});
    return f;
}

const wchar_t *face_disp() {
    static const wchar_t *f = pick_face({L"Segoe UI Variable Display Semibold", L"Segoe UI Semibold", L"Segoe UI"});
    return f;
}

std::wstring widen_utf8(const std::string &s) {
    if (s.empty()) {
        return {};
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

StringFormat &fmt_single() {
    static StringFormat *f = [] {
        StringFormat *sf = StringFormat::GenericTypographic()->Clone();
        sf->SetFormatFlags((sf->GetFormatFlags() & ~Gdiplus::StringFormatFlagsLineLimit) |
                           Gdiplus::StringFormatFlagsNoWrap);
        sf->SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        return sf;
    }();
    return *f;
}

StringFormat &fmt_wrap() {
    static StringFormat *f = [] {
        StringFormat *sf = StringFormat::GenericTypographic()->Clone();
        sf->SetFormatFlags(sf->GetFormatFlags() & ~Gdiplus::StringFormatFlagsNoWrap);
        sf->SetTrimming(Gdiplus::StringTrimmingEllipsisWord);
        return sf;
    }();
    return *f;
}

StringFormat &fmt_center() {
    static StringFormat *f = [] {
        StringFormat *sf = StringFormat::GenericTypographic()->Clone();
        sf->SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        sf->SetAlignment(Gdiplus::StringAlignmentCenter);
        sf->SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sf->SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        return sf;
    }();
    return *f;
}

void add_rr(GraphicsPath &p, const RectF &r, float rad) {
    float d = (std::min)({rad * 2.0f, r.Width, r.Height});
    if (d < 1.0f) {
        p.AddRectangle(r);
        return;
    }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

void fill_rr(Graphics &g, const RectF &r, float rad, const Color &c) {
    GraphicsPath p;
    add_rr(p, r, rad);
    SolidBrush br(c);
    g.FillPath(&br, &p);
}

void draw_rr(Graphics &g, const RectF &r, float rad, const Color &c, float w = 1.0f) {
    GraphicsPath p;
    add_rr(p, r, rad);
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

void draw_card(Graphics &g, const RectF &r, float rad, const Palette &pal, bool hover = false, bool active = false) {
    fill_rr(g, r, rad, hover ? pal.card_hover : pal.card);
    draw_rr(g, r, rad, active ? pal.accent : pal.border, active ? 1.5f : 1.0f);
}

void draw_text(Graphics &g, const std::wstring &s, const Font &f, const RectF &r, const Color &c, bool wrap = false) {
    if (s.empty() || r.Width <= 1 || r.Height <= 1) {
        return;
    }
    SolidBrush br(c);
    g.DrawString(s.c_str(), (INT) s.size(), &f, r, wrap ? &fmt_wrap() : &fmt_single(), &br);
}

void draw_text_center(Graphics &g, const std::wstring &s, const Font &f, const RectF &r, const Color &c) {
    if (s.empty()) {
        return;
    }
    SolidBrush br(c);
    g.DrawString(s.c_str(), (INT) s.size(), &f, r, &fmt_center(), &br);
}

std::wstring format_clock(double sec) {
    int s = (int) (std::max)(0.0, sec);
    wchar_t b[32];
    swprintf_s(b, L"%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    return b;
}

void draw_nav_icon(Graphics &g, int idx, RectF b, const Color &c, float sw) {
    Pen p(c, sw);
    p.SetStartCap(LineCapRound);
    p.SetEndCap(LineCapRound);
    p.SetLineJoin(LineJoinRound);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    switch (idx) {
    case 0: // Home
        g.DrawLine(&p, P(0.15f, 0.50f), P(0.50f, 0.16f));
        g.DrawLine(&p, P(0.50f, 0.16f), P(0.85f, 0.50f));
        g.DrawRectangle(&p, b.X + b.Width * 0.24f, b.Y + b.Height * 0.48f, b.Width * 0.52f, b.Height * 0.36f);
        break;
    case 1: // Devices
        draw_rr(g, RectF(b.X + b.Width * 0.25f, b.Y + b.Height * 0.12f, b.Width * 0.50f, b.Height * 0.76f),
                b.Width * 0.12f, c, sw);
        g.DrawLine(&p, P(0.43f, 0.76f), P(0.57f, 0.76f));
        break;
    case 2: // Studio (layers)
        g.DrawRectangle(&p, b.X + b.Width * 0.14f, b.Y + b.Height * 0.20f, b.Width * 0.72f, b.Height * 0.52f);
        g.DrawLine(&p, P(0.32f, 0.84f), P(0.68f, 0.84f));
        break;
    case 3: // Recording
        g.DrawEllipse(&p, b.X + b.Width * 0.16f, b.Y + b.Height * 0.16f, b.Width * 0.68f, b.Height * 0.68f);
        {
            SolidBrush br(c);
            g.FillEllipse(&br, b.X + b.Width * 0.36f, b.Y + b.Height * 0.36f, b.Width * 0.28f, b.Height * 0.28f);
        }
        break;
    case 4: // Streaming (waves)
        g.DrawArc(&p, b.X + b.Width * 0.12f, b.Y + b.Height * 0.18f, b.Width * 0.76f, b.Height * 0.76f, 225, 90);
        g.DrawArc(&p, b.X + b.Width * 0.28f, b.Y + b.Height * 0.34f, b.Width * 0.44f, b.Height * 0.44f, 225, 90);
        {
            SolidBrush br(c);
            g.FillEllipse(&br, b.X + b.Width * 0.42f, b.Y + b.Height * 0.62f, b.Width * 0.16f, b.Height * 0.16f);
        }
        break;
    case 5: // Audio (sliders)
        g.DrawLine(&p, P(0.24f, 0.18f), P(0.24f, 0.82f));
        g.DrawLine(&p, P(0.50f, 0.18f), P(0.50f, 0.82f));
        g.DrawLine(&p, P(0.76f, 0.18f), P(0.76f, 0.82f));
        g.DrawLine(&p, P(0.16f, 0.40f), P(0.32f, 0.40f));
        g.DrawLine(&p, P(0.42f, 0.62f), P(0.58f, 0.62f));
        g.DrawLine(&p, P(0.68f, 0.34f), P(0.84f, 0.34f));
        break;
    case 6: // Privacy (shield)
        {
            PointF sh[] = {P(0.50f, 0.12f), P(0.84f, 0.26f), P(0.80f, 0.62f), P(0.50f, 0.88f), P(0.20f, 0.62f),
                           P(0.16f, 0.26f)};
            g.DrawPolygon(&p, sh, 6);
        }
        break;
    case 7: // Settings
        g.DrawEllipse(&p, b.X + b.Width * 0.26f, b.Y + b.Height * 0.26f, b.Width * 0.48f, b.Height * 0.48f);
        g.DrawLine(&p, P(0.50f, 0.12f), P(0.50f, 0.24f));
        g.DrawLine(&p, P(0.50f, 0.76f), P(0.50f, 0.88f));
        g.DrawLine(&p, P(0.12f, 0.50f), P(0.24f, 0.50f));
        g.DrawLine(&p, P(0.76f, 0.50f), P(0.88f, 0.50f));
        break;
    }
}

HICON make_app_icon(int size) {
    Bitmap bmp(size, size, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.Clear(Color(0, 0, 0, 0));
    RectF r(1.0f, 1.0f, (float) size - 2.0f, (float) size - 2.0f);
    fill_rr(g, r, size * 0.24f, Color(255, 20, 33, 61));
    Pen p(Color(255, 255, 255, 255), (std::max)(1.5f, size * 0.08f));
    p.SetStartCap(LineCapRound);
    p.SetEndCap(LineCapRound);
    g.DrawArc(&p, size * 0.22f, size * 0.24f, size * 0.56f, size * 0.56f, 220, 100);
    g.DrawArc(&p, size * 0.34f, size * 0.38f, size * 0.32f, size * 0.32f, 220, 100);
    SolidBrush dot(Color(255, 59, 130, 246));
    float d = size * 0.18f;
    g.FillEllipse(&dot, (size - d) * 0.5f, size * 0.62f, d, d);
    HICON h = nullptr;
    bmp.GetHICON(&h);
    return h;
}

} // namespace

ULONG_PTR gdiplus_startup() {
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&token, &in, nullptr);
    return token;
}

void gdiplus_shutdown(ULONG_PTR token) {
    if (token) {
        Gdiplus::GdiplusShutdown(token);
    }
}

void ShellUi::startup() {
    ensure_icons();
}

void ShellUi::shutdown() {
    drop_cache();
    destroy_icons();
}

void ShellUi::ensure_icons() {
    if (!icon32_) {
        icon32_ = make_app_icon(32);
    }
    if (!icon16_) {
        icon16_ = make_app_icon(16);
    }
}

void ShellUi::destroy_icons() {
    if (icon32_) {
        DestroyIcon(icon32_);
        icon32_ = nullptr;
    }
    if (icon16_) {
        DestroyIcon(icon16_);
        icon16_ = nullptr;
    }
}

void ShellUi::drop_cache() {
    if (cache_dc_) {
        SelectObject(cache_dc_, cache_old_);
        DeleteDC(cache_dc_);
        cache_dc_ = nullptr;
    }
    if (cache_bmp_) {
        DeleteObject(cache_bmp_);
        cache_bmp_ = nullptr;
    }
    cache_bits_ = nullptr;
    cache_w_ = cache_h_ = 0;
}

bool ShellUi::ensure_cache(HDC hdc, int w, int h) {
    if (cache_dc_ && cache_w_ == w && cache_h_ == h) {
        return true;
    }
    drop_cache();
    if (w <= 0 || h <= 0) {
        return false;
    }
    cache_dc_ = CreateCompatibleDC(hdc);
    if (!cache_dc_) {
        return false;
    }
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    cache_bmp_ = CreateDIBSection(cache_dc_, &bi, DIB_RGB_COLORS, &cache_bits_, nullptr, 0);
    if (!cache_bmp_) {
        drop_cache();
        return false;
    }
    cache_old_ = SelectObject(cache_dc_, cache_bmp_);
    cache_w_ = w;
    cache_h_ = h;
    return true;
}

void ShellUi::add_hit(float x, float y, float w, float h, UiHit kind, int param) {
    RECT r = {(LONG) std::floor(x), (LONG) std::floor(y), (LONG) std::ceil(x + w), (LONG) std::ceil(y + h)};
    hits_.push_back({r, kind, param});
}

HitResult ShellUi::hit_test(POINT pt) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (PtInRect(&it->rc, pt)) {
            return {it->kind, it->param};
        }
    }
    return {};
}

void ShellUi::paint(HWND hwnd, HDC hdc, RECT client, const UiView &v, HitResult hover) {
    int w = client.right - client.left;
    int h = client.bottom - client.top;
    if (w <= 0 || h <= 0 || !ensure_cache(hdc, w, h)) {
        return;
    }
    UINT d = GetDpiForWindow(hwnd);
    dpi_ = d ? (int) d : 96;
    const float sc = dpi_ / 96.0f;
    auto S = [&](float dip) { return dip * sc; };

    hits_.clear();
    const Palette pal = palette_for(v.dark);

    Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *) cache_bits_);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.Clear(pal.bg);

    Font f_brand(face_disp(), S(15.5f), FontStyleRegular, UnitPixel);
    Font f_h1(face_disp(), S(20.0f), FontStyleRegular, UnitPixel);
    Font f_h2(face_semi(), S(14.0f), FontStyleRegular, UnitPixel);
    Font f_body(face_reg(), S(12.5f), FontStyleRegular, UnitPixel);
    Font f_semi(face_semi(), S(12.5f), FontStyleRegular, UnitPixel);
    Font f_small(face_reg(), S(11.0f), FontStyleRegular, UnitPixel);
    Font f_mono(L"Consolas", S(12.0f), FontStyleRegular, UnitPixel);
    Font f_pin(face_disp(), S(32.0f), FontStyleRegular, UnitPixel);

    auto button = [&](float bx, float by, float bw, float bh, const std::wstring &label, UiHit kind, int param,
                      bool primary = false, bool active = false, bool danger = false) {
        HitResult hr{kind, param};
        bool hov = (hover == hr);
        RectF r(bx, by, bw, bh);
        Color fill = pal.card;
        Color ink = pal.text;
        Color bdr = pal.border;
        if (danger) {
            fill = pal.danger;
            ink = pal.accent_text;
            bdr = pal.danger;
        } else if (primary || active) {
            fill = pal.accent;
            ink = pal.accent_text;
            bdr = pal.accent;
        } else if (hov) {
            fill = pal.card_hover;
        }
        fill_rr(g, r, S(6), fill);
        draw_rr(g, r, S(6), bdr, 1.0f);
        draw_text_center(g, label, f_semi, r, ink);
        add_hit(bx, by, bw, bh, kind, param);
    };

    auto pill_group = [&](float gx, float gy, float item_w, float item_h,
                          std::initializer_list<const wchar_t *> labels, int selected, UiHit kind) {
        int idx = 0;
        for (const wchar_t *lbl : labels) {
            button(gx + idx * (item_w + S(6)), gy, item_w, item_h, lbl, kind, idx, false, idx == selected);
            ++idx;
        }
    };

    // ---- 1. Left Navigation Rail ----
    const float nav_w = S(204);
    {
        SolidBrush sb(pal.sidebar);
        g.FillRectangle(&sb, 0.0f, 0.0f, nav_w, (float) h);
        Pen div(pal.border, 1.0f);
        g.DrawLine(&div, nav_w, 0.0f, nav_w, (float) h);
    }

    // Brand mark
    {
        RectF badge(S(18), S(18), S(26), S(26));
        fill_rr(g, badge, S(7), pal.accent);
        SolidBrush dot(pal.accent_text);
        g.FillEllipse(&dot, badge.X + S(9), badge.Y + S(9), S(8), S(8));
        draw_text(g, L"AirScreen", f_brand, RectF(S(52), S(18), nav_w - S(62), S(22)), pal.text);
        draw_text(g, L"v" AIRSCREEN_VERSION_W L"  Studio", f_small, RectF(S(52), S(38), nav_w - S(62), S(16)),
                  pal.muted);
    }

    static const wchar_t *kNavLabels[8] = {
        L"Home", L"Devices", L"Studio", L"Recording", L"Streaming", L"Audio", L"Privacy", L"Settings",
    };
    float ny = S(74);
    for (int i = 0; i < (int) NavTab::Count; ++i) {
        RectF nr(S(12), ny, nav_w - S(24), S(34));
        bool sel = ((int) v.tab == i);
        bool hov = (hover == HitResult{UiHit::NavTab, i});
        if (sel) {
            fill_rr(g, nr, S(7), pal.accent_soft);
        } else if (hov) {
            fill_rr(g, nr, S(7), pal.card_hover);
        }
        Color ic = sel ? pal.accent : pal.subtext;
        draw_nav_icon(g, i, RectF(nr.X + S(10), nr.Y + S(9), S(16), S(16)), ic, S(1.4f));
        draw_text(g, kNavLabels[i], sel ? f_semi : f_body,
                  RectF(nr.X + S(34), nr.Y + S(8), nr.Width - S(42), S(18)), sel ? pal.text : pal.subtext);
        // Live status dot on Recording / Streaming / Devices nav items
        if ((i == 1 && v.connected) || (i == 3 && v.recording) || (i == 4 && v.streaming)) {
            SolidBrush db((i == 3 || i == 4) ? pal.danger : pal.ok);
            g.FillEllipse(&db, nr.X + nr.Width - S(16), nr.Y + S(13), S(7), S(7));
        }
        add_hit(nr.X, nr.Y, nr.Width, nr.Height, UiHit::NavTab, i);
        ny += S(38);
    }

    // Bottom sidebar receiver pill + quick window controls
    {
        float by = (float) h - S(72);
        RectF box(S(12), by, nav_w - S(24), S(58));
        draw_card(g, box, S(8), pal);
        Color st_col = v.failed ? pal.danger : (v.connected ? pal.ok : pal.muted);
        SolidBrush sb(st_col);
        g.FillEllipse(&sb, box.X + S(12), box.Y + S(14), S(8), S(8));
        draw_text(g, v.name, f_semi, RectF(box.X + S(26), box.Y + S(9), box.Width - S(36), S(18)), pal.text);
        draw_text(g, v.status, f_small, RectF(box.X + S(12), box.Y + S(32), box.Width - S(24), S(16)), pal.subtext);
    }

    // ---- 2. Main Content Canvas ----
    const float cx = nav_w + S(28);
    const float cw = (std::max)(S(320), (float) w - nav_w - S(56));
    float cy = S(22);

    // Top bar: page title + subtle window utility controls (Update / Minimize / Close)
    draw_text(g, kNavLabels[(int) v.tab], f_h1, RectF(cx, cy, cw - S(180), S(28)), pal.text);
    if (!v.update.empty()) {
        button(cx + cw - S(210), cy, S(132), S(26), L"Update v" + v.update, UiHit::InstallUpdate, 0, true);
    }
    button(cx + cw - S(68), cy, S(30), S(26), L"—", UiHit::Minimize, 0);
    button(cx + cw - S(32), cy, S(30), S(26), L"×", UiHit::CloseApp, 0);
    cy += S(40);

    // Optional Pairing PIN Banner (visible on any tab when iOS requests a PIN)
    if (!v.pin.empty()) {
        RectF pr(cx, cy, cw, S(78));
        draw_card(g, pr, S(10), pal, false, true);
        draw_text(g, L"PAIRING PIN REQUIRED — ENTER ON YOUR IPHONE OR IPAD", f_small,
                  RectF(pr.X + S(18), pr.Y + S(12), pr.Width - S(36), S(16)), pal.accent);
        draw_text(g, v.pin, f_pin, RectF(pr.X + S(18), pr.Y + S(30), pr.Width - S(36), S(42)), pal.text);
        cy += S(92);
    }

    // ---- Tab Pages ----
    switch (v.tab) {
    case NavTab::Home: {
        // Hero Connection Status Card
        RectF hero(cx, cy, cw, S(112));
        draw_card(g, hero, S(10), pal);
        Color dot_c = v.failed ? pal.danger : (v.connected || v.computer_live ? pal.ok : pal.accent);
        SolidBrush db(dot_c);
        g.FillEllipse(&db, hero.X + S(20), hero.Y + S(23), S(10), S(10));
        std::wstring headline = v.connected ? (L"Connected — " + v.status)
                                            : (L"Ready for AirPlay on \"" + v.name + L"\"");
        draw_text(g, headline, f_h2, RectF(hero.X + S(38), hero.Y + S(18), hero.Width - S(230), S(22)), pal.text);
        std::wstring sub =
            v.connected
                ? L"Open Control Center on iPhone/iPad or switch scenes in Studio below."
                : L"On your iPhone or iPad, open Control Center → Screen Mirroring → " + v.name + L".";
        draw_text(g, sub, f_body, RectF(hero.X + S(20), hero.Y + S(46), hero.Width - S(40), S(22)), pal.subtext);
        draw_text(g, v.network_hint.empty() ? L"Local network active" : v.network_hint, f_small,
                  RectF(hero.X + S(20), hero.Y + S(78), hero.Width - S(200), S(18)), pal.muted);
        button(hero.X + hero.Width - S(108), hero.Y + S(16), S(90), S(28), L"Rename", UiHit::Rename, 0);
        cy += S(128);

        // 4 Primary Action Cards
        const float gap = S(12);
        const float aw = (cw - gap * 3) / 4.0f;
        const float ah = S(78);
        struct Act {
            const wchar_t *title;
            const wchar_t *sub;
            UiHit hit;
            bool primary;
            bool active;
            bool danger;
        };
        Act acts[4] = {
            {L"Open Studio", L"Scenes & canvas", UiHit::OpenStudio, true, false, false},
            {v.computer_live ? L"Stop PC Share" : L"Share PC Screen",
             v.computer_live ? L"Capturing active" : L"Display or window",
             v.computer_live ? UiHit::StopComputer : UiHit::ShareComputer, false, v.computer_live, false},
            {v.recording ? L"Stop Recording" : L"Start Recording",
             v.recording ? L"Saving clip now" : L"MP4 / MKV capture", UiHit::ToggleRecord, false, false, v.recording},
            {v.laser ? L"Laser On" : L"Laser Pointer", L"Present & point", UiHit::ToggleLaser, false, v.laser, false},
        };
        for (int i = 0; i < 4; ++i) {
            RectF ar(cx + i * (aw + gap), cy, aw, ah);
            HitResult hr{acts[i].hit, 0};
            bool hov = (hover == hr);
            Color fill = acts[i].danger ? pal.danger : (acts[i].primary ? pal.accent : (hov ? pal.card_hover : pal.card));
            Color ink = (acts[i].primary || acts[i].danger) ? pal.accent_text : pal.text;
            Color sink = (acts[i].primary || acts[i].danger) ? Color(210, 255, 255, 255) : pal.subtext;
            fill_rr(g, ar, S(8), fill);
            draw_rr(g, ar, S(8), acts[i].active ? pal.accent : (acts[i].danger ? pal.danger : pal.border),
                    acts[i].active ? 1.5f : 1.0f);
            draw_text(g, acts[i].title, f_semi, RectF(ar.X + S(14), ar.Y + S(16), ar.Width - S(28), S(20)), ink);
            draw_text(g, acts[i].sub, f_small, RectF(ar.X + S(14), ar.Y + S(42), ar.Width - S(28), S(18)), sink);
            add_hit(ar.X, ar.Y, ar.Width, ar.Height, acts[i].hit, 0);
        }
        cy += ah + S(18);

        // Live Measured Telemetry & Status Row
        RectF tr(cx, cy, cw, S(128));
        draw_card(g, tr, S(10), pal);
        draw_text(g, L"LIVE SYSTEM DIAGNOSTICS (MEASURED)", f_small,
                  RectF(tr.X + S(18), tr.Y + S(14), tr.Width - S(36), S(16)), pal.muted);

        const auto &t = v.telemetry;
        wchar_t res_buf[64], lat_buf[96], net_buf[96], gpu_buf[128];
        if (t.video_width > 0 && t.video_height > 0) {
            swprintf_s(res_buf, L"%dx%d  ·  %.1f fps  ·  %.0f kbps", t.video_width, t.video_height, t.rendered_fps,
                       t.video_bitrate_kbps);
        } else {
            wcscpy_s(res_buf, L"Idle — waiting for video stream");
        }
        swprintf_s(lat_buf, L"Decode %.2f ms  ·  Render %.2f ms  ·  Present %.2f ms  ·  Drops %llu", t.decode_ms,
                   t.render_ms, t.present_ms, (unsigned long long) t.video_frames_dropped);
        swprintf_s(net_buf, L"Network: %s  (Jitter %.1f ms, Audio buf %.0f / %.0f ms)",
                   NetworkAdaptationManager::quality_label((ConnectionQuality) t.net_quality), t.net_jitter_ms,
                   t.audio_buffer_ms, t.audio_target_ms);
        std::wstring gpu_s = t.gpu_adapter.empty() ? L"Direct3D 11" : widen_utf8(t.gpu_adapter);
        std::wstring dec_s = t.decoder_name.empty() ? L"Ready (D3D11VA + SW fallback)" : widen_utf8(t.decoder_name);
        swprintf_s(gpu_buf, L"GPU: %s  ·  Decoder: %s", gpu_s.c_str(), dec_s.c_str());

        draw_text(g, res_buf, f_semi, RectF(tr.X + S(18), tr.Y + S(38), tr.Width - S(36), S(20)), pal.text);
        draw_text(g, lat_buf, f_mono, RectF(tr.X + S(18), tr.Y + S(62), tr.Width - S(36), S(18)), pal.subtext);
        draw_text(g, net_buf, f_small, RectF(tr.X + S(18), tr.Y + S(84), tr.Width - S(36), S(16)), pal.subtext);
        draw_text(g, gpu_buf, f_small, RectF(tr.X + S(18), tr.Y + S(104), tr.Width - S(36), S(16)), pal.muted);
        cy += S(144);

        // Quick Toggles Strip
        button(cx, cy, S(112), S(32), v.fullscreen ? L"Exit Fullscreen" : L"Fullscreen", UiHit::ToggleFullscreen, 0,
               false, v.fullscreen);
        button(cx + S(120), cy, S(118), S(32), L"Always on Top", UiHit::ToggleTopmost, 0, false, v.always_on_top);
        button(cx + S(246), cy, S(110), S(32), L"Require PIN", UiHit::TogglePin, 0, false, v.require_pin);
        button(cx + S(364), cy, S(124), S(32), L"Control Panel", UiHit::OpenPanel, 0);
        button(cx + S(496), cy, S(110), S(32), v.annotate ? L"Annotate On" : L"Annotate", UiHit::ToggleAnnotate, 0,
               false, v.annotate);
        break;
    }

    case NavTab::Devices: {
        // AirPlay Receiver Card
        RectF c1(cx, cy, cw, S(114));
        draw_card(g, c1, S(10), pal);
        draw_text(g, L"AIRPLAY WIRELESS RECEIVER", f_small, RectF(c1.X + S(18), c1.Y + S(14), c1.Width - S(36), S(16)),
                  pal.muted);
        wchar_t ap_line[160];
        swprintf_s(ap_line, L"Receiver: %s  ·  TCP Port %u  ·  %s", v.name.c_str(), (unsigned) v.raop_port,
                   v.connected ? L"Active Session" : L"Advertising via mDNS");
        draw_text(g, ap_line, f_semi, RectF(c1.X + S(18), c1.Y + S(36), c1.Width - S(36), S(20)), pal.text);
        draw_text(g, v.network_hint, f_small, RectF(c1.X + S(18), c1.Y + S(58), c1.Width - S(36), S(16)), pal.subtext);
        button(c1.X + S(18), c1.Y + S(78), S(100), S(26), L"Rename…", UiHit::Rename, 0);
        button(c1.X + S(126), c1.Y + S(78), S(114), S(26), L"Require PIN", UiHit::TogglePin, 0, false, v.require_pin);
        button(c1.X + S(248), c1.Y + S(78), S(136), S(26), L"Strict Trust Mode", UiHit::ToggleStrictTrust, 0, false,
               v.strict_trust);
        cy += S(128);

        // USB Connectivity & Diagnostics Card
        RectF c2(cx, cy, cw, S(128));
        draw_card(g, c2, S(10), pal);
        draw_text(g, L"USB DISCOVERY & APPLE MOBILE DEVICE DIAGNOSTICS", f_small,
                  RectF(c2.X + S(18), c2.Y + S(14), c2.Width - S(140), S(16)), pal.muted);
        button(c2.X + c2.Width - S(108), c2.Y + S(10), S(90), S(24), L"Rescan USB", UiHit::RefreshUsb, 0);
        std::wstring usb_sum = v.usb.summary.empty() ? L"Probing USB / usbmuxd..." : widen_utf8(v.usb.summary);
        draw_text(g, usb_sum, f_semi, RectF(c2.X + S(18), c2.Y + S(38), c2.Width - S(36), S(20)), pal.text);
        std::wstring usb_note = widen_utf8(v.usb.requirement_note);
        draw_text(g, usb_note, f_small, RectF(c2.X + S(18), c2.Y + S(64), c2.Width - S(36), S(52)), pal.subtext, true);
        cy += S(142);

        // Connected / Discovered Devices List
        RectF c3(cx, cy, cw, (std::max)(S(120), (float) h - cy - S(24)));
        draw_card(g, c3, S(10), pal);
        draw_text(g, L"DISCOVERED & ACTIVE DEVICES", f_small,
                  RectF(c3.X + S(18), c3.Y + S(14), c3.Width - S(36), S(16)), pal.muted);
        if (v.devices.empty()) {
            draw_text(g, L"No devices connected yet. Connect via AirPlay Screen Mirroring or plug in via USB.", f_body,
                      RectF(c3.X + S(18), c3.Y + S(44), c3.Width - S(36), S(24)), pal.subtext);
        } else {
            float dy = c3.Y + S(38);
            for (size_t i = 0; i < v.devices.size() && dy + S(34) < c3.Y + c3.Height; ++i) {
                const auto &d = v.devices[i];
                std::wstring line = widen_utf8(d.name) + L"  ·  " + DeviceManager::transport_label(d.transport) +
                                    L"  ·  " + DeviceManager::state_label(d.state);
                if (d.video_width > 0) {
                    line += L"  (" + std::to_wstring(d.video_width) + L"x" + std::to_wstring(d.video_height) + L")";
                }
                draw_text(g, line, f_semi, RectF(c3.X + S(18), dy, c3.Width - S(36), S(18)), pal.text);
                if (!d.last_error.empty()) {
                    draw_text(g, widen_utf8(d.last_error), f_small,
                              RectF(c3.X + S(18), dy + S(18), c3.Width - S(36), S(16)), pal.muted);
                    dy += S(40);
                } else {
                    dy += S(26);
                }
            }
        }
        break;
    }

    case NavTab::Studio: {
        // Primary Studio Controls
        button(cx, cy, S(128), S(34), L"Open Studio", UiHit::OpenStudio, 0, true);
        button(cx + S(136), cy, S(126), S(34), L"Scene Editor…", UiHit::OpenEditor, 0);
        button(cx + S(270), cy, S(114), S(34), L"Live Preview…", UiHit::OpenPreview, 0);
        button(cx + S(392), cy, S(126), S(34), L"Control Panel", UiHit::OpenPanel, 0);
        cy += S(48);

        // Scenes Grid
        RectF sc_card(cx, cy, cw, S(124));
        draw_card(g, sc_card, S(10), pal);
        draw_text(g, L"SCENES (CLICK TO GO LIVE)", f_small,
                  RectF(sc_card.X + S(18), sc_card.Y + S(14), sc_card.Width - S(36), S(16)), pal.muted);
        float sx = sc_card.X + S(18), sy = sc_card.Y + S(38);
        float sw = (sc_card.Width - S(36) - S(24)) / 3.0f;
        for (size_t i = 0; i < v.scenes.size() && i < 6; ++i) {
            int col = (int) (i % 3);
            int row = (int) (i / 3);
            button(sx + col * (sw + S(12)), sy + row * S(38), sw, S(30), v.scenes[i].name, UiHit::SelectScene, (int) i,
                   false, v.scenes[i].live);
        }
        cy += S(138);

        // Transitions & Canvas Resolution
        RectF tr_card(cx, cy, cw, S(132));
        draw_card(g, tr_card, S(10), pal);
        draw_text(g, L"SCENE TRANSITION", f_small, RectF(tr_card.X + S(18), tr_card.Y + S(14), S(200), S(16)),
                  pal.muted);
        pill_group(tr_card.X + S(18), tr_card.Y + S(34), S(92), S(28),
                   {L"Cut", L"Crossfade", L"Fade Black", L"Slide L", L"Slide R", L"Zoom"}, v.transition_kind,
                   UiHit::SelectTransition);
        draw_text(g, L"STUDIO CANVAS RESOLUTION", f_small, RectF(tr_card.X + S(18), tr_card.Y + S(74), S(240), S(16)),
                  pal.muted);
        button(tr_card.X + S(18), tr_card.Y + S(94), S(110), S(28), L"1080p HD", UiHit::SelectCanvas, 1080, false,
               v.canvas_h == 1080);
        button(tr_card.X + S(136), tr_card.Y + S(94), S(110), S(28), L"1440p QHD", UiHit::SelectCanvas, 1440, false,
               v.canvas_h == 1440);
        button(tr_card.X + S(254), tr_card.Y + S(94), S(110), S(28), L"4K UHD", UiHit::SelectCanvas, 2160, false,
               v.canvas_h == 2160);
        cy += S(146);

        // Presentation & Annotation Tools
        RectF pt_card(cx, cy, cw, S(86));
        draw_card(g, pt_card, S(10), pal);
        draw_text(g, L"PRESENTATION & ANNOTATION TOOLS", f_small,
                  RectF(pt_card.X + S(18), pt_card.Y + S(14), pt_card.Width - S(36), S(16)), pal.muted);
        button(pt_card.X + S(18), pt_card.Y + S(40), S(116), S(30), v.laser ? L"Laser On" : L"Laser", UiHit::ToggleLaser,
               0, false, v.laser);
        button(pt_card.X + S(142), pt_card.Y + S(40), S(124), S(30), v.annotate ? L"Annotate On" : L"Annotate",
               UiHit::ToggleAnnotate, 0, false, v.annotate);
        button(pt_card.X + S(274), pt_card.Y + S(40), S(118), S(30), v.magnifier ? L"Zoom On" : L"Magnifier",
               UiHit::ToggleMagnifier, 0, false, v.magnifier);
        button(pt_card.X + S(400), pt_card.Y + S(40), S(118), S(30), v.spotlight ? L"Spotlight On" : L"Spotlight",
               UiHit::ToggleSpotlight, 0, false, v.spotlight);
        break;
    }

    case NavTab::Recording: {
        RectF r1(cx, cy, cw, S(116));
        draw_card(g, r1, S(10), pal);
        draw_text(g, L"RECORDING STATUS", f_small, RectF(r1.X + S(18), r1.Y + S(14), S(220), S(16)), pal.muted);
        std::wstring rst = v.recording
                               ? ((v.rec_paused ? L"PAUSED  " : L"RECORDING  ") + format_clock(v.rec_seconds) +
                                  L"  ·  " + widen_utf8(v.telemetry.rec_encoder))
                               : L"Ready to record studio canvas (GPU hardware encoding prioritized)";
        draw_text(g, rst, f_semi, RectF(r1.X + S(18), r1.Y + S(36), r1.Width - S(36), S(20)),
                  v.recording ? pal.danger : pal.text);
        button(r1.X + S(18), r1.Y + S(68), S(136), S(32), v.recording ? L"Stop Recording" : L"Start Recording",
               UiHit::ToggleRecord, 0, !v.recording, false, v.recording);
        if (v.recording) {
            button(r1.X + S(162), r1.Y + S(68), S(110), S(32), v.rec_paused ? L"Resume" : L"Pause", UiHit::PauseRecord,
                   0);
        }
        button(r1.X + (v.recording ? S(280) : S(162)), r1.Y + S(68), S(126), S(32), L"Open Folder",
               UiHit::OpenRecFolder, 0);
        button(r1.X + (v.recording ? S(414) : S(296)), r1.Y + S(68), S(136), S(32), L"Change Folder…",
               UiHit::ChooseRecFolder, 0);
        cy += S(130);

        RectF r2(cx, cy, cw, S(210));
        draw_card(g, r2, S(10), pal);
        draw_text(g, L"FORMAT & ENCODER PRESETS", f_small, RectF(r2.X + S(18), r2.Y + S(14), S(260), S(16)), pal.muted);

        draw_text(g, L"Container:", f_body, RectF(r2.X + S(18), r2.Y + S(42), S(100), S(20)), pal.subtext);
        pill_group(r2.X + S(124), r2.Y + S(38), S(128), S(28), {L"MP4 (Crash-Safe)", L"MKV (Matroska)"}, v.rec_format,
                   UiHit::RecFormat);

        draw_text(g, L"Video Codec:", f_body, RectF(r2.X + S(18), r2.Y + S(80), S(100), S(20)), pal.subtext);
        pill_group(r2.X + S(124), r2.Y + S(76), S(128), S(28), {L"H.264 / AVC", L"HEVC / H.265"}, v.rec_codec,
                   UiHit::RecCodec);

        draw_text(g, L"Quality Preset:", f_body, RectF(r2.X + S(18), r2.Y + S(118), S(100), S(20)), pal.subtext);
        pill_group(r2.X + S(124), r2.Y + S(114), S(96), S(28), {L"Low", L"Standard", L"High", L"Very High"},
                   v.rec_quality, UiHit::RecQuality);

        draw_text(g, L"Destination: " + v.rec_dir, f_small, RectF(r2.X + S(18), r2.Y + S(156), r2.Width - S(36), S(18)),
                  pal.subtext);
        draw_text(g, v.disk_space_text, f_small, RectF(r2.X + S(18), r2.Y + S(178), r2.Width - S(36), S(18)),
                  pal.muted);
        break;
    }

    case NavTab::Streaming: {
        RectF s1(cx, cy, cw, S(168));
        draw_card(g, s1, S(10), pal);
        draw_text(g, L"LIVE STREAMING (RTMP / RTMPS / SRT — INDEPENDENT FROM RECORDING)", f_small,
                  RectF(s1.X + S(18), s1.Y + S(14), s1.Width - S(36), S(16)), pal.muted);
        std::wstring url_disp = v.stream_url_redacted.empty() ? L"No stream server configured yet" : v.stream_url_redacted;
        draw_text(g, L"Endpoint: " + url_disp, f_semi, RectF(s1.X + S(18), s1.Y + S(38), s1.Width - S(36), S(20)),
                  pal.text);
        wchar_t st_info[160];
        swprintf_s(st_info, L"Status: %s  ·  Target: %d kbps  ·  Live: %.0f kbps  ·  Dropped: %llu",
                   widen_utf8(v.stream_stats.status).c_str(), v.stream_bitrate_kbps, v.stream_stats.bitrate_kbps,
                   (unsigned long long) v.stream_stats.frames_dropped);
        draw_text(g, st_info, f_small, RectF(s1.X + S(18), s1.Y + S(62), s1.Width - S(36), S(18)), pal.subtext);
        button(s1.X + S(18), s1.Y + S(90), S(130), S(30), v.streaming ? L"Stop Stream" : L"Start Stream",
               UiHit::ToggleStream, 0, !v.streaming, false, v.streaming);
        button(s1.X + S(156), s1.Y + S(90), S(124), S(30), L"Stream URL…", UiHit::EditStreamUrl, 0);
        button(s1.X + S(288), s1.Y + S(90), S(124), S(30), L"Stream Key…", UiHit::EditStreamKey, 0);

        // Bitrate quick pills
        const int brs[4] = {3000, 6000, 10000, 15000};
        const wchar_t *br_lbls[4] = {L"3 Mbps", L"6 Mbps", L"10 Mbps", L"15 Mbps"};
        for (int i = 0; i < 4; ++i) {
            button(s1.X + S(18) + i * S(90), s1.Y + S(128), S(84), S(26), br_lbls[i], UiHit::StreamBitrate, brs[i],
                   false, v.stream_bitrate_kbps == brs[i]);
        }
        cy += S(182);

        // OBS & Virtual Camera Integration Card
        RectF s2(cx, cy, cw, S(136));
        draw_card(g, s2, S(10), pal);
        draw_text(g, L"OBS STUDIO & VIRTUAL CAMERA INTEGRATION", f_small,
                  RectF(s2.X + S(18), s2.Y + S(14), s2.Width - S(36), S(16)), pal.muted);
        draw_text(g, L"OBS Studio: " + widen_utf8(v.integrations.obs_note), f_body,
                  RectF(s2.X + S(18), s2.Y + S(38), s2.Width - S(36), S(38)), pal.text, true);
        draw_text(g, L"Virtual Camera: " + widen_utf8(v.integrations.virtual_camera_note), f_small,
                  RectF(s2.X + S(18), s2.Y + S(82), s2.Width - S(36), S(42)), pal.subtext, true);
        break;
    }

    case NavTab::Audio: {
        // Source activation toggles
        button(cx, cy, S(156), S(32), v.mic_on ? L"Microphone: ON" : L"Microphone: OFF", UiHit::ToggleMic, 0, false,
               v.mic_on);
        button(cx + S(164), cy, S(196), S(32), v.desktop_audio_on ? L"Desktop Loopback: ON" : L"Desktop Loopback: OFF",
               UiHit::ToggleDesktopAudio, 0, false, v.desktop_audio_on);
        cy += S(46);

        // 3 OBS-inspired Mixer Channel Strips
        for (int i = 0; i < 3; ++i) {
            const auto &cfg = v.mixer_cfg[i];
            const auto &met = v.mixer_meter[i];
            RectF mc(cx, cy, cw, S(102));
            draw_card(g, mc, S(10), pal);

            std::wstring ch_title = AudioMixer::channel_name((MixerChannelId) i);
            int vol_pct = (int) std::round(cfg.volume * 100.0f);
            wchar_t vlbl[64];
            swprintf_s(vlbl, L"%s   ·   %d%%", ch_title.c_str(), vol_pct);
            draw_text(g, vlbl, f_semi, RectF(mc.X + S(16), mc.Y + S(12), S(260), S(20)), pal.text);

            // Real-time dBFS Peak Meter bar (-60..0 dB)
            RectF bar_bg(mc.X + S(16), mc.Y + S(38), mc.Width - S(32), S(10));
            fill_rr(g, bar_bg, S(4), pal.border);
            float peak = (std::max)(met.peak_db_l, met.peak_db_r);
            float frac = std::clamp((peak + 60.0f) / 60.0f, 0.0f, 1.0f);
            if (frac > 0.01f) {
                Color mc_col = met.clipping ? pal.danger : (frac > 0.82f ? pal.warn : pal.ok);
                fill_rr(g, RectF(bar_bg.X, bar_bg.Y, bar_bg.Width * frac, bar_bg.Height), S(4), mc_col);
            }
            if (met.clipping) {
                draw_text(g, L"CLIP", f_small, RectF(mc.X + mc.Width - S(58), mc.Y + S(12), S(42), S(16)), pal.danger);
            }

            // Channel Controls: Mute, Solo, Vol-, Vol+, Gate, Comp, Limiter
            float bx = mc.X + S(16), by = mc.Y + S(60);
            button(bx, by, S(64), S(28), cfg.mute ? L"Muted" : L"Mute", UiHit::MixerMute, i, false, false, cfg.mute);
            button(bx + S(70), by, S(56), S(28), L"Solo", UiHit::MixerSolo, i, false, cfg.solo);
            button(bx + S(132), by, S(34), S(28), L"-", UiHit::MixerVolDown, i);
            button(bx + S(170), by, S(34), S(28), L"+", UiHit::MixerVolUp, i);
            button(bx + S(216), by, S(82), S(28), L"Noise Gate", UiHit::MixerGate, i, false, cfg.fx.gate_enabled);
            button(bx + S(304), by, S(86), S(28), L"Compressor", UiHit::MixerComp, i, false, cfg.fx.compressor_enabled);
            button(bx + S(396), by, S(72), S(28), L"Limiter", UiHit::MixerLimiter, i, false, cfg.fx.limiter_enabled);

            cy += S(114);
        }
        break;
    }

    case NavTab::Privacy: {
        RectF p1(cx, cy, cw, S(240));
        draw_card(g, p1, S(10), pal);
        draw_text(g, L"PRIVACY & SECURITY CENTER (ZERO TELEMETRY)", f_small,
                  RectF(p1.X + S(18), p1.Y + S(14), p1.Width - S(36), S(16)), pal.muted);

        auto row = [&](float ry, const wchar_t *k, const std::wstring &val, bool active_warn = false) {
            draw_text(g, k, f_semi, RectF(p1.X + S(18), ry, S(190), S(18)), pal.subtext);
            draw_text(g, val, f_body, RectF(p1.X + S(212), ry, p1.Width - S(230), S(18)),
                      active_warn ? pal.danger : pal.text);
        };
        row(p1.Y + S(42), L"Active Connection:", v.connected ? v.status : L"None (Idle)");
        wchar_t ports[96];
        swprintf_s(ports, L"TCP %u / 7100  ·  UDP 6000 / 6001 / 7011 (Local LAN only)", (unsigned) v.raop_port);
        row(p1.Y + S(68), L"Network Listeners:", ports);
        row(p1.Y + S(94), L"Screen Capture:", v.computer_live ? (L"ACTIVE (" + v.computer_name + L")") : L"Inactive",
            v.computer_live);
        row(p1.Y + S(120), L"Microphone:", v.mic_on ? L"Armed / Active for clips" : L"Off", v.mic_on);
        row(p1.Y + S(146), L"Desktop Audio Loopback:", v.desktop_audio_on ? L"Active" : L"Off", v.desktop_audio_on);
        row(p1.Y + S(172), L"Recording / Streaming:",
            (v.recording ? std::wstring(L"Recording ") : std::wstring(L"Idle ")) +
                (v.streaming ? L"· Streaming LIVE" : L"· Stream Off"),
            v.recording || v.streaming);
        row(p1.Y + S(198), L"Local Data Folder:", v.app_data_path);
        cy += S(254);

        button(cx, cy, S(184), S(34), L"Stop All Captures Now", UiHit::StopAllCaptures, 0, false, false,
               v.computer_live || v.recording || v.streaming || v.mic_on || v.desktop_audio_on);
        button(cx + S(192), cy, S(136), S(34), L"Require PIN", UiHit::TogglePin, 0, false, v.require_pin);
        button(cx + S(336), cy, S(144), S(34), L"Strict Trust Mode", UiHit::ToggleStrictTrust, 0, false,
               v.strict_trust);
        cy += S(46);
        button(cx, cy, S(126), S(30), L"Open Log File", UiHit::OpenLog, 0);
        button(cx + S(134), cy, S(146), S(30), L"Open Data Folder", UiHit::OpenProfiles, 0);
        break;
    }

    case NavTab::Settings: {
        RectF st1(cx, cy, cw, S(224));
        draw_card(g, st1, S(10), pal);
        draw_text(g, L"APPEARANCE, ENGINE & PERFORMANCE", f_small,
                  RectF(st1.X + S(18), st1.Y + S(14), st1.Width - S(36), S(16)), pal.muted);

        draw_text(g, L"Theme:", f_body, RectF(st1.X + S(18), st1.Y + S(42), S(116), S(20)), pal.subtext);
        pill_group(st1.X + S(140), st1.Y + S(38), S(96), S(28), {L"Light", L"Dark", L"System"}, v.theme_mode,
                   UiHit::ThemeMode);

        draw_text(g, L"Quality Profile:", f_body, RectF(st1.X + S(18), st1.Y + S(82), S(116), S(20)), pal.subtext);
        pill_group(st1.X + S(140), st1.Y + S(78), S(96), S(28), {L"Performance", L"Balanced", L"High", L"Maximum"},
                   v.quality_profile, UiHit::QualityProfile);

        draw_text(g, L"Network Mode:", f_body, RectF(st1.X + S(18), st1.Y + S(122), S(116), S(20)), pal.subtext);
        pill_group(st1.X + S(140), st1.Y + S(118), S(114), S(28), {L"Stable", L"Adaptive", L"Low Latency"},
                   v.network_mode, UiHit::NetworkMode);

        draw_text(g, L"Power Mode:", f_body, RectF(st1.X + S(18), st1.Y + S(162), S(116), S(20)), pal.subtext);
        pill_group(st1.X + S(140), st1.Y + S(158), S(114), S(28), {L"Performance", L"Balanced", L"Efficiency"},
                   v.power_mode, UiHit::PowerMode);
        cy += S(238);

        RectF st2(cx, cy, cw, S(156));
        draw_card(g, st2, S(10), pal);
        draw_text(g, L"UPDATES & SYSTEM INTEGRATION", f_small,
                  RectF(st2.X + S(18), st2.Y + S(14), st2.Width - S(36), S(16)), pal.muted);

        draw_text(g, L"Channel:", f_body, RectF(st2.X + S(18), st2.Y + S(42), S(116), S(20)), pal.subtext);
        pill_group(st2.X + S(140), st2.Y + S(38), S(104), S(28), {L"Stable", L"Preview"}, v.update_channel,
                   UiHit::UpdateChannel);

        draw_text(g, L"Update Policy:", f_body, RectF(st2.X + S(18), st2.Y + S(80), S(116), S(20)), pal.subtext);
        pill_group(st2.X + S(140), st2.Y + S(76), S(96), S(28), {L"Auto", L"Ask First", L"Notify", L"Manual"},
                   v.update_policy, UiHit::UpdatePolicy);

        button(st2.X + S(18), st2.Y + S(116), S(136), S(28), L"Check for Updates", UiHit::CheckUpdates, 0);
        button(st2.X + S(162), st2.Y + S(116), S(156), S(28), L"Allow Through Firewall", UiHit::FirewallRule, 0);
        draw_text(g, L"Engine: FFmpeg 63 · OpenSSL · UxPlay · libplist · D3D11", f_small,
                  RectF(st2.X + S(330), st2.Y + S(122), st2.Width - S(346), S(18)), pal.muted);
        break;
    }

    default:
        break;
    }

    g.Flush(Gdiplus::FlushIntentionSync);
    GdiFlush();
    BitBlt(hdc, client.left, client.top, w, h, cache_dc_, 0, 0, SRCCOPY);
}

} // namespace airscreen
