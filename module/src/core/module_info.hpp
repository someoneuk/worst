#pragma once

#include "core/roblox/security/xorstr.hpp"

#ifndef ORION_VERSION
#define ORION_VERSION "1.0.0"
#endif

namespace ModuleInfo
{
// Executor & branding identity (Worst is a fork; all visible surface says Worst,
// internal identifiers such as ORION_VERSION / orion_* stay for compatibility).
inline const char* ExecutorName = XORSTR_STATIC("Worst");
inline constexpr const wchar_t* ExecutorNameW = L"Worst";
inline const char* BrandTitle = XORSTR_STATIC("WORST");
inline constexpr const char* Version = ORION_VERSION;
inline constexpr const char* VersionLabel = "v" ORION_VERSION;

// Build & release artifacts
inline constexpr const char* ModuleAssetName = "Module.dll";
inline constexpr const wchar_t* ModuleFileNameW = L"Module.dll";
inline constexpr const char* DecompilerAssetName = "decompiler.exe";
inline constexpr const wchar_t* DecompilerFileNameW = L"decompiler.exe";
inline constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

// Auto-update configuration
inline const char* RepoSlug = XORSTR_STATIC("llevel/dihh");
inline const char* AutoUpdateUrl = XORSTR_STATIC("https://api.github.com/repos/llevel/dihh/releases/latest");
inline const char* UpdaterUserAgent = XORSTR_STATIC("Worst-Updater");

// HTTP identity headers. ExecutorUserAgent is what sUNC (and other
// servers) display as the executor name for `request()` calls, so it
// must be just "Worst" like identifyexecutor() — no version suffix.
inline const char* ExecutorUserAgent = XORSTR_STATIC("Worst");
inline const char* FingerprintHeader = XORSTR_STATIC("Worst-Fingerprint");
inline const char* UserIdentifierHeader = XORSTR_STATIC("Worst-User-Identifier");

// Local services & endpoints
inline constexpr const char* CommHost = "127.0.0.1";
inline constexpr const char* CommPort = "6969";
inline constexpr const char* DecompilerUrl = "http://127.0.0.1:3000/decompile/raw";
inline constexpr const char* DecompilerProbeUrl = "http://127.0.0.1:3000/";

// Environment & paths
inline const char* HiddenGuiName = XORSTR_STATIC("WorstHiddenGui");
inline constexpr const char* WorkspaceSubdir = "workspace";
inline constexpr const char* AutoExecSubdir = "autoexec";
} // namespace ModuleInfo
