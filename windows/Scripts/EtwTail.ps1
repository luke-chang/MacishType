# Follows MacishType's live log at every level, including the info and debug
# lines that carry no event log channel and so never reach the disk. Reading
# those needs a trace session, which needs a privilege an ordinary account
# does not hold, so this elevates once when it has to. `make log` runs this.
#
# Kept alongside EtwTail.cs, which Add-Type compiles in place: the ETW consumer
# needs no project and no SDK, only the compiler already on the machine.
param(
    [string]$ProviderName = "MacishType",
    [string]$SessionName = "MacishTypeTail",
    # Set when relaunching elevated, where a failure would otherwise close the
    # window before it could be read.
    [switch]$PauseOnError
)

$ErrorActionPreference = "Stop"

# S-1-5-32-559 is BUILTIN\Performance Log Users, whose members may start a
# trace session. Administrators may too. Compared by SID because the group
# name is localized.
$c_PerformanceLogUsers = "S-1-5-32-559"

function Test-CanStartTrace {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    if ($identity.Groups.Value -contains $c_PerformanceLogUsers) { return $true }
    $principal = New-Object Security.Principal.WindowsPrincipal $identity
    return $principal.IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)
}

# Printed in the original window: the elevated one is a separate console that
# goes away with the session.
function Write-GroupAdvice {
    $sid = New-Object Security.Principal.SecurityIdentifier $c_PerformanceLogUsers
    $qualified = $sid.Translate([Security.Principal.NTAccount]).Value
    $group = ($qualified -split "\\")[-1]
    $account = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    Write-Host ""
    Write-Host "Reading the live log needs a trace session, which this account"
    Write-Host "cannot start, so this run elevates once."
    Write-Host ""
    Write-Host "To stop being prompted, add yourself to $qualified from an"
    Write-Host "elevated prompt, then sign out and back in -- a token's group"
    Write-Host "membership is fixed at logon:"
    Write-Host ""
    Write-Host "    net localgroup `"$group`" `"$account`" /add"
    Write-Host ""
}

if (-not (Test-CanStartTrace)) {
    Write-GroupAdvice
    # RunAs cannot be combined with output redirection, so the tail necessarily
    # lands in its own window.
    $process = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList `
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $PSCommandPath, `
        "-ProviderName", $ProviderName, "-SessionName", $SessionName, `
        "-PauseOnError"
    exit $process.ExitCode
}

Add-Type -Path (Join-Path $PSScriptRoot "EtwTail.cs")
$code = [EtwTail]::Run($ProviderName, $SessionName)
if ($code -ne 0 -and $PauseOnError) {
    Write-Host "press Enter to close"
    [void](Read-Host)
}
exit $code
