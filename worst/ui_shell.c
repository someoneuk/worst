// Worst - reusable native Win32 window shell. See ui_shell.h for the contract.
#include "ui_shell.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <wchar.h>

#pragma comment(lib, "dwmapi.lib")

// Windows 11 DWM attributes; the calls simply fail on older builds, which then
// fall back to a window region (updated on every size step so it never clips).
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

// ---------------------------------------------------------------------------
// Shell
// ---------------------------------------------------------------------------
DWORD ui_shell_style(void)
{
    // WS_CLIPCHILDREN keeps the parent from painting under child controls;
    // WS_CLIPSIBLINGS keeps children from painting over each other.
    return WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_SYSMENU;
}

void ui_shell_init(UiShell* sh, int min_w, int min_h, int caption_h, int corner, UiShellLayoutFn layout,
                   UiShellPaintFn paint, void* user)
{
    if (!sh)
        return;
    ZeroMemory(sh, sizeof(*sh));
    sh->min_w = min_w;
    sh->min_h = min_h;
    sh->caption_h = caption_h;
    sh->corner = corner;
    sh->layout = layout;
    sh->paint = paint;
    sh->user = user;
}

BOOL ui_shell_register(UiShell* sh, HINSTANCE inst, const wchar_t* cls, WNDPROC proc, HICON icon)
{
    (void)sh;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    // Deliberately no CS_HREDRAW / CS_VREDRAW: those invalidate the whole
    // client on every resize step, which is what made resizing flicker.
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hIcon = icon ? icon : LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = cls;
    return RegisterClassExW(&wc) != 0;
}

HWND ui_shell_create(UiShell* sh, HINSTANCE inst, const wchar_t* cls, const wchar_t* title, int w, int h, int show)
{
    if (!sh)
        return NULL;
    RECT work = {0, 0, 1366, 768};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int ww = work.right - work.left;
    const int wh = work.bottom - work.top;
    if (w > ww - 16)
        w = ww - 16;
    if (h > wh - 16)
        h = wh - 16;
    if (w < sh->min_w)
        w = sh->min_w;
    if (h < sh->min_h)
        h = sh->min_h;

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, cls, title, ui_shell_style(), CW_USEDEFAULT, CW_USEDEFAULT, w, h, NULL,
                                NULL, inst, NULL);
    if (!hwnd)
        return NULL;
    sh->hwnd = hwnd;
    sh->inst = inst;

    int x = work.left + (ww - w) / 2;
    int y = work.top + (wh - h) / 2;
    if (x < work.left)
        x = work.left;
    if (y < work.top)
        y = work.top;
    SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);

    ShowWindow(hwnd, show == SW_SHOWMINIMIZED ? SW_SHOWMINIMIZED : SW_SHOW);
    UpdateWindow(hwnd);
    return hwnd;
}

void ui_shell_layout(UiShell* sh)
{
    if (sh && sh->layout)
        sh->layout(sh);
}

BOOL ui_shell_sizing(const UiShell* sh)
{
    return sh && sh->sizing;
}

// Fills only the frame strips (outside the client rect) so restoring
// WS_THICKFRAME never brings back the white system border.
static void shell_paint_frame(HWND hwnd)
{
    HDC dc = GetWindowDC(hwnd);
    if (!dc)
        return;
    RECT wr, cr;
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    POINT p0 = {cr.left, cr.top}, p1 = {cr.right, cr.bottom};
    ClientToScreen(hwnd, &p0);
    ClientToScreen(hwnd, &p1);
    const int W = wr.right - wr.left, H = wr.bottom - wr.top;
    const int x0 = p0.x - wr.left, y0 = p0.y - wr.top, x1 = p1.x - wr.left, y1 = p1.y - wr.top;
    RECT strips[4] = {{0, 0, W, y0}, {0, y1, W, H}, {0, y0, x0, y1}, {x1, y0, W, y1}};
    HBRUSH brush = CreateSolidBrush(C_BG);
    for (int i = 0; i < 4; ++i)
        FillRect(dc, &strips[i], brush);
    DeleteObject(brush);
    ReleaseDC(hwnd, dc);
}

static void shell_round(UiShell* sh, BOOL redraw)
{
    HWND hwnd = sh ? sh->hwnd : NULL;
    if (!hwnd)
        return;

    // Prefer DWM rounding (Win11): no region, so the window can never be
    // clipped while the user drags it bigger.
    int pref = (IsZoomed(hwnd) || sh->corner <= 0) ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref))))
    {
        if (sh->region_set)
        {
            SetWindowRgn(hwnd, NULL, TRUE);
            sh->region_set = FALSE;
        }
        return;
    }

    // Win10 fallback: keep the region in sync on every size step (with
    // bRedraw = FALSE while dragging) so growing the window is never clipped.
    if (IsZoomed(hwnd) || sh->corner <= 0)
    {
        if (sh->region_set)
        {
            SetWindowRgn(hwnd, NULL, TRUE);
            sh->region_set = FALSE;
        }
        return;
    }
    RECT wr;
    GetWindowRect(hwnd, &wr);
    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0)
        return;
    const int d = ui_s(sh->corner);
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, d, d);
    if (rgn)
    {
        SetWindowRgn(hwnd, rgn, redraw);
        sh->region_set = TRUE;
    }
}

void ui_shell_round(UiShell* sh)
{
    shell_round(sh, TRUE);
}

BOOL ui_shell_proc(UiShell* sh, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT* out)
{
    if (out)
        *out = 0;
    if (!sh)
        return FALSE;
    if (hwnd)
        sh->hwnd = hwnd;

    switch (msg)
    {
    case WM_CREATE:
        // Dark DWM border (Win11); harmless failure on older builds.
        if (hwnd)
        {
            COLORREF border_color = C_BORDER;
            DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border_color, sizeof(border_color));
        }
        return FALSE; // let the app create its controls

    case WM_NCACTIVATE:
        // We paint our own frame; stop DefWindowProc drawing the system border.
        if (out)
            *out = TRUE;
        return TRUE;

    case WM_NCPAINT:
        shell_paint_frame(hwnd);
        return TRUE;

    case WM_ERASEBKGND:
        if (out)
            *out = 1;
        return TRUE;

    case WM_PAINT:
    {
        UiPaint p;
        ui_paint_begin(hwnd, &p);
        if (sh->paint)
            sh->paint(sh, p.dc, &p.rc);
        ui_paint_end(hwnd, &p);
        return TRUE;
    }

    case WM_ENTERSIZEMOVE:
        sh->sizing = TRUE;
        return TRUE;

    case WM_EXITSIZEMOVE:
        sh->sizing = FALSE;
        ui_shell_layout(sh);
        shell_round(sh, TRUE);
        InvalidateRect(hwnd, NULL, FALSE);
        return TRUE;

    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED)
        {
            // Lay children out on every step so content tracks the frame, and
            // repaint explicitly (no CS_HREDRAW means Windows won't do it).
            ui_shell_layout(sh);
            shell_round(sh, FALSE);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return TRUE;

    case WM_GETMINMAXINFO:
    {
        MINMAXINFO* mmi = (MINMAXINFO*)lparam;
        mmi->ptMinTrackSize.x = ui_s(sh->min_w);
        mmi->ptMinTrackSize.y = ui_s(sh->min_h);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        ZeroMemory(&mi, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (mon && GetMonitorInfoW(mon, &mi))
        {
            mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
        }
        return TRUE;
    }

    case WM_NCHITTEST:
    {
        if (IsZoomed(hwnd))
            return FALSE; // let DefWindowProc handle maximized windows
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        ScreenToClient(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int border = ui_s(6) + GetSystemMetrics(SM_CXSIZEFRAME);
        const BOOL left = pt.x >= -border && pt.x < border;
        const BOOL right = pt.x >= rc.right - border && pt.x <= rc.right + border;
        const BOOL top = pt.y >= -border && pt.y < border;
        const BOOL bottom = pt.y >= rc.bottom - border && pt.y <= rc.bottom + border;
        LRESULT hit = HTCLIENT;
        if (top && left)
            hit = HTTOPLEFT;
        else if (top && right)
            hit = HTTOPRIGHT;
        else if (bottom && left)
            hit = HTBOTTOMLEFT;
        else if (bottom && right)
            hit = HTBOTTOMRIGHT;
        else if (left)
            hit = HTLEFT;
        else if (right)
            hit = HTRIGHT;
        else if (top)
            hit = HTTOP;
        else if (bottom)
            hit = HTBOTTOM;
        else if (sh->caption_h > 0 && pt.y >= 0 && pt.y < ui_s(sh->caption_h) && pt.x >= 0 && pt.x < rc.right)
            hit = HTCAPTION;
        if (out)
            *out = hit;
        return TRUE;
    }

    default:
        break;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// UiScroll
// ---------------------------------------------------------------------------
void ui_scroll_init(UiScroll* s, int step, BOOL stick_bottom)
{
    if (!s)
        return;
    ZeroMemory(s, sizeof(*s));
    s->step = step > 0 ? step : 64;
    s->stick_bottom = stick_bottom;
}

int ui_scroll_max(const UiScroll* s)
{
    if (!s)
        return 0;
    const int m = s->content_h - s->view_h;
    return m > 0 ? m : 0;
}

BOOL ui_scroll_update(UiScroll* s, int content_h, int view_h)
{
    if (!s)
        return FALSE;
    const int old = s->offset;
    s->content_h = content_h;
    s->view_h = view_h;
    if (s->stick_bottom)
    {
        s->offset = ui_scroll_max(s);
    }
    else
    {
        const int max = ui_scroll_max(s);
        if (s->offset > max)
            s->offset = max;
        if (s->offset < 0)
            s->offset = 0;
    }
    return s->offset != old;
}

BOOL ui_scroll_by(UiScroll* s, int dy)
{
    if (!s)
        return FALSE;
    const int old = s->offset;
    const int max = ui_scroll_max(s);
    int next = s->offset + dy;
    if (next < 0)
        next = 0;
    if (next > max)
        next = max;
    s->offset = next;
    return s->offset != old;
}

BOOL ui_scroll_wheel(UiScroll* s, int delta)
{
    if (!s || delta == 0)
        return FALSE;
    int notches = delta / WHEEL_DELTA;
    if (notches == 0)
        notches = delta > 0 ? 1 : -1;
    return ui_scroll_by(s, -notches * (s->step > 0 ? s->step : 64));
}

void ui_scroll_reset(UiScroll* s)
{
    if (s)
        s->offset = 0;
}

int ui_scroll_gutter(void)
{
    return ui_s(12);
}

static RECT scroll_track(const UiScroll* s, const RECT* view)
{
    (void)s;
    const int w = ui_s(4);
    RECT t;
    t.right = view->right - ui_s(4);
    t.left = t.right - w;
    t.top = view->top + ui_s(2);
    t.bottom = view->bottom - ui_s(2);
    return t;
}

static int scroll_thumb_h(const UiScroll* s, const RECT* view)
{
    RECT t = scroll_track(s, view);
    const int track_h = t.bottom - t.top;
    int th = track_h;
    if (s->content_h > 0 && s->view_h > 0)
        th = (int)((long long)track_h * s->view_h / s->content_h);
    if (th < ui_s(28))
        th = ui_s(28);
    if (th > track_h)
        th = track_h;
    return th;
}

static RECT scroll_thumb(const UiScroll* s, const RECT* view)
{
    RECT t = scroll_track(s, view);
    const int th = scroll_thumb_h(s, view);
    const int max = ui_scroll_max(s);
    const int span = (t.bottom - t.top) - th;
    int y = t.top;
    if (max > 0 && span > 0)
        y += (int)((long long)span * s->offset / max);
    RECT r = {t.left, y, t.right, y + th};
    return r;
}

void ui_scroll_paint(const UiScroll* s, HDC dc, const RECT* view)
{
    if (!s || !dc || !view || ui_scroll_max(s) <= 0)
        return;
    RECT track = scroll_track(s, view);
    ui_fill_round(dc, &track, ui_s(2), RGB(0x15, 0x18, 0x21));
    RECT thumb = scroll_thumb(s, view);
    COLORREF c = RGB(0x44, 0x27, 0x2D);
    if (s->hot == 2)
        c = RGB(0x8E, 0x3C, 0x44);
    else if (s->hot == 1)
        c = RGB(0x63, 0x33, 0x3A);
    ui_fill_round(dc, &thumb, ui_s(2), c);
}

int ui_scroll_hit(UiScroll* s, const RECT* view, POINT pt)
{
    if (!s)
        return 0;
    s->hot = 0;
    if (view && ui_scroll_max(s) > 0)
    {
        RECT track = scroll_track(s, view);
        if (PtInRect(&track, pt))
        {
            RECT thumb = scroll_thumb(s, view);
            s->hot = PtInRect(&thumb, pt) ? 2 : 1;
        }
    }
    return s->hot;
}

BOOL ui_scroll_mouse(HWND hwnd, UiScroll* s, const RECT* view, UINT msg, POINT pt)
{
    if (!s || !view)
        return FALSE;
    switch (msg)
    {
    case WM_LBUTTONDOWN:
        if (ui_scroll_hit(s, view, pt) == 2)
        {
            RECT thumb = scroll_thumb(s, view);
            s->dragging = TRUE;
            s->drag_off = pt.y - thumb.top;
            s->drag_view = *view;
            SetCapture(hwnd);
            return TRUE;
        }
        if (s->hot == 1)
        {
            RECT thumb = scroll_thumb(s, view);
            const int page = s->view_h > s->step ? s->view_h - s->step : s->step;
            ui_scroll_by(s, pt.y < thumb.top ? -page : page);
            return TRUE;
        }
        return FALSE;

    case WM_MOUSEMOVE:
        if (!s->dragging)
            return FALSE;
        {
            RECT track = scroll_track(s, &s->drag_view);
            const int th = scroll_thumb_h(s, &s->drag_view);
            const int span = (track.bottom - track.top) - th;
            const int max = ui_scroll_max(s);
            if (span > 0 && max > 0)
            {
                const int y = pt.y - track.top - s->drag_off;
                int off = (int)((long long)y * max / span);
                if (off < 0)
                    off = 0;
                if (off > max)
                    off = max;
                s->offset = off;
            }
        }
        return TRUE;

    case WM_LBUTTONUP:
        if (s->dragging)
        {
            s->dragging = FALSE;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            return TRUE;
        }
        return FALSE;

    default:
        break;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// UiHotBar
// ---------------------------------------------------------------------------
void ui_hot_reset(UiHotBar* bar)
{
    if (!bar)
        return;
    bar->count = 0;
    bar->hot = 0;
    bar->down = 0;
}

void ui_hot_add(UiHotBar* bar, int id, const wchar_t* label, int style, RECT rc, BOOL enabled)
{
    if (!bar || bar->count >= UI_HOT_MAX)
        return;
    UiHotBtn* it = &bar->items[bar->count++];
    it->rc = rc;
    it->id = id;
    it->style = style;
    it->enabled = enabled ? 1 : 0;
    it->icon = UI_ICON_NONE;
    wcsncpy_s(it->label, 64, label ? label : L"", _TRUNCATE);
}

void ui_hot_add_icon(UiHotBar* bar, int id, const wchar_t* label, int style, RECT rc, BOOL enabled, int icon)
{
    ui_hot_add(bar, id, label, style, rc, enabled);
    if (bar && bar->count > 0)
        bar->items[bar->count - 1].icon = icon;
}

void ui_hot_paint(const UiHotBar* bar, HDC dc)
{
    if (!bar || !dc)
        return;
    for (int i = 0; i < bar->count; ++i)
    {
        const UiHotBtn* it = &bar->items[i];
        WorstBtnState st;
        ZeroMemory(&st, sizeof(st));
        st.style = it->style;
        st.icon = it->icon;
        st.hover = (bar->hot == it->id);
        st.pressed = (bar->down == it->id);
        btn_draw_state(dc, &it->rc, it->label, &st, it->enabled, C_PANEL);
    }
}

int ui_hot_hit(UiHotBar* bar, POINT pt)
{
    if (!bar)
        return 0;
    int id = 0;
    for (int i = 0; i < bar->count; ++i)
    {
        const UiHotBtn* it = &bar->items[i];
        if (it->enabled && PtInRect(&it->rc, pt))
        {
            id = it->id;
            break;
        }
    }
    bar->hot = id;
    return id;
}

int ui_hot_mouse(HWND hwnd, UiHotBar* bar, UINT msg, POINT pt)
{
    if (!bar)
        return 0;
    switch (msg)
    {
    case WM_MOUSEMOVE:
        ui_hot_hit(bar, pt);
        return 0;

    case WM_LBUTTONDOWN:
    {
        const int id = ui_hot_hit(bar, pt);
        if (id)
        {
            bar->down = id;
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        const int id = ui_hot_hit(bar, pt);
        const int clicked = (bar->down && bar->down == id) ? id : 0;
        bar->down = 0;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        return clicked;
    }

    default:
        break;
    }
    return 0;
}

BOOL ui_hot_busy(const UiHotBar* bar)
{
    return bar && bar->down != 0;
}
