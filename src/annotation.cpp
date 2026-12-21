#include "annotation.h"

#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "gdiplus.lib")

namespace airscreen {
namespace {

const wchar_t kAnnotClass[] = L"AirScreenAnnotationOverlay";

void draw_stroke(Gdiplus::Graphics &g, const AnnotationTool tool, uint32_t argb, float width,
                 const std::vector<POINT> &pts) {
    if (pts.empty()) {
        return;
    }
    BYTE a = (BYTE) ((argb >> 24) & 0xFF);
    BYTE r = (BYTE) ((argb >> 16) & 0xFF);
    BYTE gr = (BYTE) ((argb >> 8) & 0xFF);
    BYTE b = (BYTE) (argb & 0xFF);
    if (tool == AnnotationTool::Highlighter) {
        a = 105;
        width *= 3.4f;
    }
    Gdiplus::Color col(a, r, gr, b);
    Gdiplus::Pen pen(col, width);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);

    if (tool == AnnotationTool::Pen || tool == AnnotationTool::Highlighter) {
        if (pts.size() == 1) {
            Gdiplus::SolidBrush br(col);
            g.FillEllipse(&br, pts[0].x - width * 0.5f, pts[0].y - width * 0.5f, width, width);
            return;
        }
        std::vector<Gdiplus::PointF> gpts;
        gpts.reserve(pts.size());
        for (const auto &p : pts) {
            gpts.emplace_back((float) p.x, (float) p.y);
        }
        g.DrawLines(&pen, gpts.data(), (INT) gpts.size());
        return;
    }

    POINT p0 = pts.front();
    POINT p1 = pts.back();
    float x0 = (float) (std::min)(p0.x, p1.x);
    float y0 = (float) (std::min)(p0.y, p1.y);
    float w = (float) std::abs(p1.x - p0.x);
    float h = (float) std::abs(p1.y - p0.y);

    if (tool == AnnotationTool::Rectangle) {
        g.DrawRectangle(&pen, x0, y0, w, h);
    } else if (tool == AnnotationTool::Circle) {
        g.DrawEllipse(&pen, x0, y0, w, h);
    } else if (tool == AnnotationTool::Arrow) {
        g.DrawLine(&pen, (float) p0.x, (float) p0.y, (float) p1.x, (float) p1.y);
        float dx = (float) (p1.x - p0.x);
        float dy = (float) (p1.y - p0.y);
        float len = std::sqrt(dx * dx + dy * dy);
        if (len > 6.0f) {
            float ux = dx / len, uy = dy / len;
            float head = (std::max)(14.0f, width * 3.5f);
            float spread = head * 0.48f;
            Gdiplus::PointF tip((float) p1.x, (float) p1.y);
            Gdiplus::PointF left(p1.x - ux * head - uy * spread, p1.y - uy * head + ux * spread);
            Gdiplus::PointF right(p1.x - ux * head + uy * spread, p1.y - uy * head - ux * spread);
            g.DrawLine(&pen, tip, left);
            g.DrawLine(&pen, tip, right);
        }
    }
}

} // namespace

bool AnnotationOverlay::create(HINSTANCE inst) {
    if (hwnd_) {
        return true;
    }
    WNDCLASSEXW wc = {sizeof(wc)};
    if (!GetClassInfoExW(inst, kAnnotClass, &wc)) {
        wc = {sizeof(wc)};
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.lpszClassName = kAnnotClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        RegisterClassExW(&wc);
    }
    POINT cur = {};
    GetCursorPos(&cur);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST), &mi);
    mon_ = mi.rcMonitor;
    int w = mon_.right - mon_.left;
    int h = mon_.bottom - mon_.top;

    DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    hwnd_ = CreateWindowExW(ex, kAnnotClass, L"AirScreen Annotation", WS_POPUP, mon_.left, mon_.top, w, h, nullptr,
                            nullptr, inst, this);
    return hwnd_ != nullptr;
}

void AnnotationOverlay::set_active(HINSTANCE inst, bool on) {
    if (on == active_) {
        return;
    }
    if (on && !create(inst)) {
        return;
    }
    active_ = on;
    if (on) {
        POINT cur = {};
        GetCursorPos(&cur);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST), &mi);
        mon_ = mi.rcMonitor;
        SetWindowPos(hwnd_, HWND_TOPMOST, mon_.left, mon_.top, mon_.right - mon_.left, mon_.bottom - mon_.top,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE);
        set_drawing(true);
    } else if (hwnd_) {
        drawing_ = false;
        dragging_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void AnnotationOverlay::set_drawing(bool drawing) {
    drawing_ = drawing;
    if (!hwnd_) {
        return;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (drawing) {
        ex &= ~WS_EX_TRANSPARENT;
    } else {
        ex |= WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    redraw();
}

void AnnotationOverlay::undo() {
    if (!strokes_.empty()) {
        strokes_.pop_back();
        redraw();
    }
}

void AnnotationOverlay::clear() {
    strokes_.clear();
    current_.pts.clear();
    dragging_ = false;
    redraw();
}

void AnnotationOverlay::destroy() {
    active_ = false;
    drawing_ = false;
    dragging_ = false;
    strokes_.clear();
    if (hwnd_) {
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
    bits_ = nullptr;
    buf_w_ = buf_h_ = 0;
}

LRESULT CALLBACK AnnotationOverlay::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) ((CREATESTRUCTW *) lp)->lpCreateParams);
    }
    auto *self = (AnnotationOverlay *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    return self ? self->handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT AnnotationOverlay::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_LBUTTONDOWN:
        if (drawing_) {
            SetCapture(hwnd_);
            dragging_ = true;
            current_ = Stroke{tool_, color_, width_, {}};
            current_.pts.push_back({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            redraw();
        }
        return 0;
    case WM_MOUSEMOVE:
        if (dragging_) {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (tool_ == AnnotationTool::Pen || tool_ == AnnotationTool::Highlighter) {
                current_.pts.push_back(pt);
            } else if (current_.pts.size() == 1) {
                current_.pts.push_back(pt);
            } else if (current_.pts.size() >= 2) {
                current_.pts.back() = pt;
            }
            redraw();
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_) {
            ReleaseCapture();
            dragging_ = false;
            if (!current_.pts.empty()) {
                strokes_.push_back(std::move(current_));
            }
            current_.pts.clear();
            redraw();
        }
        return 0;
    case WM_RBUTTONUP:
        // Right-click exits drawing capture (keeps annotations visible in click-through mode).
        set_drawing(false);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            set_drawing(false);
            return 0;
        }
        if (wp == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            undo();
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void AnnotationOverlay::redraw() {
    if (!hwnd_ || !active_) {
        return;
    }
    int w = mon_.right - mon_.left;
    int h = mon_.bottom - mon_.top;
    if (w <= 0 || h <= 0) {
        return;
    }
    if (!bits_ || w != buf_w_ || h != buf_h_) {
        if (!dc_) {
            dc_ = CreateCompatibleDC(nullptr);
        }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) {
            return;
        }
        if (bmp_) {
            SelectObject(dc_, old_);
            DeleteObject(bmp_);
        }
        old_ = SelectObject(dc_, bmp);
        bmp_ = bmp;
        bits_ = bits;
        buf_w_ = w;
        buf_h_ = h;
    }

    // Minimal non-zero alpha (1/255) only while actively drawing so Windows routes mouse clicks to us;
    // completely transparent (0) while click-through.
    if (drawing_) {
        uint32_t *px = (uint32_t *) bits_;
        std::fill(px, px + (size_t) w * (size_t) h, 0x01000000u);
    } else {
        memset(bits_, 0, (size_t) w * (size_t) h * 4);
    }

    {
        Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *) bits_);
        Gdiplus::Graphics g(&canvas);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        for (const auto &st : strokes_) {
            draw_stroke(g, st.tool, st.color, st.width, st.pts);
        }
        if (dragging_ && !current_.pts.empty()) {
            draw_stroke(g, current_.tool, current_.color, current_.width, current_.pts);
        }
        // Subtle 2px perimeter indicator only while actively drawing so the teacher knows mouse is in Draw Mode.
        if (drawing_) {
            Gdiplus::Pen border(Gdiplus::Color(160, 37, 99, 235), 3.0f);
            g.DrawRectangle(&border, 1.5f, 1.5f, (float) w - 3.0f, (float) h - 3.0f);
        }
        g.Flush(Gdiplus::FlushIntentionSync);
    }
    GdiFlush();

    POINT dst = {mon_.left, mon_.top};
    SIZE sz = {w, h};
    POINT src = {0, 0};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, nullptr, &dst, &sz, dc_, &src, 0, &bf, ULW_ALPHA);
}

} // namespace airscreen
