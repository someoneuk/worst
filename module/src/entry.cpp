#include "client/env/libs/emu/emu.hpp"
#include "core/autoexec/autoexec.hpp"
#include "core/communication/communication.hpp"
#include "core/diagnostics/crash_handler.hpp"
#include "core/diagnostics/log.hpp"
#include "core/emulator/emu_api.hpp"
#include "core/emulator/emu_bridge.hpp"
#include "core/globals.hpp"
#include "core/instances/instance_manager.hpp"
#include "core/mcp/mcp_server.hpp"
#include "core/module_info.hpp"
#include "core/paths.hpp"
#include "core/roblox/offsets/client.hpp"
#include "core/updater/updater.hpp"
#include "handler/tp_handler.hpp"
#include "renderer/graphics.hpp"
#include "renderer/ui/ui.hpp"
#include "utils/utils.hpp"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <thread>

namespace
{
enum class LuauPatchResult : int
{
    Applied = 0,
    AlreadyApplied,
    ModuleMissing,
    UnexpectedOpcode,
    PatchFailed,
};

std::atomic<HMODULE> g_module{nullptr};
std::atomic<bool> g_mainStarted{false};
std::atomic<LuauPatchResult> g_luauPatchResult{LuauPatchResult::ModuleMissing};
} // namespace

bool patch(void* address, const void* bytes, size_t length)
{
    if (!address || !bytes || length == 0)
        return false;

    DWORD old = 0;

    // PAGE_EXECUTE_WRITECOPY (not plain PAGE_WRITECOPY) so the page stays
    // executable while patched: another thread can execute this page at
    // any moment, and a non-exec intermediate state NX-faults it.
    if (!VirtualProtect(address, length, PAGE_EXECUTE_WRITECOPY, &old))
        return false;

    memcpy(address, bytes, length);
    FlushInstructionCache(GetCurrentProcess(), address, length);

    DWORD restored = 0;
    if (!VirtualProtect(address, length, old, &restored))
        return false;
    return true;
}

LuauPatchResult LuauLoadDtc()
{
    HMODULE exe = GetModuleHandleA("RobloxPlayerBeta.exe");
    if (!exe)
        return LuauPatchResult::ModuleMissing;

    auto* target = reinterpret_cast<unsigned char*>(exe) + ClientOffsets::Security::LuauLoadDtcPatch;
    const uint8_t original = *target;
    if (original == 0xEB)
        return LuauPatchResult::AlreadyApplied;
    // The one-byte patch turns a short conditional jump (0x70..0x7F) into a
    // short unconditional jump and reuses the existing displacement byte.
    if (original < 0x70 || original > 0x7F)
        return LuauPatchResult::UnexpectedOpcode;

    const uint8_t hi[] = {0xEB}; // jmp
    if (!patch(target, hi, sizeof(hi)))
        return LuauPatchResult::PatchFailed;
    return LuauPatchResult::Applied;
}

void MainThread(HMODULE hModule)
{
    LogFile::Init();
    LOGF("Module", "Execution diagnostics build started; pid=%lu", GetCurrentProcessId());

    switch (g_luauPatchResult.load(std::memory_order_acquire))
    {
    case LuauPatchResult::Applied:
        LOGF("Module", "LuauLoadDtc patch applied");
        break;
    case LuauPatchResult::AlreadyApplied:
        LOGF("Module", "LuauLoadDtc patch already present");
        break;
    case LuauPatchResult::ModuleMissing:
        LOG_ERROR("Module", "LuauLoadDtc skipped: RobloxPlayerBeta.exe is not loaded");
        break;
    case LuauPatchResult::UnexpectedOpcode:
        LOG_ERROR("Module", "LuauLoadDtc skipped: unexpected opcode at target");
        break;
    case LuauPatchResult::PatchFailed:
        LOG_ERROR("Module", "LuauLoadDtc failed: could not change page protection or write patch");
        break;
    }

    Updater::StartBackgroundCheck();
    // Shared data lives under the Worst install root (HKCU\Software\Worst\InstallPath,
    // falling back to %LOCALAPPDATA%\Worst) so the setup-created scripts, workspace,
    // autoexec and .worst folders are the ones the module actually uses.
    // They sit outside the Roblox version folder and survive game updates.
    WorstPaths::EnsureLayout();
    Shared::workspace_folder = WorstPaths::Workspace();
    Shared::scripts_folder = WorstPaths::Scripts();

    {
        std::error_code ec;
        std::filesystem::create_directories(Shared::workspace_folder, ec);
        std::filesystem::create_directories(Shared::scripts_folder, ec);
    }
    module::core::graphics::ui::ensure_builtin_scripts();

    AutoExec::Initialize();

    Communication::Initialize();
    Instances::Initialize();
    Mcp::Initialize();

    TpHandler::Initialize();

    module::core::graphics::graphics->initialize();
    module::core::graphics::ui::c_ui::queue_toast("Worst", "Welcome to Worst");
}

void StartMainOnce(const orion::emu_api::Api* api)
{
    // Attach always runs (a late emulator attach still updates the bridge),
    // but the main thread starts exactly once.
    EmuBridge::Attach(api);

    HMODULE module = g_module.load(std::memory_order_acquire);
    if (!module)
        return;
    if (!g_mainStarted.exchange(true, std::memory_order_acq_rel))
        std::thread(MainThread, module).detach();
}

void StandaloneStartFallback()
{
    // The executor's Inject loads this module into an already-running Roblox
    // with a plain remote LoadLibraryW, so nobody calls orion_emu_attach.
    // Give the emulator a grace period (its attach lands right after its own
    // LoadLibraryW), then start standalone: EmuBridge stays unattached and
    // emu.* calls simply report no emulator, everything else works as a
    // classic injected module.
    Sleep(5000);
    if (g_mainStarted.load(std::memory_order_acquire))
        return;
    LOGF("Module", "no emulator attach within grace period; starting standalone (remote-injected)");
    StartMainOnce(nullptr);
}

// Called by the emulator (see orion::emu_api::ATTACH_EXPORT) on its loader
// thread right after LoadLibraryW. Attach stores the table, then the module
// thread starts, so the table is in place before the first environment build.
extern "C" __declspec(dllexport) void orion_emu_attach(const orion::emu_api::Api* api)
{
    StartMainOnce(api);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
    {
        g_module.store(hModule, std::memory_order_release);
        g_luauPatchResult.store(LuauLoadDtc(), std::memory_order_release);

        DisableThreadLibraryCalls(hModule);

        std::thread(StandaloneStartFallback).detach();

#ifdef _DEBUG
        CrashHandler::Initialize();
#endif
    }

    return TRUE;
}
