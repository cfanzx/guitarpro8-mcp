[CmdletBinding()]
param(
    [string]$Sample = '',
    [string]$GpExe = '',
    [string]$WorkDir = '',
    [string]$Tag = 'run',
    [string]$DllName = 'Gp8HandM25.dll',
    [switch]$AllowExistingGuitarPro,
    [int]$WaitMainWindowSeconds = 90,
    [int]$WaitGuiReadySeconds = 20,
    [int]$PostWindowSettleMs = 800,
    [switch]$Detached = $true
)
if (-not $WorkDir) { $WorkDir = $PSScriptRoot }
if (-not $WorkDir) { $WorkDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
if (-not $Sample) { $Sample = $env:GP8_SAMPLE_PATH }
if (-not $Sample) { throw "Sample .gp path required: pass -Sample <path> or set GP8_SAMPLE_PATH" }
if (-not $GpExe) { $GpExe = $env:GP8_EXE }
if (-not $GpExe) {
    foreach ($drv in [System.IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'Fixed' -and $_.IsReady }) {
        foreach ($rel in @('Program Files\Arobas Music\Guitar Pro 8\GuitarPro.exe', 'Program Files\Guitar Pro 8\GuitarPro.exe')) {
            $cand = Join-Path $drv.RootDirectory.FullName $rel
            if (Test-Path -LiteralPath $cand) { $GpExe = $cand; break }
        }
        if ($GpExe) { break }
    }
}
if (-not $GpExe) { throw "GuitarPro.exe not found: pass -GpExe <path> or set GP8_EXE" }
# start-m1.ps1 - start a test GP8 on a temp copy of a .gp file, inject the M1
# handler DLL, wait for the gp8_hand_<pid> pipe and LEAVE GP8 RUNNING.
# Never touches the original .gp files or the GP8 install directory.
# State is written to logs\gp8-run-<Tag>.json.

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'scripts\common-launch.ps1')

function Start-Gp8Window {
    param([string]$Executable, [string]$CopyPath, [bool]$Detach)
    $directory = Split-Path -Parent $Executable
    if ($Detach) {
        $command = '"{0}" --open "{1}"' -f $Executable, $CopyPath
        $childId = Start-DetachedCimProcess -CommandLine $command -WorkingDirectory $directory -ShowWindow 1 -Label GP8
        if ($null -ne $childId) {
            return Get-Process -Id $childId -ErrorAction Stop
        }
    }
    return Start-Process -FilePath $Executable -ArgumentList @('--open', "`"$CopyPath`"") -WorkingDirectory $directory -PassThru
}

$OutDir = Join-Path $WorkDir 'logs'
if (-not (Test-Path -LiteralPath $OutDir)) { New-Item -ItemType Directory -Force $OutDir | Out-Null }
if (-not (Test-Path -LiteralPath $Sample)) { throw "sample not found: $Sample" }
if (-not (Test-Path -LiteralPath $GpExe)) { throw "GP8 not found: $GpExe" }
$GpExe = (Resolve-Path -LiteralPath $GpExe).ProviderPath
$dllPath = Join-Path $WorkDir $DllName
if (-not (Test-Path -LiteralPath $dllPath)) { throw "DLL not found: $dllPath" }
$existing = @(Get-Process -Name 'GuitarPro' -ErrorAction SilentlyContinue)
if ($existing.Count -gt 0 -and -not $AllowExistingGuitarPro) {
    throw ("GuitarPro already running (pid " + (($existing | ForEach-Object { $_.Id }) -join ',') + "); refusing to touch it")
}

$origHash = (Get-FileHash -LiteralPath $Sample -Algorithm SHA256).Hash
$tempDir = Join-Path $env:TEMP ("gp8-m25-" + $Tag + "-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $tempDir | Out-Null
$copy = Join-Path $tempDir ("00-" + (Split-Path -Leaf $Sample))
Copy-Item -LiteralPath $Sample -Destination $copy -Force
$copyHash = (Get-FileHash -LiteralPath $copy -Algorithm SHA256).Hash

$logPath = Join-Path $OutDir ("hand-log-" + $Tag + ".txt")
if (Test-Path -LiteralPath $logPath) { Remove-Item -LiteralPath $logPath -Force }
$env:GP8M25_LOG = $logPath

$proc = $null
$startedAt = (Get-Date).ToString('yyyy-MM-ddTHH:mm:ss.fff')
try {
    Write-Output ("sample_orig={0}" -f $Sample)
    Write-Output ("sample_orig_sha256_before={0}" -f $origHash)
    Write-Output ("temp_dir={0}" -f $tempDir)
    Write-Output ("sample_copy={0}" -f $copy)
    Write-Output ("sample_copy_sha256_before={0}" -f $copyHash)
    Write-Output ("dll={0}" -f $dllPath)
    Write-Output ("hand_log={0}" -f $logPath)

    $proc = Start-Gp8Window -Executable $GpExe -CopyPath $copy -Detach $Detached
    Write-Output ("started_pid={0}" -f $proc.Id)

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $mainHwnd = [IntPtr]::Zero
    while ($sw.Elapsed.TotalSeconds -lt $WaitMainWindowSeconds) {
        Start-Sleep -Milliseconds 150
        $proc.Refresh()
        if ($proc.HasExited) { throw "GP8 exited before main window, exit=$($proc.ExitCode)" }
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $mainHwnd = $proc.MainWindowHandle; break }
    }
    if ($mainHwnd -eq [IntPtr]::Zero) { throw "main window not found within $WaitMainWindowSeconds s" }
    Write-Output ("main_window_handle=0x{0:X} after {1:N1}s title={2}" -f [int64]$mainHwnd, $sw.Elapsed.TotalSeconds, $proc.MainWindowTitle)
    if ($PostWindowSettleMs -gt 0) {
        Start-Sleep -Milliseconds $PostWindowSettleMs
    }
    $swSettle = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swSettle.ElapsedMilliseconds -lt 2500) {
        $proc.Refresh()
        if ($proc.HasExited) { throw "GP8 exited during post-window settle, exit=$($proc.ExitCode)" }
        if ($proc.Responding) { break }
        Start-Sleep -Milliseconds 100
    }
    $proc.Refresh()
    Write-Output ("pid={0} title={1} responding={2}" -f $proc.Id, $proc.MainWindowTitle, $proc.Responding)

    Write-Output "--- inject ---"
    & (Join-Path $WorkDir 'inject.ps1') -ProcessId $proc.Id -DllPath $dllPath -TimeoutSeconds 15 2>&1 | ForEach-Object { Write-Output $_ }

    Write-Output "--- wait for log guiReady ---"
    $ready = $false
    $sw2 = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw2.Elapsed.TotalSeconds -lt $WaitGuiReadySeconds) {
        Start-Sleep -Milliseconds 100
        if (Test-Path -LiteralPath $logPath) {
            $content = Get-Content -LiteralPath $logPath -Raw -Encoding UTF8 -ErrorAction SilentlyContinue
            if ($content -and $content -match 'guiReady=1') { $ready = $true; break }
        }
    }
    Write-Output ("gui_ready={0} after {1:N2}s" -f $ready, $sw2.Elapsed.TotalSeconds)
    if (-not $ready) {
        if (Test-Path -LiteralPath $logPath) {
            Write-Output "--- hand-log tail ---"
            Get-Content -LiteralPath $logPath -Encoding UTF8 -Tail 60 | ForEach-Object { Write-Output $_ }
        }
        throw "DLL did not report guiReady"
    }

    Write-Output "--- IPC ping ---"
    $ping = & (Join-Path $WorkDir 'query.ps1') -ProcessId $proc.Id -Command ping
    Write-Output $ping
    if ($ping -notmatch '"ok":true') { throw "IPC ping did not return ok:true" }

    $state = [ordered]@{
        phase = 'running'
        started_at = $startedAt
        pid = $proc.Id
        exe = $GpExe
        dll = $dllPath
        sample_orig = $Sample
        sample_orig_sha256_before = $origHash
        temp_dir = $tempDir
        sample_copy = $copy
        sample_copy_sha256_before = $copyHash
        hand_log = $logPath
        ipc_ping = $ping
    }
    $statePath = Join-Path $OutDir ("gp8-run-" + $Tag + ".json")
    $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $statePath -Encoding UTF8
    Write-Output ("state_file={0}" -f $statePath)
    Write-Output "status=RUNNING (GP8 left running intentionally)"
}
catch {
    Write-Output "startup failed: $($_.Exception.Message)"
    if ($proc -ne $null) {
        try {
            $proc.Refresh()
            if (-not $proc.HasExited) {
                Write-Output "cleaning up launched pid $($proc.Id) after startup failure"
                $sent = $proc.CloseMainWindow()
                if (-not $proc.WaitForExit(15000)) {
                    Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
                    $proc.WaitForExit(5000) | Out-Null
                }
            }
        } catch { Write-Output "cleanup error: $($_.Exception.Message)" }
    }
    throw
}
