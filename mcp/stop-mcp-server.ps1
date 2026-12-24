[CmdletBinding()]
param(
    [string]$OutDir = ''
)
if (-not $OutDir) { $OutDir = $PSScriptRoot }
if (-not $OutDir) { $OutDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
# stop-mcp-server.ps1 - stop the gp8_mcp_server.py started by start-mcp-server.ps1.
# Verifies the PID from mcp\mcp-server.pid really is the gp8_mcp_server.py
# process (command line contains the script name) before stopping it.

$ErrorActionPreference = 'Stop'
$pidPath = Join-Path $OutDir 'mcp-server.pid'
$statePath = Join-Path $OutDir 'mcp-server.json'
if (-not (Test-Path -LiteralPath $pidPath)) { throw "no $pidPath" }
$serverPid = [int]((Get-Content -LiteralPath $pidPath -Raw).Trim())
$proc = Get-Process -Id $serverPid -ErrorAction SilentlyContinue
$port = 53125
if (Test-Path -LiteralPath $statePath) {
    $state = Get-Content -LiteralPath $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
    $port = [int]$state.port
}
if ($null -eq $proc) {
    Write-Output "pid $serverPid is not running"
} else {
    $cmdline = ''
    try {
        $ci = Get-CimInstance Win32_Process -Filter "ProcessId=$($proc.Id)"
        $cmdline = [string]$ci.CommandLine
    } catch { }
    if ($cmdline -notmatch 'gp8_mcp_server\.py') {
        throw "pid $serverPid command line does not contain gp8_mcp_server.py; refusing to stop it: $cmdline"
    }
    Write-Output "stopping mcp server pid $serverPid"
    Stop-Process -Id $serverPid -Force
    try { $proc.WaitForExit(5000) | Out-Null } catch { }
}
Start-Sleep -Milliseconds 500
$left = @(Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue)
Write-Output "port_${port}_listeners_after=$($left.Count)"
if ($left.Count -gt 0) { Write-Output "port_${port}_owner=$($left[0].OwningProcess)" }
if (Test-Path -LiteralPath $statePath) {
    $state = Get-Content -LiteralPath $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
    $state | Add-Member -NotePropertyName listening -NotePropertyValue $false -Force
    $state | Add-Member -NotePropertyName stopped_at -NotePropertyValue ((Get-Date).ToString('yyyy-MM-ddTHH:mm:ss.fff')) -Force
    $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $statePath -Encoding UTF8
}

