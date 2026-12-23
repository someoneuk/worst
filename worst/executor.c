// Worst - internal executor GUI (native Win32, C only).
//
// Talks to the injected Module.dll inside RobloxPlayerBeta.exe through the
// per-instance PDX1/PDR1 control protocol registered under
// <install root>\.worst\instances\*.json, with the legacy 127.0.0.1:6969
// channel (<install root>\.worst\port.token) as a fallback.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS

#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"
#include "ui_common.h"
#include "ui_shell.h"
#include "complete_catalog.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "dwmapi.lib")

#define WORST_VERSION L"1.0.0"
#define WORST_VERSION_A "1.0.0"
#define WPATH 1024
#define APP_CLASS L"WorstExecutorWindow"
#define PREFERRED_ROBLOX_VERSION L"version-c1f9d027352b4852"
#define INSTANCE_TIMEOUT_MS 60000
#define TIMER_POLL 1
#define TIMER_FLASH 2

#define WM_APP_LOG (WM_APP + 1)
#define WM_APP_EXEC_DONE (WM_APP + 2)
#define WM_APP_INJECT_DONE (WM_APP + 3)

// ---------------------------------------------------------------------------
// Views and control identifiers
// ---------------------------------------------------------------------------
enum
{
    VIEW_EDITOR = 0,
    VIEW_SCRIPTS,
    VIEW_LOGS,
    VIEW_SETTINGS,
    VIEW_COUNT
};

enum
{
    IDC_NAV_EDITOR = 1001,
    IDC_NAV_SCRIPTS,
    IDC_NAV_LOGS,
    IDC_NAV_SETTINGS,
    IDC_BTN_INJECT = 1010,
    IDC_CAP_MIN = 1020,
    IDC_CAP_MAX,
    IDC_CAP_CLOSE,
    IDC_ED_EXECUTE = 1030,
    IDC_ED_CLEAR,
    IDC_ED_OPEN,
    IDC_ED_SAVE,
    IDC_SC_OPEN_FOLDER = 1040,
    IDC_SC_REFRESH,
    IDC_LOG_CLEAR = 1050,
    IDC_LOG_FOLDER,
    IDC_SET_OPEN_INSTALL = 1060,
    IDC_SET_OPEN_RUNTIME,
    IDC_SET_OPEN_SCRIPTS,
    IDC_SET_OPEN_AUTOEXEC,
    IDC_SET_RESYNC,
    IDC_SET_RESTORE,
    IDC_SET_AUTOINJECT,
    IDC_BTN_SIDEBAR = 1070
};

enum
{
    CONN_NONE = 0,
    CONN_INJECTING,
    CONN_CONNECTED
};

enum
{
    LOG_INFO = 0,
    LOG_OK,
    LOG_WARN,
    LOG_ERROR
};

// Log line origins. Executor (GUI) output and Roblox game output are painted
// in different colors so the two streams never blur together in the Logs view.
enum
{
    LOG_SRC_EXECUTOR = 0,
    LOG_SRC_ROBLOX = 1
};

#define C_LOG_EXEC RGB(0xA9, 0xC1, 0xE4)     // executor output (steel blue)
#define C_LOG_ROBX RGB(0xFF, 0xFF, 0xFF)     // Roblox output (pure white)
#define C_LOG_ROBX_ERR RGB(0xFF, 0x4D, 0x4D) // Roblox error output

// ---------------------------------------------------------------------------
// State structs
// ---------------------------------------------------------------------------
typedef struct LogEntry
{
    wchar_t* text;
    int level;
    int src; // LOG_SRC_*
    SYSTEMTIME time;
    int height;
    int wrap_width;
} LogEntry;

// One editor tab. `text` is synced from the EDIT control when the tab loses
// focus; `saved_text` is the content at last load/save (dirty = text differs).
#define MAX_TABS 32
typedef struct EditorTab
{
    wchar_t* text;
    wchar_t* saved_text;
    wchar_t name[128];
    wchar_t file[WPATH];
    BOOL dirty;
    int sel_start;
    int sel_end;
} EditorTab;

typedef struct TabRect
{
    RECT rc;
    RECT close_rc;
} TabRect;

typedef struct InstanceInfo
{
    wchar_t id[160];
    DWORD pid;
    int port;
    char token[64];
    unsigned long long created_ms;
    unsigned long long process_start;
    wchar_t username[64];
    unsigned long long place_id;
    wchar_t job_id[96];
    wchar_t version[32];
} InstanceInfo;

typedef struct ScriptItem
{
    wchar_t name[260];
    wchar_t full[WPATH];
    unsigned long long size;
    FILETIME mtime;
    int is_auto;
} ScriptItem;

typedef struct ScriptRow
{
    RECT row;
    RECT run_btn;
    RECT del_btn;
    int item;
} ScriptRow;

typedef struct ExecJob
{
    char* script;
    size_t length;
    wchar_t label[160];
} ExecJob;

typedef struct ExecResult
{
    int ok;
    wchar_t label[160];
    wchar_t message[2048];
} ExecResult;

typedef struct InjectResult
{
    int ok;
    wchar_t message[1024];
    InstanceInfo info;
} InjectResult;

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HINSTANCE g_inst;
static HWND g_hwnd;
static HWND g_edit;
static WNDPROC g_edit_old_proc;
static HBRUSH g_edit_brush;
static HFONT g_edit_font;
static DWORD g_ui_tid;
static HANDLE g_single_mutex;
static HDWP g_hdwp;
static UiShell g_shell;
static UiScroll g_set_scroll;
static UiHotBar g_set_hot;

static int g_view = VIEW_EDITOR;
static int g_conn = CONN_NONE;
static InstanceInfo g_instance;
static LONG g_pending_pid;
static wchar_t g_root[WPATH];
static wchar_t g_status[512] = L"Ready";
// Status flash: 1 = success (green), 2 = error (red); fades back to grey.
static int g_status_flash_kind;
static ULONGLONG g_status_flash_tick;
static HWND g_tooltips;

// Editor tabs
static EditorTab g_tabs[MAX_TABS];
static int g_tab_count;
static int g_tab_active;
static int g_tab_scroll_x; // px scrolled out of the tab bar's left edge
static TabRect g_tab_rects[MAX_TABS];
static RECT g_tab_new_rc;
static RECT g_tab_left_rc;
static RECT g_tab_right_rc;
static int g_tab_hover = -1;
static BOOL g_tab_close_hover;
static BOOL g_tab_new_hover;
static HWND g_rename_edit;
static WNDPROC g_rename_old_proc;
static int g_rename_tab = -1;
static BOOL g_rename_cancel;
static BOOL g_rename_done;

// Controls
static HWND g_nav[VIEW_COUNT];
static HWND g_btn_inject;
static HWND g_btn_sidebar;
static BOOL g_sidebar_hidden; // persisted in HKCU\Software\Worst\SidebarHidden
static HWND g_cap_min, g_cap_max, g_cap_close;
static HWND g_ed_execute, g_ed_clear, g_ed_open, g_ed_save;
static HWND g_sc_open, g_sc_refresh;
static HWND g_log_clear, g_log_folder;

// Logs
static LogEntry* g_logs;
static int g_log_count;
static int g_log_cap;
static HANDLE g_log_file = INVALID_HANDLE_VALUE;
static long g_log_scroll; // pixels scrolled up from the bottom
static int g_log_total_h;
static int g_log_wrap_w;
static int g_log_dirty = 1;

// Scripts
static ScriptItem* g_scripts;
static int g_script_count;
static ScriptRow* g_script_rows;
static int g_script_row_count;
static int g_script_scroll;

// Returns FALSE when another instance is already running (it gets focused).
static BOOL become_single_instance(const wchar_t* mutex_name, const wchar_t* cls, const wchar_t* title)
{
    g_single_mutex = CreateMutexW(NULL, TRUE, mutex_name);
    if (!g_single_mutex)
        return TRUE;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND existing = FindWindowW(cls, title);
        if (existing)
        {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return FALSE;
    }
    return TRUE;
}

// Subtle rounded corners are handled by the UiShell library (see ui_shell.c).

// ---------------------------------------------------------------------------
// Prototypes
// ---------------------------------------------------------------------------
static void log_msg(int level, const wchar_t* fmt, ...);
static void log_msg_src(int src, int level, const wchar_t* fmt, ...);
static void log_emit(int level, const wchar_t* text);
static void log_emit_src(int src, int level, const wchar_t* text);
static void status_flash(BOOL ok);
static void toggle_sidebar(void);
static void sidebar_refresh_button(void);
static EditorTab* tab_active(void);
static void tab_sync_from_editor(void);
static void tab_recompute_dirty(void);
static void tab_mark_dirty(void);
static void tab_switch_to(int idx);
static void tab_new_empty(void);
static void tab_close(int idx);
static void tab_load_active(void);
static void editor_stacks_clear(void);
static void completion_hide(void);
static void tabs_ensure_visible(int idx);
static wchar_t* get_editor_text(void);
static BOOL g_editor_restoring; // editor subclass suppresses undo snapshots while set
static void set_connected(const InstanceInfo* info, BOOL announce);
static void set_conn_state(int state);
static void switch_view(int view);
static void layout_controls(void);
static void refresh_scripts(void);
static void open_script_in_editor(const wchar_t* path);
static void editor_save(void);
static void editor_open(void);
static void start_execute_text(const wchar_t* text, const wchar_t* label);
static void start_execute_file(const wchar_t* path);
static void start_inject(void);
static RECT logs_list_rect(void);
static int status_h(void);
static void run_action(int id);
static void settings_sync(void);
static RECT settings_viewport(void);
static void shell_layout_cb(UiShell* sh);
static void shell_paint_cb(UiShell* sh, HDC dc, const RECT* rc);

// ===========================================================================
// Part 1: paths, files, registry, process helpers
// ===========================================================================
static void trim_trailing_sep(wchar_t* s)
{
    size_t n = wcslen(s);
    while (n > 0 && (s[n - 1] == L'\\' || s[n - 1] == L'/'))
        s[--n] = 0;
}

static void resolve_install_root(wchar_t* out, size_t cap)
{
    wchar_t buffer[WPATH];
    DWORD size = (DWORD)(sizeof(buffer) - sizeof(wchar_t));
    DWORD type = 0;
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
        buffer[0] = 0;
        LONG r = RegQueryValueExW(key, L"InstallPath", NULL, &type, (LPBYTE)buffer, &size);
        RegCloseKey(key);
        if (r == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && buffer[0])
        {
            trim_trailing_sep(buffer);
            if (buffer[0])
            {
                wcsncpy_s(out, cap, buffer, _TRUNCATE);
                return;
            }
        }
    }

    wchar_t local[WPATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", local, WPATH);
    if (len > 0 && len < WPATH)
    {
        _snwprintf_s(out, cap, _TRUNCATE, L"%s\\Worst", local);
        return;
    }
    wchar_t temp[WPATH];
    DWORD tlen = GetTempPathW(WPATH, temp);
    if (tlen > 0 && tlen < WPATH)
    {
        _snwprintf_s(out, cap, _TRUNCATE, L"%sWorst", temp);
        return;
    }
    wcsncpy_s(out, cap, L"Worst", _TRUNCATE);
}

static void root_path(wchar_t* out, size_t cap, const wchar_t* sub)
{
    if (!sub || !sub[0])
        wcsncpy_s(out, cap, g_root, _TRUNCATE);
    else
        path_join(out, cap, g_root, sub);
}

static BOOL dir_exists_w(const wchar_t* p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL file_exists_w(const wchar_t* p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL ensure_dir_w(const wchar_t* p)
{
    if (!p || !p[0])
        return FALSE;
    if (dir_exists_w(p))
        return TRUE;
    int r = SHCreateDirectoryExW(NULL, p, NULL);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

// One-time move of a pre-.worst install layout: <root>\exec_temp becomes
// <root>\.worst and <root>\runtime moves inside it. Best effort only: if a
// rename fails (old module still running, files locked), ensure_layout
// creates the fresh .worst tree alongside and the user re-injects.
static void migrate_legacy_layout(void)
{
    wchar_t oldp[WPATH], newp[WPATH];
    root_path(oldp, WPATH, L"exec_temp");
    root_path(newp, WPATH, L".worst");
    if (dir_exists_w(oldp) && !dir_exists_w(newp))
        MoveFileExW(oldp, newp, 0);
    ensure_dir_w(newp);

    root_path(oldp, WPATH, L"runtime");
    wchar_t newrt[WPATH];
    path_join(newrt, WPATH, newp, L"runtime");
    if (dir_exists_w(oldp) && !dir_exists_w(newrt))
        MoveFileExW(oldp, newrt, 0);
}

static void ensure_layout(void)
{
    migrate_legacy_layout();
    static const wchar_t* dirs[] = {L".worst", L".worst\\runtime", L"scripts", L"workspace", L"autoexec",
                                    L".worst\\instances", L".worst\\markers", L".worst\\logs",
                                    L".worst\\httpcache", L".worst\\monaco", L".worst\\webview2"};
    wchar_t p[WPATH];
    for (int i = 0; i < (int)(sizeof(dirs) / sizeof(dirs[0])); ++i)
    {
        root_path(p, WPATH, dirs[i]);
        ensure_dir_w(p);
    }
}

// Reads a whole file. Caller frees with free(). Returns NULL on failure.
static char* read_file_bytes(const wchar_t* path, size_t* out_len)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 32 * 1024 * 1024)
    {
        CloseHandle(h);
        return NULL;
    }
    size_t len = (size_t)sz.QuadPart;
    char* buf = (char*)malloc(len + 1);
    if (!buf)
    {
        CloseHandle(h);
        return NULL;
    }
    size_t got = 0;
    while (got < len)
    {
        DWORD r = 0;
        if (!ReadFile(h, buf + got, (DWORD)(len - got), &r, NULL) || r == 0)
            break;
        got += r;
    }
    CloseHandle(h);
    buf[got] = 0;
    if (out_len)
        *out_len = got;
    return buf;
}

static BOOL write_file_bytes(const wchar_t* path, const void* data, size_t len)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    const char* p = (const char*)data;
    size_t sent = 0;
    BOOL ok = TRUE;
    while (sent < len)
    {
        DWORD w = 0;
        if (!WriteFile(h, p + sent, (DWORD)(len - sent), &w, NULL) || w == 0)
        {
            ok = FALSE;
            break;
        }
        sent += w;
    }
    CloseHandle(h);
    return ok;
}

// UTF-8 (with optional BOM) or ANSI -> wide string. Caller frees.
static wchar_t* bytes_to_wide(const char* data, size_t len)
{
    if (!data)
        return NULL;
    const unsigned char* u = (const unsigned char*)data;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF)
    {
        data += 3;
        len -= 3;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, (int)len, NULL, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0)
    {
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, data, (int)len, NULL, 0);
    }
    if (n < 0)
        n = 0;
    wchar_t* out = (wchar_t*)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!out)
        return NULL;
    if (n > 0)
        MultiByteToWideChar(cp, flags, data, (int)len, out, n);
    out[n] = 0;
    return out;
}

static char* wide_to_utf8(const wchar_t* text, int wlen, size_t* out_len)
{
    if (wlen < 0)
        wlen = (int)wcslen(text);
    int n = WideCharToMultiByte(CP_UTF8, 0, text, wlen, NULL, 0, NULL, NULL);
    if (n < 0)
        n = 0;
    char* out = (char*)malloc((size_t)n + 1);
    if (!out)
        return NULL;
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, text, wlen, out, n, NULL, NULL);
    out[n] = 0;
    if (out_len)
        *out_len = (size_t)n;
    return out;
}

static void format_win_error(DWORD err, wchar_t* out, size_t cap)
{
    wchar_t* msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&msg, 0, NULL);
    if (n && msg)
    {
        while (n > 0 && (msg[n - 1] == L'\r' || msg[n - 1] == L'\n' || msg[n - 1] == L' '))
            msg[--n] = 0;
        _snwprintf_s(out, cap, _TRUNCATE, L"%s (error %lu)", msg, err);
        LocalFree(msg);
    }
    else
    {
        _snwprintf_s(out, cap, _TRUNCATE, L"Windows error %lu", err);
    }
}

// Copies src to dst. If overwrite is FALSE an existing dst is kept.
static BOOL copy_file_checked(const wchar_t* src, const wchar_t* dst, BOOL overwrite, wchar_t* err, size_t errcap)
{
    if (!CopyFileW(src, dst, overwrite ? FALSE : TRUE))
    {
        DWORD e = GetLastError();
        wchar_t desc[256];
        format_win_error(e, desc, 256);
        if (err && errcap)
            _snwprintf_s(err, errcap, _TRUNCATE, L"Could not copy %s: %s", src, desc);
        return FALSE;
    }
    return TRUE;
}

static void open_folder_path(const wchar_t* path)
{
    wchar_t dir[WPATH];
    wcsncpy_s(dir, WPATH, path, _TRUNCATE);
    if (!dir_exists_w(dir))
    {
        wchar_t parent[WPATH];
        wcsncpy_s(parent, WPATH, dir, _TRUNCATE);
        wchar_t* slash = wcsrchr(parent, L'\\');
        if (slash)
        {
            *slash = 0;
            ensure_dir_w(parent);
            ShellExecuteW(g_hwnd, L"open", parent, NULL, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteW(g_hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
}

static void open_folder_sub(const wchar_t* sub)
{
    wchar_t p[WPATH];
    root_path(p, WPATH, sub);
    ensure_dir_w(p);
    ShellExecuteW(g_hwnd, L"open", p, NULL, NULL, SW_SHOWNORMAL);
}

// All running RobloxPlayerBeta.exe PIDs (the emulator allows multi-instance,
// and a home-screen client can be sitting next to the in-game one).
static int find_roblox_pids(DWORD* out, int max)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);
    int count = 0;
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            if (_wcsicmp(pe.szExeFile, L"RobloxPlayerBeta.exe") == 0 && count < max)
                out[count++] = pe.th32ProcessID;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return count;
}

static DWORD find_roblox_pid(void)
{
    DWORD pids[16];
    const int n = find_roblox_pids(pids, 16);
    return n > 0 ? pids[0] : 0;
}

static BOOL find_roblox_version_dir(wchar_t* out, size_t cap)
{
    wchar_t local[WPATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", local, WPATH);
    if (len == 0 || len >= WPATH)
        return FALSE;
    wchar_t base[WPATH];
    _snwprintf_s(base, WPATH, _TRUNCATE, L"%s\\Roblox\\Versions", local);
    if (!dir_exists_w(base))
        return FALSE;

    wchar_t preferred[WPATH];
    path_join(preferred, WPATH, base, PREFERRED_ROBLOX_VERSION);
    wchar_t exe[WPATH];
    path_join(exe, WPATH, preferred, L"RobloxPlayerBeta.exe");
    if (file_exists_w(exe))
    {
        wcsncpy_s(out, cap, preferred, _TRUNCATE);
        return TRUE;
    }

    // Otherwise pick the most recently modified version folder that has the exe.
    wchar_t pattern[WPATH];
    path_join(pattern, WPATH, base, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pattern, &fd);
    if (hf == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL found = FALSE;
    ULARGE_INTEGER best;
    best.QuadPart = 0;
    wchar_t best_path[WPATH];
    best_path[0] = 0;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        wchar_t cand[WPATH], cand_exe[WPATH];
        path_join(cand, WPATH, base, fd.cFileName);
        path_join(cand_exe, WPATH, cand, L"RobloxPlayerBeta.exe");
        if (!file_exists_w(cand_exe))
            continue;
        ULARGE_INTEGER stamp;
        stamp.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        stamp.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        if (!found || stamp.QuadPart > best.QuadPart)
        {
            found = TRUE;
            best = stamp;
            wcsncpy_s(best_path, WPATH, cand, _TRUNCATE);
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    if (found)
        wcsncpy_s(out, cap, best_path, _TRUNCATE);
    return found;
}

// ===========================================================================
// Part 2: runtime sync, Roblox target status, restore
// ===========================================================================
typedef struct RobloxTargetStatus
{
    BOOL found;
    wchar_t dir[WPATH];
    BOOL emulator_installed;
    BOOL backup_present;
    BOOL module_present;
    BOOL ini_present;
} RobloxTargetStatus;

static RobloxTargetStatus g_target;
static DWORD g_target_checked_at;

// ---------------------------------------------------------------------------
// Auto-inject setting (HKCU\Software\Worst\AutoInject, default off).
//
// The emulator loads module.dll at Roblox startup when emu.ini says
// load_module=true. With auto-inject off, launching Roblox never loads Worst
// by itself; the user clicks Inject in the executor instead, which loads the
// module into the already-running Roblox process.
// ---------------------------------------------------------------------------
static BOOL g_auto_inject;
static void refresh_target_status(BOOL force);

// Rewrites the load_module line of an emu.ini buffer. Returns a malloc'd
// buffer the caller must free.
static char* emu_ini_transform(const char* data, size_t len, BOOL on, size_t* out_len)
{
    char replacement[48];
    const int repl_len = _snprintf(replacement, sizeof(replacement), "load_module = %s", on ? "true" : "false");
    char* out = (char*)malloc(len + 64);
    if (!out)
        return NULL;
    size_t o = 0;
    BOOL found = FALSE;
    size_t i = 0;
    while (i < len)
    {
        size_t line_start = i;
        while (i < len && data[i] != '\n')
            ++i;
        size_t line_end = i; // excludes '\n'
        if (i < len)
            ++i; // consume '\n'
        const BOOL had_crlf = line_end > line_start && data[line_end - 1] == '\r';
        size_t content_end = had_crlf ? line_end - 1 : line_end;

        size_t p = line_start;
        while (p < content_end && (data[p] == ' ' || data[p] == '\t'))
            ++p;
        BOOL is_key = FALSE;
        if (content_end - p >= 11 && _strnicmp(data + p, "load_module", 11) == 0)
        {
            size_t q = p + 11;
            while (q < content_end && (data[q] == ' ' || data[q] == '\t'))
                ++q;
            is_key = q < content_end && data[q] == '=';
        }
        if (is_key && !found)
        {
            found = TRUE;
            memcpy(out + o, replacement, (size_t)repl_len);
            o += (size_t)repl_len;
        }
        else
        {
            memcpy(out + o, data + line_start, line_end - line_start);
            o += line_end - line_start;
        }
        if (had_crlf || i <= len)
        {
            // Preserve the line ending we just consumed (plain '\n' lines keep
            // it; CRLF lines already copied their '\r' above).
            if (i > line_end)
                out[o++] = '\n';
        }
    }
    if (!found)
    {
        if (o < 2 || out[o - 1] != '\n')
        {
            if (o >= 1 && out[o - 1] == '\r')
                out[o++] = '\n';
            else
            {
                out[o++] = '\r';
                out[o++] = '\n';
            }
        }
        const int extra = _snprintf(out + o, 64, "load_module = %s\r\n", on ? "true" : "false");
        o += (size_t)extra;
    }
    *out_len = o;
    return out;
}

static BOOL emu_ini_write(const wchar_t* src, const wchar_t* dst, BOOL on)
{
    if (wcscmp(src, dst) == 0)
    {
        size_t len = 0;
        char* data = read_file_bytes(src, &len);
        if (!data)
            return FALSE;
        size_t out_len = 0;
        char* out = emu_ini_transform(data, len, on, &out_len);
        free(data);
        if (!out)
            return FALSE;
        BOOL ok = write_file_bytes(dst, out, out_len);
        free(out);
        return ok;
    }
    size_t len = 0;
    char* data = read_file_bytes(src, &len);
    if (!data)
        return FALSE;
    size_t out_len = 0;
    char* out = emu_ini_transform(data, len, on, &out_len);
    free(data);
    if (!out)
        return FALSE;
    BOOL ok = write_file_bytes(dst, out, out_len);
    free(out);
    return ok;
}

// Applies the auto-inject setting to the runtime emu.ini and, when a Roblox
// version folder is present, to the copy synced into it.
static void apply_auto_inject_files(void)
{
    wchar_t rt_ini[WPATH];
    root_path(rt_ini, WPATH, L".worst\\runtime\\emu.ini");
    emu_ini_write(rt_ini, rt_ini, g_auto_inject);

    wchar_t target[WPATH];
    if (find_roblox_version_dir(target, WPATH))
    {
        wchar_t tini[WPATH];
        path_join(tini, WPATH, target, L"emu.ini");
        if (file_exists_w(tini))
            emu_ini_write(tini, tini, g_auto_inject);
    }
}

static void set_auto_inject(BOOL on)
{
    g_auto_inject = on;
    HKEY key = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) ==
        ERROR_SUCCESS)
    {
        DWORD v = on ? 1 : 0;
        RegSetValueExW(key, L"AutoInject", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
        RegCloseKey(key);
    }
    apply_auto_inject_files();
    refresh_target_status(TRUE);
}

// Missing registry value defaults to off: Worst must never auto-inject into
// every Roblox launch unless the user turned the setting on.
static void init_auto_inject(void)
{
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
        DWORD v = 0, sz = sizeof(v);
        if (RegQueryValueExW(key, L"AutoInject", NULL, NULL, (LPBYTE)&v, &sz) == ERROR_SUCCESS && sz == sizeof(DWORD))
        {
            g_auto_inject = v != 0;
            RegCloseKey(key);
            apply_auto_inject_files();
            return;
        }
        RegCloseKey(key);
    }
    set_auto_inject(FALSE);
}

static void inspect_roblox_target(RobloxTargetStatus* st)
{
    ZeroMemory(st, sizeof(*st));
    st->found = find_roblox_version_dir(st->dir, WPATH);
    if (!st->found)
        return;
    wchar_t rt_emu[WPATH], rt_mod[WPATH], rt_ini[WPATH];
    root_path(rt_emu, WPATH, L".worst\\runtime\\RobloxPlayerBeta.dll");
    root_path(rt_mod, WPATH, L".worst\\runtime\\module.dll");
    root_path(rt_ini, WPATH, L".worst\\runtime\\emu.ini");
    wchar_t dll[WPATH], backup[WPATH], mod[WPATH], ini[WPATH];
    path_join(dll, WPATH, st->dir, L"RobloxPlayerBeta.dll");
    path_join(backup, WPATH, st->dir, L"RobloxPlayerBeta.dll.worst_backup");
    path_join(mod, WPATH, st->dir, L"module.dll");
    path_join(ini, WPATH, st->dir, L"emu.ini");
    st->emulator_installed = file_exists_w(rt_emu) && file_exists_w(dll) && file_equals(dll, rt_emu);
    st->backup_present = file_exists_w(backup);
    st->module_present = file_exists_w(rt_mod) && file_exists_w(mod) && file_equals(mod, rt_mod);
    st->ini_present = file_exists_w(rt_ini) && file_exists_w(ini) && file_equals(ini, rt_ini);
}

static void refresh_target_status(BOOL force)
{
    DWORD now = GetTickCount();
    if (!force && now - g_target_checked_at < 3000)
        return;
    g_target_checked_at = now;
    inspect_roblox_target(&g_target);
}

static void target_folder_name(wchar_t* out, size_t cap)
{
    if (!g_target.found || !g_target.dir[0])
    {
        wcsncpy_s(out, cap, L"Roblox not found", _TRUNCATE);
        return;
    }
    const wchar_t* base = wcsrchr(g_target.dir, L'\\');
    wcsncpy_s(out, cap, base ? base + 1 : g_target.dir, _TRUNCATE);
}

// Copies the runtime emulator and module into the Roblox version folder.
// The original RobloxPlayerBeta.dll is preserved once as .worst_backup.
// emu.ini is always written with the current auto-inject setting applied.
static BOOL sync_runtime_files_ex(wchar_t* err, size_t errcap, BOOL allow_running, BOOL include_emulator)
{
    wchar_t rt_emu[WPATH], rt_mod[WPATH], rt_ini[WPATH];
    root_path(rt_emu, WPATH, L".worst\\runtime\\RobloxPlayerBeta.dll");
    root_path(rt_mod, WPATH, L".worst\\runtime\\module.dll");
    root_path(rt_ini, WPATH, L".worst\\runtime\\emu.ini");
    if (!file_exists_w(rt_emu) || !file_exists_w(rt_mod) || !file_exists_w(rt_ini))
    {
        _snwprintf_s(err, errcap, _TRUNCATE,
                     L"Runtime files are missing from %s\\.worst\\runtime. Run setup.exe again to repair the installation.",
                     g_root);
        return FALSE;
    }

    wchar_t target[WPATH];
    if (!find_roblox_version_dir(target, WPATH))
    {
        _snwprintf_s(err, errcap, _TRUNCATE,
                     L"Roblox was not found under %%LOCALAPPDATA%%\\Roblox\\Versions. Install Roblox first.");
        return FALSE;
    }
    if (!allow_running)
    {
        DWORD running = find_roblox_pid();
        if (running != 0)
        {
            _snwprintf_s(err, errcap, _TRUNCATE,
                         L"Roblox is already running (PID %lu). Close Roblox, then click Resync runtime again.",
                         running);
            return FALSE;
        }
    }

    wchar_t dll[WPATH], backup[WPATH], tmod[WPATH], tini[WPATH];
    path_join(dll, WPATH, target, L"RobloxPlayerBeta.dll");
    path_join(backup, WPATH, target, L"RobloxPlayerBeta.dll.worst_backup");
    path_join(tmod, WPATH, target, L"module.dll");
    path_join(tini, WPATH, target, L"emu.ini");

    if (include_emulator)
    {
        const BOOL already_ours = file_exists_w(dll) && file_equals(dll, rt_emu);
        if (!already_ours)
        {
            if (!file_exists_w(backup))
            {
                if (!file_exists_w(dll))
                {
                    _snwprintf_s(err, errcap, _TRUNCATE, L"RobloxPlayerBeta.dll was not found in %s.", target);
                    return FALSE;
                }
                wchar_t desc[256];
                if (!CopyFileW(dll, backup, TRUE))
                {
                    format_win_error(GetLastError(), desc, 256);
                    _snwprintf_s(err, errcap, _TRUNCATE, L"Could not back up the original RobloxPlayerBeta.dll: %s",
                                 desc);
                    return FALSE;
                }
            }
            if (!copy_file_checked(rt_emu, dll, TRUE, err, errcap))
                return FALSE;
        }
    }
    if (!copy_file_checked(rt_mod, tmod, TRUE, err, errcap))
        return FALSE;
    if (!emu_ini_write(rt_ini, tini, g_auto_inject))
    {
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not write emu.ini into %s.", target);
        return FALSE;
    }
    refresh_target_status(TRUE);
    return TRUE;
}

static BOOL sync_runtime_files(wchar_t* err, size_t errcap)
{
    return sync_runtime_files_ex(err, errcap, FALSE, TRUE);
}

// Inject-into-running sync: module.dll (and emu.ini per the auto-inject
// setting) only. The emulator DLL is never swapped under a running Roblox.
static BOOL ensure_module_for_inject(wchar_t* err, size_t errcap)
{
    return sync_runtime_files_ex(err, errcap, TRUE, FALSE);
}

static BOOL restore_roblox_dll(wchar_t* err, size_t errcap)
{
    DWORD running = find_roblox_pid();
    if (running != 0)
    {
        _snwprintf_s(err, errcap, _TRUNCATE, L"Roblox is already running (PID %lu). Close Roblox before restoring.",
                     running);
        return FALSE;
    }
    wchar_t target[WPATH];
    if (!find_roblox_version_dir(target, WPATH))
    {
        wcsncpy_s(err, errcap, L"Roblox was not found under %LOCALAPPDATA%\\Roblox\\Versions.", _TRUNCATE);
        return FALSE;
    }
    wchar_t dll[WPATH], backup[WPATH], tmod[WPATH], tini[WPATH];
    path_join(dll, WPATH, target, L"RobloxPlayerBeta.dll");
    path_join(backup, WPATH, target, L"RobloxPlayerBeta.dll.worst_backup");
    path_join(tmod, WPATH, target, L"module.dll");
    path_join(tini, WPATH, target, L"emu.ini");
    if (!file_exists_w(backup))
    {
        _snwprintf_s(err, errcap, _TRUNCATE,
                     L"No Worst backup was found in %s. This Roblox version has not been modified by Worst.", target);
        return FALSE;
    }
    if (!MoveFileExW(backup, dll, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
    {
        wchar_t desc[256];
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not restore the original RobloxPlayerBeta.dll: %s", desc);
        return FALSE;
    }
    DeleteFileW(tmod);
    DeleteFileW(tini);
    refresh_target_status(TRUE);
    return TRUE;
}

// ===========================================================================
// Part 3: instance registry + PDX1/PDR1 + legacy channel
// ===========================================================================
static void narrow_to_wide(const char* src, wchar_t* dst, size_t cap)
{
    if (!dst || cap == 0)
        return;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, (int)cap);
    if (n <= 0)
        wcsncpy_s(dst, cap, L"", _TRUNCATE);
}

static const char* json_find_value(const char* json, const char* key)
{
    char pat[80];
    _snprintf(pat, sizeof(pat), "\"%s\"", key);
    pat[sizeof(pat) - 1] = 0;
    const char* p = strstr(json, pat);
    if (!p)
        return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    if (*p != ':')
        return NULL;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    return p;
}

// Reads a JSON string or scalar value into out (unquoted).
static BOOL json_get_scalar(const char* json, const char* key, char* out, size_t cap)
{
    const char* p = json_find_value(json, key);
    if (!p || !out || cap == 0)
        return FALSE;
    size_t n = 0;
    if (*p == '"')
    {
        ++p;
        while (*p && *p != '"')
        {
            char c = *p++;
            if (c == '\\' && *p)
            {
                char e = *p++;
                switch (e)
                {
                case 'n':
                    c = '\n';
                    break;
                case 'r':
                    c = '\r';
                    break;
                case 't':
                    c = '\t';
                    break;
                case 'u':
                    for (int i = 0; i < 4 && *p; ++i)
                        ++p;
                    c = '?';
                    break;
                default:
                    c = e;
                    break;
                }
            }
            if (n + 1 < cap)
                out[n++] = c;
        }
        out[n] = 0;
        return *p == '"';
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n')
    {
        if (n + 1 < cap)
            out[n++] = *p;
        ++p;
    }
    out[n] = 0;
    return n > 0;
}

static BOOL parse_instance_file(const wchar_t* path, InstanceInfo* out)
{
    ZeroMemory(out, sizeof(*out));
    size_t len = 0;
    char* data = read_file_bytes(path, &len);
    if (!data)
        return FALSE;
    char v[256];
    if (json_get_scalar(data, "id", v, sizeof(v)))
        narrow_to_wide(v, out->id, 160);
    if (json_get_scalar(data, "pid", v, sizeof(v)))
        out->pid = (DWORD)strtoul(v, NULL, 10);
    if (json_get_scalar(data, "port", v, sizeof(v)))
        out->port = atoi(v);
    if (json_get_scalar(data, "token", v, sizeof(v)))
        strncpy_s(out->token, sizeof(out->token), v, _TRUNCATE);
    if (json_get_scalar(data, "created_ms", v, sizeof(v)))
        out->created_ms = _strtoui64(v, NULL, 10);
    if (json_get_scalar(data, "process_start", v, sizeof(v)))
        out->process_start = _strtoui64(v, NULL, 16);
    if (json_get_scalar(data, "username", v, sizeof(v)))
        narrow_to_wide(v, out->username, 64);
    if (json_get_scalar(data, "place_id", v, sizeof(v)))
        out->place_id = _strtoui64(v, NULL, 10);
    if (json_get_scalar(data, "job_id", v, sizeof(v)))
        narrow_to_wide(v, out->job_id, 96);
    if (json_get_scalar(data, "version", v, sizeof(v)))
        narrow_to_wide(v, out->version, 32);
    free(data);
    return out->pid != 0 && out->port > 0 && out->port <= 65535 && strlen(out->token) == 32 &&
           out->process_start != 0;
}

static BOOL instance_live(const InstanceInfo* info)
{
    if (!info->pid)
        return FALSE;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info->pid);
    if (!p)
        return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    BOOL alive = GetExitCodeProcess(p, &code) && code == STILL_ACTIVE;
    if (alive && info->process_start != 0)
    {
        FILETIME c, e, k, u;
        if (GetProcessTimes(p, &c, &e, &k, &u))
        {
            ULARGE_INTEGER li;
            li.LowPart = c.dwLowDateTime;
            li.HighPart = c.dwHighDateTime;
            if (li.QuadPart != info->process_start)
                alive = FALSE;
        }
    }
    CloseHandle(p);
    return alive;
}

// Live-instance ranking for want_pid == 0: an in-game client (place_id set)
// always beats a home-screen client, whichever registered first. Picking the
// home client sent scripts to a process that queues them forever, so
// loadstring(game:HttpGet(...)) looked broken in the actual game.
static int instance_rank(const InstanceInfo* info)
{
    if (info->place_id != 0)
        return 2;
    if (info->username[0])
        return 1;
    return 0;
}

// Finds a live registered instance. want_pid == 0 picks the best-ranked one
// (in-game first, then newest).
static BOOL instance_scan(InstanceInfo* out, DWORD want_pid)
{
    wchar_t dir[WPATH], pattern[WPATH];
    root_path(dir, WPATH, L".worst\\instances");
    path_join(pattern, WPATH, dir, L"*.json");
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pattern, &fd);
    if (hf == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL found = FALSE;
    int best_rank = -1;
    unsigned long long best_created = 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        wchar_t full[WPATH];
        path_join(full, WPATH, dir, fd.cFileName);
        InstanceInfo info;
        if (!parse_instance_file(full, &info))
            continue;
        if (want_pid != 0 && info.pid != want_pid)
            continue;
        if (!instance_live(&info))
            continue;
        const int rank = (want_pid != 0) ? 2 : instance_rank(&info);
        if (!found || rank > best_rank || (rank == best_rank && info.created_ms > best_created))
        {
            found = TRUE;
            best_rank = rank;
            best_created = info.created_ms;
            *out = info;
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    return found;
}

static void put_be32(unsigned char* p, unsigned int v)
{
    p[0] = (unsigned char)((v >> 24) & 0xFF);
    p[1] = (unsigned char)((v >> 16) & 0xFF);
    p[2] = (unsigned char)((v >> 8) & 0xFF);
    p[3] = (unsigned char)(v & 0xFF);
}

static void put_be64(unsigned char* p, unsigned long long v)
{
    for (int i = 0; i < 8; ++i)
        p[i] = (unsigned char)((v >> (56 - i * 8)) & 0xFF);
}

static unsigned int get_be32(const unsigned char* p)
{
    return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) | ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static unsigned long long get_be64(const unsigned char* p)
{
    unsigned long long v = 0;
    for (int i = 0; i < 8; ++i)
        v = (v << 8) | p[i];
    return v;
}

static BOOL send_all(SOCKET s, const void* data, size_t len)
{
    const char* p = (const char*)data;
    size_t sent = 0;
    while (sent < len)
    {
        int n = send(s, p + sent, (int)(len - sent), 0);
        if (n <= 0)
            return FALSE;
        sent += (size_t)n;
    }
    return TRUE;
}

static BOOL recv_all(SOCKET s, void* data, size_t len)
{
    char* p = (char*)data;
    size_t got = 0;
    while (got < len)
    {
        int n = recv(s, p + got, (int)(len - got), 0);
        if (n <= 0)
            return FALSE;
        got += (size_t)n;
    }
    return TRUE;
}

static SOCKET connect_loopback(int port, DWORD timeout_ms)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    DWORD tv = timeout_ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
    struct sockaddr_in addr;
    ZeroMemory(&addr, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR)
    {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

static unsigned long long next_request_id(void)
{
    static LONG64 seq = 0;
    LONG64 n = InterlockedIncrement64(&seq);
    unsigned long long id = ((unsigned long long)GetTickCount64() << 20) ^ ((unsigned long long)n * 0x9E3779B97F4A7C15ull) ^
                            ((unsigned long long)GetCurrentProcessId() << 40);
    return id ? id : 1;
}

// Returns 0 = accepted, 1 = module reported failure, 2 = transport error.
static int pdx1_execute(const InstanceInfo* info, const char* script, size_t len, wchar_t* out, size_t cap)
{
    out[0] = 0;
    if (len > 8u * 1024u * 1024u)
    {
        wcsncpy_s(out, cap, L"Script exceeds the 8 MB limit.", _TRUNCATE);
        return 1;
    }
    SOCKET s = connect_loopback(info->port, 16000);
    if (s == INVALID_SOCKET)
    {
        _snwprintf_s(out, cap, _TRUNCATE, L"Could not connect to the instance control port %d", info->port);
        return 2;
    }

    unsigned char header[32 + 4 + 4 + 8 + 4];
    ZeroMemory(header, sizeof(header));
    memcpy(header, info->token, 32);
    put_be32(header + 32, 0x50445831u); // "PDX1"
    put_be32(header + 36, 1u);          // execute
    const unsigned long long req_id = next_request_id();
    put_be64(header + 40, req_id);
    put_be32(header + 48, (unsigned int)len);

    if (!send_all(s, header, sizeof(header)) || (len > 0 && !send_all(s, script, len)))
    {
        closesocket(s);
        wcsncpy_s(out, cap, L"Sending the script to the instance failed", _TRUNCATE);
        return 2;
    }

    unsigned char rh[20];
    if (!recv_all(s, rh, sizeof(rh)))
    {
        closesocket(s);
        wcsncpy_s(out, cap, L"No response from the instance control port", _TRUNCATE);
        return 2;
    }

    const unsigned int magic = get_be32(rh);
    const unsigned long long rid = get_be64(rh + 4);
    const unsigned int status = get_be32(rh + 12);
    const unsigned int mlen = get_be32(rh + 16);
    if (magic != 0x50445832u || rid != req_id || mlen > 65536)
    {
        closesocket(s);
        wcsncpy_s(out, cap, L"Invalid response from the instance", _TRUNCATE);
        return 2;
    }

    char* raw = NULL;
    if (mlen > 0)
    {
        raw = (char*)malloc((size_t)mlen + 1);
        if (!raw || !recv_all(s, raw, mlen))
        {
            free(raw);
            closesocket(s);
            wcsncpy_s(out, cap, L"Truncated response from the instance", _TRUNCATE);
            return 2;
        }
        raw[mlen] = 0;
    }
    closesocket(s);

    if (raw)
    {
        wchar_t* wmsg = bytes_to_wide(raw, mlen);
        if (wmsg)
        {
            wcsncpy_s(out, cap, wmsg, _TRUNCATE);
            free(wmsg);
        }
        else
        {
            wcsncpy_s(out, cap, L"Request finished", _TRUNCATE);
        }
        free(raw);
    }
    else
    {
        wcsncpy_s(out, cap, status == 0 ? L"Compiled and scheduled" : L"Request failed", _TRUNCATE);
    }

    if (status == 0 || status == 2)
        return 0;
    return 1;
}

static BOOL legacy_execute(const char* script, size_t len, wchar_t* out, size_t cap)
{
    out[0] = 0;
    if (len == 0 || len > 8u * 1024u * 1024u)
        return FALSE;
    wchar_t token_path[WPATH];
    root_path(token_path, WPATH, L".worst\\port.token");
    size_t tlen = 0;
    char* token = read_file_bytes(token_path, &tlen);
    if (!token || tlen < 32)
    {
        free(token);
        return FALSE;
    }
    SOCKET s = connect_loopback(6969, 4000);
    if (s == INVALID_SOCKET)
    {
        free(token);
        return FALSE;
    }
    unsigned char lenbuf[4];
    put_be32(lenbuf, (unsigned int)len);
    BOOL ok = send_all(s, token, 32) && send_all(s, lenbuf, 4) && send_all(s, script, len);
    closesocket(s);
    free(token);
    if (!ok)
        return FALSE;
    wcsncpy_s(out, cap, L"Sent through the legacy channel (127.0.0.1:6969)", _TRUNCATE);
    return TRUE;
}

// ===========================================================================
// Part 4: worker threads (execute / inject)
// ===========================================================================
static DWORD WINAPI exec_worker(LPVOID param)
{
    ExecJob* job = (ExecJob*)param;
    ExecResult* res = (ExecResult*)calloc(1, sizeof(ExecResult));
    if (res)
    {
        wcsncpy_s(res->label, 160, job->label, _TRUNCATE);
        InstanceInfo info;
        int outcome = 0; // 0 ok, 1 failed
        // Execute into the connected instance when there is one, so the PID
        // shown in the status bar is the PID that actually ran the script.
        BOOL have_info = (g_conn == CONN_CONNECTED && instance_scan(&info, g_instance.pid)) || instance_scan(&info, 0);
        if (have_info)
        {
            wchar_t msg[1500];
            int r = pdx1_execute(&info, job->script, job->length, msg, 1500);
            if (r == 0)
            {
                res->ok = 1;
                _snwprintf_s(res->message, 2048, _TRUNCATE, L"%s (PID %lu)", msg, info.pid);
            }
            else if (r == 1)
            {
                res->ok = 0;
                wcsncpy_s(res->message, 2048, msg, _TRUNCATE);
            }
            else
            {
                wchar_t legacy[600];
                if (legacy_execute(job->script, job->length, legacy, 600))
                {
                    res->ok = 1;
                    wcsncpy_s(res->message, 2048, legacy, _TRUNCATE);
                }
                else
                {
                    res->ok = 0;
                    _snwprintf_s(res->message, 2048, _TRUNCATE,
                                 L"%s. The instance did not answer on its control port; try injecting again.", msg);
                }
            }
        }
        else
        {
            wchar_t legacy[600];
            if (legacy_execute(job->script, job->length, legacy, 600))
            {
                res->ok = 1;
                wcsncpy_s(res->message, 2048, legacy, _TRUNCATE);
            }
            else
            {
                res->ok = 0;
                wcsncpy_s(res->message, 2048, L"Not injected. Launch Roblox first, then click Inject.", _TRUNCATE);
            }
        }
        (void)outcome;
        PostMessageW(g_hwnd, WM_APP_EXEC_DONE, 0, (LPARAM)res);
    }
    free(job->script);
    free(job);
    return 0;
}

static void launch_exec_job(ExecJob* job)
{
    log_msg(LOG_INFO, L"Executing %s (%u bytes)...", job->label, (unsigned)job->length);
    _snwprintf_s(g_status, 512, _TRUNCATE, L"Executing %s...", job->label);
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    HANDLE t = CreateThread(NULL, 0, exec_worker, job, 0, NULL);
    if (t)
    {
        CloseHandle(t);
    }
    else
    {
        log_msg(LOG_ERROR, L"Could not start the execution worker.");
        free(job->script);
        free(job);
    }
}

static void start_execute_text(const wchar_t* text, const wchar_t* label)
{
    if (!text || !text[0])
    {
        log_msg(LOG_WARN, L"Nothing to execute - the editor is empty.");
        _snwprintf_s(g_status, 512, _TRUNCATE, L"Nothing to execute");
        InvalidateRect(g_hwnd, NULL, FALSE);
        return;
    }
    size_t wlen = wcslen(text);
    if (wlen > 4u * 1024u * 1024u)
    {
        log_msg(LOG_WARN, L"Script is too large to execute (limit is 8 MB of UTF-8).");
        return;
    }
    ExecJob* job = (ExecJob*)calloc(1, sizeof(ExecJob));
    if (!job)
        return;
    job->script = wide_to_utf8(text, (int)wlen, &job->length);
    wcsncpy_s(job->label, 160, label ? label : L"Editor script", _TRUNCATE);
    if (!job->script || job->length == 0)
    {
        log_msg(LOG_WARN, L"Nothing to execute - the script is empty.");
        free(job->script);
        free(job);
        return;
    }
    launch_exec_job(job);
}

static void start_execute_file(const wchar_t* path)
{
    size_t len = 0;
    char* data = read_file_bytes(path, &len);
    if (!data)
    {
        log_msg(LOG_ERROR, L"Could not read script: %s", path);
        return;
    }
    const unsigned char* u = (const unsigned char*)data;
    size_t skip = 0;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF)
        skip = 3;
    if (len - skip == 0)
    {
        log_msg(LOG_WARN, L"Script is empty: %s", path);
        free(data);
        return;
    }
    ExecJob* job = (ExecJob*)calloc(1, sizeof(ExecJob));
    if (!job)
    {
        free(data);
        return;
    }
    job->length = len - skip;
    job->script = (char*)malloc(job->length + 1);
    if (!job->script)
    {
        free(job);
        free(data);
        return;
    }
    memcpy(job->script, data + skip, job->length);
    job->script[job->length] = 0;
    free(data);
    const wchar_t* base = wcsrchr(path, L'\\');
    wcsncpy_s(job->label, 160, base ? base + 1 : path, _TRUNCATE);
    launch_exec_job(job);
}

// Classic remote-thread DLL load into an already-running Roblox process.
// Inject never launches Roblox itself: the user starts Roblox (and joins the
// game they want), then Inject finds that PID and loads module.dll into it.
static BOOL remote_load_library(DWORD pid, const wchar_t* path, wchar_t* err, size_t errcap)
{
    wchar_t desc[256];
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                  PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc)
    {
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"OpenProcess on Roblox (PID %lu) failed: %s", pid, desc);
        return FALSE;
    }
    const SIZE_T bytes = (wcslen(path) + 1) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(proc, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
    {
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"VirtualAllocEx in Roblox (PID %lu) failed: %s", pid, desc);
        CloseHandle(proc);
        return FALSE;
    }
    if (!WriteProcessMemory(proc, remote, path, bytes, NULL))
    {
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"WriteProcessMemory into Roblox (PID %lu) failed: %s", pid, desc);
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return FALSE;
    }
    FARPROC load_library = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HANDLE thread = CreateRemoteThread(proc, NULL, 0, (LPTHREAD_START_ROUTINE)load_library, remote, 0, NULL);
    if (!thread)
    {
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"CreateRemoteThread in Roblox (PID %lu) failed: %s", pid, desc);
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return FALSE;
    }
    const DWORD wait = WaitForSingleObject(thread, 60000);
    DWORD code = 0;
    const BOOL got_code = GetExitCodeThread(thread, &code);
    CloseHandle(thread);
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    if (wait != WAIT_OBJECT_0)
    {
        _snwprintf_s(err, errcap, _TRUNCATE, L"Loading module.dll into Roblox (PID %lu) timed out.", pid);
        return FALSE;
    }
    if (!got_code || code == 0)
    {
        _snwprintf_s(err, errcap, _TRUNCATE,
                     L"LoadLibraryW inside Roblox (PID %lu) returned 0 - the module did not load "
                     L"(it may already be loaded, or the running client rejected it).",
                     pid);
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI inject_worker(LPVOID param)
{
    (void)param;
    InjectResult* res = (InjectResult*)calloc(1, sizeof(InjectResult));
    if (!res)
        return 0;

    wchar_t err[1024];
    err[0] = 0;
    InstanceInfo info;

    // Already loaded (auto-inject, or a previous Inject)? Just attach.
    if (instance_scan(&info, 0))
    {
        res->ok = 1;
        res->info = info;
        _snwprintf_s(res->message, 1024, _TRUNCATE, L"Worst is already loaded in Roblox (PID %lu) - attached",
                     info.pid);
        goto done;
    }

    {
        DWORD pids[16];
        const int count = find_roblox_pids(pids, 16);
        if (count == 0)
        {
            wcsncpy_s(err, 1024, L"Roblox is not running. Launch Roblox and join a game first, then click Inject.",
                      _TRUNCATE);
            goto done;
        }

        if (!ensure_module_for_inject(err, 1024))
            goto done;
        wchar_t target[WPATH];
        find_roblox_version_dir(target, WPATH);
        wchar_t modpath[WPATH];
        path_join(modpath, WPATH, target, L"module.dll");
        log_msg(LOG_INFO, L"Found running Roblox (%d process%s); loading module.dll into %s", count,
                count == 1 ? L"" : L"es", modpath);

        BOOL attempted = FALSE;
        for (int i = 0; i < count; ++i)
        {
            InterlockedExchange(&g_pending_pid, (LONG)pids[i]);
            if (instance_scan(&info, pids[i]))
            {
                res->ok = 1;
                res->info = info;
                _snwprintf_s(res->message, 1024, _TRUNCATE, L"Injected into Roblox (PID %lu)", pids[i]);
                goto done;
            }
            wchar_t rerr[512];
            rerr[0] = 0;
            if (remote_load_library(pids[i], modpath, rerr, 512))
            {
                attempted = TRUE;
                log_msg(LOG_INFO, L"Module.dll load thread finished in Roblox (PID %lu); waiting for it to register...",
                        pids[i]);
            }
            else
            {
                log_msg(LOG_ERROR, L"%s", rerr);
            }
        }

        if (attempted)
        {
            const ULONGLONG deadline = GetTickCount64() + INSTANCE_TIMEOUT_MS;
            BOOL warned = FALSE;
            while (GetTickCount64() < deadline)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (instance_scan(&info, pids[i]))
                    {
                        res->ok = 1;
                        res->info = info;
                        _snwprintf_s(res->message, 1024, _TRUNCATE, L"Injected into Roblox (PID %lu)", pids[i]);
                        goto done;
                    }
                }
                if (!warned && deadline - GetTickCount64() < INSTANCE_TIMEOUT_MS - 12000)
                {
                    warned = TRUE;
                    log_msg(LOG_INFO, L"Still waiting for the module to register with the executor...");
                }
                Sleep(350);
            }
        }

        _snwprintf_s(err, 1024, _TRUNCATE,
                     L"Roblox is running (PID %lu%s), but Worst did not register after loading module.dll. "
                     L"Try enabling Auto-inject in Settings, close and relaunch Roblox, then click Inject. "
                     L"Module diagnostics: %s\\.worst\\logs",
                     pids[0], count > 1 ? L", ..." : L"", g_root);
    }

done:
    InterlockedExchange(&g_pending_pid, 0);
    if (!res->ok && !res->message[0])
        wcsncpy_s(res->message, 1024, err[0] ? err : L"Could not inject into Roblox.", _TRUNCATE);
    PostMessageW(g_hwnd, WM_APP_INJECT_DONE, 0, (LPARAM)res);
    return 0;
}

static void start_inject(void)
{
    if (g_conn == CONN_INJECTING)
    {
        log_msg(LOG_INFO, L"Injection is already in progress...");
        return;
    }
    if (g_conn == CONN_CONNECTED)
    {
        log_msg(LOG_INFO, L"Already injected into Roblox (PID %lu).", g_instance.pid);
        _snwprintf_s(g_status, 512, _TRUNCATE, L"Already injected (PID %lu)", g_instance.pid);
        InvalidateRect(g_hwnd, NULL, FALSE);
        return;
    }
    set_conn_state(CONN_INJECTING);
    log_msg(LOG_INFO, L"Injecting Worst into the running Roblox...");
    if (g_btn_inject)
        EnableWindow(g_btn_inject, FALSE);
    HANDLE t = CreateThread(NULL, 0, inject_worker, NULL, 0, NULL);
    if (t)
    {
        CloseHandle(t);
    }
    else
    {
        log_msg(LOG_ERROR, L"Could not start the injection worker.");
        set_conn_state(CONN_NONE);
        if (g_btn_inject)
            EnableWindow(g_btn_inject, TRUE);
    }
}

// ===========================================================================
// Part 5: logging + status
// ===========================================================================
#define MAX_LOG_ENTRIES 3000
#define MAX_LOG_LINE_CHARS 1800

static const wchar_t* log_level_text(int level)
{
    switch (level)
    {
    case LOG_OK:
        return L"OK";
    case LOG_WARN:
        return L"WARN";
    case LOG_ERROR:
        return L"ERROR";
    default:
        return L"INFO";
    }
}

static void log_file_write(int src, int level, const SYSTEMTIME* st, const wchar_t* text)
{
    if (g_log_file == INVALID_HANDLE_VALUE)
        return;
    wchar_t line[MAX_LOG_LINE_CHARS + 80];
    int n = _snwprintf_s(line, MAX_LOG_LINE_CHARS + 80, _TRUNCATE, L"%02u:%02u:%02u [%s %s] %s\r\n", st->wHour,
                         st->wMinute, st->wSecond, src == LOG_SRC_ROBLOX ? L"ROBX" : L"EXEC",
                         log_level_text(level), text);
    if (n <= 0)
        return;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, line, n, NULL, 0, NULL, NULL);
    if (bytes <= 0)
        return;
    char* utf8 = (char*)malloc((size_t)bytes);
    if (!utf8)
        return;
    WideCharToMultiByte(CP_UTF8, 0, line, n, utf8, bytes, NULL, NULL);
    DWORD written = 0;
    WriteFile(g_log_file, utf8, (DWORD)bytes, &written, NULL);
    free(utf8);
}

static void log_append_entry(int src, int level, const SYSTEMTIME* st, const wchar_t* text, int len)
{
    if (g_log_count >= MAX_LOG_ENTRIES)
    {
        free(g_logs[0].text);
        memmove(g_logs, g_logs + 1, (size_t)(g_log_count - 1) * sizeof(LogEntry));
        --g_log_count;
    }
    if (g_log_count >= g_log_cap)
    {
        int newcap = g_log_cap ? g_log_cap * 2 : 128;
        LogEntry* grown = (LogEntry*)realloc(g_logs, (size_t)newcap * sizeof(LogEntry));
        if (!grown)
            return;
        g_logs = grown;
        g_log_cap = newcap;
    }
    wchar_t* copy = (wchar_t*)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!copy)
        return;
    memcpy(copy, text, (size_t)len * sizeof(wchar_t));
    copy[len] = 0;
    LogEntry* e = &g_logs[g_log_count++];
    e->text = copy;
    e->level = level;
    e->src = src;
    e->time = *st;
    e->height = 0;
    e->wrap_width = 0;
    log_file_write(src, level, st, copy);
}

static void log_emit(int level, const wchar_t* text)
{
    log_emit_src(LOG_SRC_EXECUTOR, level, text);
}

static void log_emit_src(int src, int level, const wchar_t* text)
{
    if (!text)
        return;
    // Success/error outcomes flash the status-bar text green/red (it then
    // fades back to grey). Roblox error output flashes red too.
    if (level == LOG_OK)
        status_flash(TRUE);
    else if (level == LOG_ERROR)
        status_flash(FALSE);
    SYSTEMTIME st;
    GetLocalTime(&st);
    const wchar_t* p = text;
    while (*p)
    {
        const wchar_t* start = p;
        while (*p && *p != L'\n' && *p != L'\r')
            ++p;
        int len = (int)(p - start);
        while (len > 0 && (start[len - 1] == L' ' || start[len - 1] == L'\t'))
            --len;
        if (len > 0)
        {
            int offset = 0;
            while (offset < len)
            {
                int chunk = len - offset;
                if (chunk > MAX_LOG_LINE_CHARS)
                    chunk = MAX_LOG_LINE_CHARS;
                log_append_entry(src, level, &st, start + offset, chunk);
                offset += chunk;
            }
        }
        while (*p == L'\n' || *p == L'\r')
            ++p;
    }
    g_log_dirty = 1;
    if (g_hwnd && g_view == VIEW_LOGS)
    {
        RECT lr = logs_list_rect();
        InvalidateRect(g_hwnd, &lr, FALSE);
    }
}

static void log_msg_v(int src, int level, const wchar_t* fmt, va_list ap)
{
    va_list ap2;
    ap2 = ap;
    int n = _vscwprintf(fmt, ap);
    if (n < 0)
    {
        va_end(ap2);
        return;
    }
    wchar_t* buf = (wchar_t*)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!buf)
    {
        va_end(ap2);
        return;
    }
    _vsnwprintf_s(buf, (size_t)n + 1, _TRUNCATE, fmt, ap2);
    va_end(ap2);

    if (GetCurrentThreadId() == g_ui_tid)
    {
        log_emit_src(src, level, buf);
    }
    else
    {
        wchar_t* copy = _wcsdup(buf);
        if (copy && !PostMessageW(g_hwnd, WM_APP_LOG, (WPARAM)level, (LPARAM)copy))
            free(copy);
    }
    free(buf);
}

static void log_msg(int level, const wchar_t* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_msg_v(LOG_SRC_EXECUTOR, level, fmt, ap);
    va_end(ap);
}

static void log_msg_src(int src, int level, const wchar_t* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_msg_v(src, level, fmt, ap);
    va_end(ap);
}

static void clear_logs(void)
{
    for (int i = 0; i < g_log_count; ++i)
        free(g_logs[i].text);
    g_log_count = 0;
    g_log_scroll = 0;
    g_log_total_h = 0;
    g_log_dirty = 1;
    log_msg(LOG_INFO, L"Logs cleared.");
}

// Flashes the status-bar text green (success) or red (error) for ~1.2 s,
// fading back to the resting grey. Driven by TIMER_FLASH repaints.
static void status_flash(BOOL ok)
{
    if (!g_hwnd)
        return;
    g_status_flash_kind = ok ? 1 : 2;
    g_status_flash_tick = GetTickCount64();
    SetTimer(g_hwnd, TIMER_FLASH, 33, NULL);
    RECT sr;
    GetClientRect(g_hwnd, &sr);
    sr.top = sr.bottom - status_h();
    InvalidateRect(g_hwnd, &sr, FALSE);
}

static void set_status_fmt(const wchar_t* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(g_status, 512, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (g_hwnd)
    {
        RECT sr;
        GetClientRect(g_hwnd, &sr);
        sr.top = sr.bottom - status_h();
        InvalidateRect(g_hwnd, &sr, FALSE);
    }
}

static void set_conn_state(int state)
{
    g_conn = state;
    if (state == CONN_INJECTING)
        wcsncpy_s(g_status, 512, L"Injecting...", _TRUNCATE);
    else if (state == CONN_NONE)
        wcsncpy_s(g_status, 512, L"Not injected", _TRUNCATE);
    if (g_hwnd)
    {
        if (g_btn_inject)
            EnableWindow(g_btn_inject, TRUE);
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void set_connected(const InstanceInfo* info, BOOL announce)
{
    const BOOL changed =
        (g_conn != CONN_CONNECTED || g_instance.pid != info->pid || wcscmp(g_instance.id, info->id) != 0);
    g_conn = CONN_CONNECTED;
    g_instance = *info;
    _snwprintf_s(g_status, 512, _TRUNCATE, L"Injected into Roblox (PID %lu)", info->pid);
    if (g_btn_inject)
    {
        EnableWindow(g_btn_inject, TRUE);
        btn_set_text(g_btn_inject, L"Inject");
    }
    if (changed && (announce || TRUE))
    {
        if (info->username[0])
            log_msg(LOG_OK, L"Connected to Roblox (PID %lu, user %s, place %llu).", info->pid, info->username,
                    info->place_id);
        else
            log_msg(LOG_OK, L"Connected to Roblox (PID %lu).", info->pid);
    }
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
}

static void poll_instances(void)
{
    const BOOL t_found = g_target.found;
    const BOOL t_emu = g_target.emulator_installed;
    const BOOL t_bak = g_target.backup_present;
    const BOOL t_mod = g_target.module_present;
    const BOOL t_ini = g_target.ini_present;
    wchar_t t_dir[WPATH];
    wcsncpy_s(t_dir, WPATH, g_target.dir, _TRUNCATE);
    refresh_target_status(FALSE);
    if (g_view == VIEW_SETTINGS && g_hwnd &&
        (t_found != g_target.found || t_emu != g_target.emulator_installed || t_bak != g_target.backup_present ||
         t_mod != g_target.module_present || t_ini != g_target.ini_present || wcscmp(t_dir, g_target.dir) != 0))
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_conn == CONN_INJECTING)
        return;

    InstanceInfo info;
    if (g_conn == CONN_CONNECTED && instance_scan(&info, g_instance.pid))
    {
        const BOOL was_homeless = g_instance.place_id == 0 && !g_instance.username[0];
        if (wcscmp(g_instance.id, info.id) != 0 || g_instance.pid != info.pid)
            set_connected(&info, TRUE);
        else
            g_instance = info; // keep place/username fresh (module rewrites the file on join)
        if (was_homeless)
        {
            // Connected to a home-screen client but a game is running in
            // another one: follow the user into the game instead of
            // queueing scripts in the home-screen process forever.
            InstanceInfo best;
            if (instance_scan(&best, 0) && best.pid != g_instance.pid && best.place_id != 0)
            {
                log_msg(LOG_INFO, L"Switched to the in-game Roblox instance (PID %lu).", best.pid);
                set_connected(&best, TRUE);
            }
        }
        return;
    }
    if (instance_scan(&info, 0))
    {
        if (g_conn != CONN_CONNECTED || g_instance.pid != info.pid || wcscmp(g_instance.id, info.id) != 0)
            set_connected(&info, TRUE);
        return;
    }
    if (g_conn == CONN_CONNECTED)
    {
        log_msg(LOG_WARN, L"Roblox instance (PID %lu) disconnected.", g_instance.pid);
        g_conn = CONN_NONE;
        ZeroMemory(&g_instance, sizeof(g_instance));
        wcsncpy_s(g_status, 512, L"Not injected", _TRUNCATE);
        if (g_hwnd)
            InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

// Tails .worst\logs\prints-<pid>.log, written by the module's print/warn
// mirror, so game print() output shows up in this Logs view instead of only
// in Roblox's own output console.
static DWORD g_prints_pid;
static ULONGLONG g_prints_offset;
static BOOL g_prints_primed;

static void poll_prints(void)
{
    if (g_conn != CONN_CONNECTED || g_instance.pid == 0)
        return;
    wchar_t dir[WPATH];
    root_path(dir, WPATH, L".worst\\logs");
    wchar_t path[WPATH];
    _snwprintf_s(path, WPATH, _TRUNCATE, L"%s\\prints-%lu.log", dir, (unsigned long)g_instance.pid);
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        if (g_prints_pid != g_instance.pid)
        {
            g_prints_pid = g_instance.pid;
            g_prints_offset = 0;
            g_prints_primed = FALSE;
        }
        return;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size))
    {
        CloseHandle(h);
        return;
    }
    const ULONGLONG total = (ULONGLONG)size.QuadPart;
    if (g_prints_pid != g_instance.pid)
    {
        g_prints_pid = g_instance.pid;
        g_prints_offset = 0;
        g_prints_primed = FALSE;
    }
    if (total < g_prints_offset)
    {
        g_prints_offset = 0;
        g_prints_primed = FALSE;
    }
    if (!g_prints_primed)
    {
        // First sight of this instance's prints: replay only the tail
        // (last ~64 KB starting after a newline), not the whole session.
        ULONGLONG found = total;
        if (total <= 65536)
        {
            found = 0;
        }
        else
        {
            const ULONGLONG start = total - 65536;
            LARGE_INTEGER at;
            at.QuadPart = (LONGLONG)start;
            if (SetFilePointerEx(h, at, NULL, FILE_BEGIN))
            {
                char probe[8192];
                ULONGLONG pos = start;
                DWORD got = 0;
                while (pos < total && ReadFile(h, probe, sizeof(probe), &got, NULL) && got > 0)
                {
                    const char* nl = (const char*)memchr(probe, '\n', got);
                    if (nl)
                    {
                        found = pos + (ULONGLONG)(nl - probe) + 1;
                        break;
                    }
                    pos += got;
                }
            }
        }
        g_prints_offset = found;
        g_prints_primed = TRUE;
    }
    if (total <= g_prints_offset)
    {
        CloseHandle(h);
        return;
    }

    const ULONGLONG avail = total - g_prints_offset;
    const DWORD want = avail > 262144 ? 262144 : (DWORD)avail;
    char* buf = (char*)malloc((size_t)want + 1);
    if (!buf)
    {
        CloseHandle(h);
        return;
    }
    LARGE_INTEGER at;
    at.QuadPart = (LONGLONG)g_prints_offset;
    DWORD got = 0;
    const BOOL ok = SetFilePointerEx(h, at, NULL, FILE_BEGIN) && ReadFile(h, buf, want, &got, NULL);
    CloseHandle(h);
    if (!ok || got == 0)
    {
        free(buf);
        return;
    }

    // Consume only complete lines (through the last '\n'); a line still being
    // written waits for the next poll. An oversized single line is consumed
    // whole so it cannot wedge the tail.
    DWORD take = 0;
    for (DWORD i = got; i > 0; --i)
    {
        if (buf[i - 1] == '\n')
        {
            take = i;
            break;
        }
    }
    if (take == 0)
    {
        if (got < want)
        {
            free(buf);
            return; // partial line at EOF; wait for the rest
        }
        take = got;
    }

    ULONGLONG consumed = 0;
    DWORD pos = 0;
    int lines_done = 0;
    while (pos < take && lines_done < 500)
    {
        DWORD eol = pos;
        while (eol < take && buf[eol] != '\n')
            ++eol;
        DWORD linelen = eol - pos;
        if (linelen > 0 && buf[pos + linelen - 1] == '\r')
            linelen--;
        if (linelen > 0)
        {
            int level = LOG_INFO;
            const char* text = buf + pos;
            DWORD textlen = linelen;
            if (linelen > 7 && memcmp(text, "[warn] ", 7) == 0)
            {
                level = LOG_WARN;
                text += 7;
                textlen -= 7;
            }
            else if (linelen > 8 && memcmp(text, "[error] ", 8) == 0)
            {
                level = LOG_ERROR;
                text += 8;
                textlen -= 8;
            }
            wchar_t* wide = bytes_to_wide(text, textlen);
            if (wide)
            {
                log_msg_src(LOG_SRC_ROBLOX, level, L"%s", wide);
                free(wide);
            }
        }
        consumed = (eol < take) ? (ULONGLONG)eol + 1 : (ULONGLONG)eol;
        pos = eol + 1;
        ++lines_done;
    }
    g_prints_offset += consumed;
    free(buf);
}

// ===========================================================================
// Part 6: scripts folder + editor file actions
// ===========================================================================

static void scripts_add_dir(const wchar_t* sub, int is_auto)
{
    wchar_t dir[WPATH], pattern[WPATH];
    root_path(dir, WPATH, sub);
    ensure_dir_w(dir);
    path_join(pattern, WPATH, dir, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pattern, &fd);
    if (hf == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        const wchar_t* ext = wcsrchr(fd.cFileName, L'.');
        if (!ext || (_wcsicmp(ext, L".lua") != 0 && _wcsicmp(ext, L".luau") != 0 && _wcsicmp(ext, L".txt") != 0))
            continue;
        if (g_script_count >= 512)
            break;
        ScriptItem* it = &g_scripts[g_script_count++];
        ZeroMemory(it, sizeof(*it));
        wcsncpy_s(it->name, 260, fd.cFileName, _TRUNCATE);
        path_join(it->full, WPATH, dir, fd.cFileName);
        it->size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        it->mtime = fd.ftLastWriteTime;
        it->is_auto = is_auto;
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

static void refresh_scripts(void)
{
    if (!g_scripts)
    {
        g_scripts = (ScriptItem*)calloc(512, sizeof(ScriptItem));
        if (!g_scripts)
            return;
    }
    g_script_count = 0;
    scripts_add_dir(L"scripts", 0);
    scripts_add_dir(L"autoexec", 1);
    for (int i = 1; i < g_script_count; ++i)
    {
        ScriptItem key = g_scripts[i];
        int j = i - 1;
        while (j >= 0 && (g_scripts[j].is_auto > key.is_auto ||
                          (g_scripts[j].is_auto == key.is_auto && _wcsicmp(g_scripts[j].name, key.name) > 0)))
        {
            g_scripts[j + 1] = g_scripts[j];
            --j;
        }
        g_scripts[j + 1] = key;
    }
    g_script_scroll = 0;
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
}

// Defined with the editor subclass below; declared here for Clear/Open.
static void editor_snapshot_before(BOOL typing);

// ---------------------------------------------------------------------------
// Editor tabs. The EDIT control always shows the active tab; switching syncs
// its text/selection into the tab first, then loads the new tab's text.
// ---------------------------------------------------------------------------
static int g_untitled_seq;

static EditorTab* tab_active(void)
{
    if (g_tab_count <= 0)
        return NULL;
    if (g_tab_active < 0 || g_tab_active >= g_tab_count)
        g_tab_active = 0;
    return &g_tabs[g_tab_active];
}

static void tab_free_contents(EditorTab* t)
{
    free(t->text);
    free(t->saved_text);
    t->text = NULL;
    t->saved_text = NULL;
}

static void tab_set_saved(EditorTab* t, const wchar_t* text)
{
    free(t->saved_text);
    t->saved_text = _wcsdup(text ? text : L"");
}

static void tab_recompute_dirty(void)
{
    EditorTab* t = tab_active();
    wchar_t* cur = get_editor_text();
    if (t && cur)
        t->dirty = !(t->saved_text && wcscmp(cur, t->saved_text) == 0);
    free(cur);
}

static void tab_mark_dirty(void)
{
    EditorTab* t = tab_active();
    if (t)
        t->dirty = TRUE;
}

static void tab_sync_from_editor(void)
{
    EditorTab* t = tab_active();
    if (!t || !g_edit)
        return;
    free(t->text);
    t->text = get_editor_text();
    int s = 0, e = 0;
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
    t->sel_start = s;
    t->sel_end = e;
    tab_recompute_dirty();
}

static void tab_load_active(void)
{
    EditorTab* t = tab_active();
    if (!t || !g_edit)
        return;
    completion_hide();
    g_editor_restoring = TRUE;
    SetWindowTextW(g_edit, t->text ? t->text : L"");
    const int len = GetWindowTextLengthW(g_edit);
    int s = t->sel_start, e = t->sel_end;
    if (s < 0)
        s = 0;
    if (s > len)
        s = len;
    if (e < s)
        e = s;
    if (e > len)
        e = len;
    SendMessageW(g_edit, EM_SETSEL, s, e);
    g_editor_restoring = FALSE;
    editor_stacks_clear(); // undo history belongs to the tab that was showing
    tabs_ensure_visible(g_tab_active);
}

static const wchar_t* path_base_name(const wchar_t* path)
{
    const wchar_t* base = wcsrchr(path, L'\\');
    if (!base)
        base = wcsrchr(path, L'/');
    return base ? base + 1 : path;
}

static void tab_make_untitled_name(wchar_t* out, size_t cap)
{
    _snwprintf_s(out, cap, _TRUNCATE, L"Untitled-%d", ++g_untitled_seq);
}

// Appends a tab (does not switch). Returns its index, or -1 when full.
static int tab_append(const wchar_t* name, const wchar_t* file, const wchar_t* text)
{
    if (g_tab_count >= MAX_TABS)
    {
        log_msg(LOG_WARN, L"Tab limit (%d) reached.", MAX_TABS);
        return -1;
    }
    EditorTab* t = &g_tabs[g_tab_count];
    ZeroMemory(t, sizeof(*t));
    t->text = _wcsdup(text ? text : L"");
    t->saved_text = _wcsdup(text ? text : L"");
    wcsncpy_s(t->name, 128, name && name[0] ? name : L"Untitled", _TRUNCATE);
    if (file)
        wcsncpy_s(t->file, WPATH, file, _TRUNCATE);
    t->dirty = FALSE;
    return g_tab_count++;
}

static void tab_switch_to(int idx)
{
    if (idx < 0 || idx >= g_tab_count || idx == g_tab_active)
    {
        if (idx == g_tab_active && g_edit)
            tabs_ensure_visible(idx);
        return;
    }
    tab_sync_from_editor();
    g_tab_active = idx;
    tab_load_active();
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_edit)
        SetFocus(g_edit);
}

// Creates a fresh empty tab, switches to it, and returns its index.
static int tab_create_blank(void)
{
    tab_sync_from_editor();
    wchar_t name[128];
    tab_make_untitled_name(name, 128);
    const int idx = tab_append(name, NULL, L"");
    if (idx < 0)
        return -1;
    g_tab_active = idx;
    tab_load_active();
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_edit)
        SetFocus(g_edit);
    return idx;
}

static void tab_new_empty(void)
{
    if (tab_create_blank() >= 0)
    {
        log_msg(LOG_INFO, L"New tab.");
        set_status_fmt(L"New tab");
    }
}

// Closes one tab. The active tab's replacement is loaded; closing the last
// tab leaves a fresh blank one (an editor always shows something).
static void tab_close(int idx)
{
    if (idx < 0 || idx >= g_tab_count)
        return;
    if (idx == g_tab_active)
        tab_sync_from_editor();
    EditorTab* t = &g_tabs[idx];
    if (t->dirty)
    {
        wchar_t msg[512];
        _snwprintf_s(msg, 512, _TRUNCATE, L"Close \"%s\" without saving?", t->name);
        if (MessageBoxW(g_hwnd, msg, L"Worst - Close tab", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
    }
    const BOOL was_active = (idx == g_tab_active);
    const wchar_t* closed_name = t->name;
    wchar_t closed_copy[128];
    wcsncpy_s(closed_copy, 128, closed_name, _TRUNCATE);
    tab_free_contents(t);
    for (int i = idx; i + 1 < g_tab_count; ++i)
        g_tabs[i] = g_tabs[i + 1];
    g_tab_count--;
    ZeroMemory(&g_tabs[g_tab_count], sizeof(EditorTab));
    if (g_tab_count == 0)
    {
        wchar_t name[128];
        tab_make_untitled_name(name, 128);
        tab_append(name, NULL, L"");
        g_tab_active = 0;
        tab_load_active();
    }
    else if (was_active)
    {
        if (g_tab_active >= g_tab_count)
            g_tab_active = g_tab_count - 1;
        tab_load_active();
    }
    else if (idx < g_tab_active)
    {
        g_tab_active--;
    }
    log_msg(LOG_INFO, L"Closed tab %s.", closed_copy);
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_edit)
        SetFocus(g_edit);
}

static void tab_close_others(int keep)
{
    if (keep < 0 || keep >= g_tab_count)
        return;
    tab_sync_from_editor();
    int dirty = 0;
    for (int i = 0; i < g_tab_count; ++i)
        if (i != keep && g_tabs[i].dirty)
            dirty++;
    if (dirty > 0)
    {
        wchar_t msg[256];
        _snwprintf_s(msg, 256, _TRUNCATE, L"Close %d unsaved tab%s without saving?", dirty, dirty == 1 ? L"" : L"s");
        if (MessageBoxW(g_hwnd, msg, L"Worst - Close tabs", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
    }
    EditorTab kept = g_tabs[keep];
    for (int i = 0; i < g_tab_count; ++i)
    {
        if (i == keep)
            continue;
        tab_free_contents(&g_tabs[i]);
    }
    g_tabs[0] = kept;
    for (int i = 1; i < g_tab_count; ++i)
        ZeroMemory(&g_tabs[i], sizeof(EditorTab));
    g_tab_count = 1;
    g_tab_active = 0;
    g_tab_scroll_x = 0;
    g_tab_hover = -1;
    tab_load_active();
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_edit)
        SetFocus(g_edit);
}

static wchar_t* get_editor_text(void)
{
    if (!g_edit)
        return NULL;
    int len = GetWindowTextLengthW(g_edit);
    if (len < 0)
        len = 0;
    wchar_t* buf = (wchar_t*)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!buf)
        return NULL;
    GetWindowTextW(g_edit, buf, len + 1);
    return buf;
}

static void open_script_in_editor(const wchar_t* path)
{
    size_t len = 0;
    char* data = read_file_bytes(path, &len);
    if (!data)
    {
        log_msg(LOG_ERROR, L"Could not read %s", path);
        return;
    }
    wchar_t* text = bytes_to_wide(data, len);
    free(data);
    if (!text)
    {
        log_msg(LOG_ERROR, L"Could not decode %s", path);
        return;
    }
    // Already open? Switch to that tab instead of duplicating it.
    for (int i = 0; i < g_tab_count; ++i)
    {
        if (g_tabs[i].file[0] && _wcsicmp(g_tabs[i].file, path) == 0)
        {
            free(text);
            switch_view(VIEW_EDITOR);
            tab_switch_to(i);
            if (g_edit)
                SetFocus(g_edit);
            log_msg(LOG_INFO, L"Opened %s in the editor.", path_base_name(path));
            set_status_fmt(L"Opened %s", path_base_name(path));
            return;
        }
    }
    tab_sync_from_editor();
    const int idx = tab_append(path_base_name(path), path, text);
    free(text);
    if (idx < 0)
        return;
    g_tab_active = idx;
    switch_view(VIEW_EDITOR);
    tab_load_active();
    if (g_edit)
        SetFocus(g_edit);
    log_msg(LOG_INFO, L"Opened %s in the editor.", path_base_name(path));
    set_status_fmt(L"Opened %s", path_base_name(path));
}

static void editor_execute(void)
{
    wchar_t* text = get_editor_text();
    if (!text)
        return;
    start_execute_text(text, L"Editor script");
    free(text);
    // Keep keyboard focus in the editor after Execute so Ctrl+Z / typing work
    // immediately instead of landing on the (now focused) button.
    if (g_edit)
        SetFocus(g_edit);
}

static void editor_clear(void)
{
    completion_hide();
    if (g_edit)
    {
        editor_snapshot_before(FALSE); // Ctrl+Z brings cleared text back
        SetWindowTextW(g_edit, L"");
        SetFocus(g_edit);
    }
    EditorTab* t = tab_active();
    if (t)
    {
        t->file[0] = 0;
        wchar_t name[128];
        tab_make_untitled_name(name, 128);
        wcsncpy_s(t->name, 128, name, _TRUNCATE);
        free(t->text);
        t->text = _wcsdup(L"");
        t->sel_start = t->sel_end = 0;
        tab_recompute_dirty();
    }
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    log_msg(LOG_INFO, L"Editor cleared.");
    set_status_fmt(L"Editor cleared");
}

static void editor_open(void)
{
    wchar_t file[WPATH];
    file[0] = 0;
    wchar_t init_dir[WPATH];
    root_path(init_dir, WPATH, L"scripts");
    ensure_dir_w(init_dir);
    static const wchar_t filter[] = L"Luau scripts (*.lua;*.luau;*.txt)\0*.lua;*.luau;*.txt\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = file;
    ofn.nMaxFile = WPATH;
    ofn.lpstrInitialDir = init_dir;
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn))
        open_script_in_editor(file);
}

static void editor_save(void)
{
    wchar_t* text = get_editor_text();
    if (!text)
        return;
    EditorTab* tab = tab_active();
    wchar_t path[WPATH];
    path[0] = 0;
    if (tab && tab->file[0])
    {
        wcsncpy_s(path, WPATH, tab->file, _TRUNCATE);
    }
    else
    {
        wchar_t init_dir[WPATH];
        root_path(init_dir, WPATH, L"scripts");
        ensure_dir_w(init_dir);
        static const wchar_t filter[] = L"Luau scripts (*.lua)\0*.lua\0All files (*.*)\0*.*\0\0";
        if (tab && wcslen(tab->name) > 4 && _wcsicmp(tab->name + wcslen(tab->name) - 4, L".lua") != 0 &&
            wcslen(tab->name) < WPATH - 8)
            _snwprintf_s(path, WPATH, _TRUNCATE, L"%s.lua", tab->name);
        else
            wcsncpy_s(path, WPATH, L"script.lua", _TRUNCATE);
        OPENFILENAMEW ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = filter;
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = path;
        ofn.nMaxFile = WPATH;
        ofn.lpstrInitialDir = init_dir;
        ofn.lpstrDefExt = L"lua";
        ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
        if (!GetSaveFileNameW(&ofn))
        {
            free(text);
            return;
        }
    }
    size_t bytes = 0;
    char* utf8 = wide_to_utf8(text, (int)wcslen(text), &bytes);
    free(text);
    if (!utf8)
        return;
    BOOL ok = write_file_bytes(path, utf8, bytes);
    free(utf8);
    const wchar_t* base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    if (ok)
    {
        if (tab)
        {
            wcsncpy_s(tab->file, WPATH, path, _TRUNCATE);
            wcsncpy_s(tab->name, 128, base, _TRUNCATE);
            wchar_t* cur = get_editor_text();
            free(tab->text);
            tab->text = cur;
            tab_set_saved(tab, cur);
            tab->dirty = FALSE;
        }
        log_msg(LOG_OK, L"Saved %s (%u bytes).", base, (unsigned)bytes);
        set_status_fmt(L"Saved %s", base);
        refresh_scripts();
        if (g_edit)
            SetFocus(g_edit);
    }
    else
    {
        log_msg(LOG_ERROR, L"Could not save %s", path);
        set_status_fmt(L"Save failed");
    }
}

// ===========================================================================
// Part 7: views, layout, settings actions, list geometry
// ===========================================================================
static const wchar_t* g_view_titles[VIEW_COUNT] = {L"Editor", L"Scripts", L"Logs", L"Settings"};
static const wchar_t* g_view_subs[VIEW_COUNT] = {
    L"Write Luau and execute it in the injected Roblox instance.",
    L"Scripts from the scripts and autoexec folders. Click one to open it, or run it directly.",
    L"Session activity for this executor window.",
    L"Installation, runtime target and maintenance actions."};

static int title_h(void)
{
    return ui_s(42);
}

static int status_h(void)
{
    return ui_s(28);
}

static int sidebar_w(void)
{
    return g_sidebar_hidden ? 0 : ui_s(188);
}

static int body_top_for(const RECT* content)
{
    // The header is packed tight at every width and DPI: the title and
    // subtitle rows share the height of the 32px square icon buttons (they
    // sit beside the title, right-aligned), and the body starts right below
    // the divider. (An earlier width-based "stack the buttons on their own
    // row" branch left a dead band under the subtitle whenever the scaled
    // content width fell under the threshold -- e.g. sidebar hidden on a
    // high-DPI display -- so the stacked layout is gone for good.)
    (void)content;
    return content->top + ui_s(58);
}

static RECT get_content_rect(void)
{
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    RECT out;
    out.left = sidebar_w() + ui_s(28);
    out.right = rc.right - ui_s(28);
    out.top = title_h() + ui_s(14);
    out.bottom = rc.bottom - status_h();
    if (out.right < out.left + ui_s(200))
        out.right = out.left + ui_s(200);
    if (out.bottom < out.top + ui_s(200))
        out.bottom = out.top + ui_s(200);
    return out;
}

#define SET_CARD_SHORT 150
#define SET_CARD_GAP 18
#define SET_CARD_TALL 122

static RECT settings_viewport(void)
{
    RECT c = get_content_rect();
    RECT v;
    v.left = c.left;
    v.right = c.right;
    v.top = body_top_for(&c) + ui_s(6);
    v.bottom = c.bottom - ui_s(4);
    if (v.bottom < v.top)
        v.bottom = v.top;
    return v;
}

// Card heights are measured, not fixed: the Roblox target status and the
// folders hint wrap, and at the minimum window width they need more lines.
typedef struct SettingsLayout
{
    int gutter;    // ui_scroll_gutter() while the view overflows, else 0
    int card_w;
    int c0_h; // Installation (informative)
    int c1_h; // Roblox target (informative)
    int c2_h; // Folders (informative)
    int c3_h; // Toggles: one card per switch
    int c4_h; // Actions (buttons)
    int c1_text_h; // wrapped status text height
    int c2_hint_y; // hint top, relative to card 2
    int c2_hint_h;
    int total_h;
} SettingsLayout;

// Pill-switch hit areas for the toggle card(s), rebuilt with the hot buttons.
static RECT g_set_switch_rc;
static RECT g_set_toggle_rc;
static BOOL g_set_switch_hot;
static BOOL g_set_switch_down;

static SettingsLayout g_set_layout;

static void settings_status_text(wchar_t* out, size_t cap)
{
    if (!g_target.found)
    {
        wcsncpy_s(out, cap, L"Roblox not found under %LOCALAPPDATA%\\Roblox\\Versions", _TRUNCATE);
        return;
    }
    wchar_t folder[160];
    target_folder_name(folder, 160);
    _snwprintf_s(out, cap, _TRUNCATE, L"%s - emulator %s, module %s, emu.ini %s, original backup %s, auto-inject %s",
                 folder, g_target.emulator_installed ? L"installed" : L"not installed",
                 g_target.module_present ? L"synced" : L"not synced", g_target.ini_present ? L"synced" : L"not synced",
                 g_target.backup_present ? L"present" : L"missing", g_auto_inject ? L"on" : L"off");
}

// Height of text wrapped in the small font at the given pixel width.
static int settings_wrap_h(const wchar_t* text, int width)
{
    if (width < ui_s(40))
        width = ui_s(40);
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc)
        return ui_s(16);
    RECT r = {0, 0, width, 0};
    HGDIOBJ old = SelectObject(dc, g_fonts.small_text);
    DrawTextW(dc, text, -1, &r, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteDC(dc);
    const int h = r.bottom - r.top;
    return h > ui_s(16) ? h : ui_s(16);
}

static void settings_layout_compute(SettingsLayout* L, int gutter)
{
    RECT vp = settings_viewport();
    L->gutter = gutter;
    L->card_w = (vp.right - vp.left) - gutter;
    if (L->card_w < ui_s(200))
        L->card_w = ui_s(200);

    // Card 0: fixed rows plus a one-line hint.
    L->c0_h = ui_s(SET_CARD_SHORT);

    // Card 1: informative only (actions moved to the toggles/actions cards
    // below). The status wraps, so grow the card around it.
    wchar_t status[512];
    settings_status_text(status, 512);
    L->c1_text_h = settings_wrap_h(status, L->card_w - ui_s(154) - ui_s(18));
    L->c1_h = ui_s(64) + L->c1_text_h + ui_s(16);
    if (L->c1_h < ui_s(118))
        L->c1_h = ui_s(118);

    // Card 2: rows plus the wrapped hint.
    L->c2_hint_y = ui_s(102);
    L->c2_hint_h = settings_wrap_h(
        L"Drop .lua files in the Scripts folder to run them on demand, or in Autoexec to run them at launch.",
        L->card_w - ui_s(36));
    L->c2_h = L->c2_hint_y + L->c2_hint_h + ui_s(12);
    if (L->c2_h < ui_s(SET_CARD_TALL))
        L->c2_h = ui_s(SET_CARD_TALL);

    // Card 3: one pill switch (auto-inject) in its own card.
    L->c3_h = ui_s(72);
    // Card 4: Resync / Restore buttons.
    L->c4_h = ui_s(88);

    L->total_h = ui_s(4) + L->c0_h + ui_s(SET_CARD_GAP) + L->c1_h + ui_s(SET_CARD_GAP) + L->c2_h +
                 ui_s(SET_CARD_GAP) + L->c3_h + ui_s(SET_CARD_GAP) + L->c4_h + ui_s(6);
}

static RECT settings_card_rect(int index)
{
    RECT vp = settings_viewport();
    const SettingsLayout* L = &g_set_layout;
    const int heights[5] = {L->c0_h, L->c1_h, L->c2_h, L->c3_h, L->c4_h};
    if (index < 0)
        index = 0;
    if (index > 4)
        index = 4;
    int top = vp.top + ui_s(4) - g_set_scroll.offset;
    for (int i = 0; i < index; ++i)
        top += heights[i] + ui_s(SET_CARD_GAP);
    const int h = heights[index];
    RECT r;
    r.left = vp.left;
    r.right = vp.right - L->gutter;
    r.top = top;
    r.bottom = top + h;
    return r;
}

static BOOL rect_inside(const RECT* outer, const RECT* r)
{
    return r->top >= outer->top && r->bottom <= outer->bottom && r->left >= outer->left && r->right <= outer->right;
}

// Settings actions are owner-drawn by the shell so they can scroll with the
// cards (child HWNDs would be clipped at the viewport edge).
static void build_settings_hot(void)
{
    ui_hot_reset(&g_set_hot);
    RECT vp = settings_viewport();
    const int sq = ui_s(26); // square folder-open icon buttons
    RECT r;

    // Card 0: installation row open-folder squares.
    RECT c0 = settings_card_rect(0);
    r.left = c0.right - ui_s(16) - sq;
    r.right = r.left + sq;
    r.top = c0.top + ui_s(43);
    r.bottom = r.top + sq;
    if (rect_inside(&vp, &r))
        ui_hot_add_icon(&g_set_hot, IDC_SET_OPEN_INSTALL, L"Open install folder", BTN_GHOST, r, TRUE,
                        UI_ICON_FOLDER_OPEN);
    r.top = c0.top + ui_s(73);
    r.bottom = r.top + sq;
    if (rect_inside(&vp, &r))
        ui_hot_add_icon(&g_set_hot, IDC_SET_OPEN_RUNTIME, L"Open runtime folder", BTN_GHOST, r, TRUE,
                        UI_ICON_FOLDER_OPEN);

    // Card 2: folders row open-folder squares.
    RECT c2 = settings_card_rect(2);
    r.left = c2.right - ui_s(16) - sq;
    r.right = r.left + sq;
    r.top = c2.top + ui_s(43);
    r.bottom = r.top + sq;
    if (rect_inside(&vp, &r))
        ui_hot_add_icon(&g_set_hot, IDC_SET_OPEN_SCRIPTS, L"Open scripts folder", BTN_GHOST, r, TRUE,
                        UI_ICON_FOLDER_OPEN);
    r.top = c2.top + ui_s(73);
    r.bottom = r.top + sq;
    if (rect_inside(&vp, &r))
        ui_hot_add_icon(&g_set_hot, IDC_SET_OPEN_AUTOEXEC, L"Open autoexec folder", BTN_GHOST, r, TRUE,
                        UI_ICON_FOLDER_OPEN);

    // Card 3: auto-inject pill switch (painted + hit-tested by the settings
    // paint/mouse code, not a hot button).
    RECT c3 = settings_card_rect(3);
    g_set_switch_rc.left = c3.right - ui_s(18) - ui_s(46);
    g_set_switch_rc.right = g_set_switch_rc.left + ui_s(46);
    g_set_switch_rc.top = c3.top + ui_s(40);
    g_set_switch_rc.bottom = g_set_switch_rc.top + ui_s(26);
    g_set_toggle_rc.left = c3.left + ui_s(12);
    g_set_toggle_rc.right = c3.right - ui_s(12);
    g_set_toggle_rc.top = c3.top + ui_s(36);
    g_set_toggle_rc.bottom = c3.bottom - ui_s(6);

    // Card 4: actions.
    RECT c4 = settings_card_rect(4);
    const int rw = ui_s(118), dw = ui_s(146), b2h = ui_s(26);
    r.left = c4.left + ui_s(18);
    r.right = r.left + rw;
    r.top = c4.top + ui_s(42);
    r.bottom = r.top + b2h;
    if (rect_inside(&vp, &r))
        ui_hot_add(&g_set_hot, IDC_SET_RESYNC, L"Resync runtime", BTN_PRIMARY, r, TRUE);
    r.left = c4.left + ui_s(18) + rw + ui_s(8);
    r.right = r.left + dw;
    if (rect_inside(&vp, &r))
        ui_hot_add(&g_set_hot, IDC_SET_RESTORE, L"Restore Roblox DLL", BTN_DANGER, r, TRUE);
}

static void settings_sync(void)
{
    RECT vp = settings_viewport();
    const int view_h = vp.bottom - vp.top;
    SettingsLayout L;
    // First pass reserves the scrollbar gutter; when nothing overflows, the
    // second pass drops the gutter so the cards use the full width.
    settings_layout_compute(&L, ui_scroll_gutter());
    ui_scroll_update(&g_set_scroll, L.total_h, view_h);
    if (ui_scroll_max(&g_set_scroll) <= 0)
    {
        settings_layout_compute(&L, 0);
        ui_scroll_update(&g_set_scroll, L.total_h, view_h);
    }
    g_set_layout = L;
    build_settings_hot();
}

static RECT scripts_list_rect(void)
{
    RECT c = get_content_rect();
    RECT r;
    r.left = c.left;
    r.right = c.right;
    r.top = body_top_for(&c) + ui_s(8);
    r.bottom = c.bottom - ui_s(4);
    return r;
}

static RECT logs_list_rect(void)
{
    RECT c = get_content_rect();
    RECT r;
    r.left = c.left;
    r.right = c.right;
    r.top = body_top_for(&c) + ui_s(6);
    r.bottom = c.bottom - ui_s(4);
    return r;
}

// Editor tab bar geometry. The bar sits between the header divider and the
// editor frame; tabs scroll horizontally inside it, with fixed scroll-arrow
// and new-tab buttons pinned at the right end.
static int tab_bar_h(void)
{
    return ui_s(32);
}

static RECT editor_tabbar_rect(void)
{
    RECT c = get_content_rect();
    RECT r;
    r.left = c.left;
    r.right = c.right;
    r.top = body_top_for(&c) + ui_s(2);
    r.bottom = r.top + tab_bar_h();
    return r;
}

static RECT get_editor_rect(void)
{
    RECT c = get_content_rect();
    RECT r;
    r.left = c.left;
    r.right = c.right;
    r.top = body_top_for(&c) + tab_bar_h() + ui_s(4);
    r.bottom = c.bottom - ui_s(2);
    if (r.bottom < r.top + ui_s(80))
        r.bottom = r.top + ui_s(80);
    return r;
}

// Rebuilds tab rectangles for the current bar width. Tabs wider than the
// visible strip are clipped by the caller; g_tab_scroll_x is clamped here.
static void tabs_rebuild(void)
{
    RECT bar = editor_tabbar_rect();
    const int cluster_w = ui_s(72); // left/right arrows + new-tab, pinned right
    const int view_w = (bar.right - bar.left) - cluster_w;
    g_tab_left_rc.left = bar.right - cluster_w;
    g_tab_left_rc.right = g_tab_left_rc.left + ui_s(24);
    g_tab_left_rc.top = bar.top;
    g_tab_left_rc.bottom = bar.bottom;
    g_tab_right_rc.left = g_tab_left_rc.right;
    g_tab_right_rc.right = g_tab_right_rc.left + ui_s(24);
    g_tab_right_rc.top = bar.top;
    g_tab_right_rc.bottom = bar.bottom;
    g_tab_new_rc.left = g_tab_right_rc.right;
    g_tab_new_rc.right = g_tab_new_rc.left + ui_s(24);
    g_tab_new_rc.top = bar.top;
    g_tab_new_rc.bottom = bar.bottom;

    HDC dc = GetDC(g_hwnd);
    int x = bar.left - g_tab_scroll_x;
    int total_w = 0;
    for (int i = 0; i < g_tab_count; ++i)
    {
        int tw = ui_s(96);
        if (dc)
            tw = ui_measure_text(dc, g_fonts.small_text, g_tabs[i].name) + ui_s(52);
        if (tw < ui_s(84))
            tw = ui_s(84);
        if (tw > ui_s(176))
            tw = ui_s(176);
        TabRect* tr = &g_tab_rects[i];
        tr->rc.left = x;
        tr->rc.right = x + tw;
        tr->rc.top = bar.top + ui_s(2);
        tr->rc.bottom = bar.bottom - ui_s(1);
        tr->close_rc.left = tr->rc.right - ui_s(22);
        tr->close_rc.right = tr->rc.right - ui_s(2);
        tr->close_rc.top = tr->rc.top;
        tr->close_rc.bottom = tr->rc.bottom;
        x += tw + ui_s(3);
        total_w += tw + ui_s(3);
    }
    if (dc)
        ReleaseDC(g_hwnd, dc);
    const int max_scroll = total_w > view_w && view_w > 0 ? total_w - view_w : 0;
    if (g_tab_scroll_x > max_scroll)
        g_tab_scroll_x = max_scroll;
    if (g_tab_scroll_x < 0)
        g_tab_scroll_x = 0;
}

static void tabs_ensure_visible(int idx)
{
    if (idx < 0 || idx >= g_tab_count || !g_hwnd)
        return;
    tabs_rebuild();
    RECT bar = editor_tabbar_rect();
    const int view_right = bar.right - ui_s(72);
    const TabRect* tr = &g_tab_rects[idx];
    if (tr->rc.left < bar.left)
        g_tab_scroll_x -= bar.left - tr->rc.left;
    else if (tr->rc.right > view_right)
        g_tab_scroll_x += tr->rc.right - view_right;
    tabs_rebuild();
}

static void place_ctl(HWND c, int x, int y, int w, int h)
{
    if (!c)
        return;
    if (g_hdwp)
    {
        HDWP updated = DeferWindowPos(g_hdwp, c, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        if (updated)
            g_hdwp = updated;
        else
            MoveWindow(c, x, y, w, h, TRUE);
    }
    else
    {
        MoveWindow(c, x, y, w, h, TRUE);
    }
}

static void show_ctl(HWND c, BOOL show)
{
    if (c)
        ShowWindow(c, show ? SW_SHOW : SW_HIDE);
}

static void layout_controls(void)
{
    if (!g_hwnd)
        return;
    completion_hide(); // a resize/move invalidates the popup's screen position
    g_hdwp = BeginDeferWindowPos(40);
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    const int th = title_h();

    // Title bar caption buttons + inject
    const int cap_w = ui_s(46);
    place_ctl(g_cap_min, rc.right - cap_w * 3, 0, cap_w, th);
    place_ctl(g_cap_max, rc.right - cap_w * 2, 0, cap_w, th);
    place_ctl(g_cap_close, rc.right - cap_w, 0, cap_w, th);
    const int inj_w = ui_s(32), inj_h = ui_s(32); // square syringe-icon button
    place_ctl(g_btn_inject, rc.right - cap_w * 3 - ui_s(12) - inj_w, (th - inj_h) / 2, inj_w, inj_h);

    // Sidebar toggle (lucide panel-left) sits at the right edge of the
    // sidebar's title-bar area, or at the window's left edge when collapsed.
    {
        const int sq = ui_s(30);
        const int sx = g_sidebar_hidden ? ui_s(8) : sidebar_w() - sq - ui_s(10);
        place_ctl(g_btn_sidebar, sx, (th - sq) / 2, sq, sq);
        show_ctl(g_btn_sidebar, TRUE);
    }

    // Sidebar navigation
    const int nav_x = ui_s(10), nav_w = g_sidebar_hidden ? 0 : sidebar_w() - ui_s(20), nav_h = ui_s(36),
              nav_gap = ui_s(4);
    for (int i = 0; i < VIEW_COUNT; ++i)
    {
        place_ctl(g_nav[i], nav_x, th + ui_s(14) + i * (nav_h + nav_gap), nav_w > 0 ? nav_w : 1, nav_h);
        show_ctl(g_nav[i], !g_sidebar_hidden);
    }

    RECT content = get_content_rect();
    const int hdr_y = content.top + ui_s(10), hdr_h = ui_s(32); // beside the title, always

    // Editor edit box (below the tab bar)
    RECT er = get_editor_rect();
    place_ctl(g_edit, er.left + 1, er.top + 1, er.right - er.left - 2, er.bottom - er.top - 2);
    if (g_rename_edit && g_rename_tab >= 0)
    {
        g_rename_cancel = TRUE;
        g_rename_done = TRUE;
        ShowWindow(g_rename_edit, SW_HIDE);
        g_rename_tab = -1;
        g_rename_cancel = FALSE;
        g_rename_done = FALSE;
    }
    tabs_rebuild();

    // Header buttons are small squares with Lucide icons (order right to
    // left: Execute, Clear, Save, Open in the editor).
    {
        const int sq = hdr_h, gap = ui_s(8);
        int x = content.right - sq;
        place_ctl(g_ed_execute, x, hdr_y, sq, sq);
        x -= gap + sq;
        place_ctl(g_ed_clear, x, hdr_y, sq, sq);
        x -= gap + sq;
        place_ctl(g_ed_save, x, hdr_y, sq, sq);
        x -= gap + sq;
        place_ctl(g_ed_open, x, hdr_y, sq, sq);
    }
    // Scripts header buttons
    {
        const int sq = hdr_h, gap = ui_s(8);
        int x = content.right - sq;
        place_ctl(g_sc_refresh, x, hdr_y, sq, sq);
        x -= gap + sq;
        place_ctl(g_sc_open, x, hdr_y, sq, sq);
    }
    // Logs header buttons
    {
        const int sq = hdr_h, gap = ui_s(8);
        int x = content.right - sq;
        place_ctl(g_log_clear, x, hdr_y, sq, sq);
        x -= gap + sq;
        place_ctl(g_log_folder, x, hdr_y, sq, sq);
    }
    // Settings view: scroll model + owner-drawn action buttons.
    settings_sync();

    // Visibility per view
    const BOOL ed = (g_view == VIEW_EDITOR);
    const BOOL sc = (g_view == VIEW_SCRIPTS);
    const BOOL lg = (g_view == VIEW_LOGS);
    show_ctl(g_edit, ed);
    show_ctl(g_ed_execute, ed);
    show_ctl(g_ed_clear, ed);
    show_ctl(g_ed_save, ed);
    show_ctl(g_ed_open, ed);
    show_ctl(g_sc_open, sc);
    show_ctl(g_sc_refresh, sc);
    show_ctl(g_log_clear, lg);
    show_ctl(g_log_folder, lg);

    // Maximize/restore glyph follows the window state.
    if (g_cap_max)
    {
        const wchar_t* glyph = IsZoomed(g_hwnd) ? L"\xE923" : L"\xE922";
        wchar_t cur[8];
        cur[0] = 0;
        GetWindowTextW(g_cap_max, cur, 8);
        if (wcscmp(cur, glyph) != 0)
            SetWindowTextW(g_cap_max, glyph);
    }

    if (g_edit)
    {
        g_edit_font = g_fonts.mono;
        SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_edit_font, TRUE);
    }
    if (g_hdwp)
    {
        EndDeferWindowPos(g_hdwp);
        g_hdwp = NULL;
    }
}

static void switch_view(int view)
{
    if (view < 0 || view >= VIEW_COUNT)
        return;
    completion_hide();
    g_view = view;
    for (int i = 0; i < VIEW_COUNT; ++i)
        btn_set_active(g_nav[i], i == view);
    if (view == VIEW_SCRIPTS)
        refresh_scripts();
    if (view == VIEW_SETTINGS)
        refresh_target_status(TRUE);
    layout_controls();
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void action_resync(void)
{
    wchar_t err[1024];
    if (sync_runtime_files(err, 1024))
    {
        log_msg(LOG_OK, L"Runtime files synced into %s", g_target.dir);
        set_status_fmt(L"Runtime synced");
    }
    else
    {
        log_msg(LOG_ERROR, L"%s", err);
        set_status_fmt(L"Resync failed");
        MessageBoxW(g_hwnd, err, L"Worst - Resync runtime", MB_OK | MB_ICONWARNING);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void action_restore(void)
{
    wchar_t err[1024];
    if (restore_roblox_dll(err, 1024))
    {
        log_msg(LOG_OK, L"Original RobloxPlayerBeta.dll restored in %s", g_target.dir);
        set_status_fmt(L"Original Roblox DLL restored");
    }
    else
    {
        log_msg(LOG_ERROR, L"%s", err);
        set_status_fmt(L"Restore failed");
        MessageBoxW(g_hwnd, err, L"Worst - Restore Roblox DLL", MB_OK | MB_ICONWARNING);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static int scripts_build(const RECT* list, BOOL store)
{
    if (store)
    {
        if (!g_script_rows)
            g_script_rows = (ScriptRow*)calloc(512, sizeof(ScriptRow));
        g_script_row_count = 0;
    }
    int y = list->top - g_script_scroll;
    int row_index = 0;
    for (int section = 0; section < 2; ++section)
    {
        y += ui_s(30); // section header
        int any = 0;
        for (int i = 0; i < g_script_count; ++i)
        {
            if (g_scripts[i].is_auto != section)
                continue;
            any = 1;
            RECT row;
            row.left = list->left;
            row.right = list->right;
            row.top = y;
            row.bottom = y + ui_s(44);
            if (store && g_script_rows && row_index < 512)
            {
                ScriptRow* sr = &g_script_rows[row_index++];
                sr->row = row;
                sr->item = i;
                sr->del_btn.right = row.right - ui_s(10);
                sr->del_btn.left = sr->del_btn.right - ui_s(30);
                sr->del_btn.top = row.top + (ui_s(44) - ui_s(30)) / 2;
                sr->del_btn.bottom = sr->del_btn.top + ui_s(30);
                sr->run_btn.right = sr->del_btn.left - ui_s(6);
                sr->run_btn.left = sr->run_btn.right - ui_s(30);
                sr->run_btn.top = sr->del_btn.top;
                sr->run_btn.bottom = sr->del_btn.bottom;
            }
            y += ui_s(44);
        }
        if (!any)
            y += ui_s(34);
        if (section == 0)
            y += ui_s(14);
    }
    if (store)
        g_script_row_count = row_index;
    return y - (list->top - g_script_scroll);
}

static void scripts_click(POINT pt)
{
    RECT list = scripts_list_rect();
    if (!PtInRect(&list, pt))
        return;
    scripts_build(&list, TRUE);
    for (int i = 0; i < g_script_row_count; ++i)
    {
        ScriptRow* sr = &g_script_rows[i];
        if (!PtInRect(&sr->row, pt))
            continue;
        if (sr->item < 0 || sr->item >= g_script_count)
            return;
        ScriptItem* it = &g_scripts[sr->item];
        if (PtInRect(&sr->run_btn, pt))
        {
            start_execute_file(it->full);
            return;
        }
        if (PtInRect(&sr->del_btn, pt))
        {
            wchar_t msg[600];
            _snwprintf_s(msg, 600, _TRUNCATE, L"Delete %s?\n\nThis removes the file from disk.", it->name);
            if (MessageBoxW(g_hwnd, msg, L"Worst - Delete script", MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                if (DeleteFileW(it->full))
                {
                    log_msg(LOG_INFO, L"Deleted %s", it->full);
                    set_status_fmt(L"Deleted %s", it->name);
                }
                else
                {
                    log_msg(LOG_ERROR, L"Could not delete %s", it->full);
                }
                refresh_scripts();
            }
            return;
        }
        open_script_in_editor(it->full);
        return;
    }
}

// ===========================================================================
// Part 8: painting
// ===========================================================================
static POINT g_mouse_pt = {-1, -1};
static int g_hover_script = -1;
static BOOL g_mouse_tracking;

static void format_size(unsigned long long size, wchar_t* out, size_t cap)
{
    if (size < 1024ull)
        _snwprintf_s(out, cap, _TRUNCATE, L"%llu B", size);
    else if (size < 1024ull * 1024ull)
        _snwprintf_s(out, cap, _TRUNCATE, L"%.1f KB", (double)size / 1024.0);
    else
        _snwprintf_s(out, cap, _TRUNCATE, L"%.2f MB", (double)size / (1024.0 * 1024.0));
}

static void format_file_time(const FILETIME* ft, wchar_t* out, size_t cap)
{
    FILETIME local_ft;
    SYSTEMTIME st;
    ZeroMemory(&st, sizeof(st));
    if (FileTimeToLocalFileTime(ft, &local_ft) && FileTimeToSystemTime(&local_ft, &st))
        _snwprintf_s(out, cap, _TRUNCATE, L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                     st.wMinute);
    else
        wcsncpy_s(out, cap, L"-", _TRUNCATE);
}

static void paint_titlebar(HDC dc, const RECT* rc)
{
    const int th = title_h();
    const int side_w = sidebar_w();
    // The sidebar starts at the title bar and uses C_PANEL; the rest is C_BG.
    RECT bg = {0, 0, rc->right, th};
    ui_gradient_rect(dc, &bg, RGB(0x15, 0x18, 0x21), RGB(0x0E, 0x11, 0x16));
    RECT sbg = {0, 0, side_w, th};
    ui_fill_rect(dc, &sbg, C_PANEL);
    ui_hline(dc, 0, rc->right, th - 1, C_BORDER_SOFT);
    if (side_w > 0)
        ui_vline(dc, side_w - 1, 0, rc->bottom, C_BORDER_SOFT);

    // Logo mark (transparent gradient W, same as the taskbar icon) + product name.
    // Hidden entirely when the sidebar is collapsed (the toggle button takes
    // the left edge instead).
    if (side_w > ui_s(120))
    {
        RECT lr;
        lr.left = ui_s(12);
        lr.top = 0;
        lr.right = lr.left + ui_s(38);
        lr.bottom = th;
        ui_text_gradient(dc, g_fonts.h1, L"W", lr, RGB(0xF0, 0x5A, 0x5F), RGB(0x8C, 0x1D, 0x18),
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT tr;
        tr.left = lr.right + ui_s(10);
        tr.right = side_w - ui_s(48); // clear of the sidebar toggle button
        tr.top = 0;
        tr.bottom = th;
        if (tr.right > tr.left)
            ui_text(dc, g_fonts.title, L"Worst", tr, C_TEXT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    // Injected indicator (left of the Inject button)
    const wchar_t* ind_text = L"Not injected";
    COLORREF ind_color = C_MUTED;
    if (g_conn == CONN_INJECTING)
    {
        ind_text = L"Injecting...";
        ind_color = C_AMBER;
    }
    else if (g_conn == CONN_CONNECTED)
    {
        ind_text = L"Injected";
        ind_color = C_GREEN;
    }
    const int cap_w = ui_s(46), inj_w = ui_s(32);
    int ind_right = rc->right - cap_w * 3 - ui_s(12) - inj_w - ui_s(14);
    int tw = ui_measure_text(dc, g_fonts.small_bold, ind_text);
    RECT ir;
    ir.left = ind_right - tw - ui_s(14);
    ir.right = ind_right;
    ir.top = 0;
    ir.bottom = th;
    if (ir.left > side_w + ui_s(90))
    {
        ui_dot(dc, ir.left, th / 2, ui_s(4), ind_color);
        ui_text(dc, g_fonts.small_bold, ind_text, ir, ind_color,
                DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

static void paint_sidebar(HDC dc, const RECT* rc)
{
    if (g_sidebar_hidden)
        return;
    const int th = title_h();
    const int bottom = rc->bottom - status_h();
    RECT bg = {0, th, sidebar_w(), bottom};
    ui_gradient_rect(dc, &bg, C_PANEL_HI, C_PANEL);

    // Target block anchored to the bottom of the sidebar
    const int x = ui_s(18);
    const int right = sidebar_w() - ui_s(14);
    wchar_t folder[160];
    target_folder_name(folder, 160);
    wchar_t line[220];
    if (g_conn == CONN_CONNECTED)
        _snwprintf_s(line, 220, _TRUNCATE, L"PID %lu", g_instance.pid);
    else if (g_conn == CONN_INJECTING)
        wcsncpy_s(line, 220, L"Starting Roblox...", _TRUNCATE);
    else
        wcsncpy_s(line, 220, L"No instance", _TRUNCATE);

    int y2 = bottom - ui_s(18);
    int y1 = y2 - ui_s(18);
    int y0 = y1 - ui_s(20);
    ui_hline(dc, ui_s(16), sidebar_w() - ui_s(16), y0 - ui_s(10), C_BORDER_SOFT);
    RECT r0 = {x, y0, right, y1};
    ui_text(dc, g_fonts.tiny_bold, L"ROBLOX TARGET", r0, C_DIM, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT r1 = {x, y1, right, y2};
    ui_text(dc, g_fonts.small_text, folder, r1, C_TEXT_SOFT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT r2 = {x, y2, right, y2 + ui_s(18)};
    ui_text(dc, g_fonts.tiny, line, r2, g_conn == CONN_CONNECTED ? C_GREEN : C_MUTED,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint_statusbar(HDC dc, const RECT* rc)
{
    const int sh = status_h();
    const int top = rc->bottom - sh;
    RECT bg = {0, top, rc->right, rc->bottom};
    ui_fill_rect(dc, &bg, C_STATUSBAR);
    ui_hline(dc, 0, rc->right, top, C_BORDER_SOFT);

    const wchar_t* ver = L"Worst v" WORST_VERSION;
    int x = ui_s(16);
    int vw = ui_measure_text(dc, g_fonts.small_bold, ver);
    RECT vr = {x, top, x + vw + 4, rc->bottom};
    ui_text(dc, g_fonts.small_bold, ver, vr, C_TEXT_SOFT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Right side: target summary
    wchar_t right_text[220];
    if (g_conn == CONN_CONNECTED)
    {
        if (g_instance.username[0])
            _snwprintf_s(right_text, 220, _TRUNCATE, L"PID %lu  -  %s", g_instance.pid, g_instance.username);
        else
            _snwprintf_s(right_text, 220, _TRUNCATE, L"PID %lu", g_instance.pid);
    }
    else
    {
        wcsncpy_s(right_text, 220, L"No instance", _TRUNCATE);
    }
    int rw = ui_measure_text(dc, g_fonts.small_text, right_text);
    int rx = rc->right - ui_s(16) - rw;
    RECT rr = {rx, top, rc->right - ui_s(16), rc->bottom};
    ui_text(dc, g_fonts.small_text, right_text, rr, g_conn == CONN_CONNECTED ? C_GREEN : C_MUTED,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    // Divider then status message in the remaining space. While a flash is
    // active the text is bright green/red and fades back to grey over ~1.2 s.
    int dx = x + vw + ui_s(12);
    ui_vline(dc, dx, top + ui_s(8), rc->bottom - ui_s(8), C_BORDER);
    RECT sr = {dx + ui_s(12), top, rx - ui_s(14), rc->bottom};
    if (sr.right > sr.left + ui_s(40))
    {
        COLORREF st_color = C_MUTED;
        HFONT st_font = g_fonts.small_text;
        if (g_status_flash_kind != 0)
        {
            const ULONGLONG elapsed = GetTickCount64() - g_status_flash_tick;
            const float t = elapsed >= 1200 ? 1.0f : (float)elapsed / 1200.0f;
            const COLORREF hi = g_status_flash_kind == 1 ? C_GREEN : C_LOG_ROBX_ERR;
            const int hr = GetRValue(hi), hg = GetGValue(hi), hb = GetBValue(hi);
            const int mr = GetRValue(C_MUTED), mg = GetGValue(C_MUTED), mb = GetBValue(C_MUTED);
            st_color = RGB((int)(hr + (mr - hr) * t), (int)(hg + (mg - hg) * t), (int)(hb + (mb - hb) * t));
            st_font = g_fonts.small_bold;
        }
        ui_text(dc, st_font, g_status, sr, st_color, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

static void paint_view_header(HDC dc, const RECT* content)
{
    RECT tr = {content->left, content->top, content->right, content->top + ui_s(28)};
    ui_text(dc, g_fonts.h1, g_view_titles[g_view], tr, C_TEXT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    // Keep the subtitle clear of the right-aligned header buttons (ellipsize instead of overlap).
    int sub_right = content->right;
    if (g_view == VIEW_EDITOR)
        sub_right = content->right - ui_s(168);
    else if (g_view == VIEW_SCRIPTS)
        sub_right = content->right - ui_s(88);
    else if (g_view == VIEW_LOGS)
        sub_right = content->right - ui_s(88);
    RECT sr = {content->left, content->top + ui_s(28), sub_right, content->top + ui_s(48)};
    if (sr.right > sr.left + ui_s(24))
        ui_text(dc, g_fonts.small_text, g_view_subs[g_view], sr, C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Clear divider between the header (title/buttons) and the editor/console body.
    const int dy = body_top_for(content) - ui_s(10);
    ui_hline(dc, content->left, content->right, dy, RGB(0x36, 0x3F, 0x52));
    ui_hline(dc, content->left, content->right, dy + 1, RGB(0x08, 0x0A, 0x0E));
}

static void paint_editor(HDC dc, const RECT* content)
{
    (void)content;
    // --- Tab bar ------------------------------------------------------------
    tabs_rebuild();
    RECT bar = editor_tabbar_rect();
    ui_fill_round(dc, &bar, ui_s(6), RGB(0x0D, 0x10, 0x16));
    ui_stroke_round(dc, &bar, ui_s(6), C_BORDER_SOFT, 1);

    const int view_right = bar.right - ui_s(72);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, bar.left + 1, bar.top + 1, view_right - 1, bar.bottom - 1);
    for (int i = 0; i < g_tab_count; ++i)
    {
        RECT r = g_tab_rects[i].rc;
        if (r.right < bar.left || r.left > view_right)
            continue;
        const BOOL active = (i == g_tab_active);
        const BOOL hot = (i == g_tab_hover);
        if (active)
        {
            ui_round_gradient(dc, &r, ui_s(6), RGB(0x23, 0x28, 0x36), RGB(0x16, 0x1A, 0x24));
            ui_stroke_round(dc, &r, ui_s(6), RGB(0x33, 0x3E, 0x5A), 1);
            RECT accent = r;
            accent.left += ui_s(8);
            accent.right -= ui_s(8);
            accent.bottom = accent.top + ui_s(2);
            ui_fill_round(dc, &accent, ui_s(1), C_ACCENT);
        }
        else if (hot)
        {
            ui_fill_round(dc, &r, ui_s(6), RGB(0x1A, 0x1F, 0x2A));
        }
        // Dirty dot, then the name (skipped while the rename edit covers it).
        int text_x = r.left + ui_s(10);
        if (g_tabs[i].dirty)
        {
            ui_dot(dc, r.left + ui_s(10), (r.top + r.bottom) / 2, ui_s(3), C_AMBER);
            text_x = r.left + ui_s(18);
        }
        if (!(g_rename_tab == i && g_rename_edit))
        {
            RECT tr = {text_x, r.top, g_tab_rects[i].close_rc.left - ui_s(2), r.bottom};
            if (tr.right > tr.left)
                ui_text(dc, active ? g_fonts.small_bold : g_fonts.small_text, g_tabs[i].name, tr,
                        active ? C_TEXT : (hot ? C_TEXT_SOFT : C_MUTED),
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        // Close glyph: always on the active tab, on hover otherwise (unless
        // the unsaved-changes dot is showing and the tab is inactive).
        const BOOL show_close = active || hot || !g_tabs[i].dirty;
        if (show_close)
        {
            const BOOL close_hot = hot && PtInRect(&g_tab_rects[i].close_rc, g_mouse_pt);
            ui_draw_icon(dc, &g_tab_rects[i].close_rc, UI_ICON_X,
                         close_hot ? C_TEXT : (active ? C_TEXT_SOFT : C_DIM));
        }
    }
    RestoreDC(dc, saved);

    // Pinned cluster: scroll arrows + new tab.
    {
        const COLORREF arrow_col = RGB(0xAA, 0xB3, 0xC5);
        RECT lr = g_tab_left_rc;
        lr.top += ui_s(4);
        lr.bottom -= ui_s(4);
        lr.left += ui_s(2);
        lr.right -= ui_s(2);
        const BOOL can_left = g_tab_scroll_x > 0;
        if (PtInRect(&g_tab_left_rc, g_mouse_pt))
            ui_fill_round(dc, &lr, ui_s(4), RGB(0x20, 0x25, 0x33));
        ui_draw_icon(dc, &lr, UI_ICON_CHEVRON_LEFT, can_left ? arrow_col : C_DIM);
        RECT rr = g_tab_right_rc;
        rr.top += ui_s(4);
        rr.bottom -= ui_s(4);
        rr.left += ui_s(2);
        rr.right -= ui_s(2);
        // Right arrow is enabled while content still overflows to the right.
        RECT last = g_tab_count > 0 ? g_tab_rects[g_tab_count - 1].rc : rr;
        const BOOL can_right = last.right > view_right;
        if (PtInRect(&g_tab_right_rc, g_mouse_pt))
            ui_fill_round(dc, &rr, ui_s(4), RGB(0x20, 0x25, 0x33));
        ui_draw_icon(dc, &rr, UI_ICON_CHEVRON_RIGHT, can_right ? arrow_col : C_DIM);
        RECT nr = g_tab_new_rc;
        nr.top += ui_s(3);
        nr.bottom -= ui_s(3);
        nr.left += ui_s(2);
        nr.right -= ui_s(2);
        if (g_tab_new_hover || PtInRect(&g_tab_new_rc, g_mouse_pt))
            ui_fill_round(dc, &nr, ui_s(4), RGB(0x20, 0x25, 0x33));
        ui_draw_icon(dc, &nr, UI_ICON_FILE_PLUS,
                     g_tab_new_hover ? C_TEXT : arrow_col);
    }

    // --- Editor frame --------------------------------------------------------
    RECT er = get_editor_rect();
    RECT frame = er;
    InflateRect(&frame, ui_s(1), ui_s(1));
    ui_stroke_round(dc, &frame, ui_s(6), RGB(0x2A, 0x31, 0x42), 1);
}

// Small square icon button used for script-row Run / Delete actions.
static void draw_icon_button(HDC dc, const RECT* r, int icon, int danger, BOOL hot)
{
    COLORREF gtop = RGB(0x1D, 0x24, 0x36);
    COLORREF gbot = RGB(0x13, 0x18, 0x24);
    COLORREF border = RGB(0x33, 0x3E, 0x5A);
    COLORREF fg = RGB(0xAA, 0xB3, 0xC5);
    if (danger)
    {
        gtop = hot ? RGB(0x42, 0x20, 0x25) : RGB(0x1C, 0x14, 0x18);
        gbot = hot ? RGB(0x2E, 0x12, 0x17) : RGB(0x12, 0x0F, 0x13);
        border = hot ? RGB(0x6A, 0x2A, 0x30) : RGB(0x2A, 0x31, 0x42);
        fg = hot ? C_RED : RGB(0xC8, 0x8A, 0x8A);
    }
    else if (hot)
    {
        gtop = RGB(0x28, 0x31, 0x47);
        gbot = RGB(0x18, 0x1E, 0x2E);
        border = C_ACCENT;
        fg = C_TEXT;
    }
    ui_round_gradient(dc, r, ui_s(6), gtop, gbot);
    ui_stroke_round(dc, r, ui_s(6), border, 1);
    ui_draw_icon(dc, r, icon, fg);
}

static void paint_scripts(HDC dc, const RECT* content)
{
    RECT list = scripts_list_rect();
    ui_fill_round(dc, &list, ui_s(8), C_PANEL);
    ui_stroke_round(dc, &list, ui_s(8), C_BORDER_SOFT, 1);

    const int content_h = scripts_build(&list, TRUE);
    const int list_h = list.bottom - list.top;
    const int inner_top = list.top + 1;
    const int inner_bottom = list.bottom - 1;
    const int inner_left = list.left + 1;
    const int inner_right = list.right - 1;

    int saved = SaveDC(dc);
    IntersectClipRect(dc, inner_left, inner_top, inner_right, inner_bottom);

    int y = list.top - g_script_scroll;
    int row_idx = 0;
    for (int section = 0; section < 2; ++section)
    {
        // Section header
        int count = 0;
        for (int i = 0; i < g_script_count; ++i)
            if (g_scripts[i].is_auto == section)
                ++count;
        RECT hr = {list.left + ui_s(16), y, list.right - ui_s(16), y + ui_s(30)};
        ui_text(dc, g_fonts.tiny_bold, section == 0 ? L"SCRIPTS" : L"AUTOEXEC", hr, C_DIM,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        wchar_t badge[48];
        _snwprintf_s(badge, 48, _TRUNCATE, L"%d file%s", count, count == 1 ? L"" : L"s");
        ui_text(dc, g_fonts.tiny, badge, hr, C_DIM, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        y += ui_s(30);

        if (count == 0)
        {
            RECT pr = {list.left + ui_s(16), y, list.right - ui_s(16), y + ui_s(34)};
            ui_text(dc, g_fonts.small_text,
                    section == 0 ? L"No scripts yet. Save one from the Editor." : L"No autoexec scripts in this folder.",
                    pr, C_DIM, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            y += ui_s(34);
        }
        else
        {
            for (int i = 0; i < g_script_count; ++i)
            {
                if (g_scripts[i].is_auto != section)
                    continue;
                ScriptRow* sr = (g_script_rows && row_idx < g_script_row_count) ? &g_script_rows[row_idx] : NULL;
                ++row_idx;
                RECT row;
                if (sr)
                {
                    row = sr->row;
                }
                else
                {
                    row.left = list.left;
                    row.right = list.right;
                    row.top = y;
                    row.bottom = y + ui_s(44);
                }
                const BOOL hot_row = (g_hover_script == i);
                if (hot_row)
                {
                    RECT hl = row;
                    hl.left += ui_s(6);
                    hl.right -= ui_s(6);
                    hl.top += ui_s(2);
                    hl.bottom -= ui_s(2);
                    ui_fill_round(dc, &hl, ui_s(6), C_PANEL_HI);
                }
                else
                {
                    ui_hline(dc, row.left + ui_s(16), row.right - ui_s(16), row.bottom - 1, C_BORDER_SOFT);
                }

                ScriptItem* it = &g_scripts[i];
                RECT name_r = {row.left + ui_s(16), row.top + ui_s(6), row.right - ui_s(92), row.top + ui_s(24)};
                ui_text(dc, g_fonts.body_bold, it->name, name_r, C_TEXT,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                wchar_t size_txt[32], time_txt[48], meta[128];
                format_size(it->size, size_txt, 32);
                format_file_time(&it->mtime, time_txt, 48);
                _snwprintf_s(meta, 128, _TRUNCATE, L"%s  -  %s", size_txt, time_txt);
                RECT meta_r = {row.left + ui_s(16), row.top + ui_s(23), row.right - ui_s(92), row.top + ui_s(40)};
                ui_text(dc, g_fonts.small_text, meta, meta_r, C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                if (sr)
                {
                    BOOL hot_run = PtInRect(&sr->run_btn, g_mouse_pt) != 0;
                    BOOL hot_del = PtInRect(&sr->del_btn, g_mouse_pt) != 0;
                    draw_icon_button(dc, &sr->run_btn, UI_ICON_PLAY, 0, hot_run);
                    draw_icon_button(dc, &sr->del_btn, UI_ICON_TRASH, 1, hot_del);
                }
                y += ui_s(44);
            }
        }
        if (section == 0)
            y += ui_s(14);
    }

    RestoreDC(dc, saved);

    // Scroll indicator
    if (content_h > list_h && list_h > ui_s(20))
    {
        int track_x = list.right - ui_s(7);
        RECT track = {track_x, list.top + ui_s(6), track_x + ui_s(3), list.bottom - ui_s(6)};
        ui_fill_round(dc, &track, ui_s(2), C_BORDER_SOFT);
        int track_h = track.bottom - track.top;
        int thumb_h = (int)((long long)track_h * list_h / content_h);
        if (thumb_h < ui_s(20))
            thumb_h = ui_s(20);
        int max_scroll = content_h - list_h;
        int thumb_y = track.top + (max_scroll > 0 ? (track_h - thumb_h) * g_script_scroll / max_scroll : 0);
        RECT thumb = {track_x, thumb_y, track_x + ui_s(3), thumb_y + thumb_h};
        ui_fill_round(dc, &thumb, ui_s(2), RGB(0x5E, 0x3B, 0x3F));
    }
}

static COLORREF log_level_color(int level)
{
    switch (level)
    {
    case LOG_OK:
        return C_GREEN;
    case LOG_WARN:
        return C_AMBER;
    case LOG_ERROR:
        return C_RED;
    default:
        return C_DIM;
    }
}

// Greedy wrap for log text. DrawTextW with DT_WORDBREAK never splits a token
// wider than the line, so long file paths were clipped at the panel edge;
// this breaks at spaces when possible and at characters otherwise.
typedef struct LogLine
{
    const wchar_t* start;
    int len;
} LogLine;

static int log_wrap(HDC dc, const wchar_t* text, int width, LogLine* out, int max_out)
{
    int count = 0;
    const wchar_t* p = text;
    HGDIOBJ old = SelectObject(dc, g_fonts.mono_small);
    while (*p)
    {
        while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n')
            ++p;
        if (!*p)
            break;
        SIZE sz;
        int fit = 0, last_space = -1, i = 0;
        for (; p[i] && p[i] != L'\r' && p[i] != L'\n'; ++i)
        {
            GetTextExtentPoint32W(dc, p, i + 1, &sz);
            if (sz.cx > width && fit > 0)
                break;
            if (p[i] == L' ' || p[i] == L'\t')
                last_space = i;
            fit = i + 1;
        }
        int take;
        if (!p[fit] || p[fit] == L'\r' || p[fit] == L'\n')
            take = fit; // the rest of the line fits
        else if (last_space > 0)
            take = last_space; // break at the last space that fits
        else
            take = fit > 0 ? fit : 1; // single token wider than the line: hard break
        while (take > 1 && (p[take - 1] == L' ' || p[take - 1] == L'\t'))
            --take;
        if (take < 1)
            take = 1;
        if (out && count < max_out)
        {
            out[count].start = p;
            out[count].len = take;
        }
        ++count;
        p += take;
    }
    SelectObject(dc, old);
    return count > 0 ? count : 1;
}

static int log_line_height(HDC dc)
{
    HGDIOBJ old = SelectObject(dc, g_fonts.mono_small);
    TEXTMETRICW tm;
    int h = ui_s(15);
    if (GetTextMetricsW(dc, &tm))
        h = tm.tmHeight;
    SelectObject(dc, old);
    return h;
}

static int log_entry_height(HDC dc, LogEntry* e, int text_w)
{
    if (text_w <= 0)
        text_w = ui_s(200);
    if (e->wrap_width == text_w && e->height > 0)
        return e->height;
    const int lines = log_wrap(dc, e->text, text_w, NULL, 0);
    int h = lines * log_line_height(dc) + ui_s(1);
    const int min_h = ui_s(16);
    if (h < min_h)
        h = min_h;
    e->height = h;
    e->wrap_width = text_w;
    return h;
}

static void paint_logs(HDC dc, const RECT* content)
{
    RECT list = logs_list_rect();
    ui_fill_round(dc, &list, ui_s(8), C_PANEL);
    ui_stroke_round(dc, &list, ui_s(8), C_BORDER_SOFT, 1);

    const int inner_left = list.left + ui_s(16);
    const int inner_right = list.right - ui_s(16);
    const int inner_top = list.top + ui_s(10);
    const int inner_bottom = list.bottom - ui_s(10);
    const int prefix_w = ui_s(104);
    const int gap = ui_s(10);
    const int text_w = (inner_right - prefix_w - gap) - inner_left;
    const int view_h = inner_bottom - inner_top;

    int total = 0;
    for (int i = 0; i < g_log_count; ++i)
        total += log_entry_height(dc, &g_logs[i], text_w) + ui_s(3);
    g_log_total_h = total;
    g_log_wrap_w = text_w;

    const int max_scroll = total > view_h ? total - view_h : 0;
    if (g_log_scroll > max_scroll)
        g_log_scroll = max_scroll;
    if (g_log_scroll < 0)
        g_log_scroll = 0;

    if (g_log_count == 0)
    {
        RECT pr = {list.left + ui_s(16), list.top + ui_s(20), list.right - ui_s(16), list.top + ui_s(44)};
        ui_text(dc, g_fonts.small_text, L"No log entries yet.", pr, C_DIM,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    int saved = SaveDC(dc);
    IntersectClipRect(dc, list.left + 1, list.top + 1, list.right - 1, list.bottom - 1);

    const int line_h = log_line_height(dc);
    const int text_x = inner_left + prefix_w + gap;
    int y = inner_bottom - total + (int)g_log_scroll;
    for (int i = 0; i < g_log_count; ++i)
    {
        LogEntry* e = &g_logs[i];
        const int h = e->height;
        if (y + h >= inner_top && y <= inner_bottom)
        {
            // Executor lines keep their level word; Roblox lines read OUT /
            // WARN / ERROR. Text color separates the streams at a glance:
            // executor = steel blue, Roblox = pure white, Roblox errors red.
            const wchar_t* tag = log_level_text(e->level);
            COLORREF prefix_color = log_level_color(e->level);
            COLORREF text_color = C_LOG_EXEC;
            if (e->src == LOG_SRC_ROBLOX)
            {
                if (e->level == LOG_ERROR)
                {
                    tag = L"ERROR";
                    prefix_color = C_LOG_ROBX_ERR;
                    text_color = C_LOG_ROBX_ERR;
                }
                else if (e->level == LOG_WARN)
                {
                    tag = L"WARN";
                    prefix_color = C_AMBER;
                    text_color = C_LOG_ROBX;
                }
                else
                {
                    tag = L"OUT";
                    prefix_color = RGB(0x8A, 0x93, 0xA6);
                    text_color = C_LOG_ROBX;
                }
            }
            wchar_t prefix[32];
            _snwprintf_s(prefix, 32, _TRUNCATE, L"%02u:%02u:%02u %s", e->time.wHour, e->time.wMinute, e->time.wSecond,
                         tag);
            RECT pr = {inner_left, y, inner_left + prefix_w, y + h};
            ui_text(dc, g_fonts.mono_small, prefix, pr, prefix_color,
                    DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            // Draw the entry line by line using the same wrap the height used.
            LogLine lines[256];
            const int n = log_wrap(dc, e->text, text_w, lines, 256);
            HGDIOBJ old_font = SelectObject(dc, g_fonts.mono_small);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, text_color);
            int ly = y;
            for (int k = 0; k < n && k < 256; ++k)
            {
                RECT lr = {text_x, ly, text_x + text_w + ui_s(4), ly + line_h + ui_s(2)};
                DrawTextW(dc, lines[k].start, lines[k].len, &lr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
                ly += line_h;
            }
            SelectObject(dc, old_font);
        }
        y += h + ui_s(3);
    }

    RestoreDC(dc, saved);

    if (total > view_h && view_h > ui_s(20))
    {
        int track_x = list.right - ui_s(7);
        RECT track = {track_x, list.top + ui_s(6), track_x + ui_s(3), list.bottom - ui_s(6)};
        ui_fill_round(dc, &track, ui_s(2), C_BORDER_SOFT);
        int track_h = track.bottom - track.top;
        int thumb_h = (int)((long long)track_h * view_h / total);
        if (thumb_h < ui_s(20))
            thumb_h = ui_s(20);
        // g_log_scroll == 0 is pinned to the bottom, so the thumb sits low.
        int thumb_y = track.top + (max_scroll > 0 ? (track_h - thumb_h) * (max_scroll - (int)g_log_scroll) / max_scroll : 0);
        RECT thumb = {track_x, thumb_y, track_x + ui_s(3), thumb_y + thumb_h};
        ui_fill_round(dc, &thumb, ui_s(2), RGB(0x5E, 0x3B, 0x3F));
    }
}

static void settings_card_bg(HDC dc, const RECT* card, const wchar_t* title)
{
    ui_fill_round(dc, card, ui_s(8), C_PANEL);
    ui_stroke_round(dc, card, ui_s(8), C_BORDER_SOFT, 1);
    RECT tr = {card->left + ui_s(18), card->top + ui_s(14), card->right - ui_s(18), card->top + ui_s(32)};
    ui_text(dc, g_fonts.tiny_bold, title, tr, C_DIM, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void settings_row(HDC dc, const RECT* card, int y_off, int right_limit, const wchar_t* label, const wchar_t* value)
{
    RECT lr = {card->left + ui_s(18), card->top + y_off, card->left + ui_s(148), card->top + y_off + ui_s(24)};
    ui_text(dc, g_fonts.small_text, label, lr, C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT vr = {card->left + ui_s(154), card->top + y_off, right_limit, card->top + y_off + ui_s(24)};
    if (vr.right > vr.left + ui_s(20))
        ui_text(dc, g_fonts.small_text, value, vr, C_TEXT_SOFT,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

static void paint_settings(HDC dc, const RECT* content)
{
    (void)content;
    wchar_t install_dir[WPATH], runtime_dir[WPATH], scripts_dir[WPATH], autoexec_dir[WPATH];
    wcsncpy_s(install_dir, WPATH, g_root, _TRUNCATE);
    root_path(runtime_dir, WPATH, L".worst\\runtime");
    root_path(scripts_dir, WPATH, L"scripts");
    root_path(autoexec_dir, WPATH, L"autoexec");

    const RECT vp = settings_viewport();
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, vp.left, vp.top, vp.right, vp.bottom);

    // Card 0: installation paths (Open buttons are owner-drawn at the right).
    {
        RECT card = settings_card_rect(0);
        settings_card_bg(dc, &card, L"INSTALLATION");
        int btn_left = card.right - ui_s(16) - ui_s(26);
        settings_row(dc, &card, ui_s(44), btn_left - ui_s(12), L"Install folder", install_dir);
        settings_row(dc, &card, ui_s(74), btn_left - ui_s(12), L"Runtime folder", runtime_dir);
        RECT hint = {card.left + ui_s(18), card.top + ui_s(104), card.right - ui_s(18), card.top + ui_s(126)};
        ui_text(dc, g_fonts.small_text, L"Worst keeps its runtime, caches and temp data in the .worst folder.",
                hint, C_DIM, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    // Card 1: Roblox target state + resync / restore actions.
    {
        RECT card = settings_card_rect(1);
        settings_card_bg(dc, &card, L"ROBLOX TARGET");
        wchar_t status[512];
        settings_status_text(status, 512);
        settings_row(dc, &card, ui_s(42), card.right - ui_s(18), L"Version folder",
                     g_target.found ? g_target.dir : L"-");
        // Status wraps to as many lines as the width needs; the card height
        // and the action buttons below follow the measured text height.
        {
            RECT lr = {card.left + ui_s(18), card.top + ui_s(66), card.left + ui_s(148), card.top + ui_s(90)};
            ui_text(dc, g_fonts.small_text, L"Status", lr, C_MUTED, DT_LEFT | DT_TOP | DT_SINGLELINE);
            RECT vr = {card.left + ui_s(154), card.top + ui_s(64), card.right - ui_s(18),
                       card.top + ui_s(64) + g_set_layout.c1_text_h + ui_s(2)};
            ui_text(dc, g_fonts.small_text, status, vr, C_TEXT_SOFT, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        }
    }

    // Card 2: script folders.
    {
        RECT card = settings_card_rect(2);
        settings_card_bg(dc, &card, L"FOLDERS");
        int btn_left = card.right - ui_s(16) - ui_s(26);
        settings_row(dc, &card, ui_s(44), btn_left - ui_s(12), L"Scripts folder", scripts_dir);
        settings_row(dc, &card, ui_s(74), btn_left - ui_s(12), L"Autoexec folder", autoexec_dir);
        RECT hint = {card.left + ui_s(18), card.top + g_set_layout.c2_hint_y, card.right - ui_s(18),
                     card.top + g_set_layout.c2_hint_y + g_set_layout.c2_hint_h + ui_s(2)};
        ui_text(dc, g_fonts.small_text,
                L"Drop .lua files in the Scripts folder to run them on demand, or in Autoexec to run them at launch.",
                hint, C_DIM, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    }

    // Card 3: toggles - one pill switch per card, its own row.
    {
        RECT card = settings_card_rect(3);
        settings_card_bg(dc, &card, L"AUTO-INJECT");
        // Switch geometry (mirrors build_settings_hot).
        RECT sw;
        sw.left = card.right - ui_s(18) - ui_s(46);
        sw.right = sw.left + ui_s(46);
        sw.top = card.top + ui_s(40);
        sw.bottom = sw.top + ui_s(26);
        RECT row = {card.left + ui_s(12), card.top + ui_s(36), card.right - ui_s(12), card.bottom - ui_s(6)};
        if (g_set_switch_hot)
            ui_fill_round(dc, &row, ui_s(6), C_PANEL_HI);
        RECT label = {card.left + ui_s(18), card.top + ui_s(40), sw.left - ui_s(64), card.bottom - ui_s(6)};
        if (label.right > label.left + ui_s(20))
            ui_text(dc, g_fonts.small_text, L"Load Worst automatically when Roblox launches", label, C_TEXT_SOFT,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT state = {sw.left - ui_s(52), card.top + ui_s(40), sw.left - ui_s(10), card.bottom - ui_s(6)};
        ui_text(dc, g_fonts.small_bold, g_auto_inject ? L"On" : L"Off", state,
                g_auto_inject ? C_GREEN : C_MUTED, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        // Pill track + sliding knob.
        if (g_auto_inject)
        {
            ui_round_gradient(dc, &sw, ui_s(13), RGB(0xF0, 0x5A, 0x5F), C_ACCENT);
            ui_stroke_round(dc, &sw, ui_s(13), C_ACCENT_HOVER, 1);
        }
        else
        {
            ui_fill_round(dc, &sw, ui_s(13), RGB(0x2A, 0x31, 0x42));
            ui_stroke_round(dc, &sw, ui_s(13), C_BORDER, 1);
        }
        const int knob = (sw.bottom - sw.top) - ui_s(6);
        RECT kr;
        kr.right = g_auto_inject ? sw.right - ui_s(3) : sw.left + ui_s(3) + knob;
        kr.left = kr.right - knob;
        kr.top = sw.top + ui_s(3);
        kr.bottom = kr.top + knob;
        ui_fill_round(dc, &kr, knob / 2, RGB(0xFF, 0xFF, 0xFF));
    }

    // Card 4: actions (buttons are owner-drawn hot buttons).
    {
        RECT card = settings_card_rect(4);
        settings_card_bg(dc, &card, L"ACTIONS");
        RECT hint = {card.left + ui_s(154) + ui_s(118) + ui_s(8) + ui_s(146), card.top + ui_s(42),
                     card.right - ui_s(18), card.top + ui_s(68)};
        if (hint.right > hint.left + ui_s(60))
            ui_text(dc, g_fonts.small_text, L"Syncs the emulator/module into the Roblox version folder.",
                    hint, C_DIM, DT_LEFT | DT_VCENTER | DT_WORDBREAK);
    }

    // Dividers in the gaps between cards: a breath of space, then a line.
    for (int i = 0; i < 4; ++i)
    {
        RECT a = settings_card_rect(i);
        RECT b = settings_card_rect(i + 1);
        const int y = (a.bottom + b.top) / 2;
        if (y > vp.top && y < vp.bottom)
        {
            ui_hline(dc, vp.left + ui_s(4), vp.right - g_set_layout.gutter - ui_s(4), y, C_BORDER_SOFT);
            ui_hline(dc, vp.left + ui_s(4), vp.right - g_set_layout.gutter - ui_s(4), y + 1, RGB(0x08, 0x0A, 0x0E));
        }
    }

    ui_hot_paint(&g_set_hot, dc);
    RestoreDC(dc, saved);

    // Scrollbar sits in the gutter on the right edge of the viewport.
    ui_scroll_paint(&g_set_scroll, dc, &vp);
}

static void paint_window(HDC dc, const RECT* rc)
{
    ui_gradient_rect(dc, rc, RGB(0x11, 0x13, 0x19), C_BG);
    RECT content = get_content_rect();
    paint_titlebar(dc, rc);
    paint_sidebar(dc, rc);
    paint_view_header(dc, &content);
    switch (g_view)
    {
    case VIEW_EDITOR:
        paint_editor(dc, &content);
        break;
    case VIEW_SCRIPTS:
        paint_scripts(dc, &content);
        break;
    case VIEW_LOGS:
        paint_logs(dc, &content);
        break;
    case VIEW_SETTINGS:
        paint_settings(dc, &content);
        break;
    default:
        break;
    }
    paint_statusbar(dc, rc);

    // Subtle 1px window border following the rounded corners (square maximized).
    if (IsZoomed(g_hwnd))
    {
        ui_hline(dc, 0, rc->right, 0, C_BORDER);
        ui_hline(dc, 0, rc->right, rc->bottom - 1, C_BORDER);
        ui_vline(dc, 0, 0, rc->bottom, C_BORDER);
        ui_vline(dc, rc->right - 1, 0, rc->bottom, C_BORDER);
    }
    else
    {
        RECT br = {0, 0, rc->right - 1, rc->bottom - 1};
        ui_stroke_round(dc, &br, ui_s(12), RGB(0x2A, 0x31, 0x42), 1);
    }
}

// Shell callbacks: the UiShell library calls these on resize/paint.
static void shell_layout_cb(UiShell* sh)
{
    (void)sh;
    layout_controls();
}

static void shell_paint_cb(UiShell* sh, HDC dc, const RECT* rc)
{
    (void)sh;
    paint_window(dc, rc);
}

// ===========================================================================
// Part 9: window procedure, controls, input
// ===========================================================================
static void init_log_file(void)
{
    wchar_t dir[WPATH];
    root_path(dir, WPATH, L".worst\\logs");
    ensure_dir_w(dir);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    _snwprintf_s(name, 64, _TRUNCATE, L"executor-%04u%02u%02u-%02u%02u%02u.log", st.wYear, st.wMonth, st.wDay, st.wHour,
                 st.wMinute, st.wSecond);
    wchar_t path[WPATH];
    path_join(path, WPATH, dir, name);
    g_log_file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_log_file != INVALID_HANDLE_VALUE)
        SetFilePointer(g_log_file, 0, NULL, FILE_END);
}

// ---------------------------------------------------------------------------
// Editor undo/redo.
//
// The plain EDIT control's built-in undo is unreliable here: SetWindowText
// (Clear / Open) wipes its stack, and Ctrl+Z only works while the edit itself
// has focus. So the subclass keeps its own snapshot stacks: every text
// mutation path (typing, paste, cut, Tab, programmatic replace) pushes the
// previous text+selection first, consecutive typing coalesces into one undo
// step, and EM_UNDO / EM_CANUNDO are answered from the stack so the context
// menu's Undo entry works too.
// ---------------------------------------------------------------------------
typedef struct EditorSnapshot
{
    wchar_t* text;
    int sel_start;
    int sel_end;
} EditorSnapshot;

#define EDITOR_UNDO_MAX 50
static EditorSnapshot g_editor_undo[EDITOR_UNDO_MAX];
static int g_editor_undo_count;
static EditorSnapshot g_editor_redo[EDITOR_UNDO_MAX];
static int g_editor_redo_count;
// g_editor_restoring is declared with the tab state near the top of the file.
static BOOL g_editor_typing_run;

static void editor_capture_snapshot(EditorSnapshot* snap)
{
    const int len = GetWindowTextLengthW(g_edit);
    snap->text = (wchar_t*)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!snap->text)
    {
        snap->sel_start = snap->sel_end = 0;
        return;
    }
    GetWindowTextW(g_edit, snap->text, len + 1);
    int s = 0, e = 0;
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
    snap->sel_start = s;
    snap->sel_end = e;
}

static void editor_stack_push_raw(EditorSnapshot* stack, int* count, EditorSnapshot* snap)
{
    if (*count >= EDITOR_UNDO_MAX)
    {
        free(stack[0].text);
        memmove(&stack[0], &stack[1], (EDITOR_UNDO_MAX - 1) * sizeof(EditorSnapshot));
        (*count)--;
    }
    stack[*count] = *snap;
    (*count)++;
}

static void editor_stack_clear(EditorSnapshot* stack, int* count)
{
    for (int i = 0; i < *count; ++i)
        free(stack[i].text);
    *count = 0;
}

static void editor_stacks_clear(void)
{
    editor_stack_clear(g_editor_undo, &g_editor_undo_count);
    editor_stack_clear(g_editor_redo, &g_editor_redo_count);
    g_editor_typing_run = FALSE;
}

// Snapshot the current text before a mutation. typing=TRUE coalesces a run of
// character inserts (and backspaces) into a single undo step.
static void editor_snapshot_before(BOOL typing)
{
    if (g_editor_restoring || !g_edit)
        return;
    if (GetWindowTextLengthW(g_edit) > 2 * 1024 * 1024)
        return; // avoid unbounded memory on huge pastes
    tab_mark_dirty();
    if (typing && g_editor_typing_run && g_editor_undo_count > 0)
        return;
    EditorSnapshot snap;
    editor_capture_snapshot(&snap);
    if (!snap.text)
        return;
    if (g_editor_undo_count > 0)
    {
        const EditorSnapshot* top = &g_editor_undo[g_editor_undo_count - 1];
        if (top->sel_start == snap.sel_start && top->sel_end == snap.sel_end && wcscmp(top->text, snap.text) == 0)
        {
            free(snap.text);
            g_editor_typing_run = typing;
            return;
        }
    }
    editor_stack_push_raw(g_editor_undo, &g_editor_undo_count, &snap);
    editor_stack_clear(g_editor_redo, &g_editor_redo_count);
    g_editor_typing_run = typing;
}

static BOOL editor_apply_snapshot(const EditorSnapshot* snap)
{
    g_editor_restoring = TRUE;
    SetWindowTextW(g_edit, snap->text);
    const int len = GetWindowTextLengthW(g_edit);
    int s = snap->sel_start, e = snap->sel_end;
    if (s < 0)
        s = 0;
    if (s > len)
        s = len;
    if (e < s)
        e = s;
    if (e > len)
        e = len;
    SendMessageW(g_edit, EM_SETSEL, s, e);
    g_editor_restoring = FALSE;
    return TRUE;
}

static BOOL editor_do_undo(void)
{
    if (g_editor_undo_count <= 0)
        return FALSE;
    EditorSnapshot current;
    editor_capture_snapshot(&current);
    if (current.text)
        editor_stack_push_raw(g_editor_redo, &g_editor_redo_count, &current);
    EditorSnapshot snap = g_editor_undo[--g_editor_undo_count];
    const BOOL ok = editor_apply_snapshot(&snap);
    free(snap.text);
    g_editor_typing_run = FALSE;
    completion_hide();
    tab_recompute_dirty();
    return ok;
}

static BOOL editor_do_redo(void)
{
    if (g_editor_redo_count <= 0)
        return FALSE;
    EditorSnapshot current;
    editor_capture_snapshot(&current);
    if (current.text)
        editor_stack_push_raw(g_editor_undo, &g_editor_undo_count, &current);
    EditorSnapshot snap = g_editor_redo[--g_editor_redo_count];
    const BOOL ok = editor_apply_snapshot(&snap);
    free(snap.text);
    g_editor_typing_run = FALSE;
    completion_hide();
    tab_recompute_dirty();
    return ok;
}

// ---------------------------------------------------------------------------
// Editor autocomplete. The popup UI lives here; the suggestion catalog
// (keywords, globals, snippets, member tables, ranking) is modular data in
// complete_catalog.c -- see that file to extend what gets suggested. Typing
// a word character or "." / ":" refreshes it; Up/Down navigate, Enter/Tab
// accept, Esc dismisses, Ctrl+Space forces it open for the current prefix.
// The selection is preserved across refinements when the item still matches.
// ---------------------------------------------------------------------------
#define COMP_MAX_ITEMS 512
#define COMP_MAX_ROWS 12
#define WC_WORST_COMP L"WorstCompletionPopup"

static CompSuggestion g_comp_items[COMP_MAX_ITEMS];
static int g_comp_count;
static int g_comp_sel;
static int g_comp_scroll;
static HWND g_comp_popup;
static BOOL g_comp_visible;
static BOOL g_comp_suppressed; // Esc'd: stay hidden until a new word char / dot
static wchar_t g_comp_prefix[128];

static void completion_hide(void)
{
    g_comp_visible = FALSE;
    if (g_comp_popup)
        ShowWindow(g_comp_popup, SW_HIDE);
}

static int comp_row_h(void)
{
    return ui_s(24);
}

static void comp_move(int delta)
{
    if (g_comp_count <= 0)
        return;
    g_comp_sel += delta;
    if (g_comp_sel < 0)
        g_comp_sel = 0;
    if (g_comp_sel >= g_comp_count)
        g_comp_sel = g_comp_count - 1;
    if (g_comp_sel < g_comp_scroll)
        g_comp_scroll = g_comp_sel;
    if (g_comp_sel >= g_comp_scroll + COMP_MAX_ROWS)
        g_comp_scroll = g_comp_sel - COMP_MAX_ROWS + 1;
    if (g_comp_popup)
        InvalidateRect(g_comp_popup, NULL, FALSE);
}

static void comp_position_popup(void)
{
    if (!g_comp_popup || !g_edit || g_comp_count <= 0)
        return;
    int sel_end = 0;
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)NULL, (LPARAM)&sel_end);
    DWORD packed = (DWORD)SendMessageW(g_edit, EM_POSFROMCHAR, (WPARAM)sel_end, 0);
    POINT pt;
    pt.x = (short)LOWORD(packed);
    pt.y = (short)HIWORD(packed);
    ClientToScreen(g_edit, &pt);

    HDC dc = GetDC(g_comp_popup);
    int width = ui_s(320);
    if (dc)
    {
        HGDIOBJ old = SelectObject(dc, g_fonts.small_text);
        for (int i = 0; i < g_comp_count; ++i)
        {
            SIZE lsz, dsz;
            GetTextExtentPoint32W(dc, g_comp_items[i].label, (int)wcslen(g_comp_items[i].label), &lsz);
            dsz.cx = g_comp_items[i].detail[0]
                         ? ui_measure_text(dc, g_fonts.small_text, g_comp_items[i].detail)
                         : 0;
            // badge (28) + label + gap + detail + right padding (10)
            const int need = ui_s(28) + lsz.cx + (dsz.cx ? dsz.cx + ui_s(24) : 0) + ui_s(10);
            if (need > width)
                width = need;
        }
        SelectObject(dc, old);
        ReleaseDC(g_comp_popup, dc);
    }
    if (width > ui_s(460))
        width = ui_s(460);
    const int rows = g_comp_count < COMP_MAX_ROWS ? g_comp_count : COMP_MAX_ROWS;
    const int height = rows * comp_row_h() + ui_s(2);

    RECT work = {0, 0, 1920, 1080};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = pt.x;
    int y = pt.y + ui_s(19);
    if (x + width > work.right - 2)
        x = work.right - width - 2;
    if (x < work.left + 2)
        x = work.left + 2;
    if (y + height > work.bottom - 2)
        y = pt.y - height - ui_s(2);
    if (y < work.top + 2)
        y = work.top + 2;
    SetWindowPos(g_comp_popup, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g_comp_visible = TRUE;
}

// Rebuilds the suggestion list for the word/member at the caret.
static void comp_refresh(BOOL force)
{
    if (!g_edit || !g_comp_popup)
        return;
    if (g_comp_suppressed && !force)
    {
        completion_hide();
        return;
    }
    wchar_t* text = get_editor_text();
    if (!text)
        return;
    int sel_end = 0;
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)NULL, (LPARAM)&sel_end);
    const int len = (int)wcslen(text);
    if (sel_end > len)
        sel_end = len;
    int word_start = sel_end;
    while (word_start > 0 && comp_is_ident_char(text[word_start - 1]))
        word_start--;
    const int prefix_len = sel_end - word_start;
    wchar_t prefix[128];
    const int copy_len = prefix_len < 127 ? prefix_len : 127;
    wcsncpy_s(prefix, 128, text + word_start, copy_len);
    prefix[copy_len] = 0;
    wcsncpy_s(g_comp_prefix, 128, prefix, _TRUNCATE);

    const wchar_t sep = word_start > 0 ? text[word_start - 1] : 0;
    const BOOL member = (sep == L'.' || sep == L':');
    wchar_t obj[96];
    obj[0] = 0;
    if (member)
    {
        int obj_end = word_start - 1; // index of the separator
        int obj_start = obj_end;
        while (obj_start > 0 && comp_is_ident_char(text[obj_start - 1]))
            obj_start--;
        const int olen = obj_end - obj_start < 95 ? obj_end - obj_start : 95;
        if (olen > 0)
        {
            wcsncpy_s(obj, 96, text + obj_start, olen);
            obj[olen] = 0;
        }
    }

    // Remember the current selection so refining the typed prefix keeps it
    // (e.g. local stays selected while typing "loca" -> "local").
    wchar_t prev_insert[192];
    prev_insert[0] = 0;
    if (g_comp_visible && g_comp_sel >= 0 && g_comp_sel < g_comp_count)
        wcsncpy_s(prev_insert, 192, g_comp_items[g_comp_sel].insert, _TRUNCATE);

    if (!member && prefix_len <= 0 && !force)
    {
        free(text);
        completion_hide();
        return;
    }
    g_comp_count = comp_catalog_build(prefix, member, member ? obj : NULL, text, g_comp_items, COMP_MAX_ITEMS);
    free(text);
    g_comp_sel = 0;
    g_comp_scroll = 0;
    if (prev_insert[0])
    {
        for (int i = 0; i < g_comp_count; ++i)
        {
            if (_wcsicmp(g_comp_items[i].insert, prev_insert) == 0)
            {
                g_comp_sel = i;
                if (g_comp_sel >= COMP_MAX_ROWS)
                    g_comp_scroll = g_comp_sel - COMP_MAX_ROWS + 1;
                break;
            }
        }
    }

    if (g_comp_count <= 0)
    {
        completion_hide();
        return;
    }
    comp_position_popup();
    if (g_comp_popup)
        InvalidateRect(g_comp_popup, NULL, FALSE);
}

static void comp_accept(void)
{
    if (!g_edit || g_comp_count <= 0)
    {
        completion_hide();
        return;
    }
    if (g_comp_sel < 0)
        g_comp_sel = 0;
    if (g_comp_sel >= g_comp_count)
        g_comp_sel = g_comp_count - 1;
    wchar_t insert[192];
    wcsncpy_s(insert, 192, g_comp_items[g_comp_sel].insert, _TRUNCATE);

    wchar_t* text = get_editor_text();
    if (!text)
        return;
    int sel_start = 0, sel_end = 0;
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)&sel_start, (LPARAM)&sel_end);
    const int len = (int)wcslen(text);
    if (sel_end > len)
        sel_end = len;
    int word_start = sel_end;
    while (word_start > 0 && comp_is_ident_char(text[word_start - 1]))
        word_start--;
    free(text);

    editor_snapshot_before(FALSE); // one undo step for the whole accept
    SendMessageW(g_edit, EM_SETSEL, word_start, sel_end);
    SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)insert);
    g_comp_suppressed = FALSE;
    completion_hide();
    if (g_edit)
        SetFocus(g_edit);
}

static LRESULT CALLBACK comp_popup_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        ui_fill_round(dc, &rc, ui_s(4), RGB(0x1E, 0x1E, 0x1E));
        ui_stroke_round(dc, &rc, ui_s(4), RGB(0x45, 0x45, 0x45), 1);
        const int rh = comp_row_h();
        const int plen = (int)wcslen(g_comp_prefix);
        for (int row = 0; row < COMP_MAX_ROWS; ++row)
        {
            const int idx = g_comp_scroll + row;
            if (idx < 0 || idx >= g_comp_count)
                break;
            const CompSuggestion* it = &g_comp_items[idx];
            RECT rr;
            rr.left = rc.left + ui_s(1);
            rr.right = rc.right - ui_s(1);
            rr.top = rc.top + ui_s(1) + row * rh;
            rr.bottom = rr.top + rh;
            const BOOL selected = (idx == g_comp_sel);
            if (selected)
                ui_fill_round(dc, &rr, ui_s(3), RGB(0x04, 0x39, 0x64));

            // Kind badge: a small outlined chip with a letter (k/f/m/p/C/M/s),
            // colored like VS Code's completion icons; variables use "abc".
            const int badge = ui_s(16);
            RECT br = {rr.left + ui_s(6), rr.top + (rh - badge) / 2, rr.left + ui_s(6) + badge,
                       rr.top + (rh - badge) / 2 + badge};
            COLORREF bcol = C_MUTED;
            const wchar_t* btxt = L"?";
            switch (it->kind)
            {
            case COMP_KIND_KEYWORD:
                bcol = RGB(0xC5, 0x86, 0xC0);
                btxt = L"k";
                break;
            case COMP_KIND_FUNCTION:
                bcol = RGB(0x56, 0x9C, 0xD6);
                btxt = L"f";
                break;
            case COMP_KIND_METHOD:
                bcol = RGB(0x4E, 0xC9, 0xB0);
                btxt = L"m";
                break;
            case COMP_KIND_PROPERTY:
                bcol = RGB(0x9C, 0xDC, 0xFE);
                btxt = L"p";
                break;
            case COMP_KIND_CLASS:
                bcol = RGB(0xC5, 0x86, 0xC0);
                btxt = L"C";
                break;
            case COMP_KIND_MODULE:
                bcol = RGB(0xDC, 0xDC, 0xAA);
                btxt = L"M";
                break;
            case COMP_KIND_SNIPPET:
                bcol = RGB(0xF0, 0xB4, 0x5A);
                btxt = L"s";
                break;
            default:
                bcol = RGB(0xD4, 0xD4, 0xD4);
                btxt = L"abc";
                break;
            }
            if (it->kind == COMP_KIND_VARIABLE)
            {
                ui_text(dc, g_fonts.tiny, btxt, br, selected ? RGB(0xFF, 0xFF, 0xFF) : bcol,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            else
            {
                ui_fill_round(dc, &br, ui_s(3), RGB(0x2D, 0x2D, 0x30));
                ui_stroke_round(dc, &br, ui_s(3), bcol, 1);
                ui_text(dc, g_fonts.tiny_bold, btxt, br, bcol,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            // Detail (method class, "function", ...) right-aligned, muted.
            int label_right = rr.right - ui_s(8);
            if (it->detail[0])
            {
                const int dw = ui_measure_text(dc, g_fonts.small_text, it->detail);
                RECT dr = {rr.right - ui_s(10) - dw, rr.top, rr.right - ui_s(10), rr.bottom};
                ui_text(dc, g_fonts.small_text, it->detail, dr,
                        selected ? RGB(0xB5, 0xCE, 0xE8) : RGB(0x8E, 0x8E, 0x8E),
                        DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                label_right = dr.left - ui_s(12);
            }

            // Label, with the matched prefix drawn bold/highlighted.
            const COLORREF tcol = selected ? RGB(0xFF, 0xFF, 0xFF) : RGB(0xD4, 0xD4, 0xD4);
            RECT tr = {rr.left + ui_s(28), rr.top, label_right, rr.bottom};
            const int match_len =
                (plen > 0 && (int)wcslen(it->label) >= plen && _wcsnicmp(it->label, g_comp_prefix, (size_t)plen) == 0)
                    ? plen
                    : 0;
            if (match_len > 0 && tr.right > tr.left)
            {
                HGDIOBJ old_font = SelectObject(dc, g_fonts.small_text);
                SIZE msz;
                GetTextExtentPoint32W(dc, it->label, match_len, &msz);
                SelectObject(dc, old_font);
                wchar_t head[128];
                wcsncpy_s(head, 128, it->label, (size_t)match_len);
                RECT hr = tr;
                hr.right = tr.left + msz.cx;
                ui_text(dc, g_fonts.small_bold, head, hr, selected ? RGB(0xFF, 0xFF, 0xFF) : C_ACCENT_HOVER,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                RECT rest = tr;
                rest.left = hr.right;
                ui_text(dc, g_fonts.small_text, it->label + match_len, rest, tcol,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            else
            {
                ui_text(dc, g_fonts.small_text, it->label, tr, tcol,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
        // Scrollbar thumb when the list overflows the popup.
        if (g_comp_count > COMP_MAX_ROWS)
        {
            const int track_h = rc.bottom - rc.top - ui_s(4);
            const int thumb_h = track_h * COMP_MAX_ROWS / g_comp_count;
            const int max_scroll = g_comp_count - COMP_MAX_ROWS;
            const int thumb_y = rc.top + ui_s(2) +
                                (track_h - thumb_h) * (max_scroll > 0 ? g_comp_scroll : 0) / (max_scroll > 0 ? max_scroll : 1);
            RECT thumb = {rc.right - ui_s(5), thumb_y, rc.right - ui_s(2), thumb_y + thumb_h};
            ui_fill_round(dc, &thumb, ui_s(2), RGB(0x5A, 0x5A, 0x5A));
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        const int idx = g_comp_scroll + pt.y / comp_row_h();
        if (idx >= 0 && idx < g_comp_count && idx != g_comp_sel)
        {
            g_comp_sel = idx;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        const int idx = g_comp_scroll + pt.y / comp_row_h();
        if (idx >= 0 && idx < g_comp_count)
            g_comp_sel = idx;
        comp_accept();
        return 0;
    }
    case WM_MOUSEWHEEL:
    {
        const int units = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
        g_comp_scroll -= units;
        if (g_comp_scroll < 0)
            g_comp_scroll = 0;
        const int max_scroll = g_comp_count > COMP_MAX_ROWS ? g_comp_count - COMP_MAX_ROWS : 0;
        if (g_comp_scroll > max_scroll)
            g_comp_scroll = max_scroll;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static void create_completion_popup(HWND parent)
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = comp_popup_proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WC_WORST_COMP;
    RegisterClassExW(&wc); // already-registered failure is fine
    g_comp_popup = CreateWindowExW(WS_EX_TOPMOST, WC_WORST_COMP, NULL, WS_POPUP, 0, 0, 10, 10, parent, NULL, g_inst,
                                   NULL);
}

// ---------------------------------------------------------------------------
// Inline tab rename: an EDIT control parked over the tab being renamed.
// Enter (or focus loss) commits, Esc cancels.
// ---------------------------------------------------------------------------
static void rename_sanitize(const wchar_t* in, wchar_t* out, size_t cap)
{
    size_t o = 0;
    while (*in && o + 1 < cap)
    {
        wchar_t c = *in++;
        if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' ||
            c == L'|' || c < 0x20)
            continue;
        out[o++] = c;
    }
    while (o > 0 && (out[o - 1] == L' ' || out[o - 1] == L'.'))
        o--;
    out[o] = 0;
    // Trim leading spaces.
    size_t lead = 0;
    while (out[lead] == L' ')
        lead++;
    if (lead > 0)
        memmove(out, out + lead, (wcslen(out + lead) + 1) * sizeof(wchar_t));
}

static void rename_commit(void)
{
    if (g_rename_tab < 0 || g_rename_done)
        return;
    g_rename_done = TRUE;
    const int idx = g_rename_tab;
    if (!g_rename_cancel && g_rename_edit && idx >= 0 && idx < g_tab_count)
    {
        wchar_t raw[160];
        GetWindowTextW(g_rename_edit, raw, 160);
        wchar_t clean[128];
        rename_sanitize(raw, clean, 128);
        if (clean[0])
        {
            wcsncpy_s(g_tabs[idx].name, 128, clean, _TRUNCATE);
            tabs_rebuild();
        }
    }
    if (g_rename_edit)
        ShowWindow(g_rename_edit, SW_HIDE);
    g_rename_tab = -1;
    g_rename_cancel = FALSE;
    g_rename_done = FALSE;
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
    if (g_edit)
        SetFocus(g_edit);
}

static LRESULT CALLBACK rename_edit_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_KEYDOWN && wparam == VK_RETURN)
    {
        rename_commit();
        return 0;
    }
    if (msg == WM_KEYDOWN && wparam == VK_ESCAPE)
    {
        g_rename_cancel = TRUE;
        rename_commit();
        return 0;
    }
    if (msg == WM_KILLFOCUS && !g_rename_done)
    {
        rename_commit();
        return 0;
    }
    return CallWindowProcW(g_rename_old_proc, hwnd, msg, wparam, lparam);
}

static void rename_start(int idx)
{
    if (idx < 0 || idx >= g_tab_count || !g_rename_edit)
        return;
    completion_hide();
    tabs_rebuild();
    RECT r = g_tab_rects[idx].rc;
    int x = r.left + ui_s(14);
    if (x > r.right - ui_s(30))
        x = r.left + ui_s(8);
    const int w = r.right - x - ui_s(24);
    MoveWindow(g_rename_edit, x, r.top + ui_s(3), w > ui_s(40) ? w : ui_s(40), r.bottom - r.top - ui_s(6), TRUE);
    SetWindowTextW(g_rename_edit, g_tabs[idx].name);
    g_rename_tab = idx;
    g_rename_cancel = FALSE;
    g_rename_done = FALSE;
    ShowWindow(g_rename_edit, SW_SHOW);
    SetFocus(g_rename_edit);
    SendMessageW(g_rename_edit, EM_SETSEL, 0, -1);
}

// ---------------------------------------------------------------------------
// Tooltips for the square icon buttons (their captions are the labels).
// ---------------------------------------------------------------------------
static void add_tooltip(HWND tool, const wchar_t* text)
{
    if (!g_tooltips || !tool || !text)
        return;
    TOOLINFOW ti;
    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = g_hwnd;
    ti.uId = (UINT_PTR)tool;
    ti.lpszText = (LPWSTR)text;
    SendMessageW(g_tooltips, TTM_ADDTOOL, 0, (LPARAM)&ti);
}

static void create_tooltips(HWND hwnd)
{
    g_tooltips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX, CW_USEDEFAULT,
                                 CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, NULL, g_inst, NULL);
    if (!g_tooltips)
        return;
    SendMessageW(g_tooltips, TTM_SETMAXTIPWIDTH, 0, 320);
    add_tooltip(g_btn_inject, L"Inject into Roblox");
    add_tooltip(g_btn_sidebar, L"Toggle sidebar (Ctrl+B)");
    add_tooltip(g_ed_execute, L"Execute (Ctrl+Enter)");
    add_tooltip(g_ed_clear, L"Clear editor");
    add_tooltip(g_ed_save, L"Save (Ctrl+S)");
    add_tooltip(g_ed_open, L"Open (Ctrl+O)");
    add_tooltip(g_sc_open, L"Open scripts folder");
    add_tooltip(g_sc_refresh, L"Refresh script list");
    add_tooltip(g_log_clear, L"Clear logs");
    add_tooltip(g_log_folder, L"Open log folder");
    add_tooltip(g_cap_min, L"Minimize");
    add_tooltip(g_cap_max, L"Maximize / restore");
    add_tooltip(g_cap_close, L"Close");
}

static LRESULT CALLBACK edit_subclass(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (!g_editor_restoring)
    {
        switch (msg)
        {
        case WM_SETTEXT: // SetWindowTextW: Clear / Open script in editor
        case WM_PASTE:
        case WM_CUT:
        case EM_REPLACESEL:
            editor_snapshot_before(FALSE);
            break;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            g_editor_typing_run = FALSE;
            completion_hide();
            break;
        case WM_KILLFOCUS:
            completion_hide();
            break;
        default:
            break;
        }
    }

    if (msg == EM_UNDO)
    {
        if (editor_do_undo())
            return TRUE;
        return CallWindowProcW(g_edit_old_proc, hwnd, msg, wparam, lparam);
    }
    if (msg == EM_CANUNDO)
    {
        if (g_editor_undo_count > 0)
            return TRUE;
        return CallWindowProcW(g_edit_old_proc, hwnd, msg, wparam, lparam);
    }

    if (msg == WM_KEYDOWN)
    {
        const BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        // Autocomplete popup navigation takes priority while it is open.
        if (g_comp_visible)
        {
            if (wparam == VK_UP)
            {
                comp_move(-1);
                return 0;
            }
            if (wparam == VK_DOWN)
            {
                comp_move(1);
                return 0;
            }
            if (wparam == VK_PRIOR)
            {
                comp_move(-COMP_MAX_ROWS);
                return 0;
            }
            if (wparam == VK_NEXT)
            {
                comp_move(COMP_MAX_ROWS);
                return 0;
            }
            if (wparam == VK_RETURN || wparam == VK_TAB)
            {
                comp_accept();
                return 0;
            }
            if (wparam == VK_ESCAPE)
            {
                g_comp_suppressed = TRUE;
                completion_hide();
                return 0;
            }
            if (wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_HOME || wparam == VK_END)
                completion_hide();
        }
        if (ctrl && wparam == VK_SPACE)
        {
            g_comp_suppressed = FALSE;
            comp_refresh(TRUE);
            return 0;
        }
        if (ctrl && wparam == 'B')
        {
            toggle_sidebar();
            return 0;
        }
        if (ctrl && wparam == 'T')
        {
            tab_new_empty();
            return 0;
        }
        if (ctrl && wparam == 'W')
        {
            tab_close(g_tab_active);
            return 0;
        }
        if (ctrl && wparam == VK_TAB)
        {
            if (g_tab_count > 1)
            {
                int next = shift ? g_tab_active - 1 : g_tab_active + 1;
                if (next < 0)
                    next = g_tab_count - 1;
                if (next >= g_tab_count)
                    next = 0;
                tab_switch_to(next);
            }
            return 0;
        }
        if (ctrl && wparam == 'Z')
        {
            if (shift)
                editor_do_redo();
            else
                editor_do_undo();
            return 0;
        }
        if (ctrl && wparam == 'Y')
        {
            editor_do_redo();
            return 0;
        }
        if (ctrl && (wparam == 'X' || wparam == 'V'))
        {
            editor_snapshot_before(FALSE);
        }
        if (ctrl && wparam == VK_RETURN)
        {
            editor_execute();
            return 0;
        }
        if (ctrl && wparam == 'S')
        {
            editor_save();
            return 0;
        }
        if (ctrl && wparam == 'O')
        {
            editor_open();
            return 0;
        }
        if (ctrl && wparam == 'A')
        {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        if (!ctrl && (wparam == VK_BACK || wparam == VK_DELETE))
        {
            editor_snapshot_before(TRUE);
        }
        else if (!ctrl && wparam == VK_RETURN)
        {
            editor_snapshot_before(FALSE);
        }
        else if (wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_UP || wparam == VK_DOWN || wparam == VK_HOME ||
                 wparam == VK_END || wparam == VK_PRIOR || wparam == VK_NEXT)
        {
            g_editor_typing_run = FALSE;
        }
        if (wparam == VK_TAB && !ctrl)
        {
            editor_snapshot_before(FALSE);
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"    ");
            return 0;
        }
    }
    if (msg == WM_CHAR)
    {
        if (wparam == L'\t')
        {
            editor_snapshot_before(FALSE);
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"    ");
            return 0;
        }
        if (wparam >= 0x20 && wparam != 0x7F)
            editor_snapshot_before(TRUE);
    }
    {
        const LRESULT result = CallWindowProcW(g_edit_old_proc, hwnd, msg, wparam, lparam);
        if (!g_editor_restoring)
        {
            if (msg == WM_CHAR)
            {
                const wchar_t ch = (wchar_t)wparam;
                if (ch == L'\r' || ch == L'\n' || ch == L' ')
                {
                    completion_hide();
                }
                else if (comp_is_ident_char(ch) || ch == L'.' || ch == L':')
                {
                    g_comp_suppressed = FALSE;
                    comp_refresh(FALSE);
                }
            }
            else if (msg == WM_KEYDOWN && (wparam == VK_BACK || wparam == VK_DELETE))
            {
                g_comp_suppressed = FALSE;
                comp_refresh(FALSE);
            }
            else if (msg == WM_KEYDOWN &&
                     (wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_UP || wparam == VK_DOWN))
            {
                completion_hide();
            }
        }
        return result;
    }
}

static BOOL create_controls(HWND hwnd)
{
    // Navigation (sidebar bg is C_PANEL).
    static const wchar_t* nav_texts[VIEW_COUNT] = {L"Editor", L"Scripts", L"Logs", L"Settings"};
    static const int nav_ids[VIEW_COUNT] = {IDC_NAV_EDITOR, IDC_NAV_SCRIPTS, IDC_NAV_LOGS, IDC_NAV_SETTINGS};
    for (int i = 0; i < VIEW_COUNT; ++i)
    {
        g_nav[i] = btn_create(hwnd, nav_ids[i], nav_texts[i], BTN_NAV, 10, 60, 160, 36);
        if (g_nav[i])
            btn_set_bg(g_nav[i], C_PANEL);
    }

    g_btn_inject = btn_create(hwnd, IDC_BTN_INJECT, L"Inject into Roblox", BTN_PRIMARY, 200, 8, 32, 32);
    if (g_btn_inject)
    {
        btn_set_bg(g_btn_inject, C_BG);
        btn_set_icon(g_btn_inject, UI_ICON_SYRINGE);
    }

    g_btn_sidebar = btn_create(hwnd, IDC_BTN_SIDEBAR, L"Toggle sidebar (Ctrl+B)", BTN_GHOST, 8, 6, 30, 30);
    if (g_btn_sidebar)
    {
        btn_set_bg(g_btn_sidebar, C_BG);
        btn_set_icon(g_btn_sidebar, g_sidebar_hidden ? UI_ICON_PANEL_LEFT_OPEN : UI_ICON_PANEL_LEFT_CLOSE);
    }

    g_cap_min = btn_create(hwnd, IDC_CAP_MIN, L"\xE921", BTN_CAPTION, 300, 0, 46, 42);
    g_cap_max = btn_create(hwnd, IDC_CAP_MAX, L"\xE922", BTN_CAPTION, 346, 0, 46, 42);
    g_cap_close = btn_create(hwnd, IDC_CAP_CLOSE, L"\xE8BB", BTN_CLOSE, 392, 0, 46, 42);
    if (g_cap_min)
        btn_set_bg(g_cap_min, C_BG);
    if (g_cap_max)
        btn_set_bg(g_cap_max, C_BG);
    if (g_cap_close)
        btn_set_bg(g_cap_close, C_BG);

    // Editor.
    g_edit = CreateWindowExW(0, L"EDIT", L"-- Worst editor\r\n-- Ctrl+Enter executes, Ctrl+S saves, Ctrl+O opens.\r\nprint(\"Hello from Worst!\")",
                             WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                             10, 10, 300, 200, hwnd, (HMENU)(INT_PTR)2001, g_inst, NULL);
    if (!g_edit)
        return FALSE;
    g_edit_font = g_fonts.mono;
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_edit_font, TRUE);
    g_edit_old_proc = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)edit_subclass);
    // The EDIT default text limit (32K) silently truncates large pasted scripts.
    SendMessageW(g_edit, EM_SETLIMITTEXT, 16777216, 0);
    g_edit_brush = CreateSolidBrush(C_EDIT_BG);

    g_ed_execute = btn_create(hwnd, IDC_ED_EXECUTE, L"Execute (Ctrl+Enter)", BTN_PRIMARY, 10, 10, 32, 32);
    g_ed_clear = btn_create(hwnd, IDC_ED_CLEAR, L"Clear editor", BTN_GHOST, 10, 10, 32, 32);
    g_ed_save = btn_create(hwnd, IDC_ED_SAVE, L"Save (Ctrl+S)", BTN_GHOST, 10, 10, 32, 32);
    g_ed_open = btn_create(hwnd, IDC_ED_OPEN, L"Open (Ctrl+O)", BTN_GHOST, 10, 10, 32, 32);
    if (g_ed_execute)
    {
        btn_set_bg(g_ed_execute, C_BG);
        btn_set_icon(g_ed_execute, UI_ICON_PLAY);
    }
    if (g_ed_clear)
    {
        btn_set_bg(g_ed_clear, C_BG);
        btn_set_icon(g_ed_clear, UI_ICON_ERASER);
    }
    if (g_ed_save)
    {
        btn_set_bg(g_ed_save, C_BG);
        btn_set_icon(g_ed_save, UI_ICON_SAVE);
    }
    if (g_ed_open)
    {
        btn_set_bg(g_ed_open, C_BG);
        btn_set_icon(g_ed_open, UI_ICON_FOLDER_OPEN);
    }

    // Scripts.
    g_sc_open = btn_create(hwnd, IDC_SC_OPEN_FOLDER, L"Open scripts folder", BTN_GHOST, 10, 10, 32, 32);
    g_sc_refresh = btn_create(hwnd, IDC_SC_REFRESH, L"Refresh script list", BTN_GHOST, 10, 10, 32, 32);
    if (g_sc_open)
    {
        btn_set_bg(g_sc_open, C_BG);
        btn_set_icon(g_sc_open, UI_ICON_FOLDER_OPEN);
    }
    if (g_sc_refresh)
    {
        btn_set_bg(g_sc_refresh, C_BG);
        btn_set_icon(g_sc_refresh, UI_ICON_REFRESH);
    }

    // Logs.
    g_log_clear = btn_create(hwnd, IDC_LOG_CLEAR, L"Clear logs", BTN_DANGER, 10, 10, 32, 32);
    g_log_folder = btn_create(hwnd, IDC_LOG_FOLDER, L"Open log folder", BTN_GHOST, 10, 10, 32, 32);
    if (g_log_clear)
    {
        btn_set_bg(g_log_clear, C_BG);
        btn_set_icon(g_log_clear, UI_ICON_ERASER);
    }
    if (g_log_folder)
    {
        btn_set_bg(g_log_folder, C_BG);
        btn_set_icon(g_log_folder, UI_ICON_FOLDER_OPEN);
    }

    // First editor tab owns the EDIT control's default sample text.
    {
        wchar_t* initial = get_editor_text();
        tab_append(L"Untitled", NULL, initial ? initial : L"");
        free(initial);
        g_tab_active = 0;
    }

    // Inline tab-rename edit (positioned over a tab on double-click).
    g_rename_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd,
                                    (HMENU)(INT_PTR)2002, g_inst, NULL);
    if (g_rename_edit)
    {
        SendMessageW(g_rename_edit, WM_SETFONT, (WPARAM)g_fonts.small_text, TRUE);
        g_rename_old_proc = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(g_rename_edit, GWLP_WNDPROC, (LONG_PTR)rename_edit_proc);
        SendMessageW(g_rename_edit, EM_SETLIMITTEXT, 120, 0);
    }

    create_completion_popup(hwnd);
    create_tooltips(hwnd);

    // Settings view buttons are owner-drawn by the shell (see build_settings_hot)
    // so they can scroll with the cards without child-window clipping.

    return TRUE;
}

static void sidebar_refresh_button(void)
{
    if (g_btn_sidebar)
        btn_set_icon(g_btn_sidebar, g_sidebar_hidden ? UI_ICON_PANEL_LEFT_OPEN : UI_ICON_PANEL_LEFT_CLOSE);
}

static void toggle_sidebar(void)
{
    g_sidebar_hidden = !g_sidebar_hidden;
    HKEY key = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) ==
        ERROR_SUCCESS)
    {
        DWORD v = g_sidebar_hidden ? 1 : 0;
        RegSetValueExW(key, L"SidebarHidden", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
        RegCloseKey(key);
    }
    sidebar_refresh_button();
    if (g_hwnd)
    {
        layout_controls();
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void init_sidebar_pref(void)
{
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
        DWORD v = 0, sz = sizeof(v);
        if (RegQueryValueExW(key, L"SidebarHidden", NULL, NULL, (LPBYTE)&v, &sz) == ERROR_SUCCESS && sz == sizeof(DWORD))
            g_sidebar_hidden = v != 0;
        RegCloseKey(key);
    }
}

static void toggle_maximize(HWND hwnd)
{
    if (IsZoomed(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_MAXIMIZE);
    if (g_cap_max)
    {
        wchar_t glyph = IsZoomed(hwnd) ? L'\xE923' : L'\xE922';
        wchar_t txt[2] = {glyph, 0};
        SetWindowTextW(g_cap_max, txt);
    }
}

static void update_hover_script(POINT pt)
{
    int hover = -1;
    if (g_view == VIEW_SCRIPTS)
    {
        RECT list = scripts_list_rect();
        if (PtInRect(&list, pt))
        {
            RECT rebuilt = list;
            scripts_build(&rebuilt, TRUE);
            for (int i = 0; i < g_script_row_count; ++i)
            {
                if (PtInRect(&g_script_rows[i].row, pt))
                {
                    hover = g_script_rows[i].item;
                    break;
                }
            }
        }
    }
    if (hover != g_hover_script)
    {
        g_hover_script = hover;
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void toggle_auto_inject(void)
{
    set_auto_inject(!g_auto_inject);
    log_msg(LOG_INFO, L"Auto-inject is now %s. %s", g_auto_inject ? L"on" : L"off",
            g_auto_inject ? L"Roblox will load Worst automatically on every launch."
                          : L"Roblox will no longer load Worst on launch - launch Roblox yourself, then click Inject.");
    settings_sync();
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
}

// Runs the Settings view actions (owner-drawn buttons and WM_COMMAND share it).
static void run_action(int id)
{
    switch (id)
    {
    case IDC_SET_OPEN_INSTALL:
        open_folder_sub(L"");
        break;
    case IDC_SET_OPEN_RUNTIME:
        open_folder_sub(L".worst\\runtime");
        break;
    case IDC_SET_OPEN_SCRIPTS:
        open_folder_sub(L"scripts");
        break;
    case IDC_SET_OPEN_AUTOEXEC:
        open_folder_sub(L"autoexec");
        break;
    case IDC_SET_RESYNC:
        action_resync();
        break;
    case IDC_SET_RESTORE:
        action_restore();
        break;
    case IDC_SET_AUTOINJECT:
        toggle_auto_inject();
        break;
    default:
        break;
    }
}

static void handle_wheel(WPARAM wparam, LPARAM lparam)
{
    POINT pt;
    pt.x = GET_X_LPARAM(lparam);
    pt.y = GET_Y_LPARAM(lparam);
    ScreenToClient(g_hwnd, &pt);
    const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
    const int units = delta / WHEEL_DELTA;
    if (units == 0)
        return;
    if (g_view == VIEW_EDITOR)
    {
        RECT bar = editor_tabbar_rect();
        if (PtInRect(&bar, pt))
        {
            // Wheel over the tab bar scrolls the tabs sideways.
            g_tab_scroll_x -= units * ui_s(64);
            tabs_rebuild();
            InvalidateRect(g_hwnd, &bar, FALSE);
            return;
        }
    }
    if (g_view == VIEW_SCRIPTS)
    {
        RECT list = scripts_list_rect();
        if (!PtInRect(&list, pt))
            return;
        const int content_h = scripts_build(&list, FALSE) + g_script_scroll;
        const int max_scroll = content_h - (list.bottom - list.top);
        g_script_scroll -= units * ui_s(70);
        if (g_script_scroll < 0)
            g_script_scroll = 0;
        if (g_script_scroll > max_scroll)
            g_script_scroll = max_scroll > 0 ? max_scroll : 0;
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
    else if (g_view == VIEW_LOGS)
    {
        RECT list = logs_list_rect();
        if (!PtInRect(&list, pt))
            return;
        g_log_scroll += units * ui_s(70);
        if (g_log_scroll < 0)
            g_log_scroll = 0;
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
    else if (g_view == VIEW_SETTINGS)
    {
        RECT vp = settings_viewport();
        if (!PtInRect(&vp, pt))
            return;
        if (ui_scroll_wheel(&g_set_scroll, delta))
        {
            settings_sync();
            InvalidateRect(g_hwnd, &vp, FALSE);
        }
    }
}

#define TABMENU_RENAME 5201
#define TABMENU_CLOSE 5202
#define TABMENU_CLOSE_OTHERS 5203
#define TABMENU_SAVE 5204

static int tab_hit_test(POINT pt, BOOL* on_close)
{
    if (on_close)
        *on_close = FALSE;
    if (g_view != VIEW_EDITOR)
        return -1;
    tabs_rebuild();
    RECT bar = editor_tabbar_rect();
    const int view_right = bar.right - ui_s(72);
    if (pt.x < bar.left || pt.x >= view_right || pt.y < bar.top || pt.y >= bar.bottom)
        return -1;
    for (int i = 0; i < g_tab_count; ++i)
    {
        if (PtInRect(&g_tab_rects[i].close_rc, pt))
        {
            if (on_close)
                *on_close = TRUE;
            return i;
        }
        if (PtInRect(&g_tab_rects[i].rc, pt))
            return i;
    }
    return -1;
}

static void tab_scroll_by(int dx)
{
    g_tab_scroll_x += dx;
    tabs_rebuild(); // clamps
    if (g_hwnd)
        InvalidateRect(g_hwnd, &g_tab_left_rc, FALSE);
    if (g_hwnd)
    {
        RECT bar = editor_tabbar_rect();
        InvalidateRect(g_hwnd, &bar, FALSE);
    }
}

static void tab_context_menu(POINT pt, int idx)
{
    if (idx < 0 || idx >= g_tab_count)
        return;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, TABMENU_RENAME, L"Rename");
    AppendMenuW(menu, MF_STRING, TABMENU_SAVE, L"Save");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, TABMENU_CLOSE, L"Close");
    if (g_tab_count > 1)
        AppendMenuW(menu, MF_STRING, TABMENU_CLOSE_OTHERS, L"Close others");
    POINT screen = pt;
    ClientToScreen(g_hwnd, &screen);
    const int cmd = (int)TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, screen.x,
                                         screen.y, 0, g_hwnd, NULL);
    DestroyMenu(menu);
    if (cmd == TABMENU_RENAME)
    {
        rename_start(idx);
    }
    else if (cmd == TABMENU_CLOSE)
    {
        tab_close(idx);
    }
    else if (cmd == TABMENU_CLOSE_OTHERS)
    {
        tab_close_others(idx);
    }
    else if (cmd == TABMENU_SAVE)
    {
        if (idx != g_tab_active)
            tab_switch_to(idx);
        editor_save();
    }
}

static LRESULT CALLBACK main_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    // Frame, paint, resize, min/max, hit-testing: all handled by the shell.
    LRESULT shell_result = 0;
    if (ui_shell_proc(&g_shell, hwnd, msg, wparam, lparam, &shell_result))
        return shell_result;

    switch (msg)
    {
    case WM_CREATE:
        g_hwnd = hwnd;
        ui_refresh_dpi(hwnd);
        ui_create_fonts();
        init_log_file();
        if (!create_controls(hwnd))
            return -1;
        ui_scroll_init(&g_set_scroll, ui_s(64), FALSE);
        SetTimer(hwnd, TIMER_POLL, 1400, NULL);
        layout_controls();
        switch_view(VIEW_EDITOR);
        if (g_edit)
            SetFocus(g_edit);
        return 0;

    case WM_LBUTTONDBLCLK:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (pt.y >= 0 && pt.y < title_h())
        {
            toggle_maximize(hwnd);
            return 0;
        }
        if (g_view == VIEW_EDITOR)
        {
            BOOL on_close = FALSE;
            const int idx = tab_hit_test(pt, &on_close);
            if (idx >= 0 && !on_close)
            {
                if (idx != g_tab_active)
                    tab_switch_to(idx);
                rename_start(idx);
            }
        }
        return 0;
    }

    case WM_MBUTTONDOWN:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        BOOL on_close = FALSE;
        const int idx = tab_hit_test(pt, &on_close);
        if (idx >= 0)
            tab_close(idx);
        return 0;
    }

    case WM_RBUTTONUP:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        BOOL on_close = FALSE;
        const int idx = tab_hit_test(pt, &on_close);
        if (idx >= 0)
        {
            if (idx != g_tab_active)
                tab_switch_to(idx);
            tab_context_menu(pt, idx);
        }
        return 0;
    }

    case WM_DPICHANGED:
    {
        ui_refresh_dpi(hwnd);
        ui_create_fonts();
        RECT* suggested = (RECT*)lparam;
        SetWindowPos(hwnd, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout_controls();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOVE:
        completion_hide();
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    case WM_TIMER:
        if (wparam == TIMER_POLL)
        {
            poll_instances();
            poll_prints();
        }
        else if (wparam == TIMER_FLASH)
        {
            RECT sr;
            GetClientRect(hwnd, &sr);
            sr.top = sr.bottom - status_h();
            if (g_status_flash_kind == 0 || GetTickCount64() - g_status_flash_tick >= 1200)
            {
                g_status_flash_kind = 0;
                KillTimer(hwnd, TIMER_FLASH);
            }
            InvalidateRect(hwnd, &sr, FALSE);
        }
        return 0;

    case WM_CTLCOLOREDIT:
        if ((HWND)lparam == g_edit)
        {
            HDC dc = (HDC)wparam;
            SetTextColor(dc, C_TEXT);
            SetBkColor(dc, C_EDIT_BG);
            return (LRESULT)g_edit_brush;
        }
        break;

    case WM_MOUSEMOVE:
    {
        g_mouse_pt.x = GET_X_LPARAM(lparam);
        g_mouse_pt.y = GET_Y_LPARAM(lparam);
        if (!g_mouse_tracking)
        {
            TRACKMOUSEEVENT tme;
            ZeroMemory(&tme, sizeof(tme));
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            g_mouse_tracking = TRUE;
        }
        if (g_view == VIEW_SETTINGS)
        {
            RECT vp = settings_viewport();
            if (g_set_scroll.dragging && ui_scroll_mouse(hwnd, &g_set_scroll, &vp, msg, g_mouse_pt))
            {
                settings_sync();
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            const int old_hot = g_set_hot.hot;
            const int old_down = g_set_hot.down;
            const int old_bar = g_set_scroll.hot;
            const BOOL old_switch = g_set_switch_hot;
            ui_hot_mouse(hwnd, &g_set_hot, msg, g_mouse_pt);
            ui_scroll_hit(&g_set_scroll, &vp, g_mouse_pt);
            g_set_switch_hot = PtInRect(&g_set_toggle_rc, g_mouse_pt) != 0;
            if (old_hot != g_set_hot.hot || old_down != g_set_hot.down || old_bar != g_set_scroll.hot ||
                old_switch != g_set_switch_hot)
                InvalidateRect(hwnd, &vp, FALSE);
        }
        if (g_view == VIEW_EDITOR)
        {
            BOOL on_close = FALSE;
            const int idx = tab_hit_test(g_mouse_pt, &on_close);
            const BOOL new_hot = PtInRect(&g_tab_new_rc, g_mouse_pt) != 0;
            if (idx != g_tab_hover || on_close != g_tab_close_hover || new_hot != g_tab_new_hover)
            {
                g_tab_hover = idx;
                g_tab_close_hover = on_close;
                g_tab_new_hover = new_hot;
                RECT bar = editor_tabbar_rect();
                InvalidateRect(hwnd, &bar, FALSE);
            }
        }
        update_hover_script(g_mouse_pt);
        return 0;
    }

    case WM_MOUSELEAVE:
        g_mouse_tracking = FALSE;
        g_mouse_pt.x = -1;
        g_mouse_pt.y = -1;
        g_hover_script = -1;
        g_set_hot.hot = 0;
        g_set_scroll.hot = 0;
        g_set_switch_hot = FALSE;
        g_tab_hover = -1;
        g_tab_close_hover = FALSE;
        g_tab_new_hover = FALSE;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_MOUSEWHEEL:
        handle_wheel(wparam, lparam);
        return 0;

    case WM_LBUTTONDOWN:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (g_view == VIEW_EDITOR)
        {
            tabs_rebuild();
            RECT bar = editor_tabbar_rect();
            if (PtInRect(&bar, pt))
            {
                completion_hide();
                if (PtInRect(&g_tab_new_rc, pt))
                {
                    tab_new_empty();
                    return 0;
                }
                if (PtInRect(&g_tab_left_rc, pt))
                {
                    tab_scroll_by(-ui_s(120));
                    return 0;
                }
                if (PtInRect(&g_tab_right_rc, pt))
                {
                    tab_scroll_by(ui_s(120));
                    return 0;
                }
                BOOL on_close = FALSE;
                const int idx = tab_hit_test(pt, &on_close);
                if (idx >= 0)
                {
                    if (on_close)
                    {
                        tab_close(idx);
                    }
                    else if (idx != g_tab_active)
                    {
                        tab_switch_to(idx);
                    }
                    else if (g_edit)
                    {
                        SetFocus(g_edit);
                    }
                    return 0;
                }
                return 0;
            }
        }
        if (g_view == VIEW_SETTINGS)
        {
            RECT vp = settings_viewport();
            if (PtInRect(&g_set_toggle_rc, pt))
            {
                g_set_switch_down = TRUE;
                g_set_switch_hot = TRUE;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            if (ui_scroll_mouse(hwnd, &g_set_scroll, &vp, msg, pt))
            {
                settings_sync();
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            ui_hot_mouse(hwnd, &g_set_hot, msg, pt);
            InvalidateRect(hwnd, &vp, FALSE);
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    case WM_LBUTTONUP:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (g_view == VIEW_SETTINGS)
        {
            RECT vp = settings_viewport();
            if (g_set_switch_down)
            {
                g_set_switch_down = FALSE;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                if (PtInRect(&g_set_toggle_rc, pt))
                {
                    toggle_auto_inject();
                    return 0;
                }
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            if (ui_scroll_mouse(hwnd, &g_set_scroll, &vp, msg, pt))
            {
                settings_sync();
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            const int clicked = ui_hot_mouse(hwnd, &g_set_hot, msg, pt);
            InvalidateRect(hwnd, &vp, FALSE);
            if (clicked)
            {
                run_action(clicked);
                return 0;
            }
        }
        if (g_view == VIEW_SCRIPTS)
            scripts_click(pt);
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    case WM_CAPTURECHANGED:
        g_set_hot.down = 0;
        g_set_scroll.dragging = FALSE;
        g_set_switch_down = FALSE;
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && g_view == VIEW_SETTINGS &&
            (g_set_hot.hot || g_set_scroll.hot || g_set_switch_hot))
        {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        if (LOWORD(lparam) == HTCLIENT && g_view == VIEW_EDITOR)
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            BOOL on_close = FALSE;
            if (PtInRect(&g_tab_new_rc, pt) || PtInRect(&g_tab_left_rc, pt) || PtInRect(&g_tab_right_rc, pt) ||
                tab_hit_test(pt, &on_close) >= 0)
            {
                SetCursor(LoadCursorW(NULL, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_COMMAND:
    {
        const int id = LOWORD(wparam);
        switch (id)
        {
        case IDC_NAV_EDITOR:
            switch_view(VIEW_EDITOR);
            break;
        case IDC_NAV_SCRIPTS:
            switch_view(VIEW_SCRIPTS);
            break;
        case IDC_NAV_LOGS:
            switch_view(VIEW_LOGS);
            break;
        case IDC_NAV_SETTINGS:
            switch_view(VIEW_SETTINGS);
            break;
        case IDC_BTN_INJECT:
            start_inject();
            break;
        case IDC_BTN_SIDEBAR:
            toggle_sidebar();
            break;
        case IDC_CAP_MIN:
            ShowWindow(hwnd, SW_MINIMIZE);
            break;
        case IDC_CAP_MAX:
            toggle_maximize(hwnd);
            break;
        case IDC_CAP_CLOSE:
            DestroyWindow(hwnd);
            break;
        case IDC_ED_EXECUTE:
            editor_execute();
            break;
        case IDC_ED_CLEAR:
            editor_clear();
            break;
        case IDC_ED_OPEN:
            editor_open();
            break;
        case IDC_ED_SAVE:
            editor_save();
            break;
        case IDC_SC_OPEN_FOLDER:
            open_folder_sub(L"scripts");
            break;
        case IDC_SC_REFRESH:
            refresh_scripts();
            log_msg(LOG_INFO, L"Script list refreshed (%d file%s).", g_script_count, g_script_count == 1 ? L"" : L"s");
            break;
        case IDC_LOG_CLEAR:
            clear_logs();
            break;
        case IDC_LOG_FOLDER:
            open_folder_sub(L".worst\\logs");
            break;
        case IDC_SET_OPEN_INSTALL:
        case IDC_SET_OPEN_RUNTIME:
        case IDC_SET_OPEN_SCRIPTS:
        case IDC_SET_OPEN_AUTOEXEC:
        case IDC_SET_RESYNC:
        case IDC_SET_RESTORE:
            run_action(id);
            break;
        default:
            break;
        }
        return 0;
    }

    case WM_APP_LOG:
    {
        wchar_t* text = (wchar_t*)lparam;
        if (text)
        {
            log_emit((int)wparam, text);
            free(text);
        }
        return 0;
    }

    case WM_APP_EXEC_DONE:
    {
        ExecResult* res = (ExecResult*)lparam;
        if (res)
        {
            if (res->ok)
            {
                log_msg(LOG_OK, L"Executed %s: %s", res->label, res->message);
                _snwprintf_s(g_status, 512, _TRUNCATE, L"Executed %s", res->label);
            }
            else
            {
                log_msg(LOG_ERROR, L"%s: %s", res->label, res->message);
                wcsncpy_s(g_status, 512, res->message, _TRUNCATE);
            }
            free(res);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_APP_INJECT_DONE:
    {
        InjectResult* res = (InjectResult*)lparam;
        if (res)
        {
            if (g_btn_inject)
                EnableWindow(g_btn_inject, TRUE);
            if (res->ok)
            {
                set_connected(&res->info, TRUE);
            }
            else
            {
                set_conn_state(CONN_NONE);
                wcsncpy_s(g_status, 512, L"Injection failed - see Logs", _TRUNCATE);
                log_msg(LOG_ERROR, L"Injection failed: %s", res->message);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            free(res);
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_POLL);
        KillTimer(hwnd, TIMER_FLASH);
        if (g_log_file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(g_log_file);
            g_log_file = INVALID_HANDLE_VALUE;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

// ===========================================================================
// Part 10: entry point
// ===========================================================================
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    g_inst = inst;
    g_ui_tid = GetCurrentThreadId();
    if (!become_single_instance(L"WorstExecutorInstance", APP_CLASS, L"Worst"))
        return 0;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        // The window can still open; injection/execution will report the failure.
    }

    INITCOMMONCONTROLSEX icc;
    ZeroMemory(&icc, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    resolve_install_root(g_root, WPATH);
    ensure_layout();
    refresh_target_status(TRUE);
    init_auto_inject();
    init_sidebar_pref();

    btn_register_class(inst);

    // UiShell owns the frame, rounded corners, resize handling and paint loop.
    HICON icon = LoadIconW(inst, MAKEINTRESOURCEW(IDR_WORST_ICON));
    if (!icon)
        icon = LoadIconW(NULL, IDI_APPLICATION);
    ui_shell_init(&g_shell, 620, 400, 42, 24, shell_layout_cb, shell_paint_cb, NULL);
    if (!ui_shell_register(&g_shell, inst, APP_CLASS, main_wndproc, icon))
        return 1;

    HWND hwnd = ui_shell_create(&g_shell, inst, APP_CLASS, L"Worst", 1000, 680, show);
    if (!hwnd)
        return 1;
    g_hwnd = hwnd;

    log_msg(LOG_INFO, L"Worst v%s ready. Install folder: %s", WORST_VERSION, g_root);
    {
        wchar_t folder[160];
        target_folder_name(folder, 160);
        log_msg(LOG_INFO, L"Roblox target version: %s", folder);
    }
    log_msg(LOG_INFO, L"Auto-inject on Roblox launch is %s (Settings > Roblox Target).", g_auto_inject ? L"on" : L"off");
    poll_instances();
    if (g_conn != CONN_CONNECTED)
        log_msg(LOG_INFO, L"Not injected. Launch Roblox yourself, then click Inject.");

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_edit_brush)
        DeleteObject(g_edit_brush);
    ui_destroy_fonts();
    WSACleanup();
    return (int)msg.wParam;
}

