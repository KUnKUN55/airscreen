/* Magnifier and spotlight: two more pointer tools beside the laser. Both are layered topmost windows that students
 * see whenever a whole display is shared, and that never steal clicks once they are up.
 *
 * The magnifier copies what is under the mouse straight from the screen (GDI), scales it up and draws it as a
 * round lens beside the pointer: never over the area it copies, so it never magnifies itself. */

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellscalingapi.h>

#include "pointer_tools.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "msimg32.lib")

namespace airscreen {
namespace {

const wchar_t kLensClass[] = L"AirScreenMagnifier";
const wchar_t kSpotClass[] = L"AirScreenSpotlight";
const UINT_PTR kTimer = 1;
const UINT WM_LENS_SHOW = WM_APP + 40; // wParam: show
const int kLensDip[] = {200, 300, 420};

UINT dpi_at(POINT p) {
    UINT x = 96, y = 96;
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y)) || !x) {
        x = 96;
    }
    return x;
}

void register_class(HINSTANCE inst, const wchar_t *name, WNDPROC proc, LPCWSTR cursor) {
    WNDCLASSEXW wc = {sizeof(wc)};
    if (GetClassInfoExW(inst, name, &wc)) {
        return;
    }
    wc = {sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = name;
    wc.hCursor = LoadCursorW(nullptr, cursor);
    RegisterClassExW(&wc);
}

} // namespace

Magnifier *Magnifier::self_ = nullptr;

void Magnifier::set_style(int zoom_pct, int size) {
    zoom_ = std::clamp(zoom_pct, 150, 400);
    size_ = std::clamp(size, 0, 2);
}

bool Magnifier::create(HINSTANCE inst) {
    if (hwnd_) {
        return true;
    }
    inst_ = inst;
    register_class(inst, kLensClass, proc, IDC_ARROW);
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kLensClass, L"AirScreen magnifier", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, this);
    return hwnd_ != nullptr;
}

void Magnifier::show(bool on) {
    if (on == shown_ || (on && !create(inst_))) {
        return;
    }
    shown_ = on;
    if (on) {
        tick();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetTimer(hwnd_, kTimer, 15, nullptr);
    } else if (hwnd_) {
        KillTimer(hwnd_, kTimer);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void Magnifier::set_on(HINSTANCE inst, bool on) {
    inst_ = inst;
    locked_ = on;
    show(locked_ || holding_);
}

void Magnifier::set_armed(HINSTANCE inst, bool armed) {
    inst_ = inst;
    if (armed && !hook_) {
        if (!create(inst)) {
            return;
        }
        self_ = this;
        hook_ = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, inst, 0);
    } else if (!armed && hook_) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
        holding_ = false;
        show(locked_);
    }
}

LRESULT CALLBACK Magnifier::mouse_hook(int code, WPARAM wp, LPARAM lp) {
    Magnifier *m = self_;
    if (code == HC_ACTION && m && m->hook_ && m->hwnd_) {
        auto *info = (MSLLHOOKSTRUCT *) lp;
        bool injected = (info->flags & LLMHF_INJECTED) != 0;
        if (!injected) {
            switch (wp) {
            case WM_MBUTTONDOWN:
                m->holding_ = true;
                PostMessageW(m->hwnd_, WM_LENS_SHOW, 1, 0);
                return 1; // the middle click is the zoom button while armed
            case WM_MBUTTONUP:
                m->holding_ = false;
                PostMessageW(m->hwnd_, WM_LENS_SHOW, 0, 0);
                return 1;
            case WM_MOUSEWHEEL:
                if (m->holding_ || m->shown_) {
                    if (m->holding_ || ((GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000))) {
                        short delta = (short) HIWORD(info->mouseData);
                        m->zoom_ = std::clamp(m->zoom_ + (delta > 0 ? 25 : -25), 150, 400);
                        return 1; // the wheel zooms rather than scrolling the page underneath
                    }
                }
                break;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void Magnifier::destroy() {
    if (hook_) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
    }
    if (self_ == this) {
        self_ = nullptr;
    }
    locked_ = holding_ = shown_ = false;
    if (hwnd_) {
        KillTimer(hwnd_, kTimer);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (dc_) {
        SelectObject(dc_, old_);
        DeleteDC(dc_);
        dc_ = nullptr;
    }
    if (bmp_) {
        DeleteObject(bmp_);
        bmp_ = nullptr;
    }
    if (grab_dc_) {
        SelectObject(grab_dc_, grab_old_);
        DeleteDC(grab_dc_);
        grab_dc_ = nullptr;
    }
    if (grab_bmp_) {
        DeleteObject(grab_bmp_);
        grab_bmp_ = nullptr;
    }
    bits_ = nullptr;
    buf_w_ = buf_h_ = grab_w_ = grab_h_ = 0;
}

LRESULT CALLBACK Magnifier::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) ((CREATESTRUCTW *) lp)->lpCreateParams);
    }
    auto *self = (Magnifier *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_TIMER:
        if (self && wp == kTimer) {
            self->tick();
        }
        return 0;
    case WM_LENS_SHOW:
        if (self) {
            self->show(self->locked_ || self->holding_);
        }
        return 0;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool Magnifier::ensure_buffer(int w, int h) {
    if (bits_ && w == buf_w_ && h == buf_h_) {
        return true;
    }
    if (dc_) {
        SelectObject(dc_, old_);
        DeleteDC(dc_);
        dc_ = nullptr;
    }
    if (bmp_) {
        DeleteObject(bmp_);
        bmp_ = nullptr;
    }
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    dc_ = CreateCompatibleDC(screen);
    bmp_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!dc_ || !bmp_) {
        bits_ = nullptr;
        return false;
    }
    old_ = SelectObject(dc_, bmp_);
    buf_w_ = w;
    buf_h_ = h;
    return true;
}

void Magnifier::tick() {
    if (!hwnd_) {
        return;
    }
    POINT p;
    if (!GetCursorPos(&p)) {
        return;
    }
    UINT dpi = dpi_at(p);
    int d = MulDiv(kLensDip[size_], (int) dpi, 96) & ~1; // lens diameter
    int ring = (std::max)(3, MulDiv(4, (int) dpi, 96));
    int pad = 2;
    int full = d + pad * 2;
    if (!ensure_buffer(full, full)) {
        return;
    }
    int src = (std::max)(8, d * 100 / zoom_);

    // What is under the lens, at 1:1, then scaled up into the lens.
    HDC screen = GetDC(nullptr);
    if (!grab_dc_ || grab_w_ < src || grab_h_ < src) {
        if (grab_dc_) {
            SelectObject(grab_dc_, grab_old_);
            DeleteDC(grab_dc_);
        }
        if (grab_bmp_) {
            DeleteObject(grab_bmp_);
        }
        grab_w_ = grab_h_ = (std::max)(src, 64) + 64;
        grab_dc_ = CreateCompatibleDC(screen);
        grab_bmp_ = CreateCompatibleBitmap(screen, grab_w_, grab_h_);
        grab_old_ = SelectObject(grab_dc_, grab_bmp_);
    }
    BitBlt(grab_dc_, 0, 0, src, src, screen, p.x - src / 2, p.y - src / 2, SRCCOPY);
    ReleaseDC(nullptr, screen);
    SetStretchBltMode(dc_, HALFTONE);
    SetBrushOrgEx(dc_, 0, 0, nullptr);
    StretchBlt(dc_, pad, pad, d, d, grab_dc_, 0, 0, src, src, SRCCOPY);

    // The pointer, magnified too, where it really is.
    CURSORINFO ci = {sizeof(ci)};
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
        ICONINFO ii = {};
        if (GetIconInfo(ci.hCursor, &ii)) {
            BITMAP bm = {};
            GetObject(ii.hbmMask, sizeof(bm), &bm);
            int cw = bm.bmWidth, ch = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
            float z = (float) d / (float) src;
            int x = pad + d / 2 - (int) std::lround((float) ii.xHotspot * z);
            int y = pad + d / 2 - (int) std::lround((float) ii.yHotspot * z);
            DrawIconEx(dc_, x, y, ci.hCursor, (int) std::lround(cw * z), (int) std::lround(ch * z), 0, nullptr, DI_NORMAL);
            if (ii.hbmMask) {
                DeleteObject(ii.hbmMask);
            }
            if (ii.hbmColor) {
                DeleteObject(ii.hbmColor);
            }
        }
    }

    // Round it off: opaque inside, a dark ring with a thin light edge (visible on any background), clear outside.
    auto *px = (uint32_t *) bits_;
    const float c = (float) full / 2.f, r_out = (float) d / 2.f, r_in = r_out - (float) ring;
    for (int y = 0; y < full; ++y) {
        float dy = (float) y + 0.5f - c;
        for (int x = 0; x < full; ++x) {
            float dx = (float) x + 0.5f - c;
            float dist = std::sqrt(dx * dx + dy * dy);
            uint32_t &v = px[(size_t) y * full + x];
            if (dist >= r_out + 0.5f) {
                v = 0;
                continue;
            }
            float a = std::clamp(r_out + 0.5f - dist, 0.f, 1.f); // anti-aliased outer edge
            uint32_t rgb;
            if (dist > r_out - 1.5f) {
                rgb = 0xffffff; // the light edge
            } else if (dist > r_in) {
                rgb = 0x14213d; // the dark ring (navy)
            } else {
                rgb = v & 0xffffff; // the magnified picture
                float inner = std::clamp(r_in + 0.5f - dist, 0.f, 1.f);
                if (inner < 1.f) {
                    uint32_t ringc = 0x14213d;
                    auto mix = [&](int sh) {
                        float a1 = (float) ((rgb >> sh) & 255), a2 = (float) ((ringc >> sh) & 255);
                        return (uint32_t) std::lround(a1 * inner + a2 * (1 - inner)) << sh;
                    };
                    rgb = mix(16) | mix(8) | mix(0);
                }
            }
            uint32_t al = (uint32_t) std::lround(a * 255.f);
            uint32_t r = ((rgb >> 16) & 255) * al / 255, g = ((rgb >> 8) & 255) * al / 255, b = (rgb & 255) * al / 255;
            v = (al << 24) | (r << 16) | (g << 8) | b;
        }
    }
    // The lens sits beside the pointer (above and to the right, flipped near the screen's edges), never over the
    // area it copies: a screen copy includes layered windows on current Windows, so a lens on top of its own
    // source would magnify itself. Beside it, the spot being pointed at also stays in view.
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    int off = src / 2 + MulDiv(18, (int) dpi, 96) + full / 2;
    int cx = p.x + off, cy = p.y - off;
    if (cx + full / 2 > mi.rcMonitor.right) {
        cx = p.x - off;
    }
    if (cy - full / 2 < mi.rcMonitor.top) {
        cy = p.y + off;
    }
    POINT pos = {cx - full / 2, cy - full / 2};
    SIZE size = {full, full};
    POINT zero = {0, 0};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dc_, &zero, 0, &bf, ULW_ALPHA);
}

// ---- Spotlight ----

void Spotlight::set_dim(int percent) {
    dim_ = std::clamp(percent, 20, 95);
    if (hwnd_) {
        redraw();
    }
}

void Spotlight::choose(HINSTANCE inst) {
    off();
    register_class(inst, kSpotClass, proc, IDC_CROSS);
    POINT p;
    GetCursorPos(&p);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    mon_ = mi.rcMonitor;
    int w = mon_.right - mon_.left, h = mon_.bottom - mon_.top;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    dc_ = CreateCompatibleDC(screen);
    bmp_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!dc_ || !bmp_) {
        off();
        return;
    }
    old_ = SelectObject(dc_, bmp_);
    // Not click-through yet: the next drag chooses the area.
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kSpotClass, L"AirScreen spotlight",
                            WS_POPUP, mon_.left, mon_.top, w, h, nullptr, nullptr, inst, this);
    if (!hwnd_) {
        off();
        return;
    }
    choosing_ = true;
    dragging_ = false;
    SetRectEmpty(&hole_);
    redraw();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
}

void Spotlight::off() {
    choosing_ = dragging_ = false;
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    if (dc_) {
        SelectObject(dc_, old_);
        DeleteDC(dc_);
        dc_ = nullptr;
    }
    if (bmp_) {
        DeleteObject(bmp_);
        bmp_ = nullptr;
    }
    bits_ = nullptr;
}

void Spotlight::redraw() {
    if (!hwnd_ || !bits_) {
        return;
    }
    using namespace Gdiplus;
    int w = mon_.right - mon_.left, h = mon_.bottom - mon_.top;
    Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *) bits_);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    BYTE a = (BYTE) (dim_ * 255 / 100);
    if (choosing_ && IsRectEmpty(&hole_)) {
        a = (BYTE) (a / 2); // lighter while choosing, so what is to be picked can still be read
    }
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.Clear(Color(a, 0, 0, 0));
    UINT dpi = 96;
    {
        POINT c = {(mon_.left + mon_.right) / 2, (mon_.top + mon_.bottom) / 2};
        dpi = dpi_at(c);
    }
    float k = (float) dpi / 96.f;
    if (!IsRectEmpty(&hole_)) {
        SolidBrush clear(Color(0, 0, 0, 0));
        RectF r((REAL) hole_.left, (REAL) hole_.top, (REAL) (hole_.right - hole_.left), (REAL) (hole_.bottom - hole_.top));
        g.FillRectangle(&clear, r);
        g.SetCompositingMode(CompositingModeSourceOver);
        Pen edge(Color(230, 255, 255, 255), 2.f * k);
        g.DrawRectangle(&edge, r);
    }
    if (choosing_) {
        g.SetCompositingMode(CompositingModeSourceOver);
        const wchar_t *hint = L"Drag around what students should look at   ·   Esc or right-click cancels";
        FontFamily fam(L"Segoe UI");
        Font font(&fam, 15.f * k, FontStyleBold, UnitPixel);
        RectF box;
        g.MeasureString(hint, -1, &font, PointF(0, 0), &box);
        float pw = box.Width + 32 * k, ph = box.Height + 16 * k;
        RectF plate((REAL) w / 2 - pw / 2, 28 * k, pw, ph);
        SolidBrush back(Color(235, 20, 33, 61));
        g.FillRectangle(&back, plate);
        SolidBrush ink(Color(255, 255, 255, 255));
        g.DrawString(hint, -1, &font, PointF(plate.X + 16 * k, plate.Y + 8 * k), &ink);
    }
    POINT pos = {mon_.left, mon_.top};
    SIZE size = {w, h};
    POINT zero = {0, 0};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dc_, &zero, 0, &bf, ULW_ALPHA);
}

LRESULT CALLBACK Spotlight::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) ((CREATESTRUCTW *) lp)->lpCreateParams);
    }
    auto *self = (Spotlight *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!self || self->hwnd_ != hwnd) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case WM_NCHITTEST:
        return self->choosing_ ? HTCLIENT : HTTRANSPARENT;
    case WM_LBUTTONDOWN:
        if (self->choosing_) {
            self->dragging_ = true;
            self->a_ = self->b_ = {(short) LOWORD(lp), (short) HIWORD(lp)};
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (self->dragging_) {
            self->b_ = {(short) LOWORD(lp), (short) HIWORD(lp)};
            self->hole_ = {(std::min)(self->a_.x, self->b_.x), (std::min)(self->a_.y, self->b_.y),
                           (std::max)(self->a_.x, self->b_.x), (std::max)(self->a_.y, self->b_.y)};
            self->redraw();
        }
        return 0;
    case WM_LBUTTONUP:
        if (self->dragging_) {
            self->dragging_ = false;
            ReleaseCapture();
            RECT r = self->hole_;
            if (r.right - r.left < 12 || r.bottom - r.top < 12) {
                self->off(); // a click, not a drag: nothing to light up
                return 0;
            }
            // Chosen: from now on clicks go straight through to the apps underneath.
            self->choosing_ = false;
            SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
            self->redraw();
        }
        return 0;
    case WM_RBUTTONUP:
        if (self->choosing_) {
            self->off();
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            self->off();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (self->dragging_ && (HWND) lp != hwnd) {
            self->dragging_ = false;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace airscreen
