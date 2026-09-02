# Make-style dev task runner for the Windows platform (no external make
# dependency), mirroring the fcitx5 Makefile's workflow. Run from windows\:
#
#   .\make.ps1 build          msbuild the solution (Debug, host arch)
#   .\make.ps1 release        msbuild the solution (Release, host arch)
#   .\make.ps1 prepare        sync the external resources the data tables are
#                             built from to the lock state (incremental)
#   .\make.ps1 update-resources
#                             bump the pinned upstream SHAs in the lock and
#                             re-prepare
#   .\make.ps1 debug          build + dev-install + restart; reopen test
#                             apps to pick up the new TIP DLL
#   .\make.ps1 dev-install    copy binaries into the service dir, register
#                             the TIP and import the event log channel
#                             (one UAC on first install)
#   .\make.ps1 dev-uninstall  unregister the TIP and the event log channel,
#                             stop the host, and remove the service dir
#   .\make.ps1 restart        restart the host
#   .\make.ps1 run-host       restart the host in the foreground (Ctrl+C
#                             stops it)
#   .\make.ps1 preview        build and launch the candidate window
#                             preview app (style iteration, no TSF)
#   .\make.ps1 log            follow the live log at every level (starts
#                             a trace session; elevates once if needed)
#   .\make.ps1 log-history    print what the event log kept (notice and
#                             above; no elevation needed)
#   .\make.ps1 clean          remove the build tree
#   .\make.ps1 clean-resources
#                             remove the downloaded external resources
#                             and their cache/stamp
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
    [ValidateSet("help", "build", "release", "prepare", "update-resources",
                 "debug", "dev-install", "dev-uninstall", "install", "restart",
                 "run-host", "preview", "log", "log-history", "clean",
                 "clean-resources")]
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
$sourceManifest = Join-Path $windowsRoot "MacishType.man"
$installedManifest = Join-Path $binDir "MacishType.man"
$eventChannel = ([xml](Get-Content $sourceManifest)).instrumentationManifest.
    instrumentation.events.provider.channels.channel.name
if (-not $eventChannel) { throw "no channel declared in $sourceManifest" }
$externalResources = Join-Path $windowsRoot "..\scripts\ExternalResources.py"
$wevtutil = Join-Path $env:SystemRoot "System32\wevtutil.exe"
$nativeRegsvr = Join-Path $env:SystemRoot "System32\regsvr32.exe"
$wowRegsvr = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"
# Access the service dir hands out, granted and compared by SID because
# account names localize with the OS language. AppContainer hosts like Edge
# load the TIP from here, so they need execute; the event log service only
# reads the event manifest resources out of the host exe. Without the latter
# the publisher metadata is unreadable, and the service reaches into a user
# profile at all only because it holds SeChangeNotifyPrivilege, which skips
# the checks on the directories above. Granting its own service SID rather
# than LOCAL SERVICE keeps every other service hosted there out; service SIDs
# are derived from the service name, so this one is the same on every machine.
$binDirReaders = @(
    @{ Sid = "S-1-15-2-1"; Rights = "(OI)(CI)(RX)" },
    @{ Sid = "S-1-5-80-880578595-1860270145-482643319-2788375705-1540778122"
       Rights = "(OI)(CI)(R)" }
)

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
                      [string]$project = "MacishType.slnx",
                      [switch]$SkipResources) {
    if (-not $SkipResources) { Invoke-ExternalResources "--prepare" }
    # The machine's own MSBuild runs the compilers natively; the x86 one
    # in Bin picks x86-hosted ones, and switching rebuilds everything.
    $msbuildDir = if ($hostArch -eq "ARM64") { "arm64" } else { "amd64" }
    $msbuild = Join-Path (Find-VsRoot) "MSBuild\Current\Bin\$msbuildDir\MSBuild.exe"
    & $msbuild (Join-Path $windowsRoot $project) /m /v:m /nologo `
        /p:Configuration=$configuration /p:Platform=$Platform
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
}

# The data tables are produced by the repo-level pipeline shared with the
# other platforms, which resolves its own paths and needs no working
# directory. `python3` here would reach the App Execution Alias stub rather
# than an interpreter, so name the one that resolves.
function Invoke-ExternalResources([string]$command) {
    & python $externalResources $command
    if ($LASTEXITCODE -ne 0) { throw "external resources: $command failed" }
}

# Cheap and offline, unlike --prepare: it only compares the outputs against
# the lock's stamp.
function Test-ExternalResources {
    & python $externalResources --check
    return $LASTEXITCODE -eq 0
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
        @{ Name = "MacishTypeHost.exe";    From = $outDir },
        @{ Name = "MacishType.man";        From = $windowsRoot }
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
        $pdb = Join-Path $from ([System.IO.Path]::ChangeExtension($name, "pdb"))
        if (Test-Path $pdb) { Copy-Item $pdb $binDir -Force }
        Write-Host "$name updated ($binDir)"
        $updated += $name
    }
    # No rename trick for the tables: they are read once and closed, never
    # image-mapped like the binaries above. Staging a set that is missing or
    # behind the lock has to stop the install rather than warn: the input
    # method would otherwise serve whatever an older run left behind.
    if (-not (Test-ExternalResources)) {
        throw "data tables are missing or behind the lock; run '$usage prepare'"
    }
    $tablesDir = Join-Path $binDir "tables"
    foreach ($name in @("AssociatedDictionary.zh-Hant.txt")) {
        $source = Join-Path $windowsRoot "..\tables\$name"
        $installed = Join-Path $tablesDir $name
        if ((Test-Path $installed) -and
            (Get-FileHash $installed).Hash -eq (Get-FileHash $source).Hash) {
            Write-Host "$name is unchanged"
            continue
        }
        New-Item -ItemType Directory -Force $tablesDir | Out-Null
        Copy-Item $source $tablesDir -Force
        Write-Host "$name updated ($tablesDir)"
    }
    return $updated
}

# Steps are joined into one command so a single prompt covers them all; the
# trailing exit keeps the last statement's code from leaking out.
function Invoke-Elevated([string[]]$steps) {
    $command = ($steps -join "; ") + "; exit 0"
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

# Both binaries log through the provider MacishType.man declares, and its
# channel exists only while that manifest is registered. Registering is a
# machine-wide change behind a UAC prompt, so it is left alone unless the
# manifest changed. The service dir copy is the one registered, which keeps
# `dev-uninstall` working after the build tree is gone.
function Test-EventManifestCurrent {
    if (-not (Test-Path $installedManifest)) { return $false }
    if ((Get-FileHash $installedManifest).Hash -ne
        (Get-FileHash $sourceManifest).Hash) { return $false }
    $channels = "SOFTWARE\Microsoft\Windows\CurrentVersion\WINEVT\Channels"
    $key = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey(
        "$channels\$eventChannel")
    if ($null -eq $key) { return $false }
    $key.Close()
    return $true
}

function Test-BinDirAccess {
    $granted = (Get-Acl $binDir).GetAccessRules(
        $true, $true, [System.Security.Principal.SecurityIdentifier]) |
        ForEach-Object { $_.IdentityReference.Value }
    foreach ($reader in $binDirReaders) {
        if ($granted -notcontains $reader.Sid) { return $false }
    }
    return $true
}

# True when the TIP is registered against the service dir, that dir grants the
# reads it owes and the event manifest is up to date. Lets `debug` skip the
# elevation prompt.
function Test-TipInstalled {
    return (Test-TipRegistered) -and (Test-EventManifestCurrent) -and
           (Test-BinDirAccess)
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
    return ($statements -join "; ")
}

# wevtutil is not documented to import cleanly over an existing
# registration, so drop that first and let it fail when there is none. The
# template resource the channel is described by lives in the host exe.
function Get-EventManifestUnregistration {
    return "& $(Format-Literal $wevtutil) um $(Format-Literal $installedManifest) 2>`$null"
}

function Get-EventManifestRegistration {
    return (Get-EventManifestUnregistration) + "; " +
           "& $(Format-Literal $wevtutil) im $(Format-Literal $installedManifest) " +
           "$(Format-Literal "/rf:$installedHost") $(Format-Literal "/mf:$installedHost"); " +
           "if (`$LASTEXITCODE -ne 0) { exit `$LASTEXITCODE }"
}

# Whether the channel needs importing is the caller's to read, and it has to
# be read before Update-InstalledBinaries runs: that copy makes the installed
# manifest match the source, which hides the very change this looks for.
function Install-Tip([bool]$manifestStale) {
    $grants = ($binDirReaders |
        ForEach-Object { "/grant '*$($_.Sid):$($_.Rights)'" }) -join " "
    # Permissions, then the channel, then the TIP: registering the TIP is the
    # first thing that logs, and on a fresh install its notice would have
    # nowhere to land if the channel came afterwards.
    $steps = @("icacls $(Format-Literal $binDir) $grants | Out-Null")
    if ($manifestStale) { $steps += Get-EventManifestRegistration }
    $steps += Get-TipRegistrations "'/s'"
    Invoke-Elevated $steps
    Write-Host "registered $installedTip"
    if (Test-Path $installedTipX86) { Write-Host "registered $installedTipX86" }
    if ($manifestStale) { Write-Host "imported $eventChannel" }
}

function Uninstall-Tip {
    $steps = @(Get-TipRegistrations "'/s','/u'")
    if (Test-Path $installedManifest) {
        $steps += Get-EventManifestUnregistration
    }
    Invoke-Elevated $steps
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
    "prepare" {
        Invoke-ExternalResources "--prepare"
    }
    "update-resources" {
        Invoke-ExternalResources "--update"
    }
    "clean-resources" {
        Invoke-ExternalResources "--clean"
    }
    "debug" {
        Invoke-Build
        # Read both before the copy; see Install-Tip.
        $manifestStale = -not (Test-EventManifestCurrent)
        $installed = Test-TipInstalled
        $updated = Update-InstalledBinaries
        if ($installed) { Write-Host "TIP already registered; skipping dev-install" }
        else { Install-Tip $manifestStale }
        Restart-HostProcess
        if ($updated | Where-Object { $_ -like "MacishTypeTip*.dll" }) {
            Write-Host "reopen test apps to pick up the new TIP DLL"
        }
    }
    "dev-install" {
        if (-not (Test-Path (Join-Path $tipOutDir "MacishTypeTip.dll"))) { Invoke-Build }
        $manifestStale = -not (Test-EventManifestCurrent)
        Update-InstalledBinaries | Out-Null
        Install-Tip $manifestStale
    }
    "dev-uninstall" {
        Uninstall-Tip
        Remove-Item -Recurse -Force $binDir -ErrorAction SilentlyContinue
        Write-Host "unregistered and host stopped"
        # Applications that loaded the TIP keep its image mapped until they are
        # reopened, which leaves the renamed copies behind. Everything that
        # makes the input method reachable is gone either way.
        if (Test-Path $binDir) {
            Write-Host "service dir kept: $binDir is still in use"
        } else {
            Write-Host "service dir removed"
        }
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
        # The solution build excludes this project; drive its vcxproj. The
        # data tables are an install-time dependency the preview never reads.
        Invoke-Build "Debug" "CandidateWindowPreview\CandidateWindowPreview.vcxproj" -SkipResources
        Start-Process (Join-Path $outDir "CandidateWindowPreview.exe")
        Write-Host "preview launched"
    }
    "log" {
        & (Join-Path $windowsRoot "Scripts\EtwTail.ps1")
    }
    "log-history" {
        & (Join-Path $windowsRoot "Scripts\EventHistory.ps1") -Channel $eventChannel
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
