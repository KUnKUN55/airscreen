#pragma once

#include <windows.h>
#include <cstdint>
#include <vector>

namespace airscreen {

// A magnifying lens that follows the mouse over any display (beside the pointer, showing what is under it), for showing students small things up close: a digit
// in a sum, a chemical formula, a line of code. Like the laser it is a click-through window that never takes
// focus and is never hidden from capture, so students see it whenever a whole display is shared.
//
// Two ways to use it: turned on (button, menu or Ctrl+Alt+Z) the lens stays up and follows the mouse; or, with
// "hold to zoom" armed, it shows only while the middle mouse button (the wheel) is held down, and the wheel
// changes how close it zooms. Both work while another app is in front.
class Magnifier {
public:
    ~Magnifier() { destroy(); }
    void set_style(int zoom_pct, int size); // 150..400; lens 0 small, 1 medium, 2 large
    // The lens up, following the mouse, until turned off.
    void set_on(HINSTANCE inst, bool on);
    bool on() const { return locked_; }
    // Hold-to-zoom: the middle mouse button shows the lens while it is held (the button's click is kept from
    // other apps only while this is armed).
    void set_armed(HINSTANCE inst, bool armed);
    bool armed() const { return hook_ != nullptr; }
    int zoom_pct() const { return zoom_; }
    void destroy();

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK mouse_hook(int code, WPARAM wp, LPARAM lp);
    bool create(HINSTANCE inst);
    void show(bool on);
    void tick();
    bool ensure_buffer(int w, int h);

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    HHOOK hook_ = nullptr;
    bool locked_ = false;  // turned on
    bool holding_ = false; // the middle button is down while armed
    bool shown_ = false;
    int zoom_ = 200;
    int size_ = 1;
    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    void *bits_ = nullptr;
    int buf_w_ = 0, buf_h_ = 0;
    HDC grab_dc_ = nullptr; // what is under the lens, at 1:1
    HBITMAP grab_bmp_ = nullptr;
    HGDIOBJ grab_old_ = nullptr;
    int grab_w_ = 0, grab_h_ = 0;
    static Magnifier *self_; // for the mouse hook
};

// Spotlight: everything on one display darkens except an area the teacher drags out, so students look at one
// thing (a question on a worksheet, one cell of a table). Choosing the area takes the mouse for a moment; after
// that clicks go straight through to the apps underneath. Esc or right-click while choosing cancels.
class Spotlight {
public:
    ~Spotlight() { destroy(); }
    void set_dim(int percent); // 20..95, how dark the rest goes
    // Starts choosing an area on the display under the mouse; the spotlight goes on when the mouse is let go.
    void choose(HINSTANCE inst);
    void off();
    bool on() const { return hwnd_ != nullptr; }
    bool choosing() const { return choosing_; }
    void destroy() { off(); }

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void redraw();

    HWND hwnd_ = nullptr;
    bool choosing_ = false;
    bool dragging_ = false;
    RECT mon_{};  // the display, screen pixels
    POINT a_{}, b_{}; // the area's corners, client pixels
    RECT hole_{}; // the lit area, client pixels; empty while choosing before a drag
    int dim_ = 70;
    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    void *bits_ = nullptr;
};

} // namespace airscreen
