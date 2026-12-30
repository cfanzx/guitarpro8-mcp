# Return a PID on success. Only a failed Create permits the caller to use Start-Process.
function Start-DetachedCimProcess {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$CommandLine,
        [Parameter(Mandatory)][string]$WorkingDirectory,
        [Parameter(Mandatory)][uint16]$ShowWindow,
        [Parameter(Mandatory)][string]$Label
    )

    try {
        # WMI creates the child outside the invoking job. Forward the caller's
        # environment explicitly, including GP8M25_LOG and Python options.
        $environment = [Environment]::GetEnvironmentVariables().GetEnumerator() |
            ForEach-Object { "$($_.Key)=$($_.Value)" }
        $startup = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -ErrorAction Stop -Property @{
            ShowWindow = $ShowWindow
            EnvironmentVariables = [string[]]$environment
        }
        $result = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -ErrorAction Stop -Arguments @{
            CommandLine = $CommandLine
            CurrentDirectory = $WorkingDirectory
            ProcessStartupInformation = $startup
        }
    } catch {
        Write-Warning "CIM $Label launch failed ($($_.Exception.Message)). Falling back to Start-Process."
        return $null
    }
    if ($null -ne $result.ReturnValue -and $result.ReturnValue -ne 0) {
        Write-Warning "CIM $Label launch returned $($result.ReturnValue). Falling back to Start-Process."
        return $null
    }
    # Never launch twice if creation succeeded but the child vanished or the PID is missing.
    if ($null -eq $result.ReturnValue -or $result.ProcessId -le 0) {
        throw "CIM $Label launch did not confirm a PID. Refusing to start a second process."
    }
    return [int]$result.ProcessId
}
