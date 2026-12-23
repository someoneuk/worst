// Worst - reusable native Win32 window shell (C only).
//
// Handles the parts every Worst window needs, so app code only supplies a
// layout callback and a paint callback:
//   * borderless window with a dark custom frame (no white system chrome)
//   * subtle rounded corners, square when maximized
//   * flicker-free resizing: no CS_HREDRAW/CS_VREDRAW invalidations, one
//     synchronized child layout per size step, double-buffered paint, and a
//     window region that is kept in sync while dragging (Win10)
//   * resize borders, caption drag area, min/max tracking
//   * a pixel scroll model (UiScroll) and owner-drawn button strips (UiHotBar)
//     that work inside scrolled content without child-window clipping.
//
// Usage:
//   static UiShell g_shell;
//   ui_shell_init(&g_shell, 620, 400, 42, 24, on_layout, on_paint, NULL);
//   ui_shell_register(&g_shell, inst, APP_CLASS, main_wndproc, icon);
//   HWND hwnd = ui_shell_create(&g_shell, inst, APP_CLASS, L"Worst", 1000, 680, show);
//   ...
//   LRESULT CALLBACK main_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
//   {
//       LRESULT r;
//       if (ui_shell_proc(&g_shell, hwnd, msg, wp, lp, &r))
//           return r;
//       switch (msg) { ... }
//   }
#pragma once

#include "ui_common.h"

typedef struct UiShell UiShell;
typedef void (*UiShellLayoutFn)(UiShell* sh);
typedef void (*UiShellPaintFn)(UiShell* sh, HDC dc, const RECT* rc);

struct UiShell
{
    HWND hwnd;
    HINSTANCE inst;
    void* user;
    UiShellLayoutFn layout;
    UiShellPaintFn paint;
    int min_w;     // logical px, scaled at use time
    int min_h;     // logical px
    int caption_h; // logical px of draggable title area (0 disables)
    int corner;    // logical px corner diameter (0 = square)
    BOOL sizing;   // inside a live move/resize loop
    BOOL region_set;
};

void ui_shell_init(UiShell* sh, int min_w, int min_h, int caption_h, int corner, UiShellLayoutFn layout,
                   UiShellPaintFn paint, void* user);
BOOL ui_shell_register(UiShell* sh, HINSTANCE inst, const wchar_t* cls, WNDPROC proc, HICON icon);
HWND ui_shell_create(UiShell* sh, HINSTANCE inst, const wchar_t* cls, const wchar_t* title, int w, int h, int show);
BOOL ui_shell_proc(UiShell* sh, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT* out);
void ui_shell_layout(UiShell* sh);
void ui_shell_round(UiShell* sh);
BOOL ui_shell_sizing(const UiShell* sh);
DWORD ui_shell_style(void);

// ---------------------------------------------------------------------------
// UiScroll: pixel scroll state for a viewport inside the client area.
// offset is always in [0, max]; stick_bottom pins to the end (log views).
// ---------------------------------------------------------------------------
typedef struct UiScroll
{
    int content_h;
    int view_h;
    int offset;
    int step;
    BOOL stick_bottom;
    BOOL dragging;
    RECT drag_view;
    int drag_off;
    int hot; // 0 none, 1 track, 2 thumb
} UiScroll;

void ui_scroll_init(UiScroll* s, int step, BOOL stick_bottom);
BOOL ui_scroll_update(UiScroll* s, int content_h, int view_h);
int ui_scroll_max(const UiScroll* s);
BOOL ui_scroll_by(UiScroll* s, int dy);
BOOL ui_scroll_wheel(UiScroll* s, int delta);
void ui_scroll_reset(UiScroll* s);
int ui_scroll_gutter(void);
void ui_scroll_paint(const UiScroll* s, HDC dc, const RECT* view);
int ui_scroll_hit(UiScroll* s, const RECT* view, POINT pt);
BOOL ui_scroll_mouse(HWND hwnd, UiScroll* s, const RECT* view, UINT msg, POINT pt);

// ---------------------------------------------------------------------------
// UiHotBar: owner-drawn buttons drawn on top of the parent (no child HWNDs).
// Buttons can sit anywhere inside scrolled content; only add the ones that are
// fully visible in the current viewport.
// ---------------------------------------------------------------------------
#define UI_HOT_MAX 24

typedef struct UiHotBtn
{
    RECT rc;
    int id;
    int style;
    int enabled;
    int icon; // UiIcon; 0 = paint the label instead
    wchar_t label[64];
} UiHotBtn;

typedef struct UiHotBar
{
    UiHotBtn items[UI_HOT_MAX];
    int count;
    int hot;
    int down;
} UiHotBar;

void ui_hot_reset(UiHotBar* bar);
void ui_hot_add(UiHotBar* bar, int id, const wchar_t* label, int style, RECT rc, BOOL enabled);
void ui_hot_add_icon(UiHotBar* bar, int id, const wchar_t* label, int style, RECT rc, BOOL enabled, int icon);
void ui_hot_paint(const UiHotBar* bar, HDC dc);
int ui_hot_hit(UiHotBar* bar, POINT pt);
int ui_hot_mouse(HWND hwnd, UiHotBar* bar, UINT msg, POINT pt);
BOOL ui_hot_busy(const UiHotBar* bar);
