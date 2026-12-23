// Worst setup - self-contained installer (native Win32, C only).
//
// Carries the executor and the complete runtime as RCDATA resources and
// extracts them into the chosen install folder:
//   executor.exe            (install root)
//   .worst\runtime\RobloxPlayerBeta.dll, .worst\runtime\module.dll,
//   .worst\runtime\emu.ini, .worst\runtime\decompiler.exe
// plus scripts/workspace/autoexec at the root and the rest of the
// .worst\ layout (instances/markers/logs/httpcache/...) the module expects.
// The install folder is recorded in HKCU\Software\Worst\InstallPath.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"
#include "ui_common.h"
#include "ui_shell.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dwmapi.lib")

#define WORST_VERSION L"1.0.0"
#define WPATH 1024
#define APP_CLASS L"WorstSetupWindow"
#define TIMER_NONE 0

#define WM_APP_PROGRESS (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

enum
{
    IDC_BTN_INSTALL = 1010,
    IDC_BTN_CANCEL = 1011,
    IDC_CAP_MIN = 1020,
    IDC_CAP_CLOSE = 1021,
    IDC_PATH_EDIT = 1100,
    IDC_BROWSE = 1101,
    IDC_CHK_SHORTCUT = 1102,
    IDC_CHK_LAUNCH = 1103,
    IDC_CHK_DELETE_SETUP = 1104
};

typedef struct InstallJob
{
    wchar_t root[WPATH];
    BOOL shortcut;
} InstallJob;

typedef struct InstallResult
{
    int ok;
    wchar_t root[WPATH];
    wchar_t message[1024];
    wchar_t note[512];
} InstallResult;

static HINSTANCE g_inst;
static HWND g_hwnd;
static HWND g_path_edit;
static WNDPROC g_path_old_proc;
static HBRUSH g_edit_brush;
static HFONT g_edit_font;
static DWORD g_ui_tid;

static HWND g_btn_install;
static HWND g_btn_cancel;
static HWND g_cap_min;
static HWND g_cap_close;
static HWND g_btn_browse;
static HWND g_chk_shortcut;
static HWND g_chk_launch;
static HWND g_chk_delete_setup;

static wchar_t g_status[512] = L"Ready to install.";
static int g_progress = 0;
static BOOL g_installing = FALSE;
static BOOL g_done = FALSE;
static wchar_t g_installed_root[WPATH];
static HANDLE g_single_mutex;
static HDWP g_hdwp;
static UiShell g_shell;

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
// Small helpers (path/file helpers come from ui_common)
// ---------------------------------------------------------------------------
static void trim_trailing_sep(wchar_t* s)
{
    size_t n = wcslen(s);
    while (n > 1 && (s[n - 1] == L'\\' || s[n - 1] == L'/'))
        s[--n] = 0;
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

static BOOL write_bytes_file(const wchar_t* path, const void* data, size_t len)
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

static void default_install_root(wchar_t* out, size_t cap)
{
    // Default to the folder setup.exe itself lives in.
    wchar_t exe[WPATH];
    DWORD n = GetModuleFileNameW(NULL, exe, WPATH);
    if (n > 0 && n < WPATH)
    {
        for (DWORD i = n; i > 0; --i)
        {
            if (exe[i - 1] == L'\\' || exe[i - 1] == L'/')
            {
                exe[i - 1] = 0;
                if (exe[0])
                {
                    wcsncpy_s(out, cap, exe, _TRUNCATE);
                    return;
                }
                break;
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

static void post_progress(int pct, const wchar_t* text)
{
    wchar_t* copy = _wcsdup(text ? text : L"");
    if (!copy)
        return;
    if (!PostMessageW(g_hwnd, WM_APP_PROGRESS, (WPARAM)pct, (LPARAM)copy))
        free(copy);
}

// ---------------------------------------------------------------------------
// Payload extraction + install steps (worker thread)
// ---------------------------------------------------------------------------
static BOOL extract_resource_file(int res_id, const wchar_t* dest, wchar_t* err, size_t errcap)
{
    HRSRC hrsrc = FindResourceW(g_inst, MAKEINTRESOURCEW(res_id), RT_RCDATA);
    if (!hrsrc)
    {
        wchar_t desc[256];
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Setup payload is missing (resource %d): %s", res_id, desc);
        return FALSE;
    }
    HGLOBAL handle = LoadResource(g_inst, hrsrc);
    if (!handle)
    {
        wchar_t desc[256];
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not load the setup payload: %s", desc);
        return FALSE;
    }
    const void* data = LockResource(handle);
    DWORD size = SizeofResource(g_inst, hrsrc);
    if (!data || size == 0)
    {
        _snwprintf_s(err, errcap, _TRUNCATE, L"Setup payload %d is empty.", res_id);
        return FALSE;
    }
    if (!write_bytes_file(dest, data, size))
    {
        wchar_t desc[256];
        format_win_error(GetLastError(), desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not write %s: %s", dest, desc);
        return FALSE;
    }
    return TRUE;
}

static const void* load_resource_data(int res_id, DWORD* out_size)
{
    HRSRC hrsrc = FindResourceW(g_inst, MAKEINTRESOURCEW(res_id), RT_RCDATA);
    if (!hrsrc)
        return NULL;
    HGLOBAL handle = LoadResource(g_inst, hrsrc);
    if (!handle)
        return NULL;
    *out_size = SizeofResource(g_inst, hrsrc);
    return LockResource(handle);
}

// Pre-seeds one HTTP-cache entry (the Roblox API dump) so a fresh install's
// first sUNC loadstring[complicated] run -- a ~4 MB download inside an
// 8-second budget -- hits the disk cache instead of the network. The entry
// is the module's own keying: FNV-1a64 of the URL (see HttpCacheKey in the
// module's http.cpp), body at .worst\httpcache\<key>.bin, meta text
// ("<url>\n<expiry unix>\n") at <key>.meta. Skipped silently when the build
// shipped no seed (empty resources) or the entry already exists.
static void seed_httpcache(const wchar_t* root)
{
    DWORD meta_size = 0;
    const char* meta = (const char*)load_resource_data(IDR_PAYLOAD_SEED_META, &meta_size);
    if (!meta || meta_size == 0)
        return;
    DWORD bin_size = 0;
    if (!load_resource_data(IDR_PAYLOAD_SEED_BIN, &bin_size) || bin_size == 0)
        return;

    size_t ulen = 0;
    while (ulen < meta_size && meta[ulen] != '\n' && meta[ulen] != '\r')
        ++ulen;
    if (ulen == 0 || ulen >= 1024)
        return;
    char url[1024];
    memcpy(url, meta, ulen);
    url[ulen] = 0;

    unsigned long long h = 14695981039346656037ULL;
    for (const unsigned char* p = (const unsigned char*)url; *p; ++p)
    {
        h ^= (unsigned long long)*p;
        h *= 1099511628211ULL;
    }
    wchar_t key[32];
    _snwprintf_s(key, 32, _TRUNCATE, L"%016llx", h);

    wchar_t dir[WPATH];
    path_join(dir, WPATH, root, L".worst\\httpcache");
    if (!ensure_dir(dir))
        return;

    wchar_t name[64], dest[WPATH];
    _snwprintf_s(name, 64, _TRUNCATE, L"%s.bin", key);
    path_join(dest, WPATH, dir, name);
    if (path_exists(dest))
        return; // never clobber an existing cache entry

    wchar_t err[512];
    err[0] = 0;
    if (!extract_resource_file(IDR_PAYLOAD_SEED_BIN, dest, err, 512))
        return;
    _snwprintf_s(name, 64, _TRUNCATE, L"%s.meta", key);
    path_join(dest, WPATH, dir, name);
    write_bytes_file(dest, meta, meta_size);
}

static BOOL ensure_subdir(const wchar_t* root, const wchar_t* sub, wchar_t* err, size_t errcap)
{
    wchar_t path[WPATH];
    if (sub && sub[0])
        path_join(path, WPATH, root, sub);
    else
        wcsncpy_s(path, WPATH, root, _TRUNCATE);
    if (ensure_dir(path))
        return TRUE;
    wchar_t desc[256];
    format_win_error(GetLastError(), desc, 256);
    _snwprintf_s(err, errcap, _TRUNCATE, L"Could not create folder %s: %s", path, desc);
    return FALSE;
}

static BOOL set_install_registry(const wchar_t* root, wchar_t* err, size_t errcap)
{
    HKEY key = NULL;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
    if (r != ERROR_SUCCESS)
    {
        wchar_t desc[256];
        format_win_error((DWORD)r, desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not open HKCU\\Software\\Worst: %s", desc);
        return FALSE;
    }
    DWORD bytes = (DWORD)((wcslen(root) + 1) * sizeof(wchar_t));
    r = RegSetValueExW(key, L"InstallPath", 0, REG_SZ, (const BYTE*)root, bytes);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS)
    {
        wchar_t desc[256];
        format_win_error((DWORD)r, desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not record the install path: %s", desc);
        return FALSE;
    }
    return TRUE;
}

static BOOL create_desktop_shortcut(const wchar_t* target, const wchar_t* workdir, wchar_t* err, size_t errcap)
{
    wchar_t* desktop = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desktop);
    if (hr != S_OK || !desktop || !desktop[0])
    {
        if (desktop)
            CoTaskMemFree(desktop);
        wcsncpy_s(err, errcap, L"Could not locate the Desktop folder.", _TRUNCATE);
        return FALSE;
    }
    wchar_t lnk[WPATH];
    path_join(lnk, WPATH, desktop, L"Worst.lnk");
    CoTaskMemFree(desktop);

    IShellLinkW* link = NULL;
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void**)&link);
    if (hr != S_OK || !link)
    {
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not create the shortcut object (0x%08lX).", (unsigned long)hr);
        return FALSE;
    }
    link->lpVtbl->SetPath(link, target);
    link->lpVtbl->SetWorkingDirectory(link, workdir);
    link->lpVtbl->SetIconLocation(link, target, 0);
    link->lpVtbl->SetDescription(link, L"Worst");
    IPersistFile* persist = NULL;
    hr = link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void**)&persist);
    if (hr == S_OK && persist)
    {
        hr = persist->lpVtbl->Save(persist, lnk, TRUE);
        persist->lpVtbl->Release(persist);
    }
    link->lpVtbl->Release(link);
    if (hr != S_OK)
    {
        wchar_t desc[256];
        format_win_error((DWORD)hr, desc, 256);
        _snwprintf_s(err, errcap, _TRUNCATE, L"Could not save the Desktop shortcut: %s", desc);
        return FALSE;
    }
    return TRUE;
}

static void install_worker_finish(InstallResult* res)
{
    PostMessageW(g_hwnd, WM_APP_DONE, 0, (LPARAM)res);
}

static DWORD WINAPI install_worker(LPVOID param)
{
    InstallJob* job = (InstallJob*)param;
    // Shortcut creation uses IShellLink (COM) on this worker thread.
    const HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    const BOOL com_init = SUCCEEDED(co_hr);
    InstallResult* res = (InstallResult*)calloc(1, sizeof(InstallResult));
    if (!res)
    {
        free(job);
        return 0;
    }
    wcsncpy_s(res->root, WPATH, job->root, _TRUNCATE);
    wchar_t err[1024];
    err[0] = 0;

    static const wchar_t* dirs[] = {L"", L".worst", L".worst\\runtime", L"scripts", L"workspace", L"autoexec",
                                    L".worst\\instances", L".worst\\markers", L".worst\\logs",
                                    L".worst\\httpcache", L".worst\\monaco", L".worst\\webview2"};

    post_progress(2, L"Creating folders...");
    for (int i = 0; i < (int)(sizeof(dirs) / sizeof(dirs[0])); ++i)
    {
        if (!ensure_subdir(job->root, dirs[i], err, 1024))
            goto fail;
    }

    {
        wchar_t dest[WPATH];
        struct
        {
            int id;
            const wchar_t* rel;
            int pct;
        } files[] = {{IDR_PAYLOAD_EXECUTOR, L"executor.exe", 12},
                     {IDR_PAYLOAD_EMULATOR, L".worst\\runtime\\RobloxPlayerBeta.dll", 34},
                     {IDR_PAYLOAD_MODULE, L".worst\\runtime\\module.dll", 58},
                     {IDR_PAYLOAD_DECOMPILER, L".worst\\runtime\\decompiler.exe", 78},
                     {IDR_PAYLOAD_EMUINI, L".worst\\runtime\\emu.ini", 90}};
        for (int i = 0; i < (int)(sizeof(files) / sizeof(files[0])); ++i)
        {
            wchar_t msg[600];
            _snwprintf_s(msg, 600, _TRUNCATE, L"Copying %s...", files[i].rel);
            post_progress(files[i].pct, msg);
            path_join(dest, WPATH, job->root, files[i].rel);
            if (!extract_resource_file(files[i].id, dest, err, 1024))
                goto fail;
        }
    }

    post_progress(92, L"Seeding the HTTP cache...");
    seed_httpcache(job->root);

    post_progress(93, L"Recording the install path...");
    if (!set_install_registry(job->root, err, 1024))
        goto fail;

    // Seed a starter script (never overwrite an existing one).
    {
        wchar_t example[WPATH];
        path_join(example, WPATH, job->root, L"scripts\\example.lua");
        if (!path_exists(example))
        {
            static const char sample[] =
                "-- Worst starter script\r\n"
                "-- Save your own scripts in this folder, then run them from the Scripts tab.\r\n"
                "-- Ctrl+Enter in the Editor also executes the current text.\r\n"
                "print(\"Hello from Worst!\")\r\n";
            if (!write_bytes_file(example, sample, sizeof(sample) - 1) && !res->note[0])
                wcsncpy_s(res->note, 512, L"Note: the starter script could not be written.", _TRUNCATE);
        }
    }

    // Hide the injected in-game overlay by default (external GUI drives execution).
    {
        wchar_t marker[WPATH];
        path_join(marker, WPATH, job->root, L".worst\\markers\\internal-ui.off");
        if (!write_bytes_file(marker, "", 0) && !res->note[0])
            wcsncpy_s(res->note, 512, L"Note: the internal-overlay marker could not be written.", _TRUNCATE);
    }

    if (job->shortcut)
    {
        post_progress(97, L"Creating the Desktop shortcut...");
        wchar_t target[WPATH];
        path_join(target, WPATH, job->root, L"executor.exe");
        wchar_t serr[512];
        serr[0] = 0;
        if (!create_desktop_shortcut(target, job->root, serr, 512) && !res->note[0])
        {
            _snwprintf_s(res->note, 512, _TRUNCATE, L"Note: %s", serr);
        }
    }

    post_progress(100, L"Done.");
    res->ok = 1;
    _snwprintf_s(res->message, 1024, _TRUNCATE, L"Worst installed to %s", job->root);
    goto done;

fail:
    res->ok = 0;
    wcsncpy_s(res->message, 1024, err[0] ? err : L"Installation failed.", _TRUNCATE);

done:
    if (com_init)
        CoUninitialize();
    free(job);
    install_worker_finish(res);
    return 0;
}

// Deletes the running setup.exe after a successful install. A running image
// cannot be deleted on Windows, so hand the job to a detached PowerShell
// that retries for up to two minutes -- by then this process has exited and
// the file is free. Called from WM_DESTROY when the install finished OK.
static void schedule_self_delete(void)
{
    wchar_t exe[WPATH];
    DWORD n = GetModuleFileNameW(NULL, exe, WPATH);
    if (n == 0 || n >= WPATH)
        return;
    // PowerShell single-quoted literal: double any embedded apostrophes.
    wchar_t esc[WPATH];
    size_t o = 0;
    for (DWORD i = 0; i < n && o + 2 < WPATH; ++i)
    {
        if (exe[i] == L'\'')
            esc[o++] = L'\'';
        esc[o++] = exe[i];
    }
    esc[o] = 0;

    wchar_t sysdir[MAX_PATH];
    if (GetSystemDirectoryW(sysdir, MAX_PATH) == 0)
        return;
    wchar_t ps[WPATH];
    path_join(ps, WPATH, sysdir, L"WindowsPowerShell\\v1.0\\powershell.exe");

    wchar_t cmd[4096];
    _snwprintf_s(cmd, 4096, _TRUNCATE,
                 L"\"%s\" -NoProfile -NonInteractive -WindowStyle Hidden -Command "
                 L"\"$p='%s'; for($i=0;$i -lt 120;$i++){ if(-not (Test-Path -LiteralPath $p)){break}; "
                 L"Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue; Start-Sleep -Seconds 1 }\"",
                 ps, esc);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi;
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static void launch_installed(const wchar_t* root)
{
    wchar_t exe[WPATH];
    path_join(exe, WPATH, root, L"executor.exe");
    ShellExecuteW(g_hwnd, L"open", exe, NULL, root, SW_SHOWNORMAL);
}

static void start_install(void)
{
    if (g_installing)
        return;

    wchar_t root[WPATH];
    root[0] = 0;
    GetWindowTextW(g_path_edit, root, WPATH);
    wchar_t* cursor = root;
    while (*cursor == L' ' || *cursor == L'\t')
        ++cursor;
    if (cursor != root)
        memmove(root, cursor, (wcslen(cursor) + 1) * sizeof(wchar_t));
    size_t n = wcslen(root);
    while (n > 0 && (root[n - 1] == L' ' || root[n - 1] == L'\t'))
        root[--n] = 0;
    trim_trailing_sep(root);
    if (!root[0])
    {
        MessageBoxW(g_hwnd, L"Choose an install folder first.", L"Worst setup", MB_OK | MB_ICONWARNING);
        SetFocus(g_path_edit);
        return;
    }
    SetWindowTextW(g_path_edit, root);

    InstallJob* job = (InstallJob*)calloc(1, sizeof(InstallJob));
    if (!job)
        return;
    wcsncpy_s(job->root, WPATH, root, _TRUNCATE);
    job->shortcut = btn_get_checked(g_chk_shortcut);

    g_installing = TRUE;
    g_done = FALSE;
    g_progress = 0;
    wcsncpy_s(g_status, 512, L"Installing...", _TRUNCATE);
    EnableWindow(g_btn_install, FALSE);
    EnableWindow(g_btn_cancel, FALSE);
    EnableWindow(g_btn_browse, FALSE);
    EnableWindow(g_path_edit, FALSE);
    EnableWindow(g_chk_shortcut, FALSE);
    EnableWindow(g_chk_launch, FALSE);
    EnableWindow(g_chk_delete_setup, FALSE);
    InvalidateRect(g_hwnd, NULL, FALSE);

    HANDLE t = CreateThread(NULL, 0, install_worker, job, 0, NULL);
    if (t)
    {
        CloseHandle(t);
    }
    else
    {
        free(job);
        g_installing = FALSE;
        EnableWindow(g_btn_install, TRUE);
        EnableWindow(g_btn_cancel, TRUE);
        EnableWindow(g_btn_browse, TRUE);
        EnableWindow(g_path_edit, TRUE);
        EnableWindow(g_chk_shortcut, TRUE);
        EnableWindow(g_chk_launch, TRUE);
        EnableWindow(g_chk_delete_setup, TRUE);
        wcsncpy_s(g_status, 512, L"Could not start the installer worker.", _TRUNCATE);
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void browse_for_folder(void)
{
    wchar_t display[WPATH];
    display[0] = 0;
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = g_hwnd;
    bi.pszDisplayName = display;
    bi.lpszTitle = L"Choose the Worst install folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl)
        return;
    wchar_t picked[WPATH];
    picked[0] = 0;
    if (SHGetPathFromIDListW(pidl, picked) && picked[0])
    {
        trim_trailing_sep(picked);
        SetWindowTextW(g_path_edit, picked);
    }
    CoTaskMemFree(pidl);
}

// ---------------------------------------------------------------------------
// Layout + painting
// ---------------------------------------------------------------------------
static int title_h(void)
{
    return ui_s(42);
}

static RECT body_rect(void)
{
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    RECT out;
    out.left = ui_s(28);
    out.right = rc.right - ui_s(28);
    out.top = title_h() + ui_s(22);
    out.bottom = rc.bottom - ui_s(16);
    return out;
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

static void layout_controls(void)
{
    if (!g_hwnd)
        return;
    g_hdwp = BeginDeferWindowPos(16);
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    const int th = title_h();
    const int cap_w = ui_s(46);
    place_ctl(g_cap_min, rc.right - cap_w * 2, 0, cap_w, th);
    place_ctl(g_cap_close, rc.right - cap_w, 0, cap_w, th);

    RECT body = body_rect();
    const int browse_w = ui_s(104);
    const int edit_y = body.top + ui_s(122);
    const int edit_h = ui_s(34);
    place_ctl(g_path_edit, body.left, edit_y, (body.right - body.left) - browse_w - ui_s(8), edit_h);
    place_ctl(g_btn_browse, body.right - browse_w, edit_y, browse_w, edit_h);

    const int chk_y = edit_y + edit_h + ui_s(16);
    place_ctl(g_chk_shortcut, body.left, chk_y, ui_s(240), ui_s(24));
    place_ctl(g_chk_launch, body.left, chk_y + ui_s(32), ui_s(300), ui_s(24));
    place_ctl(g_chk_delete_setup, body.left, chk_y + ui_s(64), ui_s(300), ui_s(24));

    const int btn_h = ui_s(36);
    const int btn_y = body.bottom - btn_h;
    const int w_install = ui_s(140);
    const int w_cancel = ui_s(104);
    place_ctl(g_btn_install, body.right - w_install, btn_y, w_install, btn_h);
    place_ctl(g_btn_cancel, body.right - w_install - ui_s(8) - w_cancel, btn_y, w_cancel, btn_h);
    if (g_hdwp)
    {
        EndDeferWindowPos(g_hdwp);
        g_hdwp = NULL;
    }
}

static void paint_titlebar(HDC dc, const RECT* rc)
{
    const int th = title_h();
    RECT bg = {0, 0, rc->right, th};
    ui_gradient_rect(dc, &bg, RGB(0x15, 0x18, 0x21), RGB(0x0E, 0x11, 0x16));
    ui_hline(dc, 0, rc->right, th - 1, C_BORDER_SOFT);

    // Logo mark (transparent gradient W, same as the taskbar icon)
    RECT lr;
    lr.left = ui_s(12);
    lr.top = 0;
    lr.right = lr.left + ui_s(38);
    lr.bottom = th;
    ui_text_gradient(dc, g_fonts.h1, L"W", lr, RGB(0xF0, 0x5A, 0x5F), RGB(0x8C, 0x1D, 0x18),
                     DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT tr;
    tr.left = lr.right + ui_s(10);
    tr.right = rc->right - ui_s(120);
    tr.top = 0;
    tr.bottom = th;
    ui_text(dc, g_fonts.title, L"Worst", tr, C_TEXT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    int tw = ui_measure_text(dc, g_fonts.title, L"Worst");
    RECT sr = {tr.left + tw + ui_s(8), 0, rc->right - ui_s(100), th};
    if (sr.right > sr.left + ui_s(20))
        ui_text(dc, g_fonts.small_text, L"Setup", sr, C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void paint_body(HDC dc, const RECT* rc)
{
    RECT body = body_rect();
    (void)rc;

    RECT h1 = {body.left, body.top, body.right, body.top + ui_s(34)};
    ui_text(dc, g_fonts.h1, L"Install Worst", h1, C_TEXT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT sub = {body.left, body.top + ui_s(34), body.right, body.top + ui_s(58)};
    ui_text(dc, g_fonts.small_text, L"Worst v" WORST_VERSION L" - the executor plus its full runtime, in a single setup file.", sub,
            C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    RECT note = {body.left, body.top + ui_s(62), body.right, body.top + ui_s(104)};
    ui_text(dc, g_fonts.small_text,
            L"Everything goes into the folder below: the executor, plus its runtime and caches in .worst, "
            L"and the scripts / workspace / autoexec folders it works from.",
            note, C_MUTED, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);

    RECT lab = {body.left, body.top + ui_s(102), body.right, body.top + ui_s(120)};
    ui_text(dc, g_fonts.small_bold, L"Install folder", lab, C_TEXT_SOFT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Progress bar (above the buttons).
    const int bar_y = body.bottom - ui_s(36) - ui_s(22);
    RECT track = {body.left, bar_y, body.right, bar_y + ui_s(10)};
    ui_fill_round(dc, &track, ui_s(5), C_PANEL_HI);
    if (g_progress > 0)
    {
        RECT fill = track;
        fill.right = track.left + (track.right - track.left) * g_progress / 100;
        if (fill.right < track.left + ui_s(10))
            fill.right = track.left + ui_s(10);
        ui_fill_round(dc, &fill, ui_s(5), C_ACCENT);
    }
    ui_stroke_round(dc, &track, ui_s(5), C_BORDER_SOFT, 1);

    RECT st = {body.left, bar_y - ui_s(30), body.right, bar_y - ui_s(6)};
    wchar_t status_line[640];
    if (g_progress > 0 && g_progress < 100)
        _snwprintf_s(status_line, 640, _TRUNCATE, L"%s (%d%%)", g_status, g_progress);
    else
        wcsncpy_s(status_line, 640, g_status, _TRUNCATE);
    ui_text(dc, g_fonts.small_text, status_line, st, C_MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint_window(HDC dc, const RECT* rc)
{
    ui_gradient_rect(dc, rc, RGB(0x11, 0x13, 0x19), C_BG);
    paint_titlebar(dc, rc);
    paint_body(dc, rc);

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

// ---------------------------------------------------------------------------
// Window procedure + entry point
// ---------------------------------------------------------------------------
// Path edit: Ctrl+A select-all (plain EDIT lacks it) and Enter activates Install.
static LRESULT CALLBACK path_edit_subclass(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_KEYDOWN)
    {
        const BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrl && wparam == 'A')
        {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        if (wparam == VK_RETURN)
        {
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDC_BTN_INSTALL, BN_CLICKED), 0);
            return 0;
        }
    }
    return CallWindowProcW(g_path_old_proc, hwnd, msg, wparam, lparam);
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

        g_path_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                      10, 10, 300, 34, hwnd, (HMENU)(INT_PTR)IDC_PATH_EDIT, g_inst, NULL);
        if (!g_path_edit)
            return -1;
        g_edit_font = g_fonts.body;
        SendMessageW(g_path_edit, WM_SETFONT, (WPARAM)g_edit_font, TRUE);
        g_edit_brush = CreateSolidBrush(C_EDIT_BG);
        {
            wchar_t def[WPATH];
            default_install_root(def, WPATH);
            SetWindowTextW(g_path_edit, def);
        }
        g_path_old_proc = (WNDPROC)(LONG_PTR)SetWindowLongPtrW(g_path_edit, GWLP_WNDPROC, (LONG_PTR)path_edit_subclass);

        g_btn_browse = btn_create(hwnd, IDC_BROWSE, L"Browse...", BTN_GHOST, 10, 10, 104, 34);
        g_chk_shortcut = btn_create(hwnd, IDC_CHK_SHORTCUT, L"Create a desktop shortcut", BTN_CHECK, 10, 10, 240, 24);
        g_chk_launch = btn_create(hwnd, IDC_CHK_LAUNCH, L"Launch Worst when setup finishes", BTN_CHECK, 10, 10, 300, 24);
        // Opt-in (default off): setup.exe deletes itself once the install
        // succeeded and this window closes (see schedule_self_delete).
        g_chk_delete_setup =
            btn_create(hwnd, IDC_CHK_DELETE_SETUP, L"Delete setup.exe after installing", BTN_CHECK, 10, 10, 300, 24);
        g_btn_install = btn_create(hwnd, IDC_BTN_INSTALL, L"Install", BTN_PRIMARY, 10, 10, 140, 36);
        g_btn_cancel = btn_create(hwnd, IDC_BTN_CANCEL, L"Cancel", BTN_GHOST, 10, 10, 104, 36);
        g_cap_min = btn_create(hwnd, IDC_CAP_MIN, L"\xE921", BTN_CAPTION, 10, 0, 46, 42);
        g_cap_close = btn_create(hwnd, IDC_CAP_CLOSE, L"\xE8BB", BTN_CLOSE, 56, 0, 46, 42);
        if (g_btn_browse)
            btn_set_bg(g_btn_browse, RGB(0x0E, 0x10, 0x15));
        if (g_chk_shortcut)
        {
            btn_set_bg(g_chk_shortcut, RGB(0x0D, 0x0F, 0x14));
            btn_set_checked(g_chk_shortcut, TRUE);
        }
        if (g_chk_launch)
        {
            btn_set_bg(g_chk_launch, RGB(0x0D, 0x0F, 0x14));
            btn_set_checked(g_chk_launch, TRUE);
        }
        if (g_chk_delete_setup)
            btn_set_bg(g_chk_delete_setup, RGB(0x0D, 0x0F, 0x14));
        if (g_btn_install)
            btn_set_bg(g_btn_install, C_BG);
        if (g_btn_cancel)
            btn_set_bg(g_btn_cancel, C_BG);
        if (g_cap_min)
            btn_set_bg(g_cap_min, C_BG);
        if (g_cap_close)
            btn_set_bg(g_cap_close, C_BG);

        layout_controls();
        return 0;

    case WM_LBUTTONDBLCLK:
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (pt.y >= 0 && pt.y < title_h())
        {
            if (IsZoomed(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            else
                ShowWindow(hwnd, SW_MAXIMIZE);
        }
        return 0;
    }

    case WM_DPICHANGED:
    {
        ui_refresh_dpi(hwnd);
        ui_create_fonts();
        RECT* suggested = (RECT*)lparam;
        if (g_path_edit && g_edit_font)
        {
            g_edit_font = g_fonts.body;
            SendMessageW(g_path_edit, WM_SETFONT, (WPARAM)g_edit_font, TRUE);
        }
        SetWindowPos(hwnd, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout_controls();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_CTLCOLOREDIT:
        if ((HWND)lparam == g_path_edit)
        {
            HDC dc = (HDC)wparam;
            SetTextColor(dc, C_TEXT);
            SetBkColor(dc, C_EDIT_BG);
            return (LRESULT)g_edit_brush;
        }
        break;

    case WM_COMMAND:
    {
        const int id = LOWORD(wparam);
        switch (id)
        {
        case IDC_BTN_INSTALL:
            if (g_done)
            {
                launch_installed(g_installed_root);
                DestroyWindow(hwnd);
            }
            else
            {
                start_install();
            }
            break;
        case IDC_BTN_CANCEL:
            if (!g_installing)
                DestroyWindow(hwnd);
            break;
        case IDC_BROWSE:
            browse_for_folder();
            break;
        case IDC_CAP_MIN:
            ShowWindow(hwnd, SW_MINIMIZE);
            break;
        case IDC_CAP_CLOSE:
            if (!g_installing)
                DestroyWindow(hwnd);
            break;
        default:
            break;
        }
        return 0;
    }

    case WM_APP_PROGRESS:
    {
        wchar_t* text = (wchar_t*)lparam;
        g_progress = (int)wparam;
        if (g_progress < 0)
            g_progress = 0;
        if (g_progress > 100)
            g_progress = 100;
        if (text)
        {
            wcsncpy_s(g_status, 512, text, _TRUNCATE);
            free(text);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_APP_DONE:
    {
        InstallResult* res = (InstallResult*)lparam;
        g_installing = FALSE;
        EnableWindow(g_btn_browse, TRUE);
        EnableWindow(g_path_edit, TRUE);
        EnableWindow(g_chk_shortcut, TRUE);
        EnableWindow(g_chk_launch, TRUE);
        EnableWindow(g_chk_delete_setup, TRUE);
        EnableWindow(g_btn_install, TRUE);
        EnableWindow(g_btn_cancel, TRUE);
        if (res)
        {
            if (res->ok)
            {
                g_progress = 100;
                g_done = TRUE;
                wcsncpy_s(g_installed_root, WPATH, res->root, _TRUNCATE);
                wcsncpy_s(g_status, 512, res->message, _TRUNCATE);
                if (res->note[0])
                    _snwprintf_s(g_status, 512, _TRUNCATE, L"%s (%s)", res->message, res->note);
                if (btn_get_checked(g_chk_launch))
                {
                    wchar_t root_copy[WPATH];
                    wcsncpy_s(root_copy, WPATH, res->root, _TRUNCATE);
                    free(res);
                    launch_installed(root_copy);
                    DestroyWindow(hwnd);
                    return 0;
                }
                btn_set_text(g_btn_install, L"Launch Worst");
                btn_set_text(g_btn_cancel, L"Close");
            }
            else
            {
                g_progress = 0;
                wcsncpy_s(g_status, 512, res->message, _TRUNCATE);
                MessageBoxW(hwnd, res->message, L"Worst setup", MB_OK | MB_ICONERROR);
            }
            free(res);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_DESTROY:
        if (g_done && g_chk_delete_setup && btn_get_checked(g_chk_delete_setup))
            schedule_self_delete();
        if (g_edit_brush)
            DeleteObject(g_edit_brush);
        g_edit_brush = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    g_inst = inst;
    g_ui_tid = GetCurrentThreadId();
    if (!become_single_instance(L"WorstSetupInstance", APP_CLASS, L"Worst setup"))
        return 0;

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    (void)hr;

    INITCOMMONCONTROLSEX icc;
    ZeroMemory(&icc, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    btn_register_class(inst);

    // UiShell owns the frame, rounded corners, resize handling and paint loop.
    HICON icon = LoadIconW(inst, MAKEINTRESOURCEW(IDR_WORST_ICON));
    if (!icon)
        icon = LoadIconW(NULL, IDI_APPLICATION);
    ui_shell_init(&g_shell, 500, 400, 42, 24, shell_layout_cb, shell_paint_cb, NULL);
    if (!ui_shell_register(&g_shell, inst, APP_CLASS, main_wndproc, icon))
        return 1;

    HWND hwnd = ui_shell_create(&g_shell, inst, APP_CLASS, L"Worst setup", 640, 480, show);
    if (!hwnd)
        return 1;
    g_hwnd = hwnd;

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ui_destroy_fonts();
    CoUninitialize();
    return (int)msg.wParam;
}

