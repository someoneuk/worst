# Worst

Worst is an internal Roblox executor: a Win32 C GUI (`executor.exe` +
`setup.exe` installer), an injected Luau module, and an emulator DLL proxy
that loads the module into `RobloxPlayerBeta.exe`.

**sUNC: 100% (86/86).**

## Layout

| Folder | What it is | Build output |
|---|---|---|
| `worst/` | GUI executor + installer (plain C / Win32), `build.ps1`, remote tools | `dist\executor.exe`, `dist\setup.exe` (embeds the payload) |
| `module/` | Injected module — Luau VM runtime + executor environment (Orion fork) | `build\bin\x64\Release\Module.dll` (+ `decompiler.exe`) |
| `emulator/` | DLL proxy ("puhh") that loads the module into Roblox, with `emu.ini` | `build\RobloxPlayerBeta.dll` |

See [`worst/README.md`](worst/README.md) for the full architecture:
every script, how executor ⇄ module communicate (PDX1 protocol, instance
registry, print mirror), and how the GUI is put together.

## Building everything

```powershell
# 1. Emulator (needs vcvars + nmake)
cd emulator ; .\build.ps1

# 2. Module (VS Build Tools 2022, v143)
& 'C:\BuildTools\MSBuild\Current\Bin\MSBuild.exe' module\Orion.sln `
  /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /m

# 3. GUI + installer (from the repo root)
.\worst\build.ps1        # -> worst\dist\executor.exe, worst\dist\setup.exe
```

`worst\build.ps1` stages the runtime payload (emulator DLL + `emu.ini`,
module DLL, decompiler) from the emulator/module build outputs and embeds
it into `setup.exe`. Build outputs (`dist/`, `build/` folders, intermediates)
are git-ignored — a fresh clone only needs the three builds above.
