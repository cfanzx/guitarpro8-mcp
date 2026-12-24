[CmdletBinding()]
param(
    [int]$ProcessId = 0,
    [string]$ProcessName = 'GuitarPro',
    [string]$Command = 'ping',
    [int]$Depth = 2,
    [int]$TimeoutMs = 20000
)
# query.ps1 - send one command over the gp8_hand_<pid> named pipe and print the
# JSON reply line. Examples:
#   .\query.ps1 -ProcessId 1234 -Command ping
#   .\query.ps1 -ProcessId 1234 -Command score_summary
#   .\query.ps1 -ProcessId 1234 -Command "read_bars all 1 16"
#   .\query.ps1 -ProcessId 1234 -Command "get_changes <documentId> <revision>"

$ErrorActionPreference = 'Stop'
if ($ProcessId -eq 0) {
    $p = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
    if ($p.Count -ne 1) { throw "Pass -ProcessId (found $($p.Count) $ProcessName processes)" }
    $ProcessId = $p[0].Id
}
$pipeName = "gp8_hand_$ProcessId"
$pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', $pipeName, [System.IO.Pipes.PipeDirection]::InOut)
try {
    $pipe.Connect($TimeoutMs)
    $enc = New-Object System.Text.UTF8Encoding($false)
    $sw = New-Object System.IO.StreamWriter($pipe, $enc)
    $sw.AutoFlush = $true
    $sr = New-Object System.IO.StreamReader($pipe, $enc)
    $line = if ($Command -match '^\s*dump_tree\s*$') { "dump_tree $Depth" } else { $Command }
    $sw.WriteLine($line)
    $resp = $sr.ReadLine()
    if ($null -eq $resp) { throw "no response from $pipeName" }
    [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
    Write-Output $resp
    $sw.Dispose()
    $sr.Dispose()
} finally {
    $pipe.Dispose()
}
