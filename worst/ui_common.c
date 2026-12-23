// Worst - shared native Win32 drawing helpers and controls (C only).
#include "ui_common.h"

#include <shlobj.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

UiFonts g_fonts;
int g_dpi = 96;
float g_scale = 1.0f;

typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);

void ui_refresh_dpi(HWND hwnd)
{
    UINT dpi = 96;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    GetDpiForWindowFn get_dpi = user32 ? (GetDpiForWindowFn)(void*)GetProcAddress(user32, "GetDpiForWindow") : NULL;
    if (get_dpi && hwnd)
        dpi = get_dpi(hwnd);
    if (dpi == 0)
        dpi = 96;
    g_dpi = (int)dpi;
    g_scale = (float)g_dpi / 96.0f;
}

int ui_s(int px)
{
    return (int)((float)px * g_scale + 0.5f);
}

static HFONT make_font(int px, int weight, const wchar_t* face)
{
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -ui_s(px);
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_DEFAULT_PRECIS;
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
    return CreateFontIndirectW(&lf);
}

void ui_create_fonts(void)
{
    ui_destroy_fonts();
    g_fonts.logo = make_font(15, FW_BOLD, L"Segoe UI");
    g_fonts.title = make_font(15, FW_SEMIBOLD, L"Segoe UI");
    g_fonts.h1 = make_font(21, FW_SEMIBOLD, L"Segoe UI");
    g_fonts.body = make_font(13, FW_NORMAL, L"Segoe UI");
    g_fonts.body_bold = make_font(13, FW_SEMIBOLD, L"Segoe UI");
    g_fonts.small_text = make_font(12, FW_NORMAL, L"Segoe UI");
    g_fonts.small_bold = make_font(12, FW_SEMIBOLD, L"Segoe UI");
    g_fonts.tiny = make_font(11, FW_NORMAL, L"Segoe UI");
    g_fonts.tiny_bold = make_font(11, FW_SEMIBOLD, L"Segoe UI");
    g_fonts.mono = make_font(14, FW_NORMAL, L"Consolas");
    g_fonts.mono_small = make_font(12, FW_NORMAL, L"Consolas");
    g_fonts.icon = make_font(10, FW_NORMAL, L"Segoe MDL2 Assets");
}

void ui_destroy_fonts(void)
{
    HFONT* all[] = {&g_fonts.logo,     &g_fonts.title, &g_fonts.h1,        &g_fonts.body,      &g_fonts.body_bold,
                    &g_fonts.small_text, &g_fonts.small_bold, &g_fonts.tiny, &g_fonts.tiny_bold, &g_fonts.mono,
                    &g_fonts.mono_small, &g_fonts.icon};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
    {
        if (*all[i])
            DeleteObject(*all[i]);
        *all[i] = NULL;
    }
}

int ui_measure_text(HDC dc, HFONT font, const wchar_t* text)
{
    SIZE sz;
    HGDIOBJ old = SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, (int)lstrlenW(text), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

// ---------------------------------------------------------------------------
// GDI helpers
// ---------------------------------------------------------------------------
void ui_fill_rect(HDC dc, const RECT* r, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, r, brush);
    DeleteObject(brush);
}

// Vertical gradient fill (banded lerp; repaints are on-demand so this is cheap).
void ui_gradient_rect(HDC dc, const RECT* r, COLORREF top, COLORREF bottom)
{
    const int h = r->bottom - r->top;
    if (h <= 0 || r->right <= r->left)
        return;
    const int tr = GetRValue(top), tg = GetGValue(top), tb = GetBValue(top);
    const int br = GetRValue(bottom), bg = GetGValue(bottom), bb = GetBValue(bottom);
    const int step = h > 128 ? (h / 64) : 2;
    for (int y = 0; y < h; y += step)
    {
        const int hh = (h - y) < step ? (h - y) : step;
        const float t = h > 1 ? (float)y / (float)(h - 1) : 0.0f;
        COLORREF c = RGB((int)(tr + (br - tr) * t), (int)(tg + (bg - tg) * t), (int)(tb + (bb - tb) * t));
        RECT band;
        band.left = r->left;
        band.right = r->right;
        band.top = r->top + y;
        band.bottom = band.top + hh;
        ui_fill_rect(dc, &band, c);
    }
}

void ui_fill_round(HDC dc, const RECT* r, int radius, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius * 2, radius * 2);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void ui_stroke_round(HDC dc, const RECT* r, int radius, COLORREF color, int thickness)
{
    HPEN pen = CreatePen(PS_SOLID, thickness, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius * 2, radius * 2);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

void ui_hline(HDC dc, int x0, int x1, int y, COLORREF color)
{
    RECT r;
    r.left = x0;
    r.right = x1;
    r.top = y;
    r.bottom = y + 1;
    ui_fill_rect(dc, &r, color);
}

void ui_vline(HDC dc, int x, int y0, int y1, COLORREF color)
{
    RECT r;
    r.left = x;
    r.right = x + 1;
    r.top = y0;
    r.bottom = y1;
    ui_fill_rect(dc, &r, color);
}

void ui_dot(HDC dc, int cx, int cy, int radius, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ ob = SelectObject(dc, brush);
    HGDIOBJ op = SelectObject(dc, pen);
    Ellipse(dc, cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(brush);
}

void ui_text(HDC dc, HFONT font, const wchar_t* text, RECT r, COLORREF color, UINT flags)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, flags);
    SelectObject(dc, old);
}

// Text filled with a vertical gradient (drawn band by band under a clip).
void ui_text_gradient(HDC dc, HFONT font, const wchar_t* text, RECT r, COLORREF top, COLORREF bottom, UINT flags)
{
    const int h = r.bottom - r.top;
    if (h <= 0)
    {
        ui_text(dc, font, text, r, top, flags);
        return;
    }
    const int tr = GetRValue(top), tg = GetGValue(top), tb = GetBValue(top);
    const int br = GetRValue(bottom), bg = GetGValue(bottom), bb = GetBValue(bottom);
    for (int y = 0; y < h; y += 2)
    {
        const int bh = (h - y) < 2 ? (h - y) : 2;
        const float t = h > 1 ? (float)y / (float)(h - 1) : 0.0f;
        COLORREF c = RGB((int)(tr + (br - tr) * t), (int)(tg + (bg - tg) * t), (int)(tb + (bb - tb) * t));
        int saved = SaveDC(dc);
        IntersectClipRect(dc, r.left, r.top + y, r.right, r.top + y + bh);
        ui_text(dc, font, text, r, c, flags);
        RestoreDC(dc, saved);
    }
}

void ui_text_xy(HDC dc, HFONT font, const wchar_t* text, int x, int y, COLORREF color)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    TextOutW(dc, x, y, text, (int)lstrlenW(text));
    SelectObject(dc, old);
}

void ui_paint_begin(HWND hwnd, UiPaint* p)
{
    GetClientRect(hwnd, &p->rc);
    p->target = BeginPaint(hwnd, &p->ps);
    p->dc = CreateCompatibleDC(p->target);
    const int w = p->rc.right > 0 ? p->rc.right : 1;
    const int h = p->rc.bottom > 0 ? p->rc.bottom : 1;
    p->bmp = CreateCompatibleBitmap(p->target, w, h);
    p->old_bmp = (HBITMAP)SelectObject(p->dc, p->bmp);
}

void ui_paint_end(HWND hwnd, UiPaint* p)
{
    if (p->target && p->dc && p->rc.right > 0 && p->rc.bottom > 0)
        BitBlt(p->target, 0, 0, p->rc.right, p->rc.bottom, p->dc, 0, 0, SRCCOPY);

    if (p->dc)
    {
        SelectObject(p->dc, p->old_bmp);
        DeleteDC(p->dc);
    }
    if (p->bmp)
        DeleteObject(p->bmp);
    EndPaint(hwnd, &p->ps);
}

// ---------------------------------------------------------------------------
// WorstButton control
// ---------------------------------------------------------------------------
static WorstBtnState* btn_state(HWND hwnd)
{
    return (WorstBtnState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
}

static HFONT btn_font_for_style(int style)
{
    switch (style)
    {
    case BTN_PRIMARY:
    case BTN_NAV:
    case BTN_SEG:
        return g_fonts.body_bold;
    case BTN_CAPTION:
    case BTN_CLOSE:
        return g_fonts.icon;
    default:
        return g_fonts.body;
    }
}

// Rounded-rect vertical gradient fill (clipped to the rounded shape).
void ui_round_gradient(HDC dc, const RECT* rc, int radius, COLORREF top, COLORREF bottom)
{
    HRGN rgn = CreateRoundRectRgn(rc->left, rc->top, rc->right + 1, rc->bottom + 1, radius * 2, radius * 2);
    int saved = SaveDC(dc);
    if (rgn)
        SelectClipRgn(dc, rgn);
    ui_gradient_rect(dc, rc, top, bottom);
    RestoreDC(dc, saved);
    if (rgn)
        DeleteObject(rgn);
}

// ---------------------------------------------------------------------------
// Lucide icon strokes, drawn in a 24x24 grid mapped into the target rect.
// Paths follow the upstream lucide-static SVGs (ISC license); arcs are
// approximated with short polylines, which reads fine at button sizes.
// ---------------------------------------------------------------------------
typedef struct UiIconMap
{
    RECT box;
} UiIconMap;

static POINT icon_pt(const RECT* box, float x, float y)
{
    POINT p;
    p.x = box->left + (LONG)((x / 24.0f) * (float)(box->right - box->left) + 0.5f);
    p.y = box->top + (LONG)((y / 24.0f) * (float)(box->bottom - box->top) + 0.5f);
    return p;
}

static void icon_poly(HDC dc, const RECT* box, const float* pts, int n, BOOL close_path)
{
    if (n < 1)
        return;
    POINT p = icon_pt(box, pts[0], pts[1]);
    MoveToEx(dc, p.x, p.y, NULL);
    for (int i = 1; i < n; ++i)
    {
        p = icon_pt(box, pts[i * 2], pts[i * 2 + 1]);
        LineTo(dc, p.x, p.y);
    }
    if (close_path && n > 2)
    {
        p = icon_pt(box, pts[0], pts[1]);
        LineTo(dc, p.x, p.y);
    }
}

#define ICON_POLY(dc, box, arr, close) icon_poly(dc, box, arr, (int)(sizeof(arr) / sizeof(arr[0]) / 2), close)

void ui_draw_icon(HDC dc, const RECT* rc, int icon, COLORREF color)
{
    if (!dc || !rc || icon == UI_ICON_NONE)
        return;
    const int w = rc->right - rc->left;
    const int h = rc->bottom - rc->top;
    if (w <= 0 || h <= 0)
        return;
    const int size = w < h ? w : h;
    const int pad = size * 18 / 100;
    RECT box;
    box.left = rc->left + (w - size) / 2 + pad;
    box.top = rc->top + (h - size) / 2 + pad;
    box.right = box.left + (size - pad * 2);
    box.bottom = box.top + (size - pad * 2);
    if (box.right <= box.left || box.bottom <= box.top)
        return;

    int pen_w = size / 12;
    if (pen_w < 1)
        pen_w = 1;
    HPEN pen = CreatePen(PS_SOLID, pen_w, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    switch (icon)
    {
    case UI_ICON_SYRINGE:
    {
        static const float l1[] = {18, 2, 22, 6};
        static const float l2[] = {17, 7, 20, 4};
        static const float l3[] = {9, 11, 13, 15};
        static const float l4[] = {5, 19, 2, 22};
        static const float l5[] = {14, 4, 20, 10};
        static const float body[] = {19, 9, 12, 16, 8.9f, 19.1f, 7, 20.2f, 5.3f, 19.3f, 4.7f, 18.7f, 4.7f, 16.5f, 5.5f, 14.8f, 15, 5};
        ICON_POLY(dc, &box, l1, FALSE);
        ICON_POLY(dc, &box, l2, FALSE);
        ICON_POLY(dc, &box, l3, FALSE);
        ICON_POLY(dc, &box, l4, FALSE);
        ICON_POLY(dc, &box, l5, FALSE);
        ICON_POLY(dc, &box, body, FALSE);
        break;
    }
    case UI_ICON_SAVE:
    {
        RECT outer;
        POINT a = icon_pt(&box, 3, 3), b = icon_pt(&box, 21, 21);
        outer.left = a.x;
        outer.top = a.y;
        outer.right = b.x;
        outer.bottom = b.y;
        const int rad = (box.bottom - box.top) / 8;
        RoundRect(dc, outer.left, outer.top, outer.right, outer.bottom, rad * 2, rad * 2);
        static const float inner[] = {17, 21, 17, 14, 16, 13, 8, 13, 7, 14, 7, 21};
        static const float slot[] = {7, 3, 7, 8, 8, 9, 15, 9};
        ICON_POLY(dc, &box, inner, FALSE);
        ICON_POLY(dc, &box, slot, FALSE);
        break;
    }
    case UI_ICON_ERASER:
    {
        static const float body[] = {21, 21, 8, 21, 5.5f, 20.8f, 3.2f, 17.8f, 2.6f, 15.5f, 2.6f, 14, 12.6f, 4, 15.4f, 3.6f, 21.4f, 9.6f, 21.4f, 12.4f, 12.8f, 21};
        static const float diag[] = {5.1f, 11.1f, 13.9f, 19.9f};
        ICON_POLY(dc, &box, body, TRUE);
        ICON_POLY(dc, &box, diag, FALSE);
        break;
    }
    case UI_ICON_PLAY:
    {
        static const float tri[] = {5, 6.8f, 6, 4.6f, 8, 3.4f, 19.6f, 10.2f, 20.4f, 12.3f, 19.6f, 13.8f, 8, 20.6f, 6, 19.4f, 5, 17.5f};
        ICON_POLY(dc, &box, tri, TRUE);
        break;
    }
    case UI_ICON_FOLDER_OPEN:
    {
        static const float path[] = {6, 14, 7.5f, 11.1f, 9.2f, 10.2f, 20, 10, 21.9f, 12.5f, 20.4f, 18.5f, 18.5f, 20, 4, 20, 2, 18, 2, 5, 4, 3, 7.9f, 3, 9.6f, 3.9f, 10.4f, 5.1f, 12, 6, 18, 6, 20, 8, 20, 10};
        ICON_POLY(dc, &box, path, FALSE);
        break;
    }
    case UI_ICON_REFRESH:
    {
        // Two ~300-degree arcs (screen coords, angle grows clockwise from +x).
        for (int arc = 0; arc < 2; ++arc)
        {
            float a0 = arc == 0 ? 180.0f : 0.0f;
            float a1 = arc == 0 ? 295.0f : 115.0f;
            POINT p;
            for (int i = 0; i <= 10; ++i)
            {
                const float ang = (a0 + (a1 - a0) * (float)i / 10.0f) * 0.0174532925f;
                const float cx = 12.0f + 9.0f * (float)cos((double)ang);
                const float cy = 12.0f + 9.0f * (float)sin((double)ang);
                p = icon_pt(&box, cx, cy);
                if (i == 0)
                    MoveToEx(dc, p.x, p.y, NULL);
                else
                    LineTo(dc, p.x, p.y);
            }
        }
        static const float ah1[] = {21, 3, 21, 8, 16, 8};
        static const float ah2[] = {8, 16, 3, 16, 3, 21};
        ICON_POLY(dc, &box, ah1, FALSE);
        ICON_POLY(dc, &box, ah2, FALSE);
        break;
    }
    case UI_ICON_X:
    {
        static const float l1[] = {18, 6, 6, 18};
        static const float l2[] = {6, 6, 18, 18};
        ICON_POLY(dc, &box, l1, FALSE);
        ICON_POLY(dc, &box, l2, FALSE);
        break;
    }
    case UI_ICON_PLUS:
    {
        static const float l1[] = {5, 12, 19, 12};
        static const float l2[] = {12, 5, 12, 19};
        ICON_POLY(dc, &box, l1, FALSE);
        ICON_POLY(dc, &box, l2, FALSE);
        break;
    }
    case UI_ICON_TRASH:
    {
        static const float l1[] = {10, 11, 10, 17};
        static const float l2[] = {14, 11, 14, 17};
        static const float bin[] = {19, 6, 19, 20, 17, 22, 7, 22, 5, 20, 5, 6};
        static const float lid[] = {3, 6, 21, 6};
        static const float handle[] = {8, 6, 8, 4, 10, 2, 14, 2, 16, 4, 16, 6};
        ICON_POLY(dc, &box, l1, FALSE);
        ICON_POLY(dc, &box, l2, FALSE);
        ICON_POLY(dc, &box, bin, FALSE);
        ICON_POLY(dc, &box, lid, FALSE);
        ICON_POLY(dc, &box, handle, FALSE);
        break;
    }
    case UI_ICON_CHEVRON_LEFT:
    {
        static const float p[] = {15, 18, 9, 12, 15, 6};
        ICON_POLY(dc, &box, p, FALSE);
        break;
    }
    case UI_ICON_CHEVRON_RIGHT:
    {
        static const float p[] = {9, 18, 15, 12, 9, 6};
        ICON_POLY(dc, &box, p, FALSE);
        break;
    }
    case UI_ICON_FILE_PLUS:
    {
        static const float doc[] = {11.35f, 22, 6, 22, 4, 20, 4, 4, 6, 2, 14, 2, 18, 6, 20, 8, 20, 13.35f};
        static const float fold[] = {14, 2, 14, 7, 19, 7};
        static const float l1[] = {14, 19, 20, 19};
        static const float l2[] = {17, 16, 17, 22};
        ICON_POLY(dc, &box, doc, FALSE);
        ICON_POLY(dc, &box, fold, FALSE);
        ICON_POLY(dc, &box, l1, FALSE);
        ICON_POLY(dc, &box, l2, FALSE);
        break;
    }
    case UI_ICON_PANEL_LEFT_CLOSE:
    case UI_ICON_PANEL_LEFT_OPEN:
    {
        RECT outer;
        POINT a = icon_pt(&box, 3, 3), b = icon_pt(&box, 21, 21);
        outer.left = a.x;
        outer.top = a.y;
        outer.right = b.x;
        outer.bottom = b.y;
        const int rad = (box.bottom - box.top) / 8;
        RoundRect(dc, outer.left, outer.top, outer.right, outer.bottom, rad * 2, rad * 2);
        static const float divider[] = {9, 3, 9, 21};
        static const float chev_close[] = {16, 15, 13, 12, 16, 9};
        static const float chev_open[] = {14, 9, 17, 12, 14, 15};
        ICON_POLY(dc, &box, divider, FALSE);
        if (icon == UI_ICON_PANEL_LEFT_CLOSE)
            ICON_POLY(dc, &box, chev_close, FALSE);
        else
            ICON_POLY(dc, &box, chev_open, FALSE);
        break;
    }
    default:
        break;
    }

    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

// Paints one button in the given state. Shared by the WorstButton child
// control and by owner-drawn button strips (UiHotBar) used inside scrolled
// content, so both look identical.
void btn_draw_state(HDC dc, const RECT* prc, const wchar_t* text, const WorstBtnState* st, BOOL enabled, COLORREF bg)
{
    RECT rc = *prc;
    const int radius = ui_s(6);

    // Every style paints its own background first so it blends into the panel
    // it was placed on (child buttons cannot be transparent).
    ui_fill_rect(dc, &rc, bg);

    if (st->style == BTN_PRIMARY)
    {
        COLORREF gtop = RGB(0xF0, 0x5A, 0x5F);
        COLORREF gbot = C_ACCENT;
        COLORREF fg = RGB(0xFF, 0xFF, 0xFF);
        if (!enabled)
        {
            gtop = RGB(0x55, 0x2E, 0x33);
            gbot = C_ACCENT_DIM;
            fg = RGB(0x9A, 0x6B, 0x6E);
        }
        else if (st->pressed)
        {
            gtop = RGB(0xD9, 0x3A, 0x40);
            gbot = C_ACCENT_DOWN;
        }
        else if (st->hover)
        {
            gtop = RGB(0xF7, 0x70, 0x74);
            gbot = RGB(0xE5, 0x48, 0x4D);
        }
        ui_round_gradient(dc, &rc, radius, gtop, gbot);
        if (st->icon)
            ui_draw_icon(dc, &rc, st->icon, fg);
        else
            ui_text(dc, g_fonts.body_bold, text, rc, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    else if (st->style == BTN_GHOST)
    {
        COLORREF border = RGB(0x2A, 0x31, 0x42);
        COLORREF gtop = RGB(0x1B, 0x20, 0x29);
        COLORREF gbot = RGB(0x11, 0x14, 0x1A);
        COLORREF fg = C_TEXT_SOFT;
        if (!enabled)
        {
            border = C_BORDER_SOFT;
            fg = C_DIM;
            gtop = RGB(0x14, 0x16, 0x1C);
            gbot = RGB(0x10, 0x12, 0x16);
        }
        else if (st->pressed)
        {
            border = C_ACCENT;
            fg = C_TEXT;
            gtop = RGB(0x26, 0x2A, 0x36);
            gbot = RGB(0x17, 0x1A, 0x24);
        }
        else if (st->hover)
        {
            border = RGB(0x3D, 0x47, 0x60);
            fg = C_TEXT;
            gtop = RGB(0x22, 0x28, 0x37);
            gbot = RGB(0x15, 0x19, 0x23);
        }
        ui_round_gradient(dc, &rc, radius, gtop, gbot);
        ui_stroke_round(dc, &rc, radius, border, 1);
        if (st->icon)
            ui_draw_icon(dc, &rc, st->icon, fg);
        else
            ui_text(dc, g_fonts.body, text, rc, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    else if (st->style == BTN_SUBTLE || st->style == BTN_DANGER)
    {
        COLORREF fg = st->style == BTN_DANGER ? RGB(0xFF, 0x85, 0x85) : RGB(0xAA, 0xB3, 0xC5);
        const BOOL danger = st->style == BTN_DANGER;
        COLORREF gtop = danger ? RGB(0x2E, 0x1B, 0x1F) : RGB(0x1E, 0x23, 0x2F);
        COLORREF gbot = danger ? RGB(0x1C, 0x12, 0x15) : RGB(0x13, 0x16, 0x20);
        if (!enabled)
            fg = C_DIM;
        else if (st->pressed)
        {
            fg = C_TEXT;
            ui_round_gradient(dc, &rc, radius, gtop, gbot);
        }
        else if (st->hover)
        {
            fg = danger ? RGB(0xFF, 0xA3, 0xA3) : C_TEXT;
            ui_round_gradient(dc, &rc, radius, gtop, gbot);
        }
        if (st->icon)
            ui_draw_icon(dc, &rc, st->icon, fg);
        else
            ui_text(dc, g_fonts.body, text, rc, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    else if (st->style == BTN_NAV)
    {
        COLORREF fg = RGB(0x8A, 0x93, 0xA6);
        if (st->active)
        {
            ui_round_gradient(dc, &rc, radius, RGB(0x20, 0x25, 0x33), RGB(0x15, 0x19, 0x24));
            RECT bar = rc;
            bar.left += ui_s(1);
            bar.top += ui_s(9);
            bar.bottom -= ui_s(9);
            bar.right = bar.left + ui_s(3);
            ui_fill_round(dc, &bar, ui_s(2), C_ACCENT);
            fg = C_TEXT;
        }
        else if (st->hover)
        {
            ui_round_gradient(dc, &rc, radius, RGB(0x16, 0x1B, 0x26), RGB(0x10, 0x13, 0x1B));
            fg = C_TEXT_SOFT;
        }
        RECT tr = rc;
        tr.left += ui_s(16);
        ui_text(dc, st->active ? g_fonts.body_bold : g_fonts.body, text, tr, fg,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    else if (st->style == BTN_CAPTION || st->style == BTN_CLOSE)
    {
        COLORREF fg = RGB(0xAA, 0xB3, 0xC5);
        if (st->hover)
        {
            if (st->style == BTN_CLOSE)
            {
                ui_gradient_rect(dc, &rc, RGB(0xF0, 0x5A, 0x5F), RGB(0xD9, 0x3A, 0x40));
                fg = RGB(0xFF, 0xFF, 0xFF);
            }
            else
            {
                ui_gradient_rect(dc, &rc, RGB(0x20, 0x25, 0x33), RGB(0x14, 0x18, 0x22));
                fg = C_TEXT;
            }
        }
        else if (st->pressed)
        {
            if (st->style == BTN_CLOSE)
                ui_gradient_rect(dc, &rc, RGB(0xD9, 0x3A, 0x40), RGB(0xB9, 0x2A, 0x32));
            else
                ui_gradient_rect(dc, &rc, RGB(0x1E, 0x24, 0x32), RGB(0x14, 0x18, 0x22));
            fg = C_TEXT;
        }
        ui_text(dc, g_fonts.icon, text, rc, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    else if (st->style == BTN_SEG)
    {
        if (st->active)
        {
            ui_round_gradient(dc, &rc, radius, RGB(0x2A, 0x2E, 0x38), RGB(0x1B, 0x1F, 0x29));
            ui_text(dc, g_fonts.body_bold, text, rc, C_TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        else
        {
            if (st->hover)
                ui_round_gradient(dc, &rc, radius, RGB(0x1D, 0x22, 0x2E), RGB(0x12, 0x15, 0x1E));
            ui_text(dc, g_fonts.body, text, rc, C_MUTED, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    else if (st->style == BTN_CHECK)
    {
        const int box = ui_s(16);
        RECT box_rc;
        box_rc.left = rc.left + ui_s(2);
        box_rc.top = (rc.top + rc.bottom - box) / 2;
        box_rc.right = box_rc.left + box;
        box_rc.bottom = box_rc.top + box;
        if (st->checked)
        {
            ui_round_gradient(dc, &box_rc, ui_s(4), RGB(0xF0, 0x5A, 0x5F), C_ACCENT);
            HPEN pen = CreatePen(PS_SOLID, ui_s(2), RGB(0xFF, 0xFF, 0xFF));
            HGDIOBJ old = SelectObject(dc, pen);
            int x0 = box_rc.left + ui_s(4);
            int x1 = box_rc.left + ui_s(7);
            int x2 = box_rc.right - ui_s(4);
            int y0 = box_rc.top + ui_s(8);
            int y1 = box_rc.bottom - ui_s(5);
            MoveToEx(dc, x0, y0, NULL);
            LineTo(dc, x1, y1);
            LineTo(dc, x2, box_rc.top + ui_s(5));
            SelectObject(dc, old);
            DeleteObject(pen);
        }
        else
        {
            ui_fill_round(dc, &box_rc, ui_s(4), C_BG);
            ui_stroke_round(dc, &box_rc, ui_s(4), st->hover ? RGB(0x4A, 0x56, 0x74) : RGB(0x36, 0x3F, 0x54), 1);
        }
        RECT tr = rc;
        tr.left = box_rc.right + ui_s(9);
        ui_text(dc, g_fonts.body, text, tr, enabled ? C_TEXT_SOFT : C_DIM,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

// Child-control wrapper: reads the caption + enabled state from the HWND.
static void btn_paint_dc(HWND hwnd, HDC dc, RECT rc, WorstBtnState* st)
{
    wchar_t text[128];
    text[0] = 0;
    GetWindowTextW(hwnd, text, 128);
    btn_draw_state(dc, &rc, text, st, IsWindowEnabled(hwnd), st->bg);
}

// Double-buffered wrapper: paint into memory, then blit once (kills flicker).
static void btn_paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC sdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    WorstBtnState* st = btn_state(hwnd);
    if (!st || rc.right <= 0 || rc.bottom <= 0)
    {
        EndPaint(hwnd, &ps);
        return;
    }
    HDC mdc = CreateCompatibleDC(sdc);
    HBITMAP bmp = CreateCompatibleBitmap(sdc, rc.right, rc.bottom);
    HBITMAP old_bmp = (HBITMAP)SelectObject(mdc, bmp);
    btn_paint_dc(hwnd, mdc, rc, st);
    BitBlt(sdc, 0, 0, rc.right, rc.bottom, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mdc);
    EndPaint(hwnd, &ps);
}

static void btn_notify_click(HWND hwnd)
{
    HWND parent = GetParent(hwnd);
    int id = GetDlgCtrlID(hwnd);
    if (parent)
        SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)hwnd);
}

static LRESULT CALLBACK btn_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WorstBtnState* st = btn_state(hwnd);
    switch (msg)
    {
    case WM_NCCREATE:
    {
        WorstBtnState* created = (WorstBtnState*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WorstBtnState));
        if (!created)
            return FALSE;
        created->bg = C_BG;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)created);
        return TRUE;
    }
    case WM_NCDESTROY:
        if (st)
            HeapFree(GetProcessHeap(), 0, st);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        btn_paint(hwnd);
        return 0;
    case WM_SETTEXT:
    {
        LRESULT r = DefWindowProcW(hwnd, msg, wparam, lparam);
        InvalidateRect(hwnd, NULL, FALSE);
        return r;
    }
    case WM_ENABLE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SETFONT:
        return 0;
    case WM_SIZE:
        // No CS_HREDRAW/CS_VREDRAW on the class: repaint explicitly on resize.
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT)
        {
            SetCursor(LoadCursorW(NULL, IsWindowEnabled(hwnd) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        if (st && !st->tracking)
        {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            st->tracking = 1;
        }
        if (st && !st->hover)
        {
            st->hover = 1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (st)
        {
            st->hover = 0;
            st->tracking = 0;
            if (st->pressed)
                st->pressed = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st && IsWindowEnabled(hwnd))
        {
            SetCapture(hwnd);
            st->pressed = 1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (st)
        {
            const BOOL was_pressed = st->pressed;
            st->pressed = 0;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            InvalidateRect(hwnd, NULL, FALSE);
            if (was_pressed && IsWindowEnabled(hwnd))
            {
                POINT pt;
                RECT rc;
                pt.x = (short)LOWORD(lparam);
                pt.y = (short)HIWORD(lparam);
                GetClientRect(hwnd, &rc);
                if (PtInRect(&rc, pt))
                {
                    if (st->style == BTN_CHECK)
                    {
                        st->checked = !st->checked;
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    btn_notify_click(hwnd);
                }
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (st && st->pressed)
        {
            st->pressed = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if ((wparam == VK_SPACE || wparam == VK_RETURN) && st && IsWindowEnabled(hwnd))
        {
            if (st->style == BTN_CHECK)
            {
                st->checked = !st->checked;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            btn_notify_click(hwnd);
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void btn_register_class(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    // No CS_HREDRAW/CS_VREDRAW: full invalidations on every resize step were
    // a flicker source. WM_SIZE in btn_proc invalidates deliberately instead.
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = btn_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WC_WORST_BTN;
    RegisterClassExW(&wc);
}

HWND btn_create(HWND parent, int id, const wchar_t* text, int style, int x, int y, int w, int h)
{
    HWND hwnd = CreateWindowExW(0, WC_WORST_BTN, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, x, y, w, h, parent,
                                (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (hwnd)
    {
        WorstBtnState* st = btn_state(hwnd);
        if (st)
            st->style = style;
        // The creation caption does not reliably stick for this custom class
        // (GetWindowText comes back empty at paint time), so set it explicitly.
        SetWindowTextW(hwnd, text ? text : L"");
    }
    return hwnd;
}

void btn_set_bg(HWND hwnd, COLORREF bg)
{
    WorstBtnState* st = btn_state(hwnd);
    if (st && st->bg != bg)
    {
        st->bg = bg;
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

void btn_set_active(HWND hwnd, BOOL active)
{
    WorstBtnState* st = btn_state(hwnd);
    if (st && st->active != (active ? 1 : 0))
    {
        st->active = active ? 1 : 0;
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

BOOL btn_get_active(HWND hwnd)
{
    WorstBtnState* st = btn_state(hwnd);
    return st && st->active;
}

void btn_set_checked(HWND hwnd, BOOL checked)
{
    WorstBtnState* st = btn_state(hwnd);
    if (st && st->checked != (checked ? 1 : 0))
    {
        st->checked = checked ? 1 : 0;
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

BOOL btn_get_checked(HWND hwnd)
{
    WorstBtnState* st = btn_state(hwnd);
    return st && st->checked;
}

void btn_set_text(HWND hwnd, const wchar_t* text)
{
    if (hwnd)
        SetWindowTextW(hwnd, text);
}

void btn_set_icon(HWND hwnd, int icon)
{
    WorstBtnState* st = btn_state(hwnd);
    if (st && st->icon != icon)
    {
        st->icon = icon;
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

void btn_apply_font(HWND hwnd)
{
    (void)hwnd;
}

// ---------------------------------------------------------------------------
// Path / file helpers
// ---------------------------------------------------------------------------
BOOL path_join(wchar_t* out, size_t cap, const wchar_t* a, const wchar_t* b)
{
    if (!out || cap == 0)
        return FALSE;
    if (!a || !a[0])
    {
        wcsncpy_s(out, cap, b ? b : L"", _TRUNCATE);
        return TRUE;
    }
    if (!b || !b[0])
    {
        wcsncpy_s(out, cap, a, _TRUNCATE);
        return TRUE;
    }
    const size_t la = wcslen(a);
    const BOOL a_sep = (a[la - 1] == L'\\' || a[la - 1] == L'/');
    int n = _snwprintf_s(out, cap, _TRUNCATE, L"%s%s%s", a, a_sep ? L"" : L"\\", b);
    return n >= 0;
}

BOOL path_exists(const wchar_t* path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL dir_exists(const wchar_t* path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL ensure_dir(const wchar_t* path)
{
    if (!path || !path[0])
        return FALSE;
    if (dir_exists(path))
        return TRUE;
    int res = SHCreateDirectoryExW(NULL, path, NULL);
    return res == ERROR_SUCCESS || res == ERROR_ALREADY_EXISTS || res == ERROR_FILE_EXISTS;
}

BOOL file_equals(const wchar_t* a, const wchar_t* b)
{
    WIN32_FILE_ATTRIBUTE_DATA da, db;
    if (!GetFileAttributesExW(a, GetFileExInfoStandard, &da) || !GetFileAttributesExW(b, GetFileExInfoStandard, &db))
        return FALSE;
    if (da.nFileSizeHigh != db.nFileSizeHigh || da.nFileSizeLow != db.nFileSizeLow)
        return FALSE;
    if (da.nFileSizeHigh != 0)
        return FALSE; // only compare reasonably sized files directly

    HANDLE ha = CreateFileW(a, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE hb = CreateFileW(b, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (ha == INVALID_HANDLE_VALUE || hb == INVALID_HANDLE_VALUE)
    {
        if (ha != INVALID_HANDLE_VALUE)
            CloseHandle(ha);
        if (hb != INVALID_HANDLE_VALUE)
            CloseHandle(hb);
        return FALSE;
    }

    BOOL same = TRUE;
    unsigned char buf_a[65536];
    unsigned char buf_b[65536];
    for (;;)
    {
        DWORD ra = 0, rb = 0;
        if (!ReadFile(ha, buf_a, sizeof(buf_a), &ra, NULL) || !ReadFile(hb, buf_b, sizeof(buf_b), &rb, NULL))
        {
            same = FALSE;
            break;
        }
        if (ra != rb)
        {
            same = FALSE;
            break;
        }
        if (ra == 0)
            break;
        if (memcmp(buf_a, buf_b, ra) != 0)
        {
            same = FALSE;
            break;
        }
    }
    CloseHandle(ha);
    CloseHandle(hb);
    return same;
}
