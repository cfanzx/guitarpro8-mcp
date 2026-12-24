[CmdletBinding()]
param(
    [int]$ProcessId = 0,
    [string]$ProcessName = 'GuitarPro',
    [string]$DllPath = '',
    [int]$TimeoutSeconds = 15
)
# inject.ps1 - inject a GP8 handler DLL (default Gp8HandM25.dll) into a running
# GuitarPro.exe with CreateRemoteThread(LoadLibraryW). Refuses when the module
# is already loaded or when the gp8_hand_<pid> pipe already exists (e.g. v0
# Gp8Hand.dll is resident), so two pipe servers never fight over the same name.

$ErrorActionPreference = 'Stop'
if (-not $DllPath) { $DllPath = Join-Path $PSScriptRoot 'Gp8HandM25.dll' }
if (-not (Test-Path -LiteralPath $DllPath)) { throw "DLL not found: $DllPath" }
$DllPath = (Resolve-Path -LiteralPath $DllPath).Path
$moduleLeaf = Split-Path -Leaf $DllPath

$procs = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
if ($ProcessId -ne 0) {
    $procs = @($procs | Where-Object { $_.Id -eq $ProcessId })
    if ($procs.Count -eq 0) { throw "No $ProcessName process with PID $ProcessId" }
} else {
    if ($procs.Count -eq 0) { throw "No running $ProcessName process" }
    if ($procs.Count -gt 1) {
        throw ("Multiple $ProcessName processes: " + (($procs | ForEach-Object { $_.Id }) -join ',') + "; pass -ProcessId")
    }
}
$proc = $procs[0]
$exePath = '<unknown>'
try { $exePath = $proc.MainModule.FileName } catch { }
Write-Host "target pid=$($proc.Id) exe=$exePath"

try {
    $existingMods = @($proc.Modules | Where-Object { $_.ModuleName -ieq $moduleLeaf -or $_.ModuleName -ieq 'Gp8Hand.dll' -or $_.ModuleName -ieq 'Gp8ScoreAccess.dll' })
    foreach ($m in $existingMods) {
        Write-Host ("existing handler module: {0} base=0x{1:X}" -f $m.FileName, [int64]$m.BaseAddress)
    }
    if (@($existingMods | Where-Object { $_.ModuleName -ieq $moduleLeaf }).Count -gt 0) {
        throw "$moduleLeaf is already loaded in pid $($proc.Id); refusing duplicate injection"
    }
} catch {
    if ($_.Exception.Message -like '*already loaded*') { throw }
    Write-Host "module enumeration warning: $($_.Exception.Message)"
}

if (-not ('Gp8M1Injector' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class Gp8M1Injector
{
    const uint PROCESS_CREATE_THREAD = 0x0002;
    const uint PROCESS_VM_OPERATION = 0x0008;
    const uint PROCESS_VM_WRITE = 0x0020;
    const uint PROCESS_VM_READ = 0x0010;
    const uint PROCESS_QUERY_INFORMATION = 0x0400;
    const uint MEM_COMMIT = 0x1000;
    const uint MEM_RESERVE = 0x2000;
    const uint PAGE_READWRITE = 0x04;

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, UIntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr written);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr CreateRemoteThread(IntPtr h, IntPtr attrs, UIntPtr stack, IntPtr start, IntPtr param, uint flags, out uint tid);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetExitCodeThread(IntPtr h, out uint code);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr GetModuleHandle(string name);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Ansi)]
    static extern IntPtr GetProcAddress(IntPtr mod, string name);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool WaitNamedPipe(string name, uint timeout);

    public static bool PipeExists(string name)
    {
        bool ok = WaitNamedPipe(name, 0);
        if (ok) return true;
        return Marshal.GetLastWin32Error() == 231; // ERROR_PIPE_BUSY
    }

    public static string Inject(int pid, string dllPath, int timeoutMs)
    {
        IntPtr hp = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, false, pid);
        if (hp == IntPtr.Zero)
            throw new Win32Exception(Marshal.GetLastWin32Error(), "OpenProcess");
        IntPtr remote = IntPtr.Zero;
        IntPtr thread = IntPtr.Zero;
        try
        {
            byte[] bytes = Encoding.Unicode.GetBytes(dllPath + "\0");
            remote = VirtualAllocEx(hp, IntPtr.Zero, (UIntPtr)bytes.Length, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (remote == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "VirtualAllocEx");
            UIntPtr written;
            if (!WriteProcessMemory(hp, remote, bytes, (UIntPtr)bytes.Length, out written))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "WriteProcessMemory");
            IntPtr k32 = GetModuleHandle("kernel32.dll");
            IntPtr loadLibraryW = GetProcAddress(k32, "LoadLibraryW");
            if (loadLibraryW == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "GetProcAddress(LoadLibraryW)");
            uint tid;
            thread = CreateRemoteThread(hp, IntPtr.Zero, UIntPtr.Zero, loadLibraryW, remote, 0, out tid);
            if (thread == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateRemoteThread");
            uint wait = WaitForSingleObject(thread, (uint)timeoutMs);
            if (wait != 0)
            {
                // Do NOT free the remote argument buffer: LoadLibraryW may still
                // be reading the path. The buffer stays until the process exits.
                return "TIMEOUT wait=" + wait + " tid=" + tid + " (remote buffer kept)";
            }
            uint code;
            if (!GetExitCodeThread(thread, out code))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "GetExitCodeThread");
            return "INJECTED exitCode=0x" + code.ToString("X8") + " tid=" + tid;
        }
        finally
        {
            if (thread != IntPtr.Zero) CloseHandle(thread);
            // The remote path buffer is intentionally never freed here: on a
            // timeout LoadLibraryW may still be reading it. A few dozen bytes
            // stay allocated until the target process exits.
            CloseHandle(hp);
        }
    }
}
'@
}

$pipeName = "\\.\pipe\gp8_hand_$($proc.Id)"
if ([Gp8M1Injector]::PipeExists($pipeName)) {
    throw "Pipe $pipeName already exists; another gp8_hand handler DLL is already serving this process"
}

$result = [Gp8M1Injector]::Inject($proc.Id, $DllPath, $TimeoutSeconds * 1000)
Write-Host "inject: $result"
if (-not $result.StartsWith('INJECTED')) { throw "injection failed: $result" }
if ($result -match 'exitCode=0x00000000') { throw "LoadLibraryW returned NULL (exit code 0); DLL not loaded" }

Start-Sleep -Milliseconds 500
$proc.Refresh()
try {
    $mod = @($proc.Modules | Where-Object { $_.ModuleName -ieq $moduleLeaf })
    if ($mod.Count -gt 0) {
        Write-Host ("module loaded: {0} base=0x{1:X} size={2}" -f $mod[0].FileName, [int64]$mod[0].BaseAddress, $mod[0].ModuleMemorySize)
    } else {
        Write-Host "module enumeration: $moduleLeaf not listed yet"
    }
} catch {
    Write-Host "module enumeration failed: $($_.Exception.Message)"
}
