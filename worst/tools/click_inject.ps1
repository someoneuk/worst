# Starts Worst (if needed) and clicks its Inject button via WM_COMMAND so the
# agent can inject without manual interaction. IDC_BTN_INJECT = 1010.
param(
    [string]$Exe = "C:\Users\joe\Documents\Worst\worst\dist\executor.exe",
    [int]$Command = 1010
)
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class WorstWnd {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@
$p = Get-Process executor -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $p) {
    Start-Process $Exe
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 300
        $p = Get-Process executor -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
        if ($p) { break }
    }
}
if (-not $p) { Write-Host "executor window not found"; exit 1 }
$p.Refresh()
Write-Host ("executor pid={0} hwnd=0x{1:X} -> WM_COMMAND {2}" -f $p.Id, [int64]$p.MainWindowHandle, $Command)
[WorstWnd]::PostMessageW($p.MainWindowHandle, 0x0111, [IntPtr]$Command, [IntPtr]0) | Out-Null
