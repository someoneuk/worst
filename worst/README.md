# Worst

Worst is a Roblox internal executor assembled from two existing projects plus
a new GUI window written in native Win32 C. Execution always happens inside
the Roblox process (the injected module); the GUI is only the control panel:

| Piece | Source | Output |
|---|---|---|
| Emulator (DLL proxy that loads the module) | `../emulator` | `RobloxPlayerBeta.dll` (+ `emu.ini`) |
| Injected module (Luau VM, control servers) | `../module` (Orion fork) | `Module.dll` (+ `decompiler.exe`) |
| GUI + installer | this folder (`worst/`) | `executor.exe`, single-file `setup.exe` |

All user-facing text says **Worst**, including everything a server or script
can observe: `identifyexecutor()`/`getexecutorname()` return just `Worst`,
and the HTTP identity in `ModuleInfo` (`User-Agent: Worst`,
`Exploit-Identifier: Worst`, `Worst-Fingerprint`/`Worst-User-Identifier`
headers — the `User-Agent` is what sUNC displays as the executor name and
cross-checks against `identifyexecutor()`, so a mismatch reads as spoofed),
the hidden-GUI name, in-game instance/window names, and the `__worst_*`
internal Lua globals. Only true internal/ABI identifiers in the Orion fork
keep the old name on purpose (`orion_emu_attach` export the emulator DLL
calls, `orion::emu_api`, the `%APPDATA%\Orion` data folder, `Orion.vcxproj`):
they are not visible surface, and renaming them risks breaking the build.

## How it fits together

```
setup.exe ──extracts──▶ install folder (chosen, default %LOCALAPPDATA%\Worst)
                          executor.exe
                          scripts\  workspace\  autoexec\
                          .worst\runtime\  RobloxPlayerBeta.dll, module.dll, emu.ini, decompiler.exe
                          .worst\instances|markers|logs|httpcache|monaco|webview2 (+ port.token at runtime)
                          HKCU\Software\Worst\InstallPath = <install folder>
                                │
user launches Roblox ──▶ RobloxPlayerBeta.exe loads the emulator DLL (imports)
                         (synced into the version folder once by Resync/Inject;
                         original kept as .worst_backup)
                                │
              Path A (Auto-inject ON, Settings): emulator reads emu.ini
              (load_module=true), sleeps 5 s, LoadLibrary(module.dll)
              → calls orion_emu_attach → module starts and registers
                                │
              Path B (Auto-inject OFF, the default): emu.ini says
              load_module=false, so the emulator loads nothing.
              executor.exe ──Inject──▶ finds the running Roblox PID(s),
              copies module.dll, remote LoadLibraryW into each PID.
              The module's DllMain watchdog starts it standalone after a
              5 s grace period with no emulator attach.
                                │
                       module writes .worst\instances\pid_<pid>_*.json
                       (loopback port + 32-char token + process_start …)
                       and listens on 127.0.0.1:<port> (PDX1/PDR1),
                       plus legacy 127.0.0.1:6969 (.worst\port.token)
                                │
executor.exe ──Execute──▶ connected in-game instance JSON → PDX1 frame →
                          module compiles + runs the script → PDR1 status
                          frame → shown in the Logs view / status bar
```

The module resolves the same install root as the GUI through
`HKCU\Software\Worst\InstallPath` (fallback `%LOCALAPPDATA%\Worst`) — see
`../module/src/core/paths.hpp` (`WorstPaths`). Setup writes
`.worst\markers\internal-ui.off` so the module's in-game overlay stays
hidden and the GUI is the interface. Delete that marker (or use the
module's own marker handling) to bring the overlay back.

## The files in this folder

### `executor.c` — the GUI (the main program)

A single-file native Win32 C program (no MFC/ATL, custom-drawn chrome).
Organised in numbered parts:

| Part | What it does | Key functions |
|---|---|---|
| 1 | Paths, files, registry, processes | `resolve_install_root` (registry → `%LOCALAPPDATA%\Worst`), `ensure_layout`, `read_file_bytes`/`write_file_bytes`, `bytes_to_wide`/`wide_to_utf8`, `file_exists_w`, `find_roblox_pids` (all running `RobloxPlayerBeta.exe` PIDs), `find_roblox_version_dir` (prefers `version-c1f9d027352b4852`, else newest version folder with the exe) |
| 2 | Runtime sync + restore + auto-inject | `init_auto_inject`/`set_auto_inject`/`apply_auto_inject_files` + `emu_ini_transform`/`emu_ini_write` (`HKCU\Software\Worst\AutoInject`, default **off**; rewrites `load_module` in runtime + synced `emu.ini`), `sync_runtime_files_ex` (backup-once + copy emulator/`module.dll`/`emu.ini` into the version folder; Resync refuses while Roblox runs, `ensure_module_for_inject` allows it and skips the emulator swap), `restore_roblox_dll`, `inspect_roblox_target`/`refresh_target_status` |
| 3 | Instance registry + wire protocols | `instance_scan` + `parse_instance_file`/`json_get_scalar` (reads `.worst\instances\*.json`, validates pid/process_start/token, picks the **in-game** instance first — `place_id` set beats home-screen, then newest), `pdx1_execute` (request/response frames below), `legacy_execute` (6969 fallback), `connect_loopback`, `send_all`/`recv_all` |
| 4 | Worker threads | `exec_worker` (connected instance first, else best scan; PDX1, legacy fallback, posts `WM_APP_EXEC_DONE`), `inject_worker` (**never launches Roblox**: attach if already loaded, else `remote_load_library` into each running PID via `CreateRemoteThread(LoadLibraryW)`, then poll the instance JSON up to ~60 s → `WM_APP_INJECT_DONE`), `start_inject`, `start_execute_text`/`start_execute_file` |
| 5 | Logging + connection state | `log_msg` (thread-safe: marshals to the UI thread; also appends to `.worst\logs\executor-<time>.log`), `log_emit`, `set_connected`/`set_conn_state`, `poll_instances` (1.4 s timer: connect/disconnect detection), `poll_prints` (tails the module's print mirror `.worst\logs\prints-<pid>.log` into the Logs view as `[game] …`, `[warn]` lines highlighted) |
| 6 | Scripts + editor file actions | `refresh_scripts`/`scripts_add_dir` (`.lua/.luau/.txt` from `scripts\` and `autoexec\`, sorted scripts-first), `get_editor_text`, `open_script_in_editor`, `editor_open`/`editor_save`/`editor_clear`/`editor_execute` |
| 7 | Views/layout/actions | `layout_controls` (every control positioned per view), `switch_view`, `action_resync`, `action_restore`, `scripts_build`/`scripts_click` |
| 8 | Painting | `paint_titlebar` (logo + injected dot/text), `paint_sidebar` (Roblox target block), `paint_statusbar` (`Worst v1.0.0` + status + target), `paint_scripts` (rows + Run/Delete), `paint_logs` (wrapped, colour-coded, bottom-pinned scroll), `paint_settings` (installation / Roblox target / folders cards) |
| 9 | Window procedure | `main_wndproc` (custom frame hit-testing for drag/resize, double-click maximize, mouse wheel, `WM_COMMAND` dispatch, `WM_APP_*` worker results), `create_controls`, `edit_subclass` (**Ctrl+Enter** execute, **Ctrl+S** save, **Ctrl+O** open, Tab inserts spaces, snapshot **Ctrl+Z/Ctrl+Y** undo/redo — `editor_snapshot_before`/`editor_do_undo`/`editor_do_redo`, incl. paste/cut/Clear/Open; execute returns focus to the editor) |
| 10 | Entry point | `wWinMain` (root resolution, layout, class registration, window sizing to the work area, message loop) |

Buttons that exist: **Inject** (title bar), editor **Execute / Clear / Open /
Save**, Scripts **Open folder / Refresh** (+ per-row **Run**/**Delete**), Logs
**Clear logs / Open log folder**, Settings **Open folder** ×4,
**Auto-inject: On/Off** toggle, **Resync runtime**, **Restore Roblox DLL**.

**Editor autocomplete** is an owner-drawn popup (VS Code-style rows: kind
badge, label with the matched prefix highlighted, muted detail such as
`method`/`BasePart` on the right). Typing `loc` immediately offers `local`
as the top, preselected match; after `.`/`:` it offers members of the object
being written, inferring the class from assignments in the document
(`local p = Instance.new("Part")` → BasePart members; `:WaitForChild("Humanoid")`
→ Humanoid members). ↑/↓/PgUp/PgDn navigate, Enter/Tab accept, Esc dismisses,
Ctrl+Space forces it. The popup UI lives in `executor.c`
(`comp_refresh`/`comp_accept`/`comp_popup_proc`); **everything it can suggest
is data in `complete_catalog.c`** — see below.

### `complete_catalog.c` / `complete_catalog.h` — autocomplete data + ranking

The modular suggestion catalog behind the editor popup. To change what gets
suggested, edit this file only — no popup/UI code changes needed:

| Piece | Role |
|---|---|
| `g_keywords`, `g_globals_std`, `g_globals_classes`, `g_globals_executor`, `g_snippets` | Plain (no-dot) completions. Entry macros: `KW` keyword, `FN` function (inserts `(`), `VAR` variable, `CLS` class, `MOD` module, `CTOR` `X.new(`, `SNIP` multi-line block |
| `g_members_*` tables + `g_member_registry` | Members per library object (`task`, `math`, `string`, …) and per Roblox class (`Player`, `Humanoid`, `BasePart`, `Vector3`, …). Add a table plus one `DEFTAB(name, arr, instance_class)` registry row to teach a new object; `instance_class=1` also merges the generic Instance table |
| `comp_catalog_build(prefix, member, object, document, out, max)` | Public API: collects candidates, dedupes by label, scores (exact > prefix > fuzzy subsequence, kind-weighted), sorts best-first. Document words and class inference (`infer_object_class`) come from the editor text passed in |

### `setup.c` — the installer

Same custom-chrome style as the GUI. The user picks the install folder
(Browse… via `SHBrowseForFolder`), optionally a Desktop shortcut and
auto-launch, and clicks **Install**. A worker thread extracts the embedded
payloads and builds the folder layout; progress is reported over
`WM_APP_PROGRESS`/`WM_APP_DONE`.

| Function | Role |
|---|---|
| `extract_resource_file` | Writes one `RT_RCDATA` payload (201–205) to disk |
| `install_worker` | Creates all folders, extracts `executor.exe` → root and the four runtime files → `.worst\runtime\`, pre-seeds `.worst\httpcache\` with the API-dump entry when the build shipped one (`seed_httpcache`; see the HTTP-cache note below), writes the registry value, seeds `scripts\example.lua` (only if absent), writes `.worst\markers\internal-ui.off`, optionally creates the shortcut |
| `schedule_self_delete` | "Delete setup.exe after installing" checkbox (default off): on a successful install, a detached PowerShell retries removing the running setup.exe for up to 120 s until this process exits and the image unlocks; called from `WM_DESTROY` only when the install finished OK |
| `set_install_registry` | `HKCU\Software\Worst\InstallPath` |
| `create_desktop_shortcut` | `IShellLinkW` → `Desktop\Worst.lnk` |
| `start_install` / `browse_for_folder` | UI-thread validation + folder picker |
| `launch_installed` | Launches the installed `executor.exe` |

### `ui_common.c` / `ui_common.h` — shared drawing library

Used by both programs so they look identical: palette (`C_BG`, `C_PANEL`,
`C_ACCENT`, …), DPI-scaled fonts (`g_fonts`, `ui_s`), GDI helpers
(`ui_fill_round`, `ui_stroke_round`, `ui_dot`, `ui_text`, `ui_gradient_rect`,
`ui_round_gradient`, `ui_text_gradient`), the double-buffered paint context
`UiPaint` (`ui_paint_begin`/`ui_paint_end`: draws into a memory DC, then blits
once through the `BeginPaint` DC, which is clipped to the invalid region and
skips child controls thanks to `WS_CLIPCHILDREN`), the owner-painted
**`WorstButton`** control (styles `BTN_PRIMARY`, `BTN_GHOST`, `BTN_DANGER`,
`BTN_NAV`, `BTN_CAPTION`, `BTN_CLOSE`, `BTN_CHECK`; `btn_draw_state` is
exported so owner-drawn button strips look identical to child buttons), and
path helpers (`path_join`, `path_exists`, `dir_exists`, `ensure_dir`,
`file_equals`).

Notes for anyone editing it:

- The font field is `small_text`, **not** `small` — `rpcndr.h` (pulled in by
  `windows.h`) defines `small` as `char`, which breaks the struct.
- `file_equals` compares size first, then contents (files > 4 GB compare by
  size only). The emulator/module sync relies on it to avoid re-copying and
  to detect "Roblox DLL already replaced".
- No window class uses `CS_HREDRAW`/`CS_VREDRAW` (the button class included).
  Full invalidations on every resize step were what made resizing flicker;
  repaints are invalidated explicitly in `WM_SIZE` instead.

### `ui_shell.c` / `ui_shell.h` — shared window shell library

Both `executor.exe` and `setup.exe` are thin apps on top of this library: they
only supply a layout callback and a paint callback, and the shell owns the
rest of the window behaviour.

| Piece | Role |
|---|---|
| `UiShell` (`ui_shell_init`, `ui_shell_register`, `ui_shell_create`, `ui_shell_proc`) | Registers the window class (no `CS_HREDRAW`/`CS_VREDRAW`), creates the borderless `WS_POPUP \| WS_THICKFRAME \| WS_CLIPCHILDREN \| WS_CLIPSIBLINGS` window centred in the work area, and handles `WM_NCPAINT` (dark frame strips), `WM_NCACTIVATE`, `WM_ERASEBKGND`, `WM_PAINT` (double-buffered via `UiPaint`), `WM_SIZE` (layout callback + region update + explicit `InvalidateRect`), `WM_ENTERSIZEMOVE`/`WM_EXITSIZEMOVE`, `WM_GETMINMAXINFO` (scaled min size, maximize to work area), and `WM_NCHITTEST` (resize borders + caption drag). Apps call `ui_shell_proc` first in their own WndProc and only handle app-specific messages. |
| Rounded corners (`ui_shell_round`) | Tries DWM `DWMWA_WINDOW_CORNER_PREFERENCE` / `DWMWA_BORDER_COLOR` first (Windows 11). On Windows 10 (19044) those calls fail, so it falls back to `SetWindowRgn(CreateRoundRectRgn)`, updated on **every** `WM_SIZE` with `bRedraw = FALSE` and once more with `TRUE` on `WM_EXITSIZEMOVE` — a region left at the old size was what clipped a growing window mid-drag. Square when maximized. |
| `UiScroll` (`ui_scroll_init/update/by/wheel/paint/hit/mouse`) | Pixel scroll model for a viewport: `offset` clamped to `[0, max]`, optional stick-to-bottom, wheel stepping, painted track/thumb (hover/active colours), thumb dragging, track paging. Used by the Settings view (`g_set_scroll`). |
| `UiHotBar` (`ui_hot_reset/add/paint/hit/mouse/busy`) | Owner-drawn buttons on the parent window (no child HWNDs) painted with `btn_draw_state`, so buttons placed inside scrolled content move with the cards and are clipped naturally at the viewport edge. Used for the six Settings action buttons. |

**Settings scrolling.** The Settings view is a scrollable viewport (`settings_viewport`). Card heights are *measured* at the current width (`settings_layout_compute`, using the wrapped height of the Roblox target status and the Folders hint), so at the minimum window size (620×400) the cards grow and the view overflows; the scrollbar gutter is reserved only when it does (`settings_sync` runs a two-pass measurement). The wheel over the viewport, scrollbar paging and thumb dragging all go through `UiScroll`; `paint_settings` clips to the viewport, offsets the cards by `g_set_scroll.offset`, paints the hot buttons inside the same clip, then the scrollbar.

App-side pattern (both programs):

```c
ui_shell_init(&g_shell, 620, 400, 42, 24, shell_layout_cb, shell_paint_cb, NULL);
ui_shell_register(&g_shell, inst, APP_CLASS, main_wndproc, icon);
HWND hwnd = ui_shell_create(&g_shell, inst, APP_CLASS, L"Worst", 1000, 680, show);
...
LRESULT CALLBACK main_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT r;
    if (ui_shell_proc(&g_shell, hwnd, msg, wp, lp, &r))
        return r;
    switch (msg) { /* WM_CREATE, WM_COMMAND, WM_MOUSEWHEEL, WM_APP_*, ... */ }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
```

### Resources and build

| File | Role |
|---|---|
| `resource.h` | IDs: icon 101; payloads 201 executor, 202 emulator DLL, 203 `module.dll`, 204 `emu.ini`, 205 `decompiler.exe` |
| `executor.rc` / `setup.rc` | Icon, manifest, version info; `setup.rc` also embeds `build\payload\*` as RCDATA |
| `executor.manifest` / `setup.manifest` | Per-monitor-v2 DPI awareness + Common Controls v6 |
| `worst.ico` | Generated by `build.ps1` if missing (transparent bold-italic W, red→dark-red gradient, 16–256px) |
| `build.ps1` | Finds VS via `vswhere -products *`, builds `dist\executor.exe`, stages the payload from the emulator/module build outputs, builds `dist\setup.exe` |

## Wire protocols (executor ⇄ module)

Both channels are loopback-only and authenticated with a random 32-hex-char
token the module generates at startup.

**PDX1/PDR1 (per-instance, preferred).** The module registers
`.worst\instances\pid_<pid>_<createdMs>_<token8>.json`:
`{id, pid, port, token, created_ms, process_start (hex FILETIME), username,
place_id, job_id, version}`. The executor validates the pid is alive with the
matching `process_start`, then connects to `127.0.0.1:<port>`:

| Direction | Layout |
|---|---|
| Request | `[token 32][BE32 "PDX1"][BE32 cmd=1 execute][BE64 requestId][BE32 len][script UTF-8]` |
| Response | `[BE32 "PDR1"][BE64 requestId][BE32 status][BE32 msgLen][message]` |

Status: `0` success ("Compiled and scheduled"), `1` failed (compile/load/
runtime error text in the message), `2` queued (waiting for the game thread),
`3` rejected. `cmd=2` is a ping that returns instance info JSON.

**Legacy 6969 (fallback).** `[token from .worst\port.token][BE32 len]
[script]` to `127.0.0.1:6969`. Fire-and-forget (no response). Used only when
no PDX1 instance answers.

**Print mirror.** The module wrapper around `print`/`warn` appends every
executor-env line to `.worst\logs\prints-<pid>.log` (`[warn] ` prefix for
`warn`, 5 MB rotation) before calling the original builtin, so script output
shows in the GUI Logs view instead of only in Roblox's own console. The
mirror closures are deliberately **not** tracked as executor closures, so
`isexecutorclosure(print)` stays `false`.

## Remote harness (`worst\tools\worst_remote.py`)

Run scripts in the injected client and read its console output without
touching the GUI (used to iterate on the sUNC suite):

```powershell
python worst\tools\worst_remote.py status            # live instances
python worst\tools\worst_remote.py ping
python worst\tools\worst_remote.py run dist\scripts\sUNC.lua --wait 30 --idle 10 --save out.log
python worst\tools\worst_remote.py exec "print(game.PlaceId)" --wait 3
python worst\tools\worst_remote.py tail --lines 80   # replay prints-<pid>.log
python worst\tools\worst_remote.py watch --seconds 30
```

It picks the live in-game instance (`place_id` set) from
`.worst\instances\*.json`, sends PDX1 `cmd=1`, then tails
`prints-<pid>.log` until `--wait` seconds pass **and** `--idle` quiet
seconds follow, so long tests (sUNC runs ~1 minute) are captured whole.
`worst\tools\click_inject.ps1` starts the executor if needed and clicks its
Inject button (`WM_COMMAND 1010`) so an agent can inject headlessly.

## Building everything

```powershell
# 1. Emulator (needs vcvars + nmake)
cd emulator ; .\build.ps1   # or: cmd /c '"vcvars64.bat" && nmake /nologo all'

# 2. Module (VS Build Tools 2022, v143)
& 'C:\BuildTools\MSBuild\Current\Bin\MSBuild.exe' module\Orion.sln `
  /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /m

# 3. GUI + installer
.\worst\build.ps1        # -> worst\dist\executor.exe, worst\dist\setup.exe
```

`build.ps1` locates the toolchain with
`vswhere -latest -products *` (the `-products *` matters on machines where
only Build Tools are installed), falling back to `C:\BuildTools`.

## Using it

1. Run `setup.exe`, pick the folder, **Install**. It creates
   `scripts`, `workspace`, `autoexec`, `.worst` (+ `runtime`, `instances`,
   `markers`, `logs`, `httpcache`, `monaco`, `webview2`), places
   `executor.exe`, seeds `scripts\example.lua`, hides the in-game overlay
   marker, can put a **Worst** shortcut on the Desktop, and — with the
   optional **Delete setup.exe after installing** checkbox ticked — deletes
   the installer itself once the install succeeds and setup closes.
2. Launch **Roblox** yourself and join a game. Open **Worst** and click
   **Inject**: it finds the running Roblox PID(s) and loads `module.dll`
   into them (Worst never launches Roblox for you). If the module is
   already loaded it simply attaches. The title-bar indicator turns green
   **Injected** once the module registers.
3. Write Luau in the Editor (**Ctrl+Enter** or **Execute**, **Ctrl+Z** undoes),
   or pick a file in **Scripts** and hit **Run**. Responses land in **Logs**.
4. **Settings → Auto-inject** (default **Off**) controls whether Roblox loads
   Worst by itself on every launch via `emu.ini` `load_module`. Leave it off
   and use **Inject**; turn it on only if you want every launch injected.
   **Resync runtime** re-copies the runtime (e.g. after a Roblox update);
   **Restore Roblox DLL** puts the untouched original back and removes
   `module.dll`/`emu.ini` from the version folder.

Requirements: Roblox must be **running** for Inject, and **closed** for
Resync/Restore (the executor tells you either way). No admin rights needed —
everything installs per-user.

## Layout after install

```
<install root>\                 (default %LOCALAPPDATA%\Worst)
  executor.exe
  scripts\                      your scripts (Scripts tab + Editor saves)
  workspace\                    module workspace folder
  autoexec\                     scripts the module runs at launch
  .worst\                       everything Worst itself owns (hidden-data folder)
    runtime\
      RobloxPlayerBeta.dll      emulator proxy (copied into Roblox on Inject)
      module.dll                injected module
      emu.ini                   emulator config (load_module mirrors the Auto-inject setting, default false; module_dll=module.dll, stealth, multi_instance)
      decompiler.exe
    instances\                  per-instance control registrations (*.json)
    markers\                    internal-ui.off hides the in-game overlay
    logs\                       executor session logs + module logs/crashlogs
    httpcache\                  HttpGet response cache (`max-age` entries, `*.bin`/`*.meta`)
    monaco\  webview2\          module in-game UI assets (when overlay enabled)
    port.token                  legacy-channel token (written by the module)
```

Pre-.worst installs (`exec_temp\` + a top-level `runtime\`) are migrated
in place on first launch — by `migrate_legacy_layout` in the GUI and
`WorstPaths::MigrateLegacyLayout` in the module (best-effort renames; a
renamed-away folder is simply recreated if a file was locked).

## Notes / limitations

- The executor targets the newest `Roblox\Versions\version-*` folder that
  contains `RobloxPlayerBeta.exe`, preferring
  `version-c1f9d027352b4852` when present. After a Roblox update, click
  **Resync runtime** in Settings.
- Inject polling waits up to ~60 s for the instance registration (the
  emulator sleeps 5 s before loading the module; a remote-injected module
  likewise waits a 5 s grace period for an emulator attach that never comes,
  then starts standalone).
- With several Roblox clients open, execution targets the connected
  **in-game** instance (`place_id` set); a home-screen instance queues
  scripts forever waiting for a game thread, which is why the executor
  prefers — and follows the user into — the in-game client.
- The module's own auto-updater network check is disabled in this fork
  (`Updater::StartBackgroundCheck` is a no-op) so Orion releases can never
  overwrite the Worst build; updates ship through `setup.exe`.
- **sUNC bytecode convention.** `getscriptbytecode` returns the game's chunk
  with byte[1] rewritten to **6**, whatever version the client compiled with
  (v14 today) — sUNC checks for 6, and `decompile` gates on the same check.
  `loadstring` conversely **rejects raw bytecode** (returns `nil` + error):
  do not "helpfully" load the byte-6 chunk back — a v6 header on a v14 body
  misdecodes and crashes the client. (An earlier shortcut that loaded
  bytecode in `loadstring` failed sUNC's "bytecode should not be loadable"
  check; both halves are load-bearing.)
- **HTTP cache (`loadstring[complicated]` flake).** That sUNC subtest
  downloads a 4,070,157-byte API dump from `setup.roblox.com` (served with
  `Cache-Control: max-age=31536000`) inside an 8-second budget. On a slow
  network path the download alone measured 6–16 s while `loadstring` itself
  takes ~0.25 s, so the subtest flipped between pass and
  `Request timed out (8 seconds)` run-to-run (98% ↔ 100%) with no code
  change. `HttpGet` therefore caches GET 200 responses
  (`HttpCacheStoreResponse` in `do_request`, `http.cpp`): always in memory
  (served on the legacy debUNC lookup when the caller passes an explicit
  boolean argument), and on disk under `.worst\httpcache\` when the
  response carries a `max-age`. A no-argument `HttpGet` serves only fresh
  (unexpired) entries; `nocache=true` always refetches. The first-ever fetch
  is still slow once — after that it is ~10 ms (measured: 15.9 s → 0.008 s
  in-session, 0.147 s from disk in a fresh process; two consecutive full
  sUNC runs at 100% / 86/86 followed). Because the *first* fetch on a fresh
  install still has to beat the 8-second budget, `build.ps1` stages that one
  cache entry at build time (freshest local copy, else a re-download) as
  payload resources 206/207 and `setup.exe` seeds it into
  `.worst\httpcache\` (`seed_httpcache`, FNV-1a keyed exactly like the module;
  never overwrites an existing entry). After a Roblox update the seeded URL
  goes stale and harmless — the next completed fetch re-primes the cache.
  Parallel ranged downloads were
  measured and do not help (7.6 s vs 8.5 s single) — the limit is aggregate
  bandwidth on that path, not a per-connection cap.
