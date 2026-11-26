# Make-style dev task runner for the Windows platform (no external make
# dependency), mirroring the fcitx5 Makefile's workflow. Run from windows\:
#
#   .\make.ps1 prepare           Sync external resources to lock state (incremental; auto-run by builds)
#   .\make.ps1 update-resources  Bump pinned upstream SHAs in lock and re-prepare
#   .\make.ps1 build             Build Debug version (host architecture)
#   .\make.ps1 debug             Build, deploy, register when stale, and restart the host
#   .\make.ps1 debug-register    Same as debug, forcing a re-register (unregister + register)
#   .\make.ps1 debug-remove      Unregister, stop the host, and delete the service dir
#   .\make.ps1 restart           Restart the host process
#   .\make.ps1 release           Build Release version (host architecture)
#   .\make.ps1 package           Build the installer package (Release, every architecture)
#   .\make.ps1 clean             Clean build artifacts
#   .\make.ps1 clean-resources   Remove downloaded external resources and cache/stamp
#   .\make.ps1 log               Follow the live log at every level (starts a trace session)
#   .\make.ps1 log-history       Show recent log history (notice and above; no elevation)
#   .\make.ps1 preview           Build and run CandidateWindow preview app
#   .\make.ps1 test-contract     Build JsHostCli and run the jshost contract tests
#   .\make.ps1 test-host         Build and run the host's unit tests
#
# Builds target the host architecture unless -Platform says otherwise:
# '.\make.ps1 build -Platform x64' cross-builds an x64 TIP.
#
# debug and debug-register leave the built-in engine directory beside the
# binaries holding exactly the engines -BuiltInEngines names, from the
# repo's engines\ ('.\make.ps1 debug -BuiltInEngines array30,example', or
# 'all' for every folder there with a manifest); without it the directory
# is left empty. The user's own engines stay in
# %LOCALAPPDATA%\MacishType\engines.
#
# debug and debug-register also leave two ways for the system to start the
# installed host, both of this user's own: a scheduled task that a TIP in a
# sandbox or an elevated app asks through the event log, and a start at
# every logon (HKCU Run), after which the host leaves at once unless this
# user has the input method. debug-remove takes both away.
#
# The development install and the package register the same text service,
# so only one of them can be installed at a time: debug, debug-register,
# debug-remove and restart refuse while anything but the development install
# is registered, and say what to remove first.
#
# package builds the Release binaries of x64 and Arm64 under one version
# stamp and wraps them in a single installer, MacishType-v*.msi beside this
# script, which carries the engines -BuiltInEngines names as built-in ones
# ('.\make.ps1 package -BuiltInEngines array30') and then ends in
# .with-engines.msi. It installs nothing.
# -TestHooks adds a way to fail an installation at its end, for walking the
# rollbacks; such a package is not for release.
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
    [ValidateSet("help", "prepare", "update-resources", "build", "debug",
                 "debug-register", "debug-remove", "restart", "release",
                 "package", "install", "clean", "clean-resources", "log",
                 "log-history", "preview", "test-contract", "test-host")]
    [string]$Target = "help",
    [ValidateSet("x64", "ARM64")]
    [string]$Platform,
    [string[]]$BuiltInEngines = @(),
    [switch]$TestHooks
)

$ErrorActionPreference = "Stop"
# Started with -File, a comma list arrives as one string.
$BuiltInEngines = @($BuiltInEngines | ForEach-Object { $_ -split "," } |
                    ForEach-Object { $_.Trim() } | Where-Object { $_ })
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
$developmentDir = Join-Path $dataDir "bin"
$binDir = $developmentDir
# What this run renames an image it replaces to, so that Install-Tip finds
# the TIP it replaced.
$asideSuffix = ".locked-" + (Get-Date -Format "HHmmss")
$installedTip = Join-Path $binDir "MacishTypeTip.dll"
$installedTipX86 = Join-Path $binDir "MacishTypeTip.x86.dll"
$installedHost = Join-Path $binDir "MacishTypeHost.exe"
# Mirrors c_HostRequestMessage in Common\HostRequest.h: the line a
# TIP that cannot start the host itself writes to the event log, and what
# the task below is triggered by.
$c_HostRequestMessage = "host requested"
$c_HostTaskName = "MacishType Host (development)"
$c_RunKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$c_RunValueName = "MacishType (development)"
# Mirrors EnginesDirectory(EngineLayer::BuiltIn): beside the executables.
$builtInDir = Join-Path $binDir "engines"
$engineSources = Join-Path $windowsRoot "..\engines"
# The names -BuiltInEngines takes: the engine ids fcitx5's PRELOAD_ENGINES
# takes, since an engine in engines\ is for every platform.
$c_EngineIdPattern = '^[A-Za-z0-9_-]+$'
# What an engine folder in the repo holds for its development only, at any
# depth; the same patterns the fcitx5 install rule in fcitx5/CMakeLists.txt
# leaves out.
$c_EngineDevFiles = @("setup.py", "*.test.mjs", "README.md", "_storage",
                      "__pycache__", ".git*")
# Mirrors c_TipClsid in Common\TipClsid.h.
$c_TipClsid = "{197ce696-e657-45ad-98fb-6c1467eaa92d}"
# Mirrors UpgradeCode in MacishTypeInstaller\Package.wxs.
$c_UpgradeCode = "{433869AF-14D5-4B51-AFF9-E47E6375CB5F}"
# What the TIP declares to the system: the category list, the profile's
# fields and the CLSID keys all come out of these files, so the
# registry holds something else once any of them changed. The stamp is
# written beside the binaries it was built from, so what gets deployed and
# what the stamp describes cannot drift apart.
$c_RegistrationSources = @("MacishTypeTip\DllMain.cpp",
                          "MacishTypeTip\Guids.h",
                          "Common\TipClsid.h",
                          "Common\TipProfile.h",
                          "MacishTypeTip\Resource.h")
$builtStamp = Join-Path $tipOutDir "MacishTypeTip.registration"
$registeredStamp = Join-Path $binDir "registered.stamp"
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

function Write-RegistrationStamp {
    $hashes = foreach ($name in $c_RegistrationSources) {
        (Get-FileHash (Join-Path $windowsRoot $name)).Hash
    }
    New-Item -ItemType Directory -Force (Split-Path $builtStamp) | Out-Null
    Set-Content -Path $builtStamp -Value ($hashes -join " ") -Encoding ascii
}

# True when the registry already holds what this build declares.
function Test-RegistrationCurrent {
    if (-not (Test-Path $builtStamp) -or -not (Test-Path $registeredStamp)) {
        return $false
    }
    return (Get-Content $builtStamp -Raw) -eq (Get-Content $registeredStamp -Raw)
}

# $Properties are further MSBuild properties, each as "Name=Value" with no
# trailing backslash, which would swallow the quote closing the argument.
function Invoke-Build([string]$configuration = "Debug",
                      [string]$project = "MacishType.slnx",
                      [switch]$SkipResources,
                      [string]$BuildPlatform = $Platform,
                      [string[]]$Properties = @(),
                      [switch]$Restore) {
    if (-not $SkipResources) { Invoke-ExternalResources "--prepare" }
    # The caller's stamp, as packaging passes one, or one for this build.
    if (-not ($Properties -like "MacishTypeVersionStamp=*")) {
        $Properties += "MacishTypeVersionStamp=$(Get-VersionStamp)"
    }
    # The machine's own MSBuild runs the compilers natively; the x86 one
    # in Bin picks x86-hosted ones, and switching rebuilds everything.
    $msbuildDir = if ($hostArch -eq "ARM64") { "arm64" } else { "amd64" }
    $msbuild = Join-Path (Find-VsRoot) "MSBuild\Current\Bin\$msbuildDir\MSBuild.exe"
    $arguments = @((Join-Path $windowsRoot $project), "/m", "/v:m", "/nologo",
                   "/p:Configuration=$configuration", "/p:Platform=$BuildPlatform")
    foreach ($property in $Properties) { $arguments += "/p:$property" }
    if ($Restore) { $arguments += "/restore" }
    & $msbuild $arguments
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
    Write-RegistrationStamp
}

# The data tables are produced by the repo-level pipeline shared with the
# other platforms, which resolves its own paths and needs no working
# directory. `python3` here would reach the App Execution Alias stub rather
# than an interpreter, so name the one that resolves.
function Invoke-ExternalResources([string]$command) {
    & python $externalResources $command
    if ($LASTEXITCODE -ne 0) { throw "external resources: $command failed" }
}

# Content compare; a file that is not there counts as different.
function Test-SameFile([string]$left, [string]$right) {
    if (-not (Test-Path $left) -or -not (Test-Path $right)) { return $false }
    return (Get-FileHash $left).Hash -eq (Get-FileHash $right).Hash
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
    $updated = @()
    $payload = @(
        @{ Name = "MacishTypeTip.dll";      From = $tipOutDir },
        @{ Name = "MacishTypeTip.x86.dll";  From = $x86TipOutDir },
        @{ Name = "MacishTypeHost.exe";     From = $outDir },
        @{ Name = "MacishTypeSettings.exe"; From = $outDir },
        @{ Name = "MacishType.man";         From = $windowsRoot }
    )
    foreach ($item in $payload) {
        $name = $item.Name
        $from = $item.From
        $source = Join-Path $from $name
        $installed = Join-Path $binDir $name
        if (Test-SameFile $installed $source) {
            Write-Host "$name is unchanged"
            continue
        }
        if (Test-Path $installed) {
            try { Rename-Item $installed "$name$asideSuffix" -ErrorAction Stop }
            catch { }
        }
        Copy-Item $source $binDir -Force
        $pdb = Join-Path $from ([System.IO.Path]::ChangeExtension($name, "pdb"))
        if (Test-Path $pdb) { Copy-Item $pdb $binDir -Force }
        Write-Host "$name updated ($binDir)"
        $updated += $name
    }
    # No rename trick for the runtime scripts and tables: they are read once
    # and closed, never image-mapped like the binaries above.
    $resources = @(
        @{ Name = "globals.js";  From = (Join-Path $windowsRoot "..\shared\js"); To = (Join-Path $binDir "js") },
        @{ Name = "hostglue.js"; From = (Join-Path $windowsRoot "..\jshost\js"); To = (Join-Path $binDir "js") }
    )
    foreach ($name in @("AssociatedDictionary.zh-Hant.txt",
                        "SymbolNames.zh-Hant.txt",
                        "WordFrequency.zh-Hant.txt")) {
        $resources += @{ Name = $name; From = (Join-Path $windowsRoot "..\tables"); To = (Join-Path $binDir "tables"); Prepared = $true }
    }
    foreach ($item in $resources) {
        $name = $item.Name
        $source = Join-Path $item.From $name
        if (-not (Test-Path $source)) {
            # Builds prepare the tables, so a missing one is not a first run.
            if ($item.Prepared) { throw "$name is missing; run '$usage prepare'" }
            throw "$name is missing from $($item.From)"
        }
        $installed = Join-Path $item.To $name
        if (Test-SameFile $installed $source) {
            Write-Host "$name is unchanged"
            continue
        }
        New-Item -ItemType Directory -Force $item.To | Out-Null
        Copy-Item $source $item.To -Force
        Write-Host "$name updated ($($item.To))"
    }
    return $updated
}

# Turns 'all' into every folder in engines\ carrying a manifest under such a
# name, as fcitx5's PRELOAD_ENGINES=all does, then fails before anything is
# built when a name is no engine id or has no engine in the repo. Names
# match as fcitx5 matches them, case included: the folder name becomes the
# engine's id, and only listing the folder gives it in its own case.
function Resolve-BuiltInEngines {
    $found = @(Get-ChildItem -LiteralPath $engineSources -Directory -Force |
        Where-Object { $_.Name -cmatch $c_EngineIdPattern -and
                       (Test-Path -LiteralPath (Join-Path $_.FullName "manifest.json")) } |
        ForEach-Object { $_.Name })
    if ($BuiltInEngines.Count -eq 1 -and $BuiltInEngines[0] -eq "all") {
        $script:BuiltInEngines = $found
        Write-Host "BuiltInEngines all: $($found -join ', ')"
        return
    }
    foreach ($name in $BuiltInEngines) {
        if ($name -cnotmatch $c_EngineIdPattern) {
            throw "'$name' is not a valid engine id (want [A-Za-z0-9_-])"
        }
        if ($found -cnotcontains $name) {
            throw "no engine named '$name' in $engineSources"
        }
    }
}

# Removes `path` when it is there, a link to a folder by itself at any
# depth, `path` included: deleting one recursively in Windows PowerShell
# deletes what it leads to.
function Remove-EngineTree([string]$path) {
    $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    if (-not $item) { return }
    if (-not $item.PSIsContainer) {
        Remove-Item -LiteralPath $path -Force
        return
    }
    if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        [System.IO.Directory]::Delete($path)
        return
    }
    Get-ChildItem -LiteralPath $path -Force |
        ForEach-Object { Remove-EngineTree $_.FullName }
    Remove-Item -LiteralPath $path -Force
}

# Copies the engine folder `source` into `target`, leaving out what
# $c_EngineDevFiles names.
function Copy-EngineFolder([string]$source, [string]$target) {
    New-Item -ItemType Directory -Force $target | Out-Null
    foreach ($item in Get-ChildItem -LiteralPath $source -Force) {
        $name = $item.Name
        if ($c_EngineDevFiles | Where-Object { $name -like $_ }) { continue }
        $destination = Join-Path $target $name
        if ($item.PSIsContainer) {
            Copy-EngineFolder $item.FullName $destination
        } else {
            Copy-Item -LiteralPath $item.FullName $destination -Force
        }
    }
}

# Runs each chosen engine's setup.py, which brings in what the engine needs
# that the repo does not hold, such as data tables, in the engine's folder
# as the fcitx5 install runs it. It runs before anything is deployed, so a
# failure leaves the installed engines as they were.
function Invoke-EngineSetup {
    foreach ($name in $BuiltInEngines) {
        $source = Join-Path $engineSources $name
        $setup = Join-Path $source "setup.py"
        if (-not (Test-Path -LiteralPath $setup)) { continue }
        Push-Location -LiteralPath $source
        try { & python $setup }
        finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { throw "$name setup.py failed" }
    }
}

# Fills the built-in engine directory afresh with the engines
# -BuiltInEngines names. The host does not watch it; this runs while none
# runs, as a session loading a built-in engine meanwhile would read a
# folder being replaced.
function Update-BuiltInEngines {
    Remove-EngineTree $builtInDir
    New-Item -ItemType Directory -Force $builtInDir | Out-Null
    foreach ($name in $BuiltInEngines) {
        Copy-EngineFolder (Join-Path $engineSources $name) `
            (Join-Path $builtInDir $name)
        Write-Host "$name installed as a built-in engine ($builtInDir)"
    }
    if ($BuiltInEngines.Count -eq 0) {
        Write-Host "no built-in engines ($builtInDir)"
    }
}

# Steps are joined into one command so a single prompt covers them all; the
# trailing exit keeps the last statement's code from leaking out.
function Invoke-Elevated([string[]]$steps) {
    $command = (@($steps | Where-Object { $_ }) -join "; ") + "; exit 0"
    $process = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList `
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", $command
    if ($process.ExitCode -ne 0) { throw "elevated step failed ($($process.ExitCode))" }
}

# Both copies register under the CLSID, each into the registry view
# processes of its bitness see.
function Test-TipRegistered {
    $native = "HKLM:\SOFTWARE\Classes\CLSID\$c_TipClsid\InprocServer32"
    $wow = "HKLM:\SOFTWARE\Classes\Wow6432Node\CLSID\$c_TipClsid\InprocServer32"
    return ((Get-ItemProperty $native -ErrorAction SilentlyContinue).'(default)' -eq $installedTip) -and
           ((Get-ItemProperty $wow -ErrorAction SilentlyContinue).'(default)' -eq $installedTipX86)
}

# Whether the package is installed, any version of it. Windows Installer
# lists the products of the upgrade code without checking or repairing any,
# which listing Win32_Product would.
function Test-PackageInstalled {
    if (-not ("MacishType.Packages" -as [type])) {
        Add-Type -Namespace MacishType -Name Packages -MemberDefinition @"
[DllImport("msi.dll", CharSet = CharSet.Unicode)]
public static extern uint MsiEnumRelatedProducts(string upgradeCode, uint reserved,
    uint index, System.Text.StringBuilder productCode);
"@
    }
    $product = New-Object System.Text.StringBuilder 39
    return [MacishType.Packages]::MsiEnumRelatedProducts($c_UpgradeCode, 0, 0, $product) -eq 0
}

# The file the system has the TIP registered from, in the native view, there
# or not.
function Get-TipRegistration {
    $view = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
        [Microsoft.Win32.RegistryHive]::LocalMachine,
        [Microsoft.Win32.RegistryView]::Registry64)
    $key = $view.OpenSubKey("SOFTWARE\Classes\CLSID\$c_TipClsid\InprocServer32")
    if ($null -eq $key) { return $null }
    try { return $key.GetValue("") } finally { $key.Close() }
}

# The TIP the system has registered. None when its file is gone: nothing is
# left to unregister it with, and the next registration replaces it, since
# unregistering goes by the CLSID alone.
function Get-RegisteredTip {
    $tip = Get-TipRegistration
    if (-not $tip -or -not (Test-Path -LiteralPath $tip -PathType Leaf)) { return $null }
    return $tip
}

function Test-SameDirectory([string]$left, [string]$right) {
    if (-not $left -or -not $right) { return $false }
    return [System.IO.Path]::GetFullPath($left).TrimEnd("\") -ieq
           [System.IO.Path]::GetFullPath($right).TrimEnd("\")
}

# The development install and the package register the same CLSID, so only
# one of them can be in place. A target that installs or removes the
# development install goes ahead only while it, or nothing, is; switching
# takes removing the other one first.
function Assert-DevelopmentOnly {
    if (Test-PackageInstalled) {
        throw "MacishType is installed from its package; uninstall it in Settings > Apps first"
    }
    $tip = Get-RegisteredTip
    if (-not $tip -or (Test-SameDirectory (Split-Path -Parent $tip) $developmentDir)) {
        return
    }
    throw "the text service is registered from $tip; unregister it first, " +
          "elevated: regsvr32 /u `"$tip`""
}

# Both binaries log through the provider MacishType.man declares, and its
# channel exists only while that manifest is registered. Registering is a
# machine-wide change behind a UAC prompt, so it is left alone unless the
# manifest changed. The service dir copy is the one registered, which keeps
# `debug-remove` working after the build tree is gone.
function Test-EventManifestCurrent {
    if (-not (Test-SameFile $installedManifest $sourceManifest)) {
        return $false
    }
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

# True when `debug` can skip the elevation prompt: the TIP is registered
# against the service dir and declares what the sources declare, the event
# channel is current and the dir grants the reads it owes. The manifest
# verdict is the caller's, read before the copy that would hide it; it goes
# first so the ACL read never runs against a service dir that is not there.
function Test-TipInstalled([bool]$manifestStale) {
    return -not $manifestStale -and (Test-TipRegistered) -and
           (Test-RegistrationCurrent) -and (Test-BinDirAccess)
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
# through the 32-bit regsvr32. Both run under a single elevation; a copy
# that is not there is left out, and with neither the result is empty.
function Get-TipRegistrations([string]$flags, [string]$tip = $installedTip,
                              [string]$tipX86 = $installedTipX86) {
    $statements = @()
    if (Test-Path -LiteralPath $tip) {
        $statements += Regsvr32Statement $nativeRegsvr $tip $flags
    }
    if (Test-Path -LiteralPath $tipX86) {
        $statements += Regsvr32Statement $wowRegsvr $tipX86 $flags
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

# Whether the channel needs importing is the caller's to read; see
# Invoke-DebugCycle.
function Install-Tip([bool]$manifestStale) {
    $grants = ($binDirReaders |
        ForEach-Object { "/grant '*$($_.Sid):$($_.Rights)'" }) -join " "
    # Permissions, then the channel, then the TIP: registering the TIP is the
    # first thing that logs, and on a fresh install its notice would have
    # nowhere to land if the channel came afterwards.
    $steps = @("icacls $(Format-Literal $binDir) $grants | Out-Null")
    if ($manifestStale) { $steps += Get-EventManifestRegistration }
    # The build being replaced unregisters first, from the copy
    # Update-InstalledBinaries moved aside where there is one, so it takes
    # away what it registered, whatever this build declares
    # (DllUnregisterServer succeeds with nothing to remove, so a first
    # install passes through).
    $replaced = @($installedTip, $installedTipX86) | ForEach-Object {
        if (Test-Path -LiteralPath "$_$asideSuffix") { "$_$asideSuffix" } else { $_ }
    }
    $steps += Get-TipRegistrations "'/s','/u'" $replaced[0] $replaced[1]
    $steps += Get-TipRegistrations "'/s'"
    Invoke-Elevated $steps
    if (Test-Path $builtStamp) { Copy-Item $builtStamp $registeredStamp -Force }
    Write-Host "registered $installedTip"
    if (Test-Path $installedTipX86) { Write-Host "registered $installedTipX86" }
    if ($manifestStale) { Write-Host "imported $eventChannel" }
}

# Prompts only when there is something to unregister: a TIP registered from
# the service dir, or the event manifest. Running it again after a removal
# that had to leave a held DLL behind goes through without one.
function Uninstall-Tip {
    $steps = @()
    $tip = Get-TipRegistration
    if ($tip -and (Test-SameDirectory (Split-Path -Parent $tip) $binDir)) {
        $steps += Get-TipRegistrations "'/s','/u'"
    }
    if (Test-Path $installedManifest) {
        $steps += Get-EventManifestUnregistration
    }
    if (@($steps | Where-Object { $_ }).Count -gt 0) { Invoke-Elevated $steps }
    Stop-HostProcess
}

# The installed-keyboards list is per user and survives unregistration, so
# removing the dev install takes our entry out of it too. Windows keeps at
# least one keyboard per language, so a lone entry is left in place.
function Remove-InstalledKeyboard {
    $list = Get-WinUserLanguageList
    $changed = $false
    foreach ($language in $list) {
        $ours = @($language.InputMethodTips |
            Where-Object { $_ -like "*$c_TipClsid*" })
        if ($ours.Count -eq 0) { continue }
        if ($ours.Count -ge $language.InputMethodTips.Count) {
            Write-Host "$($language.LanguageTag): kept, it is the only keyboard"
            continue
        }
        foreach ($tip in $ours) { [void]$language.InputMethodTips.Remove($tip) }
        $changed = $true
    }
    if ($changed) {
        Set-WinUserLanguageList $list -Force
        Write-Host "removed from the installed keyboards"
    }
}

# The profile is registered as not enabled by default; the user's own value
# that adding it to the list writes is what enables it, and unregistering
# leaves that value alone. An entry listed while the profile was registered
# enabled by default may lack it, and stays out of the switcher until
# InstallLayoutOrTip writes it, which leaves the list as it is. Nothing is
# added for a user who does not list it.
function Enable-ListedKeyboard {
    $listed = @(Get-WinUserLanguageList | ForEach-Object { $_.InputMethodTips } |
        Where-Object { $_ -like "*$c_TipClsid*" })
    if ($listed.Count -eq 0) { return }
    Add-Type -Namespace MacishType -Name InputMethods -MemberDefinition @"
[DllImport("input.dll", CharSet = CharSet.Unicode)]
public static extern bool InstallLayoutOrTip(string profile, uint flags);
"@
    foreach ($tip in $listed) {
        [void][MacishType.InputMethods]::InstallLayoutOrTip($tip, 0)
    }
    Write-Host "enabled in the keyboard list"
}

# A task of the current user's own, which takes no elevation. It starts the
# host with the user's ordinary token when a TIP inside a sandbox or an
# elevated app asks.
# Every setting here departs from a default that would hurt: a task is
# stopped after 72 hours, runs below normal (4 is the one priority that
# leaves the memory priority normal too), stays off on battery power, and
# skips a trigger while an earlier run, the host itself, is still going.
# The host is handed the user who asked and leaves for another one's
# request: a task of one user's own never sees another user's, but passing
# it here runs the check a task for every user needs. Registering over a
# task leaves a host it started running.
function Register-HostTask {
    $sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $query = "<QueryList><Query Id=`"0`" Path=`"$eventChannel`">" +
             "<Select Path=`"$eventChannel`">" +
             "*[System[Provider[@Name='MacishType'] and Security[@UserID='$sid']]] and " +
             "*[EventData[Data[@Name='message']='$c_HostRequestMessage']]" +
             "</Select></Query></QueryList>"
    $xml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <Triggers>
    <EventTrigger>
      <Enabled>true</Enabled>
      <Subscription>$([System.Security.SecurityElement]::Escape($query))</Subscription>
      <ValueQueries>
        <Value name="writer">Event/System/Security/@UserID</Value>
      </ValueQueries>
    </EventTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>$sid</UserId>
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>Parallel</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>
    <Priority>4</Priority>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>$([System.Security.SecurityElement]::Escape($installedHost))</Command>
      <Arguments>--requested-by `$(writer)</Arguments>
    </Exec>
  </Actions>
</Task>
"@
    Register-ScheduledTask -TaskName $c_HostTaskName -Xml $xml -Force | Out-Null
}

function Unregister-HostTask {
    Unregister-ScheduledTask -TaskName $c_HostTaskName -Confirm:$false `
        -ErrorAction SilentlyContinue
}

function Register-LogonStart {
    Set-ItemProperty -Path $c_RunKey -Name $c_RunValueName `
        -Value "`"$installedHost`" --logon"
}

function Unregister-LogonStart {
    Remove-ItemProperty -Path $c_RunKey -Name $c_RunValueName `
        -ErrorAction SilentlyContinue
}

function Stop-HostProcess {
    Get-Process MacishTypeHost -ErrorAction SilentlyContinue | Stop-Process -Force
}

function Restart-HostProcess {
    if (-not (Test-Path $installedHost)) {
        throw "host is not installed ('$usage debug' first)"
    }
    Stop-HostProcess
    Start-Sleep -Milliseconds 300
    # The stopped host released its renamed old image; apps may still pin
    # the TIP's, which the next update sweeps instead.
    Get-ChildItem "$binDir\*.locked-*" -ErrorAction SilentlyContinue |
        ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
    Start-Process -WindowStyle Hidden $installedHost
    Write-Host "host restarted"
}

# debug and debug-register run the same cycle; the latter registers even
# when nothing says it has to. The manifest verdict is read before the
# copy, which makes the installed manifest match the source and would hide
# the very change it looks for.
function Invoke-DebugCycle([bool]$forceRegister) {
    Assert-DevelopmentOnly
    Resolve-BuiltInEngines
    Invoke-Build
    Invoke-EngineSetup
    $manifestStale = -not (Test-EventManifestCurrent)
    $register = $forceRegister -or -not (Test-TipInstalled $manifestStale)
    $updated = Update-InstalledBinaries
    if ($register) {
        Install-Tip $manifestStale
        Enable-ListedKeyboard
    }
    else { Write-Host "registration is current; left alone" }
    # A sandboxed app taking the focus is enough for its TIP to ask the task
    # for a host, so the task is away while the built-in engines are
    # replaced; a host an ordinary app starts in that time is stopped again
    # by Restart-HostProcess. The task comes back even when a step in
    # between fails, without hiding that failure.
    Unregister-HostTask
    try {
        Stop-HostProcess
        Update-BuiltInEngines
        Restart-HostProcess
    } finally {
        try { Register-HostTask }
        catch { Write-Warning "could not register the host task: $_" }
    }
    Register-LogonStart
    if ($updated | Where-Object { $_ -like "MacishTypeTip*.dll" }) {
        Write-Host "reopen test apps to pick up the new TIP DLL"
    }
}

# The stamp Directory.Build.targets gives a build on its own: the day, the
# commit, and the time when the tree holds uncommitted changes. Worked out
# here so that a build, or a package, carries one stamp throughout: each
# project would otherwise read the clock as it compiles, and the host logs a
# TIP whose stamp differs from its own as one an upgrade replaced.
function Get-VersionStamp {
    $repo = Join-Path $windowsRoot ".."
    $now = Get-Date
    $hash = "unknown"
    $dirty = ""
    try {
        $found = & git -C $repo rev-parse --short=7 HEAD
        if ($LASTEXITCODE -eq 0 -and $found) {
            $hash = $found
            & git -C $repo diff --quiet HEAD
            if ($LASTEXITCODE -eq 1) { $dirty = ".dirty." + $now.ToString("HHmm") }
        }
    } catch { }
    return $now.ToString("yyyyMMdd") + "." + $hash + $dirty
}

function Get-ProductVersion {
    $header = Get-Content (Join-Path $windowsRoot "Common\Version.h") -Raw
    if ($header -notmatch '#define MACISHTYPE_VERSION "(\d+\.\d+\.\d+)"') {
        throw "no version in Common\Version.h"
    }
    return $Matches[1]
}

# Windows Installer shows rich text only, so its license page gets the
# repository's license as that, each paragraph on one line the way the macOS
# package shows it. Anything outside ASCII goes in as a Unicode escape, which
# takes a signed 16-bit number.
function Write-LicenseRtf([string]$target) {
    $license = (Get-Content (Join-Path $windowsRoot "..\LICENSE") -Raw -Encoding UTF8).
        Replace("`r", "").Trim()
    $rtf = New-Object System.Text.StringBuilder
    [void]$rtf.Append("{\rtf1\ansi\deff0{\fonttbl{\f0\fnil Segoe UI;}}\f0\fs18 ")
    $separator = ""
    foreach ($paragraph in ($license -split "\n{2,}")) {
        [void]$rtf.Append($separator)
        $separator = "\par\par`r`n"
        foreach ($unit in ($paragraph -replace "\s*\n\s*", " ").ToCharArray()) {
            $code = [int]$unit
            if ($unit -eq "\" -or $unit -eq "{" -or $unit -eq "}") { [void]$rtf.Append("\$unit") }
            elseif ($code -lt 128) { [void]$rtf.Append($unit) }
            else {
                if ($code -gt 32767) { $code -= 65536 }
                [void]$rtf.Append("\u$code`?")
            }
        }
    }
    [void]$rtf.Append("}")
    Set-Content -Path $target -Value $rtf.ToString() -Encoding ascii
}

# wix.exe of the version the installer project builds with, out of the
# package the build restored.
function Find-Wix {
    $project = Get-Content (Join-Path $windowsRoot "MacishTypeInstaller\MacishTypeInstaller.wixproj") -Raw
    if ($project -notmatch 'Sdk="WixToolset\.Sdk/([^"]+)"') { throw "no WiX version in the installer project" }
    $packages = $env:NUGET_PACKAGES
    if (-not $packages) { $packages = Join-Path $env:USERPROFILE ".nuget\packages" }
    $toolDir = if ($hostArch -eq "ARM64") { "arm64" } else { "x64" }
    $wix = Join-Path $packages "wixtoolset.sdk\$($Matches[1])\tools\net472\$toolDir\wix.exe"
    if (-not (Test-Path $wix)) { throw "wix.exe is not at $wix" }
    return $wix
}

function Invoke-Package {
    Resolve-BuiltInEngines
    $stamp = Get-VersionStamp
    $version = Get-ProductVersion
    Invoke-ExternalResources "--prepare"
    # Each native build chains the x86 TIP's, so that takes the stamp too.
    foreach ($name in @("x64", "ARM64")) {
        Invoke-Build "Release" -SkipResources -BuildPlatform $name `
            -Properties @("MacishTypeVersionStamp=$stamp")
    }
    Invoke-EngineSetup

    $packageRoot = Join-Path $windowsRoot "build\package"
    $stage = Join-Path $packageRoot "stage"
    Remove-EngineTree $stage
    New-Item -ItemType Directory -Force $stage | Out-Null
    $license = Join-Path $stage "License.rtf"
    Write-LicenseRtf $license
    # Both languages are built from one product code: the transform between
    # them would otherwise turn one product into another.
    $properties = @("MacishTypeVersionStamp=$stamp", "ProductVersion=$version",
                    "ProductCode={$([guid]::NewGuid().ToString().ToUpper())}",
                    "LicenseRtf=$license")
    if ($BuiltInEngines.Count -gt 0) {
        $engines = Join-Path $stage "engines"
        foreach ($name in $BuiltInEngines) {
            Copy-EngineFolder (Join-Path $engineSources $name) (Join-Path $engines $name)
        }
        $properties += "EnginesStage=$engines"
    }
    if ($TestHooks) { $properties += "TestHooks=true" }
    Invoke-Build "Release" "MacishTypeInstaller\MacishTypeInstaller.wixproj" -SkipResources `
        -BuildPlatform "x64" -Properties $properties -Restore

    # Named and placed like the macOS package: beside the platform's sources.
    $name = "MacishType-v$version-" + ($stamp -replace '^(\d+)\.', '$1-')
    if ($TestHooks) { $name += "-test" }
    if ($BuiltInEngines.Count -gt 0) { $name += ".with-engines" }
    $package = Join-Path $windowsRoot "$name.msi"
    & (Join-Path $windowsRoot "Scripts\EmbedLanguageTransform.ps1") `
        -BasePackage (Join-Path $packageRoot "Release\en-US\MacishTypeInstaller.msi") `
        -LocalizedPackage (Join-Path $packageRoot "Release\zh-TW\MacishTypeInstaller.msi") `
        -Language 1028 -Output $package -Wix (Find-Wix)
    Write-Host "package: $package"
    if ($BuiltInEngines.Count -eq 0) { Write-Host "no built-in engines in it" }
    else { Write-Host "built-in engines: $($BuiltInEngines -join ', ')" }
}

switch ($Target) {
    "build" {
        Invoke-Build
    }
    "release" {
        Invoke-Build "Release"
    }
    "package" {
        Invoke-Package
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
        Invoke-DebugCycle $false
    }
    "debug-register" {
        Invoke-DebugCycle $true
    }
    "debug-remove" {
        Assert-DevelopmentOnly
        # The task and the logon start first, so the system starts no host
        # while the rest is taken away. An application that still has the
        # TIP loaded can start one after Uninstall-Tip stops the host, and
        # bin then stays, as reported below.
        Unregister-HostTask
        Unregister-LogonStart
        Uninstall-Tip
        Remove-InstalledKeyboard
        # The built-in engines go first, a link among them by itself: the
        # recursive delete below would follow it in Windows PowerShell. When
        # they cannot all go, bin stays, and says so below.
        try {
            Remove-EngineTree $builtInDir
            Remove-Item -Recurse -Force $binDir -ErrorAction SilentlyContinue
        } catch {
            Write-Host "cannot remove the built-in engines: $_"
        }
        Write-Host "unregistered and host stopped"
        # Applications that loaded the TIP keep its image mapped until they are
        # reopened, which leaves the renamed copies behind. Everything that
        # makes the input method reachable is gone either way.
        if (Test-Path $binDir) {
            Write-Host "service dir kept: $binDir is still in use"
        } else {
            Write-Host "service dir removed"
        }
        $left = Get-TipRegistration
        if ($left) {
            Write-Host "still registered from $left, which is gone; the next install replaces it"
        }
    }
    "install" {
        Write-Host "not implemented yet (reserved for the release install; use $usage debug)"
        exit 1
    }
    "restart" {
        Assert-DevelopmentOnly
        Restart-HostProcess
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
    "test-contract" {
        # The solution build excludes the CLI; build it here.
        Invoke-Build "Debug" "Imported\JsHostCli\JsHostCli.vcxproj" -SkipResources
        & python (Join-Path $windowsRoot "..\jshost\tests\RunContractTests.py") `
            --cli (Join-Path $outDir "JsHostCli.exe")
        if ($LASTEXITCODE -ne 0) { throw "contract tests failed" }
    }
    "test-host" {
        # The solution build excludes the tests; build them here.
        Invoke-Build "Debug" "MacishTypeHostTests\MacishTypeHostTests.vcxproj" -SkipResources
        & (Join-Path $outDir "MacishTypeHostTests.exe")
        if ($LASTEXITCODE -ne 0) { throw "host unit tests failed" }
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
        # The usage lines are picked out of the header comment by shape, so
        # edits there never desync the help. Same-width prefix replacement
        # keeps the description column aligned.
        $prefix = $usage.PadRight(".\make.ps1".Length)
        Write-Host "MacishType (Windows) - Available Commands:"
        Write-Host ""
        Get-Content $PSCommandPath |
            Where-Object { $_ -match '^#   \.\\make\.ps1 ' } |
            ForEach-Object { ($_ -replace "^# ?", "") -replace [regex]::Escape(".\make.ps1"), $prefix }
        Write-Host ""
        Write-Host "Quick Start:"
        Write-Host "  $usage debug"
        Write-Host "  Then pick MacishType from the input switcher (Win+Space)"
    }
}
