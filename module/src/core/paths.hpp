#pragma once

// Worst install layout resolution.
//
// setup.exe records the chosen install folder in HKCU\Software\Worst\InstallPath.
// User content (scripts, workspace, autoexec) hangs directly off that root;
// everything the executor itself owns -- the runtime DLLs, caches, logs,
// instance registrations -- lives in the hidden-data folder `<root>\.worst`
// (formerly `exec_temp`, with `runtime` beside it). The executor GUI and the
// injected module resolve the same paths through here so they always agree.
// When the registry value is missing (for example a manual build that was
// never installed through setup), fall back to %LOCALAPPDATA%\Worst.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#include <filesystem>
#include <string>

namespace WorstPaths
{
inline std::wstring TrimTrailingSeparators(std::wstring value)
{
    while (!value.empty() && (value.back() == L'\\' || value.back() == L'/'))
        value.pop_back();
    return value;
}

inline std::filesystem::path InstallRoot()
{
    static const std::filesystem::path cached = []() -> std::filesystem::path
    {
        wchar_t buffer[MAX_PATH * 2]{};
        DWORD size = static_cast<DWORD>(sizeof(buffer) - sizeof(wchar_t));
        DWORD type = 0;
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Worst", 0, KEY_READ, &key) == ERROR_SUCCESS)
        {
            const LONG result =
                RegQueryValueExW(key, L"InstallPath", nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size);
            RegCloseKey(key);
            if (result == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && buffer[0] != L'\0')
            {
                const std::wstring value = TrimTrailingSeparators(std::wstring(buffer));
                if (!value.empty())
                    return std::filesystem::path(value);
            }
        }

        wchar_t localAppData[MAX_PATH]{};
        const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (len > 0 && len < MAX_PATH)
            return std::filesystem::path(std::wstring(localAppData, len)) / L"Worst";

        wchar_t temp[MAX_PATH]{};
        const DWORD tempLen = GetTempPathW(MAX_PATH, temp);
        if (tempLen > 0 && tempLen < MAX_PATH)
            return std::filesystem::path(std::wstring(temp, tempLen)) / L"Worst";

        return std::filesystem::path(L"Worst");
    }();
    return cached;
}

// `<root>\.worst`: runtime DLLs, caches, logs, instances -- everything
// Worst owns itself. (Named ExecTemp historically; renamed to WorstDir when
// the folder became `.worst`.)
inline std::filesystem::path WorstDir() { return InstallRoot() / L".worst"; }
inline std::filesystem::path Runtime() { return WorstDir() / L"runtime"; }
inline std::filesystem::path Scripts() { return InstallRoot() / L"scripts"; }
inline std::filesystem::path Workspace() { return InstallRoot() / L"workspace"; }
inline std::filesystem::path AutoExec() { return InstallRoot() / L"autoexec"; }

inline std::filesystem::path Instances() { return WorstDir() / L"instances"; }
inline std::filesystem::path Markers() { return WorstDir() / L"markers"; }
inline std::filesystem::path Logs() { return WorstDir() / L"logs"; }
inline std::filesystem::path HttpCache() { return WorstDir() / L"httpcache"; }
inline std::filesystem::path Monaco() { return WorstDir() / L"monaco"; }
inline std::filesystem::path WebView2() { return WorstDir() / L"webview2"; }
inline std::filesystem::path PortTokenFile() { return WorstDir() / L"port.token"; }

// One-time move of a pre-.worst layout (`<root>\exec_temp` -> `<root>\.worst`,
// `<root>\runtime` -> `<root>\.worst\runtime`). Best effort: failures (files
// locked by a still-running old module) just leave the old folders behind.
inline void MigrateLegacyLayout()
{
    std::error_code ec;
    const auto root = InstallRoot();
    const auto legacy = root / L"exec_temp";
    const auto data = root / L".worst";
    if (std::filesystem::is_directory(legacy, ec) && !std::filesystem::exists(data, ec))
        std::filesystem::rename(legacy, data, ec);
    std::filesystem::create_directories(data, ec);
    const auto legacy_runtime = root / L"runtime";
    const auto runtime = data / L"runtime";
    if (std::filesystem::is_directory(legacy_runtime, ec) && !std::filesystem::exists(runtime, ec))
        std::filesystem::rename(legacy_runtime, runtime, ec);
}

// Creates the folders the module writes into. Safe to call repeatedly.
inline void EnsureLayout()
{
    MigrateLegacyLayout();
    std::error_code ec;
    for (const auto& dir : {Runtime(), Scripts(), Workspace(), AutoExec(), WorstDir(), Instances(), Markers(), Logs(),
                            HttpCache(), Monaco(), WebView2()})
        std::filesystem::create_directories(dir, ec);
}
} // namespace WorstPaths
