[CmdletBinding()]
param(
    [int]$ProcessId = 0,
    [string]$WorkDir = '',
    [string]$Tag = 'run',
    [int]$CloseTimeoutSeconds = 25,
    [switch]$KeepOpenDialog
)
if (-not $WorkDir) { $WorkDir = $PSScriptRoot }
if (-not $WorkDir) { $WorkDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
# stop-m2.ps1 - gracefully close the GP8 launched by start-m2.ps1.
#
# When the score was modified in memory (writes are NOT saved), GP8 shows a
# modal "这个文档已经修改。要储存这些修改吗？" (存储 / 不存储 / 取消) dialog that
# blocks its GUI thread (and therefore the pipe). This script detects that
# dialog through UI Automation and clicks "不存储" / "Don't Save" so the process
# closes without saving; only if that fails does it force-stop the one PID it
# launched. The on-disk copy is never written by this script.
#
# Uses only the PID from logs\gp8-run-<Tag>.json (or -ProcessId) and verifies
# the process name. Prints hash / residue checks.

$ErrorActionPreference = 'Stop'
$OutDir = Join-Path $WorkDir 'logs'
$statePath = Join-Path $OutDir ("gp8-run-" + $Tag + ".json")
$state = $null
if (Test-Path -LiteralPath $statePath) {
    $state = Get-Content -LiteralPath $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
}
if ($ProcessId -eq 0) {
    if ($null -eq $state) { throw "no -ProcessId and no $statePath" }
    $ProcessId = [int]$state.pid
}
$proc = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue

# ---- UI Automation helpers (dialog dismissal) ------------------------------
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
if (-not ('W32M2Stop' -as [type])) {
    Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class W32M2Stop
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder sb, int n);
    public static long[] VisibleWindows(uint target)
    {
        var r = new List<long>();
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == target && IsWindowVisible(h)) r.Add(h.ToInt64());
            return true;
        }, IntPtr.Zero);
        return r.ToArray();
    }
    public static string Title(long h)
    {
        var sb = new StringBuilder(512);
        GetWindowText(new IntPtr(h), sb, 512);
        return sb.ToString();
    }
}
'@
}

# "不存储" (don't save) / "不保存" / "否" / English variants; built from char
# codes because Windows PowerShell 5.1 reads .ps1 files as ANSI.
$script:DontSaveNames = @(
    (-join ([char]0x4e0d, [char]0x50a8, [char]0x5b58)),   # 不储存 (observed GP8 dialog button)
    (-join ([char]0x4e0d, [char]0x5b58, [char]0x50a8)),   # 不存储 (alternate wording)
    (-join ([char]0x4e0d, [char]0x4fdd, [char]0x5b58)),   # 不保存
    (-join ([char]0x5426)),                               # 否
    'No',
    "Don't Save",
    "Don't save",
    'Do not save',
    'Discard'
)
$script:AE = [System.Windows.Automation.AutomationElement]
$script:TS = [System.Windows.Automation.TreeScope]

function Try-DismissSaveDialog {
    param([int]$TargetPid)
    $clicked = $false
    try {
        $wins = [W32M2Stop]::VisibleWindows([uint32]$TargetPid)
        foreach ($h in $wins) {
            $title = [W32M2Stop]::Title($h)
            try {
                $root = $script:AE::FromHandle([IntPtr]$h)
            } catch { continue }
            if ($null -eq $root) { continue }
            $cond = New-Object System.Windows.Automation.PropertyCondition(
                $script:AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)
            $buttons = $root.FindAll($script:TS::Descendants, $cond)
            foreach ($b in $buttons) {
                $name = $b.Current.Name
                if ($script:DontSaveNames -contains $name) {
                    Write-Output ("save_dialog_found: window='{0}' button='{1}' -> invoking" -f $title, $name)
                    try {
                        $b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                        $clicked = $true
                        Start-Sleep -Milliseconds 300
                        break
                    } catch {
                        Write-Output ("invoke failed: " + $_.Exception.Message)
                    }
                }
            }
            if ($clicked) { break }
        }
    } catch {
        Write-Output ("try_dismiss error: " + $_.Exception.Message)
    }
    return $clicked
}

if ($null -eq $proc) {
    Write-Output "pid $ProcessId is not running"
} else {
    if ($proc.ProcessName -ne 'GuitarPro') {
        throw "pid $ProcessId is $($proc.ProcessName), not GuitarPro; refusing to stop it"
    }
    Write-Output ("stopping pid {0} name={1} title={2}" -f $ProcessId, $proc.ProcessName, $proc.MainWindowTitle)
    $sent = $proc.CloseMainWindow()
    Write-Output ("close_main_window_sent={0}" -f $sent)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $dismissed = 0
    while ($sw.Elapsed.TotalSeconds -lt $CloseTimeoutSeconds) {
        Start-Sleep -Milliseconds 300
        $proc.Refresh()
        if ($proc.HasExited) { break }
        if (Try-DismissSaveDialog -TargetPid $ProcessId) { $dismissed++ }
    }
    if (-not $proc.HasExited) {
        Write-Output "graceful close timed out; retrying WM_CLOSE once"
        $sent2 = $proc.CloseMainWindow()
        Write-Output ("close_main_window_sent_retry={0}" -f $sent2)
        $sw2 = [System.Diagnostics.Stopwatch]::StartNew()
        while ($sw2.Elapsed.TotalSeconds -lt 6) {
            Start-Sleep -Milliseconds 300
            $proc.Refresh()
            if ($proc.HasExited) { break }
            if (Try-DismissSaveDialog -TargetPid $ProcessId) { $dismissed++ }
        }
    }
    Write-Output ("save_dialog_dismissed_count={0}" -f $dismissed)
    if (-not $proc.HasExited) {
        Write-Output "graceful close failed; force-stopping only pid $ProcessId"
        Stop-Process -Id $ProcessId -Force -ErrorAction SilentlyContinue
        $proc.WaitForExit(5000) | Out-Null
    }
    if ($proc.HasExited) { Write-Output ("launched_process_exit_code={0}" -f $proc.ExitCode) }
}
Start-Sleep -Milliseconds 800
$left = @(Get-Process -Name 'GuitarPro' -ErrorAction SilentlyContinue)
Write-Output ("remaining_guitarpro_processes={0}" -f $left.Count)
if ($left.Count -gt 0) {
    Write-Output ("remaining_pids=" + (($left | ForEach-Object { $_.Id }) -join ','))
}
if ($null -ne $state) {
    $origHashAfter = (Get-FileHash -LiteralPath $state.sample_orig -Algorithm SHA256).Hash
    Write-Output ("sample_orig_sha256_after={0}" -f $origHashAfter)
    Write-Output ("sample_orig_unchanged={0}" -f ($state.sample_orig_sha256_before -eq $origHashAfter))
    if (Test-Path -LiteralPath $state.sample_copy) {
        $copyAfter = (Get-FileHash -LiteralPath $state.sample_copy -Algorithm SHA256).Hash
        Write-Output ("sample_copy_sha256_after={0}" -f $copyAfter)
        Write-Output ("sample_copy_unchanged={0}" -f ($state.sample_copy_sha256_before -eq $copyAfter))
    }
    $state | Add-Member -NotePropertyName phase -NotePropertyValue 'stopped' -Force
    $state | Add-Member -NotePropertyName stopped_at -NotePropertyValue ((Get-Date).ToString('yyyy-MM-ddTHH:mm:ss.fff')) -Force
    $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $statePath -Encoding UTF8
}
