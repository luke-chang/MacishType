# Make-style dev task runner for the Windows platform (no external make
# dependency), mirroring the fcitx5 Makefile's workflow. Run from windows\:
#
#   .\make.ps1 build          msbuild the solution (Debug, host arch)
#   .\make.ps1 release        msbuild the solution (Release, host arch)
#   .\make.ps1 debug          build + dev-install + restart; reopen test
#                             apps to pick up the new TIP DLL
#   .\make.ps1 dev-install    copy binaries into the service dir and
#                             register the TIP (one UAC on first install)
#   .\make.ps1 dev-uninstall  unregister the TIP, stop the host, and
#                             remove the service dir
#   .\make.ps1 restart        restart the host
#   .\make.ps1 run-host       restart the host in the foreground (Ctrl+C
#                             stops it)
#   .\make.ps1 preview        build and launch the candidate window
#                             preview app (style iteration, no TSF)
#   .\make.ps1 log            follow the TIP log
#   .\make.ps1 log-host       follow the host log
#   .\make.ps1 clean          remove the build tree
#
# Builds target the host architecture unless -Platform says otherwise:
# '.\make.ps1 build -Platform x64' cross-builds an x64 TIP.
#
# The TIP is loaded into whatever app has the input focus, so on Arm64 it
# is built as Arm64X to also serve apps running under x64 emulation, and
# every build also produces the x86 copy that 32-bit applications load.
#
# The service dir is %LOCALAPPDATA%\MacishType\bin: `build` never touches
# it, so a rebuild cannot swap the TIP out from under running apps, and
# removing the build tree never breaks the installed input method.
# Works from both in-box Windows PowerShell 5.1 and pwsh 7: keep this file
# ASCII-only (5.1 reads BOM-less files as ANSI) and avoid 7-only syntax.
param(
    [Parameter(Position = 0)]
    [ValidateSet("help", "build", "release", "debug", "dev-install",
                 "dev-uninstall", "install", "restart", "run-host",
                 "preview", "log", "log-host", "clean")]
    [string]$Target = "help",
    [ValidateSet("x64", "ARM64")]
    [string]$Platform
)

$ErrorActionPreference = "Stop"
$windowsRoot = $PSScriptRoot
# The machine's architecture, which the platform defaults to;
# $env:PROCESSOR_ARCHITECTURE reports the shell's own, which differs in a
# 32-bit or emulated shell.
$sysEnv = "HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment"
$hostArch = (Get-ItemProperty $sysEnv).PROCESSOR_ARCHITECTURE
if (-not $Platform) {
    $Platform = if ($hostArch -eq "ARM64") { "ARM64" } else { "x64" }
}
$outDir = Join-Path $windowsRoot "build\$Platform\Debug"
# The Arm64X TIP lands under the Arm64EC configuration it is linked
# from; everything else comes from the plain platform directory.
$tipOutDir = $outDir
if ($Platform -eq "ARM64") {
    $tipOutDir = Join-Path $windowsRoot "build\ARM64EC\Debug"
}
# The TIP project chains an x86 copy off every native build, because
# 32-bit applications cannot load the native one.
$x86TipOutDir = Join-Path $windowsRoot "build\Win32\Debug"
$dataDir = Join-Path $env:LOCALAPPDATA "MacishType"
$binDir = Join-Path $dataDir "bin"
$installedTip = Join-Path $binDir "MacishTypeTip.dll"
$installedTipX86 = Join-Path $binDir "MacishTypeTip.x86.dll"
$installedHost = Join-Path $binDir "MacishTypeHost.exe"
$nativeRegsvr = Join-Path $env:SystemRoot "System32\regsvr32.exe"
$wowRegsvr = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"

# Usage strings adapt to how the script was started: through a `make`
# wrapper function in the user's profile, or directly.
$usage = ".\make.ps1"
if (Get-PSCallStack | Where-Object { $_.Command -eq "make" }) { $usage = "make" }

function Find-VsRoot {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        # -latest does not see the Dev18 product line; pin the range. 5.1
        # turns redirected native stderr into a terminating error under
        # ErrorActionPreference Stop, so treat any failure as not-found.
        try {
            $found = & $vswhere -products * -version "[18.0,19.0)" `
                -property installationPath 2>$null | Select-Object -First 1
            if ($found) { return $found }
        } catch { }
    }
    $fallback = "C:\Program Files\Microsoft Visual Studio\18\Community"
    if (Test-Path $fallback) { return $fallback }
    throw "Visual Studio 2026 not found"
}

function Invoke-Build([string]$configuration = "Debug",
                      [string]$project = "MacishType.slnx") {
    # The machine's own MSBuild runs the compilers natively; the x86 one
    # in Bin picks x86-hosted ones, and switching rebuilds everything.
    $msbuildDir = if ($hostArch -eq "ARM64") { "arm64" } else { "amd64" }
    $msbuild = Join-Path (Find-VsRoot) "MSBuild\Current\Bin\$msbuildDir\MSBuild.exe"
    & $msbuild (Join-Path $windowsRoot $project) /m /v:m /nologo `
        /p:Configuration=$configuration /p:Platform=$Platform
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
}

# Every process hosting the TIP keeps its DLL locked, and a running host
# locks its exe; renaming live files is allowed and lets fresh copies
# land. Running processes keep the renamed old image until restarted.
# Binaries an incremental build did not relink are skipped (hash compare),
# so an unchanged TIP never demands reopening test apps. Returns the names
# that were actually updated.
function Update-InstalledBinaries {
    New-Item -ItemType Directory -Force $binDir | Out-Null
    Get-ChildItem "$binDir\*.locked-*" -ErrorAction SilentlyContinue |
        ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
    $stamp = Get-Date -Format "HHmmss"
    $updated = @()
    $payload = @(
        @{ Name = "MacishTypeTip.dll";     From = $tipOutDir },
        @{ Name = "MacishTypeTip.x86.dll"; From = $x86TipOutDir },
        @{ Name = "MacishTypeHost.exe";    From = $outDir }
    )
    foreach ($item in $payload) {
        $name = $item.Name
        $from = $item.From
        $source = Join-Path $from $name
        $installed = Join-Path $binDir $name
        if ((Test-Path $installed) -and
            (Get-FileHash $installed).Hash -eq (Get-FileHash $source).Hash) {
            Write-Host "$name is unchanged"
            continue
        }
        if (Test-Path $installed) {
            try { Rename-Item $installed "$name.locked-$stamp" -ErrorAction Stop }
            catch { }
        }
        Copy-Item $source $binDir -Force
        $pdb = [System.IO.Path]::ChangeExtension($name, "pdb")
        Copy-Item (Join-Path $from $pdb) $binDir -Force
        Write-Host "$name updated ($binDir)"
        $updated += $name
    }
    return $updated
}

function Invoke-Elevated([string]$command) {
    $process = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList `
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", $command
    if ($process.ExitCode -ne 0) { throw "elevated step failed ($($process.ExitCode))" }
}

# CLSID mirrors c_TipClsid in MacishTypeTip\Guids.h. Both copies register
# under it, each into the registry view processes of its bitness see.
function Test-TipRegistered {
    $clsid = "{197ce696-e657-45ad-98fb-6c1467eaa92d}"
    $native = "HKLM:\SOFTWARE\Classes\CLSID\$clsid\InprocServer32"
    $wow = "HKLM:\SOFTWARE\Classes\Wow6432Node\CLSID\$clsid\InprocServer32"
    return ((Get-ItemProperty $native -ErrorAction SilentlyContinue).'(default)' -eq $installedTip) -and
           ((Get-ItemProperty $wow -ErrorAction SilentlyContinue).'(default)' -eq $installedTipX86)
}

# True when the TIP is registered against the service dir and the
# AppContainer ACE is present. Lets `debug` skip the elevation prompt.
function Test-TipInstalled {
    if (-not (Test-TipRegistered)) { return $false }
    # Compare by SID; account names localize with the OS language.
    $rules = (Get-Acl $binDir).GetAccessRules(
        $true, $true, [System.Security.Principal.SecurityIdentifier])
    return [bool]($rules | Where-Object { $_.IdentityReference.Value -eq "S-1-15-2-1" })
}

# A string literal for an elevated command: a path in single quotes, any
# quote of its own written twice.
function Format-Literal([string]$text) {
    return "'" + $text.Replace("'", "''") + "'"
}

# regsvr32 is a GUI-subsystem process, so calling it plainly neither waits
# for it nor yields an exit code, and the elevated shell reaching its own
# exit first cancels the launch. Wait on each one instead. Start-Process
# joins its arguments with spaces as they are, so the path goes in quoted.
function Regsvr32Statement([string]$exe, [string]$dll, [string]$flags) {
    $quoted = '"' + $dll + '"'
    return "`$p = Start-Process -Wait -PassThru $(Format-Literal $exe) " +
           "-ArgumentList $flags,$(Format-Literal $quoted); " +
           "if (`$p.ExitCode -ne 0) { exit `$p.ExitCode }"
}

# A CLSID has one entry per registry view, so the 32-bit copy has to go
# through the 32-bit regsvr32. Both run under a single elevation.
function Get-TipRegistrations([string]$flags) {
    $statements = @(Regsvr32Statement $nativeRegsvr $installedTip $flags)
    if (Test-Path $installedTipX86) {
        $statements += Regsvr32Statement $wowRegsvr $installedTipX86 $flags
    }
    return ($statements -join "; ") + "; exit 0"
}

function Install-Tip {
    Invoke-Elevated ("icacls '$binDir' /grant '*S-1-15-2-1:(OI)(CI)(RX)' | Out-Null; " +
                     (Get-TipRegistrations "'/s'"))
    Write-Host "registered $installedTip"
    if (Test-Path $installedTipX86) { Write-Host "registered $installedTipX86" }
}

function Uninstall-Tip {
    Invoke-Elevated (Get-TipRegistrations "'/s','/u'")
    Stop-HostProcess
}

function Stop-HostProcess {
    Get-Process MacishTypeHost -ErrorAction SilentlyContinue | Stop-Process -Force
}

function Restart-HostProcess([switch]$Foreground) {
    if (-not (Test-Path $installedHost)) {
        throw "host is not installed ('$usage dev-install' first)"
    }
    Stop-HostProcess
    Start-Sleep -Milliseconds 300
    # The stopped host released its renamed old image; apps may still pin
    # the TIP's, which the next update sweeps instead.
    Get-ChildItem "$binDir\*.locked-*" -ErrorAction SilentlyContinue |
        ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
    if ($Foreground) {
        & $installedHost
    } else {
        Start-Process -WindowStyle Hidden $installedHost
        Write-Host "host restarted (hidden; '$usage run-host' runs it in the foreground)"
    }
}

switch ($Target) {
    "build" {
        Invoke-Build
    }
    "release" {
        Invoke-Build "Release"
    }
    "debug" {
        Invoke-Build
        $updated = Update-InstalledBinaries
        if (Test-TipInstalled) { Write-Host "TIP already registered; skipping dev-install" }
        else { Install-Tip }
        Restart-HostProcess
        if ($updated | Where-Object { $_ -like "MacishTypeTip*.dll" }) {
            Write-Host "reopen test apps to pick up the new TIP DLL"
        }
    }
    "dev-install" {
        if (-not (Test-Path (Join-Path $tipOutDir "MacishTypeTip.dll"))) { Invoke-Build }
        Update-InstalledBinaries | Out-Null
        Install-Tip
    }
    "dev-uninstall" {
        Uninstall-Tip
        Remove-Item -Recurse -Force $binDir -ErrorAction SilentlyContinue
        Write-Host "unregistered, host stopped, service dir removed"
    }
    "install" {
        Write-Host "not implemented yet (reserved for the release install; use dev-install)"
        exit 1
    }
    "restart" {
        Restart-HostProcess
    }
    "run-host" {
        Restart-HostProcess -Foreground
    }
    "preview" {
        # A running preview holds its own image, so the link fails unless it
        # is gone before the build starts.
        Get-Process CandidateWindowPreview -ErrorAction SilentlyContinue |
            Stop-Process -Force
        # The solution build excludes this project; drive its vcxproj.
        Invoke-Build "Debug" "CandidateWindowPreview\CandidateWindowPreview.vcxproj"
        Start-Process (Join-Path $outDir "CandidateWindowPreview.exe")
        Write-Host "preview launched"
    }
    "log" {
        Get-Content -Wait -Tail 20 (Join-Path $dataDir "tip.log")
    }
    "log-host" {
        Get-Content -Wait -Tail 20 (Join-Path $dataDir "host.log")
    }
    "clean" {
        Write-Host "Cleaning build artifacts..."
        $buildRoot = Join-Path $windowsRoot "build"
        if (Test-Path $buildRoot) {
            Write-Host "Remove-Item -Recurse -Force $buildRoot"
            Remove-Item -Recurse -Force $buildRoot
        }
        Write-Host "$([char]0x2713) Clean complete"
    }
    default {
        # The usage lines are picked out of the header comment by shape
        # (target lines and their indented continuations), so edits there
        # never desync the help. Same-width prefix replacement keeps the
        # description column aligned.
        $prefix = $usage.PadRight(".\make.ps1".Length)
        Get-Content $PSCommandPath |
            Where-Object { $_ -match '^#   (\.\\make\.ps1 |    )' } |
            ForEach-Object { ($_ -replace "^# ?", "") -replace [regex]::Escape(".\make.ps1"), $prefix }
    }
}
