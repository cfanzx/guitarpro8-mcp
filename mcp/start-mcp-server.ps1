[CmdletBinding()]
param(
    [int]$Port = 53125,
    [string]$OutDir = '',
    [string]$Python = '',
    [switch]$CompactSchema,
    [ValidateSet('full', 'core')]
    [string]$Toolset = 'full'
)
if (-not $OutDir) { $OutDir = $PSScriptRoot }
if (-not $OutDir) { $OutDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
if (-not $Python) {
    if ($env:GP8_PYTHON) {
        $Python = $env:GP8_PYTHON
    } else {
        $cmd = Get-Command python -ErrorAction SilentlyContinue
        $Python = if ($cmd) { $cmd.Source } else { 'python' }
    }
}
# start-mcp-server.ps1 - start gp8_mcp_server.py in the background, record PID
# and logs under mcp\, and wait until the port is listening.

$ErrorActionPreference = 'Stop'
$script = Join-Path $OutDir 'gp8_mcp_server.py'
if (-not (Test-Path -LiteralPath $script)) { throw "server script not found: $script" }
if (-not (Test-Path -LiteralPath $Python)) { throw "python not found: $Python" }
$busy = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw "port $Port is already listening (OwningProcess=$($busy[0].OwningProcess))" }
$pidPath = Join-Path $OutDir 'mcp-server.pid'
if (Test-Path -LiteralPath $pidPath) {
    $oldPid = [int](Get-Content -LiteralPath $pidPath -Raw).Trim()
    $old = Get-Process -Id $oldPid -ErrorAction SilentlyContinue
    if ($old -ne $null) { throw "mcp-server.pid points to live process $oldPid; stop it first" }
    Remove-Item -LiteralPath $pidPath -Force
}
$outLog = Join-Path $OutDir 'mcp-server.out.log'
$errLog = Join-Path $OutDir 'mcp-server.err.log'
if (Test-Path -LiteralPath $outLog) { Remove-Item -LiteralPath $outLog -Force }
if (Test-Path -LiteralPath $errLog) { Remove-Item -LiteralPath $errLog -Force }
$argList = @("`"$script`"", '--port', "$Port", '--log', "`"$(Join-Path $OutDir 'mcp-server-log.jsonl')`"")
if ($CompactSchema) { $argList += '--compact-schema' }
if ($Toolset -ne 'full') { $argList += @('--toolset', $Toolset) }
$proc = Start-Process -FilePath $Python -ArgumentList $argList -WorkingDirectory $OutDir -WindowStyle Hidden `
    -RedirectStandardOutput $outLog -RedirectStandardError $errLog -PassThru
Set-Content -LiteralPath $pidPath -Value "$($proc.Id)" -Encoding ASCII
$deadline = (Get-Date).AddSeconds(10)
$listening = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    $proc.Refresh()
    if ($proc.HasExited) { break }
    $conn = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
    if ($conn.Count -gt 0 -and $conn[0].OwningProcess -eq $proc.Id) { $listening = $true; break }
}
$state = [ordered]@{
    pid = $proc.Id
    port = $Port
    host = '127.0.0.1'
    url = "http://127.0.0.1:$Port/mcp"
    python = $Python
    script = $script
    stdout_log = $outLog
    stderr_log = $errLog
    started_at = (Get-Date).ToString('yyyy-MM-ddTHH:mm:ss.fff')
    compact_schema = [bool]$CompactSchema
    toolset = $Toolset
    listening = $listening
}
$state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $OutDir 'mcp-server.json') -Encoding UTF8
Write-Output "mcp_server_pid=$($proc.Id)"
Write-Output "port=$Port listening=$listening"
Write-Output "url=http://127.0.0.1:$Port/mcp"
if (Test-Path -LiteralPath $outLog) { Write-Output "stdout_log=$(Get-Content -LiteralPath $outLog -Raw -Encoding UTF8)" }
if (Test-Path -LiteralPath $errLog) {
    $errText = Get-Content -LiteralPath $errLog -Raw -Encoding UTF8 -ErrorAction SilentlyContinue
    if ($errText) { Write-Output "stderr_log=$errText" }
}
if (-not $listening) {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    throw "MCP server failed to listen on port $Port"
}

