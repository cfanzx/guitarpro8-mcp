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
. (Join-Path $PSScriptRoot '..\scripts\common-launch.ps1')

function Start-DetachedMcpPython {
    param([string]$Executable, [string[]]$ServerArgs, [string]$Directory,
          [string]$StdOut, [string]$StdErr)

    # CIM creates python.exe directly outside the invoking shell's job. There
    # is no shell to redirect output, so open the logs in that same interpreter.
    $bootstrap = "import runpy,sys; sys.stdout=open(sys.argv[1],'w',encoding='utf-8',buffering=1); " +
                 "sys.stderr=open(sys.argv[2],'w',encoding='utf-8',buffering=1); " +
                 "del sys.argv[:3]; runpy.run_path(sys.argv[0],run_name='__main__')"
    $command = '"{0}" -c "{1}" "{2}" "{3}" {4}' -f $Executable, $bootstrap, $StdOut, $StdErr, ($ServerArgs -join ' ')
    $childId = Start-DetachedCimProcess -CommandLine $command -WorkingDirectory $Directory -ShowWindow 0 -Label Python
    if ($null -ne $childId) {
        try {
            return Get-Process -Id $childId -ErrorAction Stop
        } catch {
            throw "MCP Python PID $childId exited early or could not be inspected. Check stderr at $StdErr. $($_.Exception.Message)"
        }
    }
    return Start-Process -FilePath $Executable -ArgumentList $ServerArgs -WorkingDirectory $Directory -WindowStyle Hidden `
        -RedirectStandardOutput $StdOut -RedirectStandardError $StdErr -PassThru
}

$OutDir = (Resolve-Path -LiteralPath $OutDir).ProviderPath
$script = Join-Path $OutDir 'gp8_mcp_server.py'
if (-not (Test-Path -LiteralPath $script)) { throw "server script not found: $script" }
if (-not (Test-Path -LiteralPath $Python)) { throw "python not found: $Python" }
$Python = (Resolve-Path -LiteralPath $Python).ProviderPath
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
$proc = Start-DetachedMcpPython -Executable $Python -ServerArgs $argList -Directory $OutDir -StdOut $outLog -StdErr $errLog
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
    throw "MCP server PID $($proc.Id) failed to listen on port $Port. Check stderr at $errLog."
}

