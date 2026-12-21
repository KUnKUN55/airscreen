#pragma once

#include <windows.h>
#include <cstdint>
#include <vector>

namespace airscreen {

enum class AnnotationTool {
    Pen = 0,
    Highlighter = 1,
    Arrow = 2,
    Rectangle = 3,
    Circle = 4,
};

// Full-display transparent annotation overlay for live teaching & presentations.
// Supports Pen, Highlighter, Arrow, Rectangle, Circle, Undo, Clear, and Click-Through mode.
// Never excluded from screen capture so students see annotations in shared screens and recordings.
class AnnotationOverlay {
public:
    ~AnnotationOverlay() { destroy(); }

    void set_tool(AnnotationTool tool) { tool_ = tool; }
    AnnotationTool tool() const { return tool_; }
    void set_color(uint32_t argb) { color_ = argb; }
    uint32_t color() const { return color_; }
    void set_size(float px) { width_ = px < 2.0f ? 2.0f : (px > 32.0f ? 32.0f : px); }
    float size() const { return width_; }

    // Turn the overlay on/off. When `drawing` is true, mouse drags draw; when false, clicks pass through
    // while existing drawings stay visible on screen.
    void set_active(HINSTANCE inst, bool on);
    bool active() const { return active_; }
    void set_drawing(bool drawing);
    bool drawing() const { return drawing_; }

    void undo();
    void clear();
    bool has_strokes() const { return !strokes_.empty(); }
    void destroy();

private:
    struct Stroke {
        AnnotationTool tool = AnnotationTool::Pen;
        uint32_t color = 0xFFE53935;
        float width = 4.0f;
        std::vector<POINT> pts; // monitor-client coordinates
    };

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    bool create(HINSTANCE inst);
    void redraw();

    HWND hwnd_ = nullptr;
    bool active_ = false;
    bool drawing_ = false;
    bool dragging_ = false;
    RECT mon_{};

    AnnotationTool tool_ = AnnotationTool::Pen;
    uint32_t color_ = 0xFFE53935; // clean crimson
    float width_ = 4.0f;

    std::vector<Stroke> strokes_;
    Stroke current_;

    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    void *bits_ = nullptr;
    int buf_w_ = 0, buf_h_ = 0;
};

} // namespace airscreen
