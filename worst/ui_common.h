// Worst - shared native Win32 drawing helpers and controls (C only).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

// ---------------------------------------------------------------------------
// Palette
// ---------------------------------------------------------------------------
#define C_BG            RGB(0x0B, 0x0D, 0x11)
#define C_PANEL         RGB(0x12, 0x15, 0x1B)
#define C_PANEL_HI      RGB(0x17, 0x1B, 0x24)
#define C_EDIT_BG       RGB(0x0E, 0x11, 0x17)
#define C_STATUSBAR     RGB(0x09, 0x0B, 0x0F)
#define C_BORDER        RGB(0x23, 0x28, 0x33)
#define C_BORDER_SOFT   RGB(0x1B, 0x1F, 0x29)
#define C_TEXT          RGB(0xF2, 0xF4, 0xF8)
#define C_TEXT_SOFT     RGB(0xD5, 0xDB, 0xE8)
#define C_MUTED         RGB(0x7D, 0x87, 0x9B)
#define C_DIM           RGB(0x5A, 0x62, 0x73)
#define C_ACCENT        RGB(0xE5, 0x48, 0x4D)
#define C_ACCENT_HOVER  RGB(0xF0, 0x5A, 0x5F)
#define C_ACCENT_DOWN   RGB(0xC8, 0x33, 0x39)
#define C_ACCENT_DIM    RGB(0x47, 0x24, 0x2B)
#define C_GREEN         RGB(0x3D, 0xD6, 0x8C)
#define C_AMBER         RGB(0xF0, 0xB4, 0x5A)
#define C_RED           RGB(0xFF, 0x6B, 0x6B)
#define C_RED_BG        RGB(0x3A, 0x17, 0x1B)

// ---------------------------------------------------------------------------
// DPI + fonts
// ---------------------------------------------------------------------------
typedef struct UiFonts
{
    HFONT logo;
    HFONT title;
    HFONT h1;
    HFONT body;
    HFONT body_bold;
    HFONT small_text; // NOTE: do not name this "small" - rpcndr.h defines small as char
    HFONT small_bold;
    HFONT tiny;
    HFONT tiny_bold;
    HFONT mono;
    HFONT mono_small;
    HFONT icon;
} UiFonts;

extern UiFonts g_fonts;
extern int g_dpi;
extern float g_scale;

void ui_refresh_dpi(HWND hwnd);
int ui_s(int px);
int ui_measure_text(HDC dc, HFONT font, const wchar_t* text);
void ui_create_fonts(void);
void ui_destroy_fonts(void);

// ---------------------------------------------------------------------------
// GDI helpers
// ---------------------------------------------------------------------------
void ui_fill_rect(HDC dc, const RECT* r, COLORREF color);
void ui_gradient_rect(HDC dc, const RECT* r, COLORREF top, COLORREF bottom);
void ui_round_gradient(HDC dc, const RECT* r, int radius, COLORREF top, COLORREF bottom);
void ui_fill_round(HDC dc, const RECT* r, int radius, COLORREF color);
void ui_stroke_round(HDC dc, const RECT* r, int radius, COLORREF color, int thickness);
void ui_hline(HDC dc, int x0, int x1, int y, COLORREF color);
void ui_vline(HDC dc, int x, int y0, int y1, COLORREF color);
void ui_dot(HDC dc, int cx, int cy, int radius, COLORREF color);
void ui_text(HDC dc, HFONT font, const wchar_t* text, RECT r, COLORREF color, UINT flags);
void ui_text_gradient(HDC dc, HFONT font, const wchar_t* text, RECT r, COLORREF top, COLORREF bottom, UINT flags);
void ui_text_xy(HDC dc, HFONT font, const wchar_t* text, int x, int y, COLORREF color);

// Double-buffered paint context. Draw into `dc` (memory DC); ui_paint_end
// blits it once through `target` (the BeginPaint DC, which is clipped to the
// invalid region and, thanks to WS_CLIPCHILDREN, never over child controls).
typedef struct UiPaint
{
    HDC dc;
    HDC target;
    HBITMAP bmp;
    HBITMAP old_bmp;
    PAINTSTRUCT ps;
    RECT rc;
} UiPaint;

void ui_paint_begin(HWND hwnd, UiPaint* p);
void ui_paint_end(HWND hwnd, UiPaint* p);

// ---------------------------------------------------------------------------
// WorstButton: small owner-painted child control.
// Sends WM_COMMAND (BN_CLICKED) to its parent on click.
// ---------------------------------------------------------------------------
#define WC_WORST_BTN L"WorstButton"

enum
{
    BTN_PRIMARY = 0,
    BTN_GHOST,
    BTN_SUBTLE,
    BTN_DANGER,
    BTN_NAV,
    BTN_CAPTION,
    BTN_CLOSE,
    BTN_SEG,
    BTN_CHECK
};

// Lucide icons (https://lucide.dev, ISC licensed), drawn as vector strokes
// in a 24x24 grid. Icon buttons keep their text caption for tooltips but
// paint only the glyph.
enum
{
    UI_ICON_NONE = 0,
    UI_ICON_SYRINGE,
    UI_ICON_SAVE,
    UI_ICON_ERASER,
    UI_ICON_PLAY,
    UI_ICON_FOLDER_OPEN,
    UI_ICON_REFRESH,
    UI_ICON_X,
    UI_ICON_PLUS,
    UI_ICON_TRASH,
    UI_ICON_CHEVRON_LEFT,
    UI_ICON_CHEVRON_RIGHT,
    UI_ICON_FILE_PLUS,
    UI_ICON_PANEL_LEFT_CLOSE,
    UI_ICON_PANEL_LEFT_OPEN
};

void ui_draw_icon(HDC dc, const RECT* rc, int icon, COLORREF color);

typedef struct WorstBtnState
{
    int style;
    COLORREF bg;
    int hover;
    int pressed;
    int active;
    int checked;
    int tracking;
    int icon; // UiIcon; 0 = paint the text caption instead
} WorstBtnState;

void btn_register_class(HINSTANCE inst);
HWND btn_create(HWND parent, int id, const wchar_t* text, int style, int x, int y, int w, int h);
// Draws a button in an arbitrary state (used by owner-drawn button strips).
void btn_draw_state(HDC dc, const RECT* rc, const wchar_t* text, const WorstBtnState* st, BOOL enabled, COLORREF bg);
void btn_set_bg(HWND hwnd, COLORREF bg);
void btn_set_active(HWND hwnd, BOOL active);
BOOL btn_get_active(HWND hwnd);
void btn_set_checked(HWND hwnd, BOOL checked);
BOOL btn_get_checked(HWND hwnd);
void btn_set_text(HWND hwnd, const wchar_t* text);
void btn_set_icon(HWND hwnd, int icon);
void btn_apply_font(HWND hwnd);

// Common path / file helpers shared by executor and setup.
BOOL path_join(wchar_t* out, size_t cap, const wchar_t* a, const wchar_t* b);
BOOL path_exists(const wchar_t* path);
BOOL dir_exists(const wchar_t* path);
BOOL ensure_dir(const wchar_t* path);
BOOL file_equals(const wchar_t* a, const wchar_t* b);
