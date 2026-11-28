/* Idle window: a full-window color field that shows receiver state (waiting, pairing, connected, failed),
 * the receiver name, and the toolbar. Mirrored video replaces it once the first frame arrives. */

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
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
using Gdiplus::LinearGradientBrush;
using Gdiplus::LineCapRound;
using Gdiplus::LineJoinRound;
using Gdiplus::Pen;
using Gdiplus::PointF;
using Gdiplus::RectF;
using Gdiplus::SmoothingModeAntiAlias;
using Gdiplus::SolidBrush;
using Gdiplus::StringFormat;
using Gdiplus::UnitPixel;

namespace airscreen {
namespace {
enum class Mood { Wait, Pair, Live, Fail };

// "Grand rounds": a clinical case-report look. White paper, pale slate panels, hairline rules, navy ink, and red
// kept for one meaning only: something is wrong (a failure, an error) or live and needs attention (recording,
// the laser). Dark mode is the same chart read at night: deep navy paper, light ink.
struct Theme {
    Color paper, panel, rule, ink, body, label, red, blue, mute;
    Color on_fill, on_ink;                   // a control that is on: filled with ink
    Color ecg_paper, ecg_fine, ecg_bold, trace; // the ECG-paper strip
};

Theme theme_for(bool dark) {
    if (dark) {
        return {Color(255, 15, 22, 38),    Color(255, 24, 34, 58),    Color(255, 42, 58, 87),
                Color(255, 232, 238, 247), Color(255, 201, 211, 227), Color(255, 138, 154, 180),
                Color(255, 232, 72, 95),   Color(255, 111, 163, 208), Color(255, 91, 107, 133),
                Color(255, 232, 238, 247), Color(255, 15, 22, 38),    Color(255, 27, 30, 50),
                Color(255, 44, 44, 68),    Color(255, 82, 58, 84),    Color(255, 159, 192, 255)};
    }
    return {Color(255, 255, 255, 255), Color(255, 242, 245, 249), Color(255, 213, 221, 232),
            Color(255, 20, 33, 61),    Color(255, 47, 59, 82),    Color(255, 107, 120, 144),
            Color(255, 200, 16, 46),   Color(255, 63, 124, 172),  Color(255, 154, 169, 191),
            Color(255, 20, 33, 61),    Color(255, 255, 255, 255), Color(255, 255, 247, 248),
            Color(255, 246, 213, 218), Color(255, 234, 163, 173), Color(255, 20, 33, 61)};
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

const wchar_t *face_text() {
    static const wchar_t *face = pick_face({L"Segoe UI Variable Text", L"Segoe UI"});
    return face;
}

const wchar_t *face_strong() {
    static const wchar_t *face = pick_face({L"Segoe UI Variable Text Semibold", L"Segoe UI Semibold"});
    return face;
}

const wchar_t *face_display() {
    static const wchar_t *face = pick_face({L"Segoe UI Variable Display Semibold", L"Segoe UI Semibold"});
    return face;
}

StringFormat &line_format() {
    // Typographic metrics so text starts exactly at x; an ellipsis when a line meets its width. LineLimit is
    // cleared because it silently drops a display-size line whose layout box rounds a hair short.
    static StringFormat *fmt = [] {
        StringFormat *f = StringFormat::GenericTypographic()->Clone();
        f->SetFormatFlags((f->GetFormatFlags() & ~Gdiplus::StringFormatFlagsLineLimit) |
                          Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
        f->SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        return f;
    }();
    return *fmt;
}

float ascent(const Font &f) {
    FontFamily fam;
    f.GetFamily(&fam);
    return f.GetSize() * (float) fam.GetCellAscent(f.GetStyle()) / (float) fam.GetEmHeight(f.GetStyle());
}

float width_of(Graphics &g, const std::wstring &s, const Font &f) {
    RectF box;
    g.MeasureString(s.c_str(), (INT) s.size(), &f, PointF(0, 0), &line_format(), &box);
    return box.Width;
}

// One line with its baseline at `baseline`, trimmed to max_w. Returns the width used.
float draw_line(Graphics &g, const std::wstring &s, const Font &f, float x, float baseline, float max_w,
                const Color &c) {
    if (s.empty() || max_w <= 0) {
        return 0;
    }
    SolidBrush brush(c);
    RectF rc(x, baseline - ascent(f), max_w, f.GetHeight(&g) * 1.5f);
    g.DrawString(s.c_str(), (INT) s.size(), &f, rc, &line_format(), &brush);
    return (std::min)(width_of(g, s, f), max_w);
}

void add_round_rect(GraphicsPath &p, RectF r, float rad) {
    float d = rad * 2.f;
    if (d > r.Width) {
        d = r.Width;
    }
    if (d > r.Height) {
        d = r.Height;
    }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

void fill_round(Graphics &g, const RectF &r, float rad, const Color &c) {
    GraphicsPath p;
    add_round_rect(p, r, rad);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void draw_round(Graphics &g, const RectF &r, float rad, const Color &c, float w) {
    GraphicsPath p;
    add_round_rect(p, r, rad);
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

bool drift_allowed() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on != FALSE;
}


// Public Sans when it is installed (the theme's face), else Segoe UI; both set digits on equal widths, so
// numbers line up as in a chart.
const wchar_t *face_ui() {
    static const wchar_t *face = pick_face({L"Public Sans", L"Segoe UI"});
    return face;
}

void round_pen(Pen &p) {
    p.SetStartCap(LineCapRound);
    p.SetEndCap(LineCapRound);
    p.SetLineJoin(LineJoinRound);
}

void icon_pencil(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    PointF body[] = {P(0.16f, 0.84f), P(0.38f, 0.78f), P(0.91f, 0.25f), P(0.75f, 0.09f), P(0.22f, 0.62f)};
    g.DrawPolygon(&p, body, 5);
    g.DrawLine(&p, P(0.78f, 0.37f), P(0.63f, 0.22f));
}

void icon_expand(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    PointF corners[4][3] = {{P(0.14f, 0.40f), P(0.14f, 0.14f), P(0.40f, 0.14f)},
                            {P(0.60f, 0.14f), P(0.86f, 0.14f), P(0.86f, 0.40f)},
                            {P(0.86f, 0.60f), P(0.86f, 0.86f), P(0.60f, 0.86f)},
                            {P(0.40f, 0.86f), P(0.14f, 0.86f), P(0.14f, 0.60f)}};
    for (auto &corner : corners) {
        g.DrawLines(&p, corner, 3);
    }
}

void icon_pin(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    PointF body[] = {P(0.40f, 0.12f), P(0.40f, 0.44f), P(0.24f, 0.60f), P(0.76f, 0.60f), P(0.60f, 0.44f),
                     P(0.60f, 0.12f)};
    g.DrawLine(&p, P(0.34f, 0.12f), P(0.66f, 0.12f));
    g.DrawLines(&p, body, 6);
    g.DrawLine(&p, P(0.5f, 0.60f), P(0.5f, 0.90f));
}

void icon_lock(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    draw_round(g, RectF(b.X + 0.20f * b.Width, b.Y + 0.44f * b.Height, 0.60f * b.Width, 0.46f * b.Height),
               0.12f * b.Width, c, w);
    g.DrawArc(&p, b.X + 0.32f * b.Width, b.Y + 0.12f * b.Height, 0.36f * b.Width, 0.40f * b.Height, 180, 180);
    g.DrawLine(&p, P(0.32f, 0.32f), P(0.32f, 0.44f));
    g.DrawLine(&p, P(0.68f, 0.32f), P(0.68f, 0.44f));
}

void icon_moon(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    // Crescent: the outer circle's arc outside a smaller offset circle, closed back along that circle's arc.
    GraphicsPath path;
    path.AddArc(b.X + 0.14f * b.Width, b.Y + 0.16f * b.Height, 0.72f * b.Width, 0.72f * b.Height, 14.2f, 248.5f);
    path.AddArc(b.X + 0.38f * b.Width, b.Y + 0.06f * b.Height, 0.60f * b.Width, 0.60f * b.Height, 221.1f, -165.4f);
    path.CloseFigure();
    g.DrawPath(&p, &path);
}

// A laser pointer: a short beam ending in a lit spot.
void icon_laser(Graphics &g, RectF b, const Color &c, float w) {
    Pen p(c, w);
    round_pen(p);
    auto P = [&](float u, float v) { return PointF(b.X + u * b.Width, b.Y + v * b.Height); };
    g.DrawLine(&p, P(0.12f, 0.88f), P(0.52f, 0.48f));
    SolidBrush spot(c);
    float r = 0.17f * b.Width;
    PointF s = P(0.68f, 0.32f);
    g.FillEllipse(&spot, s.X - r, s.Y - r, r * 2, r * 2);
    Pen ray(Color((BYTE) (c.GetA() * 0.7f), c.GetR(), c.GetG(), c.GetB()), w * 0.8f);
    round_pen(ray);
    g.DrawLine(&ray, P(0.68f, 0.02f), P(0.68f, 0.10f));
    g.DrawLine(&ray, P(0.98f, 0.32f), P(0.90f, 0.32f));
    g.DrawLine(&ray, P(0.90f, 0.10f), P(0.84f, 0.16f));
}

// The signature strip: pale ECG paper with a millimetre grid (fine lines every `cell`, bold every fifth) and a
// thin PQRST trace running across it. Never put text on it.
void draw_ecg(Graphics &g, const RectF &band, const Theme &t, float cell, float stroke) {
    SolidBrush paper(t.ecg_paper);
    g.FillRectangle(&paper, band);
    auto mode = g.GetSmoothingMode();
    g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
    Pen fine(t.ecg_fine, 1.f), bold(t.ecg_bold, 1.f);
    int i = 0;
    for (float x = band.X; x <= band.GetRight(); x += cell, ++i) {
        g.DrawLine(i % 5 == 0 ? &bold : &fine, x, band.Y, x, band.GetBottom());
    }
    i = 0;
    for (float y = band.Y; y <= band.GetBottom(); y += cell, ++i) {
        g.DrawLine(i % 5 == 0 ? &bold : &fine, band.X, y, band.GetRight(), y);
    }
    g.SetSmoothingMode(mode);

    // One beat, as fractions of its width (u) and of the amplitude (v, up is negative): flat, P, flat, Q, R, S,
    // flat, T, flat.
    static const float beat[][2] = {{0.00f, 0.f},    {0.10f, 0.f},   {0.13f, -0.08f}, {0.16f, -0.10f},
                                    {0.19f, 0.f},    {0.26f, 0.f},   {0.28f, 0.07f},  {0.31f, -1.f},
                                    {0.34f, 0.30f},  {0.37f, 0.f},   {0.47f, 0.f},    {0.52f, -0.17f},
                                    {0.57f, -0.20f}, {0.62f, 0.f},   {1.00f, 0.f}};
    const int n = (int) (sizeof(beat) / sizeof(beat[0]));
    const float base = band.Y + band.Height * 0.62f;
    const float amp = band.Height * 0.48f;
    const float bw = (std::max)(cell * 25.f, band.Height * 2.2f);
    std::vector<PointF> pts;
    for (float x0 = band.X - bw * 0.35f; x0 < band.GetRight(); x0 += bw) {
        for (int k = 0; k < n; ++k) {
            pts.push_back(PointF(x0 + beat[k][0] * bw, base + beat[k][1] * amp));
        }
    }
    Pen trace(t.trace, stroke);
    trace.SetLineJoin(LineJoinRound);
    g.SetClip(band);
    g.DrawLines(&trace, pts.data(), (INT) pts.size());
    g.ResetClip();
}

// A section tab: the label in semibold ink with a 2 px ink underline, as at the top of every case slide.
float draw_tab(Graphics &g, const std::wstring &s, const Font &f, float x, float baseline, float max_w,
               const Theme &t, float underline_y, float thick) {
    float w = draw_line(g, s, f, x, baseline, max_w, t.ink);
    SolidBrush rule(t.ink);
    g.FillRectangle(&rule, x, underline_y, w, thick);
    return w;
}

// The AirScreen logo (src/app/logo_hi.png, embedded as a resource), decoded once. The stream stays alive with
// the bitmap, as GDI+ requires.
Bitmap *logo_bitmap() {
    static Bitmap *bmp = [] () -> Bitmap * {
        HMODULE mod = GetModuleHandleW(nullptr);
        HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(103 /* IDR_LOGO */), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
        HGLOBAL data = res ? LoadResource(mod, res) : nullptr;
        const BYTE *bytes = data ? (const BYTE *) LockResource(data) : nullptr;
        if (!bytes) {
            return nullptr;
        }
        IStream *stream = SHCreateMemStream(bytes, SizeofResource(mod, res));
        if (!stream) {
            return nullptr;
        }
        auto *b = new Bitmap(stream);
        if (b->GetLastStatus() != Gdiplus::Ok) {
            delete b;
            stream->Release();
            return nullptr;
        }
        return b; // lives for the process, with its stream
    }();
    return bmp;
}

void draw_logo_image(Graphics &g, const RectF &box) {
    Bitmap *bmp = logo_bitmap();
    if (!bmp) {
        return;
    }
    auto mode = g.GetInterpolationMode();
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.DrawImage(bmp, box);
    g.SetInterpolationMode(mode);
}

void draw_mark(Graphics &g, RectF box) {
    // Fallback window icon only; the shipped icon is src/app/app.ico, made from the same picture.
    draw_logo_image(g, box);
}

HICON icon_from_size(int size) {
    Bitmap bmp(size, size, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.Clear(Color(0, 0, 0, 0));
    draw_mark(g, RectF(0, 0, (float) size, (float) size));
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

} // namespace

ULONG_PTR gdiplus_startup() {
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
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
    destroy_icons();
    drop_cache();
}

void ShellUi::ensure_icons() {
    if (!icon32_) {
        icon32_ = icon_from_size(32);
    }
    if (!icon16_) {
        icon16_ = icon_from_size(16);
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
    cache_key_.clear();
    base_.clear();
    base_.shrink_to_fit();
    base_key_.clear();
}

bool ShellUi::ensure_cache(HDC hdc, int w, int h) {
    if (cache_bmp_ && cache_w_ == w && cache_h_ == h) {
        return true;
    }
    drop_cache();
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    cache_dc_ = CreateCompatibleDC(hdc);
    if (!cache_dc_) {
        return false;
    }
    cache_bmp_ = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &cache_bits_, nullptr, 0);
    if (!cache_bmp_ || !cache_bits_) {
        DeleteDC(cache_dc_);
        cache_dc_ = nullptr;
        cache_bmp_ = nullptr;
        cache_bits_ = nullptr;
        return false;
    }
    cache_old_ = SelectObject(cache_dc_, cache_bmp_);
    cache_w_ = w;
    cache_h_ = h;
    return true;
}

void ShellUi::paint(HWND hwnd, HDC hdc, RECT client, const UiView &view, int hover) {
    client_ = client;
    int w = client.right - client.left;
    int h = client.bottom - client.top;
    if (w < 2 || h < 2) {
        return;
    }
    int dpi = hwnd ? (int) GetDpiForWindow(hwnd) : 96;
    dpi = (std::max)(dpi, 96);
    if (dpi != dpi_) {
        dpi_ = dpi;
        cache_key_.clear();
        base_key_.clear();
    }
    auto D = [this](float v) { return v * (float) dpi_ / 96.f; };
    if (!ensure_cache(hdc, w, h)) {
        // Out of memory for a picture this size: plain ground rather than nothing at all.
        HBRUSH b = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(hdc, &client, b);
        DeleteObject(b);
        return;
    }

    wchar_t head[128];
    swprintf_s(head, L"%d|%d|%d|%d|%d%d%d%d%d%d%d|", w, h, dpi_, hover, (int) view.connected,
               (int) view.always_on_top, (int) view.require_pin, (int) view.fullscreen, (int) view.dark,
               (int) view.laser, (int) view.failed);
    std::wstring key = head + view.name + L'\x1f' + view.status + L'\x1f' + view.pin + L'\x1f' + view.detail + L'' + view.update;
    if (key != cache_key_) {
        paint_still(w, h, view, hover);
        GdiFlush();
        cache_key_ = key;
    }

    // Only what Windows asked to have repainted: on an animation tick, that is the small moving area.
    RECT clip = client;
    RECT box;
    if (GetClipBox(hdc, &box) != ERROR && box.right > box.left && box.bottom > box.top) {
        IntersectRect(&clip, &box, &client);
    }
    int cw = clip.right - clip.left, ch = clip.bottom - clip.top;
    if (cw <= 0 || ch <= 0) {
        return;
    }
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bm = mem ? CreateCompatibleBitmap(hdc, cw, ch) : nullptr;
    if (!bm) {
        if (mem) {
            DeleteDC(mem);
        }
        BitBlt(hdc, clip.left, clip.top, cw, ch, cache_dc_, clip.left, clip.top, SRCCOPY);
        return;
    }
    HGDIOBJ old = SelectObject(mem, bm);
    BitBlt(mem, 0, 0, cw, ch, cache_dc_, clip.left, clip.top, SRCCOPY);
    {
        Graphics g(mem);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.TranslateTransform((float) -clip.left, (float) -clip.top);
        double t = drift_allowed() ? (double) GetTickCount64() / 1000.0 : 0.0;
        if (show_logo_) {
            float fy = float_logo_ ? D(5) * (float) sin(t * 0.9) : 0.f;
            float k = float_logo_ ? 0.5f + 0.5f * (float) sin(t * 1.6) : 0.4f;
            float s = logo_s_, cx = logo_x_ + s * 0.5f, cy = logo_y_ + s * 0.5f + fy;
            if (glow_argb_ >> 24) {
                GraphicsPath glow;
                glow.AddEllipse(cx - s * 0.52f, cy - s * 0.36f, s * 1.04f, s * 0.72f);
                Gdiplus::PathGradientBrush pg(&glow);
                Color gc(glow_argb_);
                pg.SetCenterColor(Color((BYTE) (36 + 46 * k), gc.GetR(), gc.GetG(), gc.GetB()));
                Color edge(0, gc.GetR(), gc.GetG(), gc.GetB());
                int n = 1;
                pg.SetSurroundColors(&edge, &n);
                g.FillPath(&pg, &glow);
            }
            draw_logo_image(g, RectF(logo_x_, logo_y_ + fy, s, s));
        }
        if (dot_r_ > 0) {
            Color dot(dot_argb_);
            if (breathe_) {
                // A slow breathing halo while waiting: alive, never insistent.
                float k = 0.5f + 0.5f * (float) sin(t * 2.2);
                float hr = dot_r_ + dot_r_ * k;
                fill_round(g, RectF(dot_x_ - hr, dot_y_ - hr, hr * 2, hr * 2), hr,
                           Color((BYTE) (70 * (1.f - k) + 20), dot.GetR(), dot.GetG(), dot.GetB()));
            }
            fill_round(g, RectF(dot_x_ - dot_r_, dot_y_ - dot_r_, dot_r_ * 2, dot_r_ * 2), dot_r_, dot);
        }
    }
    BitBlt(hdc, clip.left, clip.top, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bm);
    DeleteDC(mem);
}
void ShellUi::paint_still(int w, int h, const UiView &view, int hover) {
    auto D = [this](float v) { return v * (float) dpi_ / 96.f; };
    const Mood mood = view.failed         ? Mood::Fail
                      : !view.pin.empty() ? Mood::Pair
                      : view.connected    ? Mood::Live
                                          : Mood::Wait;
    const Theme t = theme_for(view.dark);
    name_rc_ = {};
    edit_rc_ = {};
    dark_rc_ = {};
    update_rc_ = {};
    for (auto &r : btn_rc_) {
        r = {};
    }

    Graphics g(cache_dc_);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    {
        SolidBrush paper(t.paper);
        g.FillRectangle(&paper, 0, 0, w, h);
    }

    const float m = std::clamp((float) w * 0.05f, D(28), D(64));
    const float x = m;
    const float avail = (float) w - m * 2.f;
    const bool controls = !view.fullscreen && view.pin.empty();
    const bool art = w >= (int) D(880) && h >= (int) D(540);
    const float col_w = art ? avail * 0.58f : avail;

    // --- Header: the state as a section tab on the left; version, update and dark mode on the right. -------------
    const float head_base = D(32);
    {
        Font tab_f(face_strong(), D(13), FontStyleRegular, UnitPixel);
        std::wstring s = !view.pin.empty() ? L"Pairing" : view.status;
        Color dot = mood == Mood::Fail   ? t.red
                    : mood == Mood::Pair ? t.ink
                    : mood == Mood::Live ? t.blue
                                         : t.mute;
        dot_r_ = D(4.5f);
        dot_x_ = x + dot_r_;
        dot_y_ = head_base - D(4.5f);
        dot_argb_ = dot.GetValue();
        draw_tab(g, s, tab_f, x + D(16), head_base, avail * 0.5f, t, head_base + D(7), D(2));
    }
    breathe_ = mood == Mood::Wait && drift_allowed();

    float right = x + avail; // the header fills leftwards from the right margin
    const float tile = D(30);
    if (controls) {
        RectF dr(right - tile, head_base - D(21), tile, tile);
        bool hot = hover == (int) UiHit::Dark;
        if (view.dark) {
            fill_round(g, dr, D(6), t.on_fill);
        } else {
            fill_round(g, dr, D(6), t.panel);
            draw_round(g, dr, D(6), hot ? t.ink : t.rule, D(1));
        }
        float is = D(15);
        icon_moon(g, RectF(dr.X + (tile - is) * 0.5f, dr.Y + (tile - is) * 0.5f, is, is),
                  view.dark ? t.on_ink : t.ink, D(1.5f));
        dark_rc_ = {(LONG) dr.X, (LONG) dr.Y, (LONG) dr.GetRight(), (LONG) dr.GetBottom()};
        right = dr.X - D(10);

        if (!view.update.empty()) {
            Font up_f(face_strong(), D(12), FontStyleRegular, UnitPixel);
            std::wstring text = L"Update to " + view.update;
            float tw = width_of(g, text, up_f);
            RectF ur(right - (D(12) + D(14) + D(8) + tw + D(12)), head_base - D(21), D(12) + D(14) + D(8) + tw + D(12),
                     tile);
            if (ur.X > x + avail * 0.45f) {
                bool hot = hover == (int) UiHit::Update;
                Color fill = hot ? Color(255, 52, 108, 154) : t.blue;
                fill_round(g, ur, D(6), fill);
                Color white(255, 255, 255, 255);
                float ac = ur.X + D(12) + D(7), am = ur.Y + tile * 0.5f;
                Pen ap(white, D(1.6f));
                round_pen(ap);
                g.DrawEllipse(&ap, ac - D(7), am - D(7), D(14), D(14));
                g.DrawLine(&ap, ac, am + D(3.5f), ac, am - D(3.5f));
                g.DrawLine(&ap, ac - D(3), am - D(0.5f), ac, am - D(3.5f));
                g.DrawLine(&ap, ac + D(3), am - D(0.5f), ac, am - D(3.5f));
                draw_line(g, text, up_f, ac + D(7) + D(8), am + D(12) * 0.36f, tw + 2, white);
                update_rc_ = {(LONG) ur.X, (LONG) ur.Y, (LONG) ur.GetRight(), (LONG) ur.GetBottom()};
                right = ur.X - D(12);
            }
        }

        // Open studio: the studio picture without sharing anything first (text, title cards, backgrounds, or
        // recording this PC). Filled navy: the one primary action on this screen.
        {
            Font st_f(face_strong(), D(13), FontStyleRegular, UnitPixel);
            const wchar_t *text = L"Open studio";
            float tw = width_of(g, text, st_f);
            float sw = D(14) + tw + D(10) + D(10) + D(14);
            RectF sr(right - sw, head_base - D(21), sw, tile);
            if (sr.X > x + avail * 0.42f) {
                bool hot = hover == (int) UiHit::Studio;
                fill_round(g, sr, D(6), hot ? Color(255, 40, 58, 96) : t.on_fill);
                draw_line(g, text, st_f, sr.X + D(14), sr.Y + tile * 0.5f + D(13) * 0.36f, tw + 2, t.on_ink);
                // An arrow: into the studio.
                Pen ap(t.on_ink, D(1.6f));
                round_pen(ap);
                float ax = sr.GetRight() - D(14) - D(10), ay = sr.Y + tile * 0.5f;
                g.DrawLine(&ap, ax, ay, ax + D(10), ay);
                g.DrawLine(&ap, ax + D(6), ay - D(4), ax + D(10), ay);
                g.DrawLine(&ap, ax + D(6), ay + D(4), ax + D(10), ay);
                btn_rc_[5] = {(LONG) sr.X, (LONG) sr.Y, (LONG) sr.GetRight(), (LONG) sr.GetBottom()};
                right = sr.X - D(12);
            }
        }
    }
    {
        Font ver_f(face_text(), D(11), FontStyleRegular, UnitPixel);
        std::wstring ver = L"AirScreen " AIRSCREEN_VERSION_W L"  ·  AirPlay receiver";
        float vw = width_of(g, ver, ver_f);
        if (right - vw > x + avail * 0.45f) {
            draw_line(g, ver, ver_f, right - vw, head_base, vw + 2, t.label);
        }
    }

    // --- The ECG strip, full bleed under the header. -----------------------------------------------------------------
    const float band_top = D(54);
    const float cell = (std::max)(4.f, std::round(D(8)));
    const float band_h = std::round(std::clamp((float) h * 0.16f, cell * 8, cell * 19) / cell) * cell;
    draw_ecg(g, RectF(0, band_top, (float) w, band_h), t, cell, D(1.6f));

    // --- Footer: a hairline, the PC's address on the left, the shortcuts on the right. -----------------------------
    const float foot = (float) h - D(34);
    {
        SolidBrush rule(t.rule);
        g.FillRectangle(&rule, x, foot, avail, 1.f);
        Font foot_f(face_text(), D(11), FontStyleRegular, UnitPixel);
        float base = foot + D(21);
        float used = 0;
        if (!view.detail.empty()) {
            used = draw_line(g, view.detail, foot_f, x, base, avail * 0.5f, t.label);
        }
        const wchar_t *keys = L"Ctrl+R record   ·   Ctrl+M mic   ·   Ctrl+Alt+L laser   ·   F11 full screen";
        float kw = width_of(g, keys, foot_f);
        if (x + avail - kw > x + used + D(24)) {
            draw_line(g, keys, foot_f, x + avail - kw, base, kw + 2, t.label);
        }
    }

    // --- Content between the strip and the footer. -----------------------------------------------------------------
    const float top = band_top + band_h + D(26);
    const float content_bottom = foot - D(22);
    const float row_h = D(36);
    const float row_y = content_bottom - row_h;
    const bool steps = controls && mood == Mood::Wait;
    const float steps_h = D(62);
    const float steps_y = row_y - D(26) - steps_h;
    const float bottom = steps ? steps_y - D(26) : controls ? row_y - D(32) : content_bottom;

    // The logo in the right column, floating gently while waiting (drawn each frame by paint()).
    show_logo_ = art;
    float_logo_ = art && mood == Mood::Wait && drift_allowed();
    glow_argb_ = 0; // no glow: this theme keeps to flat paper
    {
        float cw = avail - col_w;
        float ls = std::clamp((std::min)(cw * 0.72f, (content_bottom - top) * 0.82f), D(120), D(320));
        logo_s_ = ls;
        logo_x_ = x + col_w + (cw - ls) * 0.5f;
        logo_y_ = top + (content_bottom - top - ls) * 0.5f;
    }

    if (!view.pin.empty()) {
        // The PIN takes the lockup: large bold digits, spaced to be read back one at a time.
        Font hint_f(face_text(), D(12), FontStyleRegular, UnitPixel);
        const float track = 0.08f;
        float px = std::clamp((std::min)((float) w * 0.13f, (float) h * 0.22f), D(56), D(180));
        auto spaced = [&](const Font &font, float size) {
            float tw = 0;
            for (wchar_t ch : view.pin) {
                tw += width_of(g, std::wstring(1, ch), font) + size * track;
            }
            return tw - size * track;
        };
        {
            Font probe(face_ui(), px, Gdiplus::FontStyleBold, UnitPixel);
            float tw = spaced(probe, px);
            if (tw > col_w) {
                px *= col_w / tw;
            }
        }
        Font pin_f(face_ui(), px, Gdiplus::FontStyleBold, UnitPixel);
        draw_line(g, L"Enter this PIN on your iPad or iPhone", hint_f, x, bottom - px * 0.95f, col_w, t.label);
        float cx = x;
        for (wchar_t ch : view.pin) {
            cx += draw_line(g, std::wstring(1, ch), pin_f, cx, bottom, col_w, t.ink) + px * track;
        }
        edit_rc_ = {(LONG) x, (LONG) (bottom - px * 0.74f), (LONG) cx, (LONG) bottom};
    } else {
        // The receiver's name, bold navy, stating what this screen is; a line of body text under it.
        bool tagline = mood == Mood::Wait || mood == Mood::Fail;
        float px = std::clamp((std::min)((float) w * 0.075f, (float) h * 0.12f), D(38), D(110));
        {
            Font probe(face_ui(), px, Gdiplus::FontStyleBold, UnitPixel);
            float nw = width_of(g, view.name, probe);
            if (nw > col_w) {
                px = (std::max)(D(30), px * col_w / nw);
            }
        }
        Font name_f(face_ui(), px, Gdiplus::FontStyleBold, UnitPixel);
        float name_base = tagline ? bottom - D(30) : bottom;
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        float name_right = x + draw_line(g, view.name, name_f, x, name_base, col_w, t.ink);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        float pencil_s = std::clamp(px * 0.24f, D(16), D(28));
        if (hover == (int) UiHit::Name) {
            RectF ib(name_right + px * 0.14f, name_base - px * 0.36f - pencil_s * 0.5f, pencil_s, pencil_s);
            icon_pencil(g, ib, t.label, (std::max)(D(1.5f), pencil_s * 0.09f));
        }
        name_rc_ = {(LONG) x, (LONG) (name_base - px * 0.74f), (LONG) (name_right + px * 0.14f + pencil_s),
                    (LONG) (name_base + px * 0.22f)};
        edit_rc_ = name_rc_;
        if (tagline) {
            Font tag_f(face_text(), D(15), FontStyleRegular, UnitPixel);
            // Red only because something is wrong.
            draw_line(g,
                      mood == Mood::Fail ? L"AirPlay could not start. Open the log from the settings menu."
                                         : L"Ready to mirror your iPad or iPhone",
                      tag_f, x, bottom, col_w, mood == Mood::Fail ? t.red : t.body);
        }
    }

    if (steps) {
        // How to connect, read like a vitals panel: three large numerals with their label beneath, separated by
        // hairline rules rather than boxed in cards.
        Font num_f(face_ui(), D(30), Gdiplus::FontStyleBold, UnitPixel);
        Font lab_f(face_text(), D(12), FontStyleRegular, UnitPixel);
        const std::wstring labels[3] = {L"Open Control Center", L"Tap Screen Mirroring", L"Choose " + view.name};
        float lw[3], total = 0;
        const float pad = D(22);
        for (int i = 0; i < 3; ++i) {
            lw[i] = (std::max)(width_of(g, labels[i], lab_f), D(24));
            total += lw[i] + (i ? pad * 2 : pad);
        }
        float shrink = total > col_w ? col_w / total : 1.f;
        float cx = x;
        SolidBrush rule(t.rule);
        for (int i = 0; i < 3; ++i) {
            if (i) {
                cx += pad * shrink;
                g.FillRectangle(&rule, cx, steps_y + D(4), 1.f, steps_h - D(8));
                cx += pad * shrink;
            }
            float cwid = lw[i] * shrink;
            draw_line(g, std::wstring(1, (wchar_t) (L'1' + i)), num_f, cx, steps_y + D(32), cwid + D(30), t.ink);
            draw_line(g, labels[i], lab_f, cx, steps_y + D(52), cwid, t.label);
            cx += cwid;
        }
    }

    if (controls) {
        // Rename | Full Screen, Always on Top, Require PIN | Laser: flat buttons on the panel tone with hairline
        // borders; on fills with ink; the laser on is red, because it is live.
        const int kN = 5;
        const wchar_t *labels[kN] = {L"Rename", L"Full Screen", L"Always on Top", L"Require PIN", L"Laser"};
        bool on[kN] = {false, view.fullscreen, view.always_on_top, view.require_pin, view.laser};
        Font btn_f(face_strong(), D(13), FontStyleRegular, UnitPixel);
        const float gap = D(8), split = D(18), icon_s = D(16), icon_gap = D(8);
        float label_w[kN];
        for (int i = 0; i < kN; ++i) {
            label_w[i] = width_of(g, labels[i], btn_f);
        }
        int mode = 0; // icons and words; words (the laser keeps its icon); round icon buttons
        auto button_w = [&](int i, int md) {
            if (md == 2) {
                return row_h;
            }
            float pad = md == 0 ? D(14) : D(10);
            return pad * 2 + (md == 0 || i == 4 ? icon_s + icon_gap : 0) + label_w[i];
        };
        auto row_width = [&](int md) {
            float tw = gap * 2 + split * 2;
            for (int i = 0; i < kN; ++i) {
                tw += button_w(i, md);
            }
            return tw;
        };
        while (mode < 2 && row_width(mode) > col_w) {
            ++mode;
        }
        float bx = x;
        const float rad = D(6);
        for (int i = 0; i < kN; ++i) {
            float bw = button_w(i, mode);
            RectF br(bx, row_y, bw, row_h);
            bool hot = hover == (int) UiHit::Rename + i;
            Color ink = t.ink;
            if (i == 4 && on[i]) {
                fill_round(g, br, rad, t.red);
                ink = Color(255, 255, 255, 255);
            } else if (on[i]) {
                fill_round(g, br, rad, t.on_fill);
                ink = t.on_ink;
            } else if (i == 0) {
                if (hot) {
                    fill_round(g, br, rad, t.panel);
                }
                draw_round(g, br, rad, hot ? t.ink : t.rule, D(1));
            } else {
                fill_round(g, br, rad, t.panel);
                draw_round(g, br, rad, hot ? t.ink : t.rule, D(1));
            }
            float pad = mode == 0 ? D(14) : D(10);
            float cx = br.X + pad;
            if (mode != 1 || i == 4) {
                if (mode == 2) {
                    cx = br.X + (bw - icon_s) * 0.5f;
                }
                RectF ib(cx, row_y + (row_h - icon_s) * 0.5f, icon_s, icon_s);
                float sw = D(1.6f);
                if (i == 0) {
                    icon_pencil(g, ib, ink, sw);
                } else if (i == 1) {
                    icon_expand(g, ib, ink, sw);
                } else if (i == 2) {
                    icon_pin(g, ib, ink, sw);
                } else if (i == 3) {
                    icon_lock(g, ib, ink, sw);
                } else {
                    icon_laser(g, ib, ink, sw); // red only once it is on
                }
                cx += icon_s + icon_gap;
            }
            if (mode != 2) {
                draw_line(g, labels[i], btn_f, cx, row_y + row_h * 0.5f + D(13) * 0.35f, label_w[i] + 2, ink);
            }
            btn_rc_[i] = {(LONG) br.X, (LONG) br.Y, (LONG) br.GetRight(), (LONG) br.GetBottom()};
            bx += bw + (i == 0 || i == 3 ? split : gap);
        }
    }

    // What the animation timer repaints, each on its own: the state dot with its halo, and the floating logo.
    RECT all = {0, 0, w, h};
    anim_rc_[0] = anim_rc_[1] = {};
    if (breathe_ && dot_r_ > 0) {
        float e = dot_r_ * 2.f + D(2);
        RECT a = {(LONG) (dot_x_ - e), (LONG) (dot_y_ - e), (LONG) (dot_x_ + e) + 1, (LONG) (dot_y_ + e) + 1};
        IntersectRect(&anim_rc_[0], &a, &all);
    }
    if (float_logo_) {
        RECT l = {(LONG) (logo_x_ - D(2)), (LONG) (logo_y_ - D(8)), (LONG) (logo_x_ + logo_s_ + D(2)) + 1,
                  (LONG) (logo_y_ + logo_s_ + D(8)) + 1};
        IntersectRect(&anim_rc_[1], &l, &all);
    }
    animating_ = !IsRectEmpty(&anim_rc_[0]) || !IsRectEmpty(&anim_rc_[1]);
}

UiHit ShellUi::hit_test(POINT pt) const {
    if (PtInRect(&name_rc_, pt)) {
        return UiHit::Name;
    }
    static const UiHit order[6] = {UiHit::Rename, UiHit::Fullscreen, UiHit::Topmost,
                                   UiHit::Pin,    UiHit::Laser,      UiHit::Studio};
    for (int i = 0; i < 6; ++i) {
        if (PtInRect(&btn_rc_[i], pt)) {
            return order[i];
        }
    }
    if (PtInRect(&dark_rc_, pt)) {
        return UiHit::Dark;
    }
    if (PtInRect(&update_rc_, pt)) {
        return UiHit::Update;
    }
    return UiHit::None;
}

bool ShellUi::cursor_hand(UiHit hit) const {
    return hit != UiHit::None;
}

} // namespace airscreen
