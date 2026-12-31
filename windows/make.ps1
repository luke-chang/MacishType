# Make-style dev task runner for the Windows platform (no external make
# dependency), mirroring the fcitx5 Makefile's workflow. Run from windows\:
#
#   .\make.ps1 prepare           Sync external resources to lock state (incremental; auto-run by builds)
#   .\make.ps1 update-resources  Bump pinned upstream SHAs in lock and re-prepare
#   .\make.ps1 build             Build Debug version (host architecture)
#   .\make.ps1 test-contract     Build JsHostCli and run the jshost contract tests
#   .\make.ps1 test-host         Build and run the host's unit tests
#   .\make.ps1 debug             Build, deploy, register when stale, and restart the host
#   .\make.ps1 debug-register    Same as debug, forcing a re-register (unregister + register)
#   .\make.ps1 debug-remove      Unregister, stop the host, and delete the service dir
#   .\make.ps1 restart           Restart the host process
#   .\make.ps1 release           Build Release version (host architecture)
#   .\make.ps1 install-engines   Install engines from ..\engines\ as copies or junctions
#   .\make.ps1 uninstall-engines Remove engines from %LOCALAPPDATA% (junctions leave their source)
#   .\make.ps1 install           Production install into Program Files (elevated), as the package does
#   .\make.ps1 uninstall         Remove the production install and this user's settings (elevated)
#   .\make.ps1 package           Build the installer package (Release, every architecture)
#   .\make.ps1 clean             Clean build artifacts
#   .\make.ps1 clean-resources   Remove downloaded external resources and cache/stamp
#   .\make.ps1 log               Follow the live log at every level (starts a trace session)
#   .\make.ps1 log-history       Show recent log history (notice and above; no elevation)
#   .\make.ps1 preview           Build and run CandidateWindow preview app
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
# user has the input method. debug-remove takes both away, and puts back
# the system's Ctrl+Shift where the settings app turned it off.
#
# install builds the Release binaries of the host architecture and lays them
# out in Program Files as the package does: the same registrations, the task
# for every user and the start at every logon (HKLM Run), but no Start menu
# entry. -BuiltInEngines works as for debug. Before it elevates, it asks
# what the package's pages ask, in the package's words: adding the input
# method to this user's keyboard list, making it the default, restarting
# File Explorer, and which built-in engines to turn on. With no console to
# answer on, it does only what -AddKeyboard, -SetDefault, -RestartExplorer
# and -EnableEngines ('-EnableEngines array30', or 'all' for every built-in
# one) say, and leaves the engines not named as they are. uninstall takes
# all of it away, puts back what those options and the settings app changed
# and deletes this user's MacishType settings; the files in
# %LOCALAPPDATA%\MacishType stay.
#
# install-engines puts engines from the repo's engines\ in this user's
# engines folder, %LOCALAPPDATA%\MacishType\engines, which every install
# reads and the host watches: each as a copy, or as a junction to its
# source folder, through which edits reach the host as they are saved. It
# asks which ones and how; -Engines names them instead ('-Engines
# array30,example', or 'all'), copied unless -Junction says otherwise, and
# then nothing is asked. uninstall-engines removes what it is asked to, or
# what -Engines names, from that folder; a junction goes by itself, leaving
# its source folder. Neither needs an install in place, nor touches the
# built-in engines.
#
# The development install, the package and install register the same text
# service, so only one of them can be in place at a time: debug,
# debug-register, debug-remove, restart, install and uninstall refuse while
# another one is, and say what to remove first.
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
                 "package", "install", "uninstall", "install-engines",
                 "uninstall-engines", "clean", "clean-resources",
                 "log", "log-history", "preview", "test-contract", "test-host")]
    [string]$Target = "help",
    [ValidateSet("x64", "ARM64")]
    [string]$Platform,
    [string[]]$BuiltInEngines = @(),
    [string[]]$Engines = @(),
    [switch]$Junction,
    [switch]$TestHooks,
    [switch]$AddKeyboard,
    [switch]$SetDefault,
    [switch]$RestartExplorer,
    [string[]]$EnableEngines = @(),
    # The machine-wide part of install or uninstall, which they start
    # elevated themselves.
    [ValidateSet("", "Machine")]
    [string]$Phase = ""
)

$ErrorActionPreference = "Stop"
# Started with -File, a comma list arrives as one string.
function Split-Names([string[]]$names) {
    return @($names | ForEach-Object { $_ -split "," } |
             ForEach-Object { $_.Trim() } | Where-Object { $_ })
}
$BuiltInEngines = @(Split-Names $BuiltInEngines)
$Engines = @(Split-Names $Engines)
$EnableEngines = @(Split-Names $EnableEngines)
if ($EnableEngines.Count -gt 0 -and $Target -ne "install") {
    throw "-EnableEngines goes with install"
}
# -Engines and -BuiltInEngines are easily mixed up, and a target that ignored
# the other one would install nothing of what was named. Without -Engines, the
# engine targets ask.
if ($Target -eq "install-engines" -or $Target -eq "uninstall-engines") {
    if ($BuiltInEngines.Count -gt 0) { throw "$Target takes -Engines, not -BuiltInEngines" }
    if ($Junction -and $Target -eq "uninstall-engines") { throw "-Junction goes with install-engines" }
    if ($Engines.Count -eq 0 -and [Console]::IsInputRedirected) {
        throw "$Target needs a console to ask which engines; -Engines names them instead"
    }
} elseif ($Engines.Count -gt 0 -or $Junction) {
    throw "-Engines and -Junction go with install-engines and uninstall-engines; -BuiltInEngines names built-in engines"
}
$windowsRoot = $PSScriptRoot
# The machine's architecture, which the platform defaults to;
# $env:PROCESSOR_ARCHITECTURE reports the shell's own, which differs in a
# 32-bit or emulated shell.
$sysEnv = "HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment"
$hostArch = (Get-ItemProperty $sysEnv).PROCESSOR_ARCHITECTURE
if (-not $Platform) {
    $Platform = if ($hostArch -eq "ARM64") { "ARM64" } else { "x64" }
}
# install and uninstall work on a Release build laid out in Program Files,
# as the package lays it out; every other target on the development install.
# What differs between the two is picked here and below, once.
$programFilesLayout = $Target -eq "install" -or $Target -eq "uninstall"
$installConfiguration = if ($programFilesLayout) { "Release" } else { "Debug" }
$outDir = Join-Path $windowsRoot "build\$Platform\$installConfiguration"
# The Arm64X TIP lands under the Arm64EC configuration it is linked
# from; everything else comes from the plain platform directory.
$tipOutDir = $outDir
if ($Platform -eq "ARM64") {
    $tipOutDir = Join-Path $windowsRoot "build\ARM64EC\$installConfiguration"
}
# The TIP project chains an x86 copy off every native build, because
# 32-bit applications cannot load the native one.
$x86TipOutDir = Join-Path $windowsRoot "build\Win32\$installConfiguration"
# Written by Write-QuickJsLicense for the installs and the package to carry.
$quickJsLicense = Join-Path $windowsRoot "build\licenses\quickjs-ng.LICENSE.txt"
$dataDir = Join-Path $env:LOCALAPPDATA "MacishType"
$developmentDir = Join-Path $dataDir "bin"
# ProgramW6432 names the 64-bit Program Files whatever this shell's bitness.
$programFilesDir = if ($env:ProgramW6432) { Join-Path $env:ProgramW6432 "MacishType" }
if ($programFilesLayout -and -not $programFilesDir) {
    throw "ProgramW6432 is not set, so Program Files cannot be found"
}
$binDir = if ($programFilesLayout) { $programFilesDir } else { $developmentDir }
# What this run renames an image it replaces to, so that Install-Tip finds
# the TIP it replaced: a token like the package's, which no copy an earlier
# run left behind can carry.
$asideSuffix = ".locked-" + [guid]::NewGuid().ToString().ToUpperInvariant()
$installedTip = Join-Path $binDir "MacishTypeTip.dll"
$installedTipX86 = Join-Path $binDir "MacishTypeTip.x86.dll"
$installedHost = Join-Path $binDir "MacishTypeHost.exe"
# Mirrors c_HostRequestMessage in Common\HostRequest.h: the line a
# TIP that cannot start the host itself writes to the event log, and what
# the task below is triggered by.
$c_HostRequestMessage = "host requested"
# Mirrors EnginesDirectory(EngineLayer::BuiltIn): beside the executables.
$builtInDir = Join-Path $binDir "engines"
# Mirrors EnginesDirectory(EngineLayer::User), the same for every install.
$userEnginesDir = Join-Path $dataDir "engines"
$engineSources = Join-Path $windowsRoot "..\engines"
# The names -BuiltInEngines takes: the engine ids BUILT_IN_ENGINES takes on
# macOS and fcitx5, since an engine in engines\ is for every platform.
$c_EngineIdPattern = '^[A-Za-z0-9_-]+$'
# What an engine folder in the repo holds for its development only, at any
# depth; the same patterns macos/Scripts/StageEngineResources.py and
# fcitx5/CMakeLists.txt leave out.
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
$sourceManifest = Join-Path $windowsRoot "MacishType.man"
$installedManifest = Join-Path $binDir "MacishType.man"
$eventChannel = ([xml](Get-Content $sourceManifest)).instrumentationManifest.
    instrumentation.events.provider.channels.channel.name
if (-not $eventChannel) { throw "no channel declared in $sourceManifest" }
$eventLogFile = Join-Path $env:SystemRoot `
    ("System32\winevt\Logs\" + $eventChannel.Replace("/", "%4") + ".evtx")
$externalResources = Join-Path $windowsRoot "..\scripts\ExternalResources.py"
$wevtutil = Join-Path $env:SystemRoot "System32\wevtutil.exe"
$nativeRegsvr = Join-Path $env:SystemRoot "System32\regsvr32.exe"
$wowRegsvr = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"
if ($programFilesLayout) {
    # Mirror c_TaskName and TaskXml in MacishTypeInstallerActions\HostTask.cpp
    # and the LogonStart component in MacishTypeInstaller\Package.wxs: one
    # task for every user, started for whoever asks.
    $c_HostTaskName = "MacishType Host"
    $hostTaskPrincipal = "<Principal id=`"Users`"><GroupId>S-1-5-32-545</GroupId>" +
                         "<RunLevel>LeastPrivilege</RunLevel></Principal>"
    $hostTaskContext = "Users"
    $hostTaskRequester = ""
    $c_RunKey = "HKLM:\Software\Microsoft\Windows\CurrentVersion\Run"
    $c_RunValueName = "MacishTypeHost"
    # Program Files grants both reads below already. The package registers on
    # every install, keeping no stamp, and carries no symbols.
    $binDirReaders = @()
    $registeredStamp = $null
    $copySymbols = $false
} else {
    # A task of this user's own, which takes no elevation.
    $sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $c_HostTaskName = "MacishType Host (development)"
    $hostTaskPrincipal = "<Principal id=`"Author`"><UserId>$sid</UserId>" +
                         "<LogonType>InteractiveToken</LogonType>" +
                         "<RunLevel>LeastPrivilege</RunLevel></Principal>"
    $hostTaskContext = "Author"
    $hostTaskRequester = " and Security[@UserID='$sid']"
    $c_RunKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
    $c_RunValueName = "MacishType (development)"
    # Access the service dir hands out, granted and compared by SID because
    # account names localize with the OS language. AppContainer hosts like
    # Edge load the TIP from here, so they need execute; the event log service
    # only reads the event manifest resources out of the host exe. Without the
    # latter the publisher metadata is unreadable, and the service reaches
    # into a user profile at all only because it holds
    # SeChangeNotifyPrivilege, which skips the checks on the directories
    # above. Granting its own service SID rather than LOCAL SERVICE keeps
    # every other service hosted there out; service SIDs are derived from the
    # service name, so this one is the same on every machine.
    $binDirReaders = @(
        @{ Sid = "S-1-15-2-1"; Rights = "(OI)(CI)(RX)" },
        @{ Sid = "S-1-5-80-880578595-1860270145-482643319-2788375705-1540778122"
           Rights = "(OI)(CI)(R)" }
    )
    $registeredStamp = Join-Path $binDir "registered.stamp"
    $copySymbols = $true
}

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
function Invoke-Build([string]$configuration = $installConfiguration,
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

# The vcpkg port's copyright appends the whole of libunicode-table.h for the
# Unicode notice in a comment at its top. The license installed keeps the
# sections up to that file's heading, then only the notice, line endings
# as they are.
function Write-QuickJsLicense([string]$buildPlatform) {
    $triplet = $buildPlatform.ToLowerInvariant() + "-windows-static"
    $source = Join-Path $windowsRoot "vcpkg_installed\$triplet\$triplet\share\quickjs-ng\copyright"
    $match = [regex]::Match([System.IO.File]::ReadAllText($source),
        '(?s)\A(.*?libunicode-table\.h:\s*).*?/\*\s*(UNICODE LICENSE V3.*?\n)\s*\*/')
    if (-not $match.Success) { throw "no Unicode notice in $source" }
    New-Item -ItemType Directory -Force (Split-Path $quickJsLicense) | Out-Null
    [System.IO.File]::WriteAllText($quickJsLicense,
        $match.Groups[1].Value + $match.Groups[2].Value)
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
    Assert-InstallSources
    New-Item -ItemType Directory -Force $binDir | Out-Null
    Get-ChildItem "$binDir\*.locked-*" -ErrorAction SilentlyContinue |
        ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
    $updated = @()
    foreach ($item in Get-InstalledPayload) {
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
        if ($copySymbols -and (Test-Path $pdb)) { Copy-Item $pdb $binDir -Force }
        Write-Host "$name updated ($binDir)"
        $updated += $name
    }
    # No rename trick for the runtime scripts and tables: they are read once
    # and closed, never image-mapped like the binaries above.
    foreach ($item in Get-InstalledResources) {
        $source = Join-Path $item.From $item.Name
        $installed = Join-Path $item.To $item.As
        if (Test-SameFile $installed $source) {
            Write-Host "$($item.As) is unchanged"
            continue
        }
        New-Item -ItemType Directory -Force $item.To | Out-Null
        Copy-Item $source $installed -Force
        Write-Host "$($item.As) updated ($($item.To))"
    }
    return $updated
}

# The images Update-InstalledBinaries puts in place, each from where its
# build leaves it, the host first (mirrors c_Images in
# MacishTypeInstallerActions\Images.cpp), and the event manifest.
function Get-InstalledPayload {
    return @(
        @{ Name = "MacishTypeHost.exe";     From = $outDir },
        @{ Name = "MacishTypeTip.dll";      From = $tipOutDir },
        @{ Name = "MacishTypeTip.x86.dll";  From = $x86TipOutDir },
        @{ Name = "MacishTypeSettings.exe"; From = $outDir },
        @{ Name = "MacishTypeLookup.exe";   From = $outDir },
        @{ Name = "MacishType.man";         From = $windowsRoot }
    )
}

# The other files it puts in place, each under the name As gives it.
function Get-InstalledResources {
    $resources = @(
        @{ Name = "globals.js";  From = (Join-Path $windowsRoot "..\shared\js"); To = (Join-Path $binDir "js") },
        @{ Name = "hostglue.js"; From = (Join-Path $windowsRoot "..\jshost\js"); To = (Join-Path $binDir "js") }
    )
    $tables = Join-Path $windowsRoot "..\tables"
    foreach ($name in @("AssociatedDictionary.zh-Hant.txt",
                        "SymbolNames.zh-Hant.txt",
                        "WordFrequency.zh-Hant.txt")) {
        $resources += @{ Name = $name; From = $tables; To = (Join-Path $binDir "tables"); Prepared = $true }
    }
    # The licenses the package installs, under the names it gives them, which
    # the settings app's About page opens.
    $licenses = Join-Path $binDir "licenses"
    $resources += @(
        @{ Name = "LICENSE"; From = (Join-Path $windowsRoot ".."); To = $licenses; As = "MacishType.LICENSE.txt" },
        @{ Name = "McBopomofo.LICENSE.txt"; From = $tables; To = $licenses; Prepared = $true },
        @{ Name = "CLDR.LICENSE.txt"; From = $tables; To = $licenses; Prepared = $true },
        @{ Name = (Split-Path -Leaf $quickJsLicense); From = (Split-Path $quickJsLicense); To = $licenses }
    )
    foreach ($item in $resources) {
        if (-not $item.As) { $item.As = $item.Name }
    }
    return $resources
}

# Fails before anything is put in place when a file to install is missing.
function Assert-InstallSources {
    foreach ($item in @(Get-InstalledPayload) + @(Get-InstalledResources)) {
        if (Test-Path -LiteralPath (Join-Path $item.From $item.Name)) { continue }
        # Builds prepare the tables, so a missing one is not a first run.
        if ($item.Prepared) { throw "$($item.Name) is missing; run '$usage prepare'" }
        throw "$($item.Name) is missing from $($item.From)"
    }
}

# The folders in engines\ carrying a manifest under an engine id.
function Get-RepoEngineFolders {
    return @(Get-ChildItem -LiteralPath $engineSources -Directory -Force |
        Where-Object { $_.Name -cmatch $c_EngineIdPattern -and
                       (Test-Path -LiteralPath (Join-Path $_.FullName "manifest.json")) })
}

# Turns 'all' into every engine in engines\, as BUILT_IN_ENGINES=all does on
# macOS and fcitx5, then fails before anything is built when a name is no
# engine id or has no engine in the repo. Names match as they do there, case
# included: the folder name becomes the engine's id, and only listing the
# folder gives it in its own case. `parameter` is what the names came in.
function Resolve-RepoEngines([string[]]$names, [string]$parameter) {
    $found = @(Get-RepoEngineFolders | ForEach-Object { $_.Name })
    if ($names.Count -eq 1 -and $names[0] -eq "all") {
        Write-Host "$parameter all: $($found -join ', ')"
        return $found
    }
    foreach ($name in $names) {
        if ($name -cnotmatch $c_EngineIdPattern) {
            throw "'$name' is not a valid engine id (want [A-Za-z0-9_-])"
        }
        if ($found -cnotcontains $name) {
            throw "no engine named '$name' in $engineSources"
        }
    }
    return $names
}

function Resolve-BuiltInEngines {
    $script:BuiltInEngines = @(Resolve-RepoEngines $BuiltInEngines "BuiltInEngines" |
        Select-Object -Unique)
}

function Resolve-EnableEngines {
    if ($EnableEngines.Count -eq 1 -and $EnableEngines[0] -eq "all") {
        $script:EnableEngines = $BuiltInEngines
    }
    foreach ($name in $EnableEngines) {
        if ($BuiltInEngines -cnotcontains $name) {
            throw "-EnableEngines names '$name', which -BuiltInEngines does not"
        }
    }
}

# Removes `path` when it is there, a link to a folder by itself at any
# depth, `path` included: deleting one recursively in Windows PowerShell
# deletes what it leads to.
function Remove-Tree([string]$path) {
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
        ForEach-Object { Remove-Tree $_.FullName }
    Remove-Item -LiteralPath $path -Force
}

function Test-EngineDevFile([string]$name) {
    return [bool]($c_EngineDevFiles | Where-Object { $name -like $_ })
}

# Copies the engine folder `source` into `target`, leaving out what
# $c_EngineDevFiles names.
function Copy-EngineFolder([string]$source, [string]$target) {
    New-Item -ItemType Directory -Force $target | Out-Null
    foreach ($item in Get-ChildItem -LiteralPath $source -Force) {
        $name = $item.Name
        if (Test-EngineDevFile $name) { continue }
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
# as macOS and fcitx5 run it. It runs before anything is deployed, so a
# failure leaves the installed engines as they were.
function Invoke-EngineSetup([string[]]$names) {
    foreach ($name in $names) {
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
    Remove-Tree $builtInDir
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

# The manifest's `name`, which is either a string or a locale map, read in
# `language`, else in English; "" when the manifest does not read.
function Get-EngineDisplayName([string]$manifest, [string]$language = "en") {
    try {
        $name = (Get-Content -LiteralPath $manifest -Raw -Encoding UTF8 | ConvertFrom-Json).name
    } catch {
        return ""
    }
    if ($name -is [string]) { return $name }
    if ($name -is [System.Management.Automation.PSCustomObject]) {
        $locales = @($name.PSObject.Properties | ForEach-Object { $_.Name } | Sort-Object)
        foreach ($locale in @($language, "en") + $locales) {
            if ($name.$locale -is [string]) { return $name.$locale }
        }
    }
    return ""
}

# The engines in engines\, each with its folder and what it is called.
function Get-RepoEngines {
    return @(Get-RepoEngineFolders | ForEach-Object {
        @{ Id = $_.Name; Source = $_.FullName
           Name = (Get-EngineDisplayName (Join-Path $_.FullName "manifest.json")) }
    })
}

# How `item`, at an engine's place in this user's engines folder, holds it:
# "copy", or the kind of link, "junction" or "symlink"; "" for nothing there,
# or a file.
function Get-EngineForm($item) {
    if (-not $item) { return "" }
    if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        if ($item.LinkType -eq "SymbolicLink") { return "symlink" }
        return "junction"
    }
    if ($item.PSIsContainer) { return "copy" }
    return ""
}

# Where the link `item` leads, in full: a symlink's target can be relative to
# the folder the link is in. Windows PowerShell gives the target as a list,
# pwsh as a string.
function Get-LinkTarget($item) {
    $linkTarget = @($item.Target)[0]
    if (-not $linkTarget -or [System.IO.Path]::IsPathRooted($linkTarget)) { return $linkTarget }
    return [System.IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $item.FullName) $linkTarget))
}

# A name in this user's engines folder for an engine folder on its way in or
# out: hidden, so the host passes over it, and new each time, so that a folder
# an earlier run had to leave there is never taken for this run's.
function Get-HiddenEngineName([string]$id, [string]$purpose) {
    return ".$id.$purpose-" + [guid]::NewGuid().ToString("N")
}

# What this user's engines folder serves, engines from elsewhere too: every
# folder in it, links included, but the hidden ones the host passes over,
# where installing stages its work.
function Get-UserEngineEntries {
    if (-not (Test-Path -LiteralPath $userEnginesDir -PathType Container)) { return @() }
    return @(Get-ChildItem -LiteralPath $userEnginesDir -Directory -Force |
        Where-Object { -not $_.Name.StartsWith(".") } | Sort-Object Name |
        ForEach-Object {
            $form = Get-EngineForm $_
            $linkTarget = if ($form -ne "copy") { Get-LinkTarget $_ }
            @{ Id = $_.Name; Path = $_.FullName; Form = $form; Target = $linkTarget
               Name = (Get-EngineDisplayName (Join-Path $_.FullName "manifest.json")) }
        })
}

function Format-EngineForm($entry) {
    if ($entry.Form -eq "copy") { return "copy" }
    return "$($entry.Form) -> $($entry.Target)"
}

# The built-in engine folder of either layout that holds an engine named
# `name`. The host lists it beside the user's engine of that name, as a
# second engine.
function Find-BuiltInEngine([string]$name) {
    foreach ($directory in @($developmentDir, $programFilesDir)) {
        if (-not $directory) { continue }
        $folder = Join-Path $directory "engines\$name"
        if (Test-Path -LiteralPath $folder -PathType Container) { return $folder }
    }
    return $null
}

# Whether the setup.py the engine folder `source` ships finds what it
# generates current; an engine without one generates nothing.
function Test-EngineSetupCurrent([string]$source) {
    $setup = Join-Path $source "setup.py"
    if (-not (Test-Path -LiteralPath $setup)) { return $true }
    # Windows PowerShell turns redirected native stderr into a terminating
    # error under Stop.
    $ErrorActionPreference = "Continue"
    Push-Location -LiteralPath $source
    try { & python $setup --check 2>&1 | Out-Null }
    finally { Pop-Location }
    return $LASTEXITCODE -eq 0
}

# Relative path -> every file Copy-EngineFolder carries out of `root`.
function Get-EngineFiles([string]$root, [string]$prefix = "", [hashtable]$found = @{}) {
    foreach ($item in Get-ChildItem -LiteralPath $root -Force) {
        if (Test-EngineDevFile $item.Name) { continue }
        $relative = $prefix + $item.Name
        if ($item.PSIsContainer) {
            [void](Get-EngineFiles $item.FullName "$relative\" $found)
        } else {
            $found[$relative] = $item
        }
    }
    return $found
}

# Whether the copy `copy` holds what Copy-EngineFolder would make of `source`
# now, file for file.
function Test-EngineCopyCurrent([string]$copy, [string]$source) {
    $installed = Get-EngineFiles $copy
    $current = Get-EngineFiles $source
    if ($installed.Count -ne $current.Count) { return $false }
    foreach ($name in $current.Keys) {
        $file = $installed[$name]
        if (-not $file -or $file.Length -ne $current[$name].Length) { return $false }
        if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne
            (Get-FileHash -LiteralPath $current[$name].FullName).Hash) { return $false }
    }
    return $true
}

# Why `entry` in this user's engines folder, of the repo's `engine`, is out
# of date, or "" when it is current or not the repo's to judge: a link that
# leads elsewhere, or a name the repo has no engine under.
function Get-EngineStaleness($entry, $engine) {
    if (-not $engine) { return "" }
    if ($entry.Form -eq "copy") {
        if ((Test-EngineSetupCurrent $engine.Source) -and
            (Test-EngineCopyCurrent $entry.Path $engine.Source)) { return "" }
        return "outdated"
    }
    if (-not (Test-SameDirectory $entry.Target $engine.Source)) { return "" }
    if (Test-EngineSetupCurrent $engine.Source) { return "" }
    return "data tables outdated"
}

function Show-UserEngines($repoEngines) {
    $entries = @(Get-UserEngineEntries)
    Write-Host "Installed in $($userEnginesDir):"
    Write-Host ""
    if ($entries.Count -eq 0) {
        Write-Host "  (nothing yet)"
        Write-Host ""
        return
    }
    $width = ($entries | ForEach-Object { $_.Id.Length } | Measure-Object -Maximum).Maximum
    $anyOutdated = $false
    foreach ($entry in $entries) {
        $kind = Format-EngineForm $entry
        $engine = $repoEngines | Where-Object { $_.Id -eq $entry.Id } | Select-Object -First 1
        $reason = Get-EngineStaleness $entry $engine
        if ($reason) {
            $kind += "  ($reason)"
            $anyOutdated = $true
        }
        Write-Host ("  " + $entry.Id.PadRight($width) + "  " + $kind)
    }
    Write-Host ""
    if ($anyOutdated) {
        Write-Host "Reinstall an outdated engine below to update it."
        Write-Host ""
    }
}

# A numbered pick from `items`, each shown as its id, name and note.
function Read-EngineSelection($items, [string]$heading, [string]$verb) {
    $width = ($items | ForEach-Object { $_.Id.Length } | Measure-Object -Maximum).Maximum
    Write-Host "$($heading):"
    Write-Host ""
    for ($i = 0; $i -lt $items.Count; $i++) {
        $columns = @(("  $($i + 1)) " + $items[$i].Id.PadRight($width)),
                     $items[$i].Name, $items[$i].Note) | Where-Object { $_ }
        Write-Host ($columns -join "  ")
    }
    Write-Host ""
    :prompt while ($true) {
        $answer = (Read-Host "$verb which? (numbers, `"all`", empty to cancel)").Trim()
        if (-not $answer) { return @() }
        if ($answer -match '^(all|a)$') { return $items }
        $chosen = New-Object System.Collections.Generic.List[int]
        foreach ($token in ($answer -split '[ ,]+' | Where-Object { $_ })) {
            $number = 0
            if ($token -notmatch '^\d+$' -or -not [int]::TryParse($token, [ref]$number) -or
                $number -lt 1 -or $number -gt $items.Count) {
                Write-Host "  `"$token`" is not one of the numbers above."
                continue prompt
            }
            if (-not $chosen.Contains($number - 1)) { $chosen.Add($number - 1) }
        }
        if ($chosen.Count -gt 0) { return @($chosen | ForEach-Object { $items[$_] }) }
    }
}

# A copy is self-contained; through a junction, edits to the source folder
# reach the host as they are saved.
function Read-EngineInstallForm([string]$default) {
    while ($true) {
        $answer = (Read-Host "Install as [c]opy or [j]unction? (default $default)").Trim()
        if (-not $answer) { return $default }
        if ($answer -match '^(c|copy)$') { return "copy" }
        if ($answer -match '^(j|junction)$') { return "junction" }
        Write-Host '  Answer "c" or "j".'
    }
}

# Deletes a folder this run hid from the host; one that cannot go now stays
# hidden, and is named.
function Remove-HiddenEngineFolder([string]$path) {
    try { Remove-Tree $path }
    catch { Write-Host "  left behind, hidden from the host: $path" }
}

# Puts the repo's `engine` in this user's engines folder as `form`, a copy or
# a junction to its source folder, asking what needs confirming when `ask`
# says it can, and throws when it cannot be installed. The new folder is
# staged under a hidden name, then swapped in by two renames: a folder
# missing, or deleted halfway, would be what the host takes for the engine
# removed, and the host forgets a removed engine's settings. What the swap
# moved aside goes back when it cannot finish, Ctrl+C included. A copy takes
# the _storage of the copy it replaces along; behind a link, the storage
# belongs to the folder linked to and stays there.
function Install-UserEngine($engine, [string]$form, [bool]$ask) {
    $enginePath = Join-Path $userEnginesDir $engine.Id
    $existing = Get-Item -LiteralPath $enginePath -Force -ErrorAction SilentlyContinue
    if ($existing -and -not $existing.PSIsContainer) {
        throw "$enginePath is a file, not an engine folder; move it away first"
    }
    $existingForm = Get-EngineForm $existing
    $linked = $existingForm -in "junction", "symlink"
    $storage = Join-Path $enginePath "_storage"
    $keptStorage = $existingForm -eq "copy" -and (Test-Path -LiteralPath $storage -PathType Container)
    if ($form -eq "junction") {
        if ($linked -and (Test-SameDirectory (Get-LinkTarget $existing) $engine.Source)) {
            # The link serves the source folder, so setup is the whole update.
            Invoke-EngineSetup @($engine.Id)
            Write-Host "  already a $existingForm to the source folder"
            return
        }
        if ($keptStorage) {
            Write-Host "  Replacing the copy with a junction discards its _storage\, the engine's own data."
            if (-not $ask) { throw "not replaced: that takes confirming on a console" }
            if (-not (Read-YesNo "  Continue?" $false)) {
                Write-Host "  skipped"
                return
            }
            $keptStorage = $false
        }
    } elseif ($linked) {
        Write-Host ("  replacing the $existingForm with a copy: later source edits stop reaching the host," +
                    " and the engine's _storage\ stays in its source folder")
    }
    Invoke-EngineSetup @($engine.Id)
    New-Item -ItemType Directory -Force $userEnginesDir | Out-Null
    $staging = Join-Path $userEnginesDir (Get-HiddenEngineName $engine.Id "new")
    $aside = Get-HiddenEngineName $engine.Id "old"
    $asidePath = Join-Path $userEnginesDir $aside
    $placed = $false
    try {
        if ($form -eq "junction") {
            New-Item -ItemType Junction -Path $staging -Target $engine.Source | Out-Null
        } else {
            Copy-EngineFolder $engine.Source $staging
            if ($keptStorage) {
                Copy-Item -LiteralPath $storage (Join-Path $staging "_storage") -Recurse
            }
        }
        if ($existing) { Rename-Item -LiteralPath $enginePath -NewName $aside }
        Rename-Item -LiteralPath $staging -NewName $engine.Id
        $placed = $true
    } finally {
        if (-not $placed -and $existing -and
            (Get-Item -LiteralPath $asidePath -Force -ErrorAction SilentlyContinue)) {
            try { Rename-Item -LiteralPath $asidePath -NewName $existing.Name }
            catch { Write-Host "  the engine as it was is at $asidePath; rename it back to $($existing.Name)" }
        }
        Remove-HiddenEngineFolder $staging
    }
    Remove-HiddenEngineFolder $asidePath
    if ($form -eq "junction") { Write-Host "  installed: $enginePath -> $($engine.Source)" }
    else { Write-Host "  installed: $enginePath" }
}

# Whether this user has the engine `id` turned on: the host takes one from
# either engine folder as off unless enabled is 1.
function Test-EngineEnabled([string]$id) {
    $enabled = (Get-ItemProperty -LiteralPath "HKCU:\Software\MacishType\Engines\$id" `
        -Name enabled -ErrorAction SilentlyContinue).enabled
    return $enabled -is [int] -and $enabled -eq 1
}

# As WriteEngineEnabled in MacishTypeHost\SettingsStore.cpp stores it for an
# engine of either folder: off is no value at all.
function Set-EngineEnabled([string]$id, [bool]$on) {
    $path = "Software\MacishType\Engines\$id"
    $user = [Microsoft.Win32.Registry]::CurrentUser
    $key = if ($on) { $user.CreateSubKey($path) } else { $user.OpenSubKey($path, $true) }
    if (-not $key) { return }
    try {
        if ($on) { $key.SetValue("enabled", 1, [Microsoft.Win32.RegistryValueKind]::DWord) }
        else { $key.DeleteValue("enabled", $false) }
    } finally {
        $key.Close()
    }
}

# Which of the engines `names`, whose ids start with `prefix`, are off.
function Write-EnginesOff([string]$prefix, [string[]]$names) {
    $off = @($names | Where-Object { -not (Test-EngineEnabled "$prefix$_") })
    if ($off.Count -gt 0) {
        Write-Host ""
        Write-Host "Off until turned on in the settings app: $($off -join ', ')"
    }
}

# With -Engines nothing is asked: a reinstall goes ahead, as naming the
# engine asks for it, and only a copy's storage, which a junction would
# discard, stops one.
function Invoke-InstallEngines {
    $ask = $Engines.Count -eq 0
    $repoEngines = @(Get-RepoEngines)
    if ($repoEngines.Count -eq 0) { throw "no engine folder with a manifest.json in $engineSources" }
    foreach ($engine in $repoEngines) { $engine.BuiltIn = Find-BuiltInEngine $engine.Id }
    if ($ask) {
        foreach ($engine in $repoEngines) {
            $engine.Installed = Get-EngineForm (Get-Item -LiteralPath (Join-Path $userEnginesDir $engine.Id) `
                -Force -ErrorAction SilentlyContinue)
            $notes = @()
            if ($engine.Installed) { $notes += "installed ($($engine.Installed))" }
            if ($engine.BuiltIn) { $notes += "built in too" }
            $engine.Note = $notes -join ", "
        }
        Show-UserEngines $repoEngines
        $sourceDir = (Get-Item -LiteralPath $engineSources).FullName
        $picked = @(Read-EngineSelection $repoEngines "Engines in $sourceDir" "Install")
        if ($picked.Count -eq 0) {
            Write-Host "Nothing selected."
            return
        }
        $selected = @()
        foreach ($engine in $picked) {
            if (-not $engine.Installed) {
                $selected += $engine
                continue
            }
            Write-Host "  $($engine.Id) is already installed as a $($engine.Installed):"
            Write-Host "  $(Join-Path $userEnginesDir $engine.Id)"
            if (Read-YesNo "  Reinstall?" $false) { $selected += $engine }
        }
        if ($selected.Count -eq 0) {
            Write-Host "Nothing to install."
            return
        }
        # A reinstall of links only keeps them links unless told otherwise, so
        # that updating one is not what turns it into a copy.
        $linksOnly = @($selected | Where-Object { $_.Installed -notin "junction", "symlink" }).Count -eq 0
        $form = if ($Junction) { "junction" }
                else { Read-EngineInstallForm $(if ($linksOnly) { "junction" } else { "copy" }) }
    } else {
        $names = @(Resolve-RepoEngines $Engines "Engines")
        $selected = @($repoEngines | Where-Object { $names -ccontains $_.Id })
        $form = if ($Junction) { "junction" } else { "copy" }
    }
    $failed = @()
    $installed = @()
    foreach ($engine in $selected) {
        Write-Host ""
        Write-Host "$($engine.Id):"
        if ($engine.BuiltIn) {
            Write-Host "  a built-in engine of that name stays beside it, listed apart: $($engine.BuiltIn)"
        }
        try {
            Install-UserEngine $engine $form $ask
            $installed += $engine.Id
        } catch {
            Write-Host "  $($_.Exception.Message)"
            $failed += $engine.Id
        }
    }
    Write-EnginesOff "js:" $installed
    if ($failed.Count -gt 0) { throw "not installed: $($failed -join ', ')" }
}

# Takes `entry` out of this user's engines folder: a link by itself, a copy
# under a hidden name first, so that the host sees it gone at once even when
# deleting it fails partway.
function Remove-UserEngine($entry) {
    if ($entry.Form -ne "copy") {
        Remove-Tree $entry.Path
        Write-Host "  removed $($entry.Path)"
        return
    }
    $aside = Get-HiddenEngineName $entry.Id "old"
    $asidePath = Join-Path $userEnginesDir $aside
    Rename-Item -LiteralPath $entry.Path -NewName $aside
    Write-Host "  removed $($entry.Path)"
    Remove-HiddenEngineFolder $asidePath
}

# With -Engines nothing is asked; the names match the folders as Windows
# matches file names, and 'all' takes every one.
function Invoke-UninstallEngines {
    $ask = $Engines.Count -eq 0
    $all = $Engines.Count -eq 1 -and $Engines[0] -eq "all"
    $entries = @(Get-UserEngineEntries)
    if (($ask -or $all) -and $entries.Count -eq 0) {
        Write-Host "Nothing installed in $userEnginesDir"
        return
    }
    if ($ask) {
        foreach ($entry in $entries) { $entry.Note = Format-EngineForm $entry }
        $selected = @(Read-EngineSelection $entries "Installed in $userEnginesDir" "Uninstall")
        if ($selected.Count -eq 0) {
            Write-Host "Nothing selected."
            return
        }
    } elseif ($all) {
        $selected = $entries
    } else {
        foreach ($name in $Engines) {
            if (-not ($entries | Where-Object { $_.Id -eq $name })) {
                throw "nothing named '$name' in $userEnginesDir"
            }
        }
        $selected = @($entries | Where-Object { $Engines -contains $_.Id })
    }
    Write-Host ""
    Write-Host "This removes:"
    foreach ($entry in $selected) {
        if ($entry.Form -ne "copy") {
            $what = "the $($entry.Form) only, never the folder it leads to"
        } elseif (Test-Path -LiteralPath (Join-Path $entry.Path "_storage") -PathType Container) {
            $what = "the copy, with its _storage\ (the engine's own data)"
        } else {
            $what = "the copy"
        }
        Write-Host "  $($entry.Id): $what"
    }
    Write-Host "The host forgets the settings of an engine whose folder is gone."
    if ($ask -and -not (Read-YesNo "Continue?" $false)) {
        Write-Host "Nothing removed."
        return
    }
    $failed = @()
    foreach ($entry in $selected) {
        try {
            Remove-UserEngine $entry
        } catch {
            Write-Host "  could not remove $($entry.Path): $($_.Exception.Message)"
            $failed += $entry.Id
        }
    }
    if ($failed.Count -gt 0) { throw "not removed: $($failed -join ', ')" }
}

function Test-Elevated {
    $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
    return (New-Object System.Security.Principal.WindowsPrincipal $identity).IsInRole(
        [System.Security.Principal.WindowsBuiltInRole]::Administrator)
}

# Steps are joined into one command so a single prompt covers them all; the
# trailing exit keeps the last statement's code from leaking out. Already
# elevated, as the machine-wide part of install is, they run in a child of
# this shell, with no prompt and no window. The command goes encoded: given
# to -Command, it would lose the double quotes around a path.
function Invoke-Elevated([string[]]$steps) {
    $command = (@($steps | Where-Object { $_ }) -join "; ") + "; exit 0"
    $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($command))
    if (Test-Elevated) {
        & powershell -NoProfile -ExecutionPolicy Bypass -EncodedCommand $encoded
        $code = $LASTEXITCODE
    } else {
        $process = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList `
            "-NoProfile", "-ExecutionPolicy", "Bypass", "-EncodedCommand", $encoded
        $code = $process.ExitCode
    }
    if ($code -ne 0) { throw "elevated step failed ($code)" }
}

# Both copies register under the CLSID, each into the registry view
# processes of its bitness see.
function Test-TipRegistered {
    $native = "HKLM:\SOFTWARE\Classes\CLSID\$c_TipClsid\InprocServer32"
    $wow = "HKLM:\SOFTWARE\Classes\Wow6432Node\CLSID\$c_TipClsid\InprocServer32"
    return ((Get-ItemProperty $native -ErrorAction SilentlyContinue).'(default)' -eq $installedTip) -and
           ((Get-ItemProperty $wow -ErrorAction SilentlyContinue).'(default)' -eq $installedTipX86)
}

# The Win32 calls this script makes, compiled once a run. HolderIds asks the
# Restart Manager, as the package does, which processes hold any of the files
# named, by their names now.
function Use-NativeMethods {
    if ("MacishType.Native" -as [type]) { return }
    Add-Type -Namespace MacishType -Name Native -MemberDefinition @"
[DllImport("input.dll", CharSet = CharSet.Unicode)]
public static extern bool InstallLayoutOrTip(string profile, uint flags);
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool MoveFileEx(string existing, string replacement, uint flags);
[DllImport("user32.dll", SetLastError = true)]
public static extern bool SystemParametersInfo(uint action, uint param,
    System.IntPtr value, uint update);
[DllImport("user32.dll")]
public static extern System.IntPtr GetShellWindow();
[DllImport("advapi32.dll")]
static extern bool GetTokenInformation(System.IntPtr token, int infoClass,
    out int information, int length, out int returned);

// TokenElevationType of this process's token, GetCurrentProcessToken's
// pseudo-handle: 1 for a token that is not split, 2 for the elevated half.
public static int ElevationType() {
    int type, returned;
    return GetTokenInformation(new System.IntPtr(-4), 18, out type, 4, out returned)
        ? type : 0;
}

[StructLayout(LayoutKind.Sequential)]
public struct RmUniqueProcess {
    public int ProcessId;
    public System.Runtime.InteropServices.ComTypes.FILETIME StartTime;
}
[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
public struct RmProcessInfo {
    public RmUniqueProcess Process;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string AppName;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)] public string ServiceShortName;
    public int ApplicationType;
    public uint AppStatus;
    public uint TSSessionId;
    [MarshalAs(UnmanagedType.Bool)] public bool Restartable;
}
[DllImport("rstrtmgr.dll", CharSet = CharSet.Unicode)]
static extern int RmStartSession(out uint session, int flags, System.Text.StringBuilder key);
[DllImport("rstrtmgr.dll")]
static extern int RmEndSession(uint session);
[DllImport("rstrtmgr.dll", CharSet = CharSet.Unicode)]
static extern int RmRegisterResources(uint session, uint files, string[] names,
    uint applications, RmUniqueProcess[] processes, uint services, string[] serviceNames);
[DllImport("rstrtmgr.dll")]
static extern int RmGetList(uint session, out uint needed, ref uint count,
    [In, Out] RmProcessInfo[] processes, ref uint reasons);

public static int[] HolderIds(string[] paths) {
    uint session;
    if (RmStartSession(out session, 0, new System.Text.StringBuilder(33)) != 0) {
        return new int[0];
    }
    try {
        if (RmRegisterResources(session, (uint)paths.Length, paths, 0, null, 0, null) != 0) {
            return new int[0];
        }
        uint needed = 0, count = 0, reasons = 0;
        RmProcessInfo[] found = null;
        int result = RmGetList(session, out needed, ref count, null, ref reasons);
        // ERROR_MORE_DATA, again while the list grows between the calls.
        while (result == 234) {
            found = new RmProcessInfo[needed];
            count = needed;
            result = RmGetList(session, out needed, ref count, found, ref reasons);
        }
        if (result != 0 || found == null) {
            return new int[0];
        }
        int[] ids = new int[count];
        for (int i = 0; i < count; i++) {
            ids[i] = found[i].Process.ProcessId;
        }
        return ids;
    } finally {
        RmEndSession(session);
    }
}
"@
}

# Whether the package is installed, any version of it. Windows Installer
# lists the products of the upgrade code without checking or repairing any,
# which listing Win32_Product would.
function Test-PackageInstalled {
    $installer = New-Object -ComObject WindowsInstaller.Installer
    return @($installer.RelatedProducts($c_UpgradeCode)).Count -gt 0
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

# The development install, the package and install register the same CLSID,
# so only one of them can be in place. A target that installs or removes one
# goes ahead only while that one, or nothing, is; switching takes removing
# the other one first. install's is told from the package's by the package
# being installed, since both live in Program Files.
function Assert-NoOtherInstall {
    if (Test-PackageInstalled) {
        throw "MacishType is installed from its package; uninstall it in Settings > Apps first"
    }
    $tip = Get-RegisteredTip
    if (-not $tip) { return }
    $directory = Split-Path -Parent $tip
    if (Test-SameDirectory $directory $binDir) { return }
    if (Test-SameDirectory $directory $developmentDir) {
        throw "the development install is in place; '$usage debug-remove' first"
    }
    if (Test-SameDirectory $directory $programFilesDir) {
        throw "MacishType is installed in $programFilesDir; '$usage uninstall' first"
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
    return Test-EventChannelRegistered
}

# The channel name holds a slash, which the registry provider would take for
# a key separator.
function Test-EventChannelRegistered {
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
    $steps = @()
    if ($binDirReaders.Count -gt 0) {
        $steps += "icacls $(Format-Literal $binDir) $grants | Out-Null"
    }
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
    if ($registeredStamp -and (Test-Path $builtStamp)) {
        Copy-Item $builtStamp $registeredStamp -Force
    }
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
    $listed = @(Get-ListedKeyboards)
    if ($listed.Count -eq 0) { return }
    Use-NativeMethods
    foreach ($tip in $listed) {
        [void][MacishType.Native]::InstallLayoutOrTip($tip, 0)
    }
    Write-Host "enabled in the keyboard list"
}

function Get-ListedKeyboards {
    return @(Get-WinUserLanguageList | ForEach-Object { $_.InputMethodTips } |
        Where-Object { $_ -like "*$c_TipClsid*" })
}

# Starts the host with the asking user's ordinary token when a TIP inside a
# sandbox or an elevated app asks; whose task it is comes with the layout.
# Every setting here departs from a default that would hurt: a task is
# stopped after 72 hours, runs below normal (4 is the one priority that
# leaves the memory priority normal too), stays off on battery power, and
# skips a trigger while an earlier run, the host itself, is still going.
# The host is handed the user who asked and leaves for another one's
# request: a task of one user's own never sees another user's, but passing
# it here runs the check a task for every user needs. Registering over a
# task leaves a host it started running.
function Register-HostTask {
    $query = "<QueryList><Query Id=`"0`" Path=`"$eventChannel`">" +
             "<Select Path=`"$eventChannel`">" +
             "*[System[Provider[@Name='MacishType']$hostTaskRequester]] and " +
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
    $hostTaskPrincipal
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>Parallel</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>
    <Priority>4</Priority>
  </Settings>
  <Actions Context="$hostTaskContext">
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

# Ends the hosts, or the processes of another image, that run out of $binDir:
# a host another install started is not this one's to end. Elevated, that
# takes in every session.
function Stop-HostProcess([string]$image = "MacishTypeHost") {
    $processes = @(Get-Process $image -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and (Test-SameDirectory (Split-Path -Parent $_.Path) $binDir) })
    $processes | Stop-Process -Force -ErrorAction SilentlyContinue
    foreach ($process in $processes) {
        try { [void]$process.WaitForExit(3000) } catch { }
    }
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
    Assert-NoOtherInstall
    Resolve-BuiltInEngines
    Invoke-Build
    Invoke-EngineSetup $BuiltInEngines
    Write-QuickJsLicense $Platform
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
    Write-EnginesOff "js:builtin:" $BuiltInEngines
}

# A string of the package's, from the installer project's English
# localization file: like everything else this script writes, in English.
function Read-PackageString([string]$id) {
    $document = New-Object System.Xml.XmlDocument
    $document.Load((Join-Path $windowsRoot "MacishTypeInstaller\en-US.wxl"))
    $names = New-Object System.Xml.XmlNamespaceManager $document.NameTable
    $names.AddNamespace("w", "http://wixtoolset.org/schemas/v4/wxl")
    $node = $document.SelectSingleNode("//w:String[@Id='$id']", $names)
    if (-not $node) { throw "no string $id in en-US.wxl" }
    return $node.GetAttribute("Value")
}

# Whether the session manager's work for the next boot names `path` already
# (mirrors QueuedForBoot in MacishTypeInstallerActions\Images.cpp). The list
# holds pairs, an NT path to move, flags ahead of it as in "*1\??\C:\...", and
# where to, empty for a deletion.
function Test-QueuedForBoot([string]$path) {
    $pending = (Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager" `
        -Name PendingFileRenameOperations -ErrorAction SilentlyContinue).PendingFileRenameOperations
    foreach ($entry in @($pending)) {
        if (-not $entry) { continue }
        $source = $entry
        if ($source.StartsWith("*") -and $source.IndexOf("\") -ge 0) {
            $source = $source.Substring($source.IndexOf("\"))
        }
        if ($source -ieq "\??\$path") { return $true }
    }
    return $false
}

function Remove-AtBoot([string]$path) {
    Use-NativeMethods
    $none = [System.Management.Automation.Language.NullString]::Value
    if (Test-QueuedForBoot $path) {
        Write-Host "already left to the next boot: $path"
    } elseif ([MacishType.Native]::MoveFileEx($path, $none, 4)) {
        Write-Host "left to the next boot: $path"
    } else {
        Write-Host "could not leave to the next boot: $path"
    }
}

# Deletes the file at `path` now, or at the next boot while something holds
# it. Whether it is still there.
function Remove-NowOrAtBoot([string]$path) {
    try {
        Remove-Item -LiteralPath $path -Force -ErrorAction Stop
        Write-Host "deleted: $path"
        return $false
    } catch {
        Remove-AtBoot $path
        return $true
    }
}

# Takes away the copies runs moved aside, now or at the next boot. How many
# stay.
function Remove-AsideCopies {
    $held = 0
    foreach ($aside in @(Get-ChildItem -LiteralPath $binDir -Filter "*.locked-*" -Force `
                            -ErrorAction SilentlyContinue)) {
        if (Remove-NowOrAtBoot $aside.FullName) { $held++ }
    }
    return $held
}

# The text service images in $binDir, or only the copies moved aside from
# them.
function Get-TextServicePaths([bool]$inPlace) {
    $paths = @()
    foreach ($live in @($installedTip, $installedTipX86)) {
        if ($inPlace) { $paths += $live }
        $paths += @(Get-ChildItem -LiteralPath $binDir -Filter "$(Split-Path -Leaf $live).locked-*" `
                        -Force -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
    }
    return $paths
}

# Mirrors c_ShellParts and RestartedWithShell in
# MacishTypeInstallerActions\Shell.cpp: the parts of the shell that load a
# text service and come back on their own once ended.
$c_ShellParts = @("explorer", "SearchHost", "StartMenuExperienceHost",
                  "ShellExperienceHost", "TextInputHost")

# The shell processes in this session that hold any of `paths`, a WebView2
# process counting as the one it serves (ShellHolders in Images.cpp).
function Get-ShellHolders([string[]]$paths) {
    $paths = @(@($paths) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
    if ($paths.Count -eq 0) { return @() }
    Use-NativeMethods
    $ids = @([MacishType.Native]::HolderIds($paths))
    if ($ids.Count -eq 0) { return @() }
    $session = (Get-Process -Id $PID).SessionId
    $user = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $processes = @{}
    Get-CimInstance Win32_Process | ForEach-Object { $processes[[int]$_.ProcessId] = $_ }
    $found = @()
    foreach ($id in $ids) {
        $process = $processes[[int]$id]
        if (-not $process -or $process.SessionId -ne $session) { continue }
        $image = $process.ExecutablePath
        if ($process.Name -ieq "msedgewebview2.exe") { $image = Get-WebViewHost $process $processes }
        if (-not (Test-ShellPart $image)) { continue }
        # Another user's shell is not this user's to restart.
        $owner = (Invoke-CimMethod -InputObject $process -MethodName GetOwnerSid `
            -ErrorAction SilentlyContinue).Sid
        if ($owner -eq $user) { $found += $process }
    }
    return $found
}

# The application a WebView2 process serves: up through its WebView2 parents
# to the first process of another kind. A parent must have started first, or
# its identifier went to a later process (WebViewHost in Holders.cpp).
function Get-WebViewHost($process, $processes) {
    $child = $process
    for ($depth = 0; $depth -lt 8; $depth++) {
        $parent = $processes[[int]$child.ParentProcessId]
        if (-not $parent -or $parent.CreationDate -gt $child.CreationDate) { return $null }
        if ($parent.Name -ine "msedgewebview2.exe") { return $parent.ExecutablePath }
        $child = $parent
    }
    return $null
}

function Test-ShellPart([string]$image) {
    if (-not $image) { return $false }
    $windows = $env:SystemRoot.TrimEnd("\") + "\"
    return $image.StartsWith($windows, [System.StringComparison]::OrdinalIgnoreCase) -and
           ($c_ShellParts -contains [System.IO.Path]::GetFileNameWithoutExtension($image))
}

# Ends `holders` of `paths`, as Stop-Process does with the exit code that has
# Windows start the shell again; failing that, within a few seconds, starts
# it here (RestartShell in Shell.cpp). Returns once they no longer hold
# `paths`, or two seconds on: a process can still show as a holder for a
# moment after it ended, the WebView2 ones going with the shell part they
# serve.
function Restart-Shell([object[]]$holders, [string[]]$paths) {
    Restart-ShellProcesses $holders
    Use-NativeMethods
    $ids = @($holders | ForEach-Object { [int]$_.ProcessId })
    for ($waited = 0; $waited -lt 2000; $waited += 250) {
        if (-not ([MacishType.Native]::HolderIds($paths) | Where-Object { $ids -contains $_ })) {
            break
        }
        Start-Sleep -Milliseconds 250
    }
}

function Restart-ShellProcesses([object[]]$holders) {
    $ended = Get-Date
    $endedExplorer = $false
    foreach ($holder in $holders) {
        $name = "$($holder.Name) $($holder.ProcessId)"
        $process = Get-Process -Id $holder.ProcessId -ErrorAction SilentlyContinue
        # The process may have exited since, its identifier going to another.
        if (-not $process -or
            [Math]::Abs(($process.StartTime - $holder.CreationDate).TotalSeconds) -gt 1) {
            Write-Host "already gone: $name"
            continue
        }
        $process | Stop-Process -Force -ErrorAction SilentlyContinue
        $exited = $false
        try { $exited = $process.WaitForExit(5000) } catch { }
        if (-not $exited) {
            Write-Host "could not end $name"
            continue
        }
        Write-Host "ended $name"
        if ($holder.Name -ieq "explorer.exe") { $endedExplorer = $true }
    }
    if (-not $endedExplorer) { return }
    Use-NativeMethods
    $winlogon = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon"
    $restarts = (Get-ItemProperty $winlogon -Name AutoRestartShell `
        -ErrorAction SilentlyContinue).AutoRestartShell -ne 0
    $session = (Get-Process -Id $PID).SessionId
    for ($waited = 0; $restarts -and $waited -lt 30000; $waited += 250) {
        if ([MacishType.Native]::GetShellWindow() -ne [IntPtr]::Zero) { break }
        # Past five seconds, only an Explorer on its way is waited for.
        if ($waited -ge 5000 -and -not (Get-Process explorer -ErrorAction SilentlyContinue |
                Where-Object { $_.SessionId -eq $session -and $_.StartTime -gt $ended })) {
            break
        }
        Start-Sleep -Milliseconds 250
    }
    if ([MacishType.Native]::GetShellWindow() -ne [IntPtr]::Zero) {
        Write-Host "File Explorer is back"
    } else {
        Start-Process (Join-Path $env:SystemRoot "explorer.exe")
        Write-Host "started File Explorer"
    }
}

# Mirrors Common\InstallerRecord.cpp, Common\ToggleHotkeys.h and
# KeyboardList.cpp in MacishTypeInstallerActions: what the options and the
# settings app changed, recorded where and as the package's removal reads it
# back. Of the shell's keyboard-switching hotkeys, "3" is unassigned.
$c_RecordKey = "HKCU:\Software\MacishType\Installer"
# The app id the host's notifications go out under (Common\NotificationApp.h),
# and the user's choices Windows keeps for it.
$c_NotificationAppKey = "HKCU:\Software\Classes\AppUserModelId\MacishType"
$c_NotificationSettingsKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\MacishType"
$c_DefaultRecord = "inputMethodOverride"
$c_CtrlShiftRecord = "ctrlShiftHotkeys"
$c_UserProfileKey = "HKCU:\Control Panel\International\User Profile"
$c_ToggleKey = "HKCU:\Keyboard Layout\Toggle"

function Read-Record([string]$name) {
    $values = (Get-ItemProperty -LiteralPath $c_RecordKey -Name $name `
        -ErrorAction SilentlyContinue).$name
    return @($values | Where-Object { $_ })
}

function Write-Record([string]$name, [string[]]$values) {
    if (-not (Test-Path -LiteralPath $c_RecordKey)) {
        New-Item -Path $c_RecordKey -Force | Out-Null
    }
    New-ItemProperty -LiteralPath $c_RecordKey -Name $name -PropertyType MultiString `
        -Value $values -Force | Out-Null
}

# Puts back the hotkeys the settings app turned off, as RestoreSystemCtrlShift
# in Common\ToggleHotkeys.cpp does: only where a hotkey is still unassigned,
# keeping in the record just what could not be written back. Whether it put
# any back.
function Restore-CtrlShift {
    $record = @(Read-Record $c_CtrlShiftRecord)
    if ($record.Count -eq 0) { return $false }
    $left = @()
    $restored = $false
    if (Test-Path -LiteralPath $c_ToggleKey) {
        foreach ($entry in $record) {
            $separator = $entry.IndexOf("=")
            if ($separator -lt 0) { continue }
            $name = $entry.Substring(0, $separator)
            $held = $entry.Substring($separator + 1)
            $current = (Get-ItemProperty -LiteralPath $c_ToggleKey -Name $name `
                -ErrorAction SilentlyContinue).$name
            if ($current -ne "3") {
                Write-Host "left as the user set it: $name"
                continue
            }
            try {
                if ($held) {
                    Set-ItemProperty -LiteralPath $c_ToggleKey -Name $name -Value $held -Type String
                } else {
                    Remove-ItemProperty -LiteralPath $c_ToggleKey -Name $name
                }
                Write-Host "restored $name"
                $restored = $true
            } catch {
                Write-Host "could not restore ${name}: $_"
                $left += $entry
            }
        }
    }
    if ($left.Count -gt 0) {
        Write-Record $c_CtrlShiftRecord $left
    } else {
        Remove-ItemProperty -LiteralPath $c_RecordKey -Name $c_CtrlShiftRecord -ErrorAction SilentlyContinue
        $key = Get-Item -LiteralPath $c_RecordKey -ErrorAction SilentlyContinue
        if ($key -and $key.ValueCount -eq 0 -and $key.SubKeyCount -eq 0) {
            Remove-Item -LiteralPath $c_RecordKey
        }
    }
    if ($restored) {
        Use-NativeMethods
        # SPI_SETLANGTOGGLE has the shell read the hotkeys again.
        [void][MacishType.Native]::SystemParametersInfo(0x5B, 0, [IntPtr]::Zero, 0)
    }
    return $restored
}

function Get-InputMethodOverride {
    return (Get-ItemProperty -LiteralPath $c_UserProfileKey -Name InputMethodOverride `
        -ErrorAction SilentlyContinue).InputMethodOverride
}

function Test-NamesUs([string]$text) {
    return $text -like "*$c_TipClsid*"
}

# "0404:{CLSID}{profile}", as the keyboard list names the text service, with
# the profile its registration declares (c_ProfileLangId and c_ProfileGuid in
# Common\TipProfile.h).
function Get-OurProfile {
    $profiles = "HKLM:\SOFTWARE\Microsoft\CTF\TIP\$c_TipClsid\LanguageProfile\0x00000404"
    $profile = @(Get-ChildItem -LiteralPath $profiles -ErrorAction SilentlyContinue)[0]
    if (-not $profile) { return $null }
    return "0404:" + $c_TipClsid.ToUpperInvariant() + $profile.PSChildName.ToUpperInvariant()
}

# The override it replaces is recorded first. One naming the text service
# already came from an earlier install, whose record holds the user's own.
function Set-DefaultInputMethod([string]$profile) {
    $earlier = Get-InputMethodOverride
    if (-not (Test-NamesUs $earlier)) {
        if ($earlier) {
            Write-Record $c_DefaultRecord @($earlier)
        } else {
            Remove-ItemProperty -LiteralPath $c_RecordKey -Name $c_DefaultRecord `
                -ErrorAction SilentlyContinue
        }
    }
    Set-WinDefaultInputMethodOverride -InputTip $profile
    Write-Host "made the default input method: $profile"
}

# Puts back the override the record holds, or clears it, while it names the
# text service or did at `before`: unregistering and leaving the keyboard
# list may each have cleared it since.
function Restore-DefaultInputMethod([string]$before) {
    if (-not (Test-NamesUs $before) -and -not (Test-NamesUs (Get-InputMethodOverride))) {
        return
    }
    $replaced = @(Read-Record $c_DefaultRecord)
    if ($replaced.Count -gt 0) {
        Set-WinDefaultInputMethodOverride -InputTip $replaced[0]
        Write-Host "put back the default input method: $($replaced[0])"
    } else {
        Set-WinDefaultInputMethodOverride
        Write-Host "cleared the default input method"
    }
}

# Asks until the answer is yes or no; Enter takes `default`.
function Read-YesNo([string]$prompt, [bool]$default) {
    $choices = if ($default) { "[Y/n]" } else { "[y/N]" }
    $question = if ($prompt) { "$prompt $choices" } else { $choices }
    while ($true) {
        $answer = (Read-Host $question).Trim()
        if (-not $answer) { return $default }
        if ($answer -match "^(y|yes)$") { return $true }
        if ($answer -match "^(n|no)$") { return $false }
    }
}

# One yes-or-no question in the package's words, its note beneath.
function Read-Option([string]$id, [string]$noteId, [bool]$default) {
    Write-Host ""
    Write-Host (Read-PackageString $id)
    if ($noteId) { Write-Host ("  " + (Read-PackageString $noteId)) }
    return Read-YesNo "" $default
}

# What the package's pages would offer, asked on the console, when and as
# they offer it (DetectOptions in MacishTypeInstallerActions\Actions.cpp and
# the pages in MacishTypeInstaller\Ui.wxs): the first two on a first install
# only, the default only along with the keyboard list, File Explorer only
# while the shell holds the text service, and the built-in engines every
# time, each as this user has it. A switch answers its question; with no
# console to ask on, the switches are all there is.
function Read-InstallOptions {
    $options = @{
        AddKeyboard = [bool]$AddKeyboard
        SetDefault = [bool]$SetDefault
        RestartExplorer = [bool]$RestartExplorer
        Engines = @{}
    }
    foreach ($name in $EnableEngines) { $options.Engines[$name] = $true }
    # Restarted from the elevated half of a split token, the shell would come
    # back elevated (CanRestartShell in Shell.cpp).
    Use-NativeMethods
    $canRestartShell = [MacishType.Native]::ElevationType() -ne 2
    if ($RestartExplorer -and -not $canRestartShell) {
        Write-Host "File Explorer is left alone: from an elevated shell it would come back elevated"
        $options.RestartExplorer = $false
    }
    if ([Console]::IsInputRedirected) { return $options }
    $first = -not (Get-RegisteredTip)
    if ($first -and -not $AddKeyboard) {
        $options.AddKeyboard = Read-Option "OptionsAddKeyboard" "OptionsAddKeyboardNote" $true
    }
    if ($first -and $options.AddKeyboard -and -not $SetDefault) {
        $options.SetDefault = Read-Option "OptionsSetDefault" "" $false
    }
    if ($canRestartShell -and -not $RestartExplorer -and
        @(Get-ShellHolders (Get-TextServicePaths $true)).Count -gt 0) {
        $options.RestartExplorer = Read-Option "OptionsRestartExplorer" "OptionsRestartExplorerNote" $false
    }
    $unanswered = @($BuiltInEngines | Where-Object { -not $options.Engines[$_] })
    if ($unanswered.Count -gt 0) {
        Write-Host ""
        Write-Host (Read-PackageString "EnginesDlgDescription")
        Write-Host ("  " + (Read-PackageString "EnginesDlgNote"))
    }
    foreach ($name in $unanswered) {
        $label = Get-EngineDisplayName (Join-Path $engineSources "$name\manifest.json")
        if (-not $label) { $label = $name }
        $options.Engines[$name] = Read-YesNo "  $label" (Test-EngineEnabled "js:builtin:$name")
    }
    return $options
}

# In ApplyUserChoices' order, the shell last. The default goes with the
# keyboard list: it is made only for an input method listed.
function Set-InstallOptions($options) {
    $profile = Get-OurProfile
    if (-not $profile) { throw "the text service registered no profile" }
    Use-NativeMethods
    # On before off, as ApplyEngineChoices does.
    foreach ($name in $options.Engines.Keys | Sort-Object { $options.Engines[$_] } -Descending) {
        Set-EngineEnabled "js:builtin:$name" $options.Engines[$name]
    }
    $added = $false
    if ($options.AddKeyboard) {
        $added = [MacishType.Native]::InstallLayoutOrTip($profile, 0)
        if ($added) { Write-Host "added to the keyboard list: $profile" }
        else { Write-Host "could not add to the keyboard list: $profile" }
    }
    if ($options.SetDefault) {
        if ($added -or @(Get-ListedKeyboards).Count -gt 0) { Set-DefaultInputMethod $profile }
        else { Write-Host "not made the default input method: it is not in the keyboard list" }
    }
    Enable-ListedKeyboard
    if ($options.RestartExplorer) {
        $asides = @(Get-TextServicePaths $false)
        $holders = @(Get-ShellHolders $asides)
        if ($holders.Count -eq 0) { Write-Host "File Explorer left alone: it holds no earlier text service" }
        else { Restart-Shell $holders $asides }
    }
}

# Runs the machine-wide part of install or uninstall elevated: here when this
# shell is, otherwise in an elevated copy of this script, under one prompt,
# whose output is shown here once it ends. The copy builds nothing and runs
# no script of the repo's but this one.
function Invoke-MachinePhase {
    if (Test-Elevated) {
        Invoke-MachineWork
        return
    }
    $log = [System.IO.Path]::GetTempFileName()
    try {
        $arguments = "$Target -Phase Machine -Platform $Platform"
        if ($BuiltInEngines.Count -gt 0) {
            $arguments += " -BuiltInEngines " + (Format-Literal ($BuiltInEngines -join ","))
        }
        # What stops the script before its own handler, such as a failure at
        # its top level, reaches the log through the catch.
        $command = "try { & $(Format-Literal $PSCommandPath) $arguments *> $(Format-Literal $log) } " +
                   "catch { `$_ | Out-String | Out-File -Append -LiteralPath $(Format-Literal $log); exit 1 }; " +
                   "exit `$LASTEXITCODE"
        $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($command))
        $process = Start-Process powershell -Verb RunAs -Wait -PassThru -WindowStyle Hidden `
            -ArgumentList "-NoProfile", "-ExecutionPolicy", "Bypass", "-EncodedCommand", $encoded
        Get-Content -LiteralPath $log | ForEach-Object { Write-Host $_ }
        if ($process.ExitCode -ne 0) { throw "the elevated part failed ($($process.ExitCode))" }
    } finally {
        Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
    }
}

function Invoke-MachineWork {
    if (-not (Test-Elevated)) { throw "the machine-wide part has to run elevated" }
    if ($Target -eq "install") { Install-ProgramFiles } else { Uninstall-ProgramFiles }
}

# The machine-wide part of install. The hosts are ended again once the files
# are in place: an application's TIP may have started the earlier host in
# the meantime, and nothing tells a host the built-in engines changed. The
# task comes back even when a step fails, as long as there is a host for it.
function Install-ProgramFiles {
    $manifestStale = -not (Test-EventManifestCurrent)
    Unregister-HostTask
    try {
        Stop-HostProcess
        [void](Update-InstalledBinaries)
        Update-BuiltInEngines
        Stop-HostProcess
        Install-Tip $manifestStale
    } finally {
        if (Test-Path -LiteralPath $installedHost) {
            try { Register-HostTask }
            catch { Write-Warning "could not register the host task: $_" }
        }
    }
    Register-LogonStart
    [void](Remove-AsideCopies)
}

# The machine-wide part of uninstall: what starts a host goes first.
function Uninstall-ProgramFiles {
    Unregister-HostTask
    Unregister-LogonStart
    Stop-HostProcess
    # Left running, the settings app could write its settings back once they
    # are deleted, and either would keep its image until the next boot.
    Stop-HostProcess "MacishTypeSettings"
    Stop-HostProcess "MacishTypeLookup"
    $registrations = Get-TipRegistrations "'/s','/u'"
    if ($registrations) { Invoke-Elevated @($registrations) }
    Remove-EventChannel
    Remove-InstalledFiles
}

# A log file the event log service still holds is left as it is, not to the
# next boot: an install before then would lose its new log.
function Remove-EventChannel {
    $ErrorActionPreference = "Continue"
    if (Test-EventChannelRegistered) {
        $manifest = if (Test-Path -LiteralPath $installedManifest) { $installedManifest } else { $sourceManifest }
        & $wevtutil cl $eventChannel 2>&1 | Out-Null
        & $wevtutil um $manifest 2>&1 | Out-Null
        Write-Host "unregistered $eventChannel"
    }
    if (Test-Path -LiteralPath $eventLogFile) {
        try {
            Remove-Item -LiteralPath $eventLogFile -Force -ErrorAction Stop
            Write-Host "deleted: $eventLogFile"
        } catch {
            Write-Host "event log kept: $eventLogFile ($($_.Exception.Message))"
        }
    }
}

# Takes away what Update-InstalledBinaries and Update-BuiltInEngines put in
# place. The images go first, the host before the others: once its image is
# gone, no application still holding the text service can start a host
# again, and one started meanwhile is ended then. An image something holds is
# moved aside before it is left to the next boot: left under its own name, it
# would take a later install's image with it (RemoveLive in Images.cpp). The
# directory goes now, or after its last copy at the next boot.
function Remove-InstalledFiles {
    if (-not (Test-Path -LiteralPath $binDir)) { return }
    $held = 0
    foreach ($item in Get-InstalledPayload) {
        if (Remove-InstalledImage $item.Name) { $held++ }
        if ($item.Name -eq "MacishTypeHost.exe") { Stop-HostProcess }
    }
    $held += Remove-AsideCopies
    $trees = @(Get-InstalledResources | ForEach-Object { $_.To }) + @($builtInDir)
    foreach ($tree in ($trees | Sort-Object -Unique)) { Remove-Tree $tree }
    try {
        [System.IO.Directory]::Delete($binDir)
        Write-Host "removed $binDir"
    } catch {
        if ($held -gt 0) { Remove-AtBoot $binDir }
        else { Write-Host "kept $($binDir): it holds files install did not put there" }
    }
}

# Whether the image is still there, under some name.
function Remove-InstalledImage([string]$image) {
    $live = Join-Path $binDir $image
    if (-not (Test-Path -LiteralPath $live)) { return $false }
    try {
        Remove-Item -LiteralPath $live -Force -ErrorAction Stop
        Write-Host "deleted: $live"
        return $false
    } catch { }
    $aside = "$image$asideSuffix"
    try {
        Rename-Item -LiteralPath $live -NewName $aside -ErrorAction Stop
    } catch {
        Write-Host "could not take away $live"
        return $true
    }
    return Remove-NowOrAtBoot (Join-Path $binDir $aside)
}

# Whether install left anything machine-wide for uninstall to take away. A
# log file an earlier uninstall had to keep counts, for another try.
function Test-MachineRecords {
    return (Test-Path -LiteralPath $binDir) -or (Test-EventChannelRegistered) -or
        (Test-Path -LiteralPath $eventLogFile) -or
        [bool](Get-ScheduledTask -TaskName $c_HostTaskName -ErrorAction SilentlyContinue) -or
        [bool](Get-ItemProperty -Path $c_RunKey -Name $c_RunValueName -ErrorAction SilentlyContinue)
}

# Everything that needs no elevation runs here, as the user: building and
# asking before the prompt, applying the options after the machine-wide part
# went through, so that turning the prompt down changes nothing.
function Invoke-Install {
    Assert-NoOtherInstall
    Resolve-BuiltInEngines
    Resolve-EnableEngines
    Invoke-Build
    Invoke-EngineSetup $BuiltInEngines
    Write-QuickJsLicense $Platform
    Assert-InstallSources
    $options = Read-InstallOptions
    Invoke-MachinePhase
    Set-InstallOptions $options
    $asides = @(Get-TextServicePaths $false)
    if ($asides.Count -gt 0 -and @([MacishType.Native]::HolderIds($asides)).Count -gt 0) {
        Write-Host "applications opened earlier keep the earlier text service until they are reopened"
    }
    Write-EnginesOff "js:builtin:" $BuiltInEngines
    Write-Host "installed in $binDir; '$usage uninstall' removes it"
}

# The user's records go after the machine-wide part, and the options are put
# back before the settings key, which holds what they changed, is deleted.
function Invoke-Uninstall {
    Assert-NoOtherInstall
    $override = Get-InputMethodOverride
    if (Test-MachineRecords) { Invoke-MachinePhase }
    else { Write-Host "nothing machine-wide to remove" }
    Remove-InstalledKeyboard
    Restore-DefaultInputMethod $override
    [void](Restore-CtrlShift)
    foreach ($key in @("HKCU:\Software\Microsoft\CTF\TIP\$c_TipClsid", "HKCU:\Software\MacishType",
                       $c_NotificationAppKey, $c_NotificationSettingsKey)) {
        if (Test-Path -LiteralPath $key) {
            Remove-Item -LiteralPath $key -Recurse -Force
            Write-Host "deleted $key"
        }
    }
    Write-LeftRegistration
    Write-Host "kept $dataDir"
}

# A registration a removal leaves behind can only point at a file gone.
function Write-LeftRegistration {
    $left = Get-TipRegistration
    if ($left) {
        Write-Host "still registered from $left, which is gone; the next install replaces it"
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

# The property that carries the choice for built-in engine `name`: a public
# one, so that a command line can give it, which takes no '-'.
function Get-EngineProperty([string]$name) {
    return "ENABLE_" + $name.ToUpperInvariant().Replace("-", "_")
}

# How many engines the package's page has room for.
$c_EnginePageRows = 9

# Two folder names can make one property, and more engines than rows would
# run over the buttons; said before anything is built.
function Assert-EnginePage {
    if ($BuiltInEngines.Count -gt $c_EnginePageRows) {
        throw "the package's engines page has room for $c_EnginePageRows engines"
    }
    foreach ($group in $BuiltInEngines | Group-Object { Get-EngineProperty $_ }) {
        if ($group.Count -gt 1) {
            throw "$($group.Group -join ' and ') would share the property $($group.Name)"
        }
    }
}

# What the package's engines page needs of the engines it is built with, in
# `directory`: Controls.wxi, a check box each, which Ui.wxs includes in the
# page; Properties.wxi, their properties and the two lists the custom
# actions read, which Package.wxs includes; and what the engines are called,
# in each language.
function Write-EnginePage([string]$directory) {
    New-Item -ItemType Directory -Force $directory | Out-Null
    $controls = @()
    $properties = @()
    $names = @()
    $choices = @()
    foreach ($name in $BuiltInEngines) {
        $property = Get-EngineProperty $name
        $row = $controls.Count
        $controls += "<Control Id=`"Engine$row`" Type=`"CheckBox`" X=`"20`" Y=`"$(86 + 16 * $row)`" " +
                     "Width=`"330`" Height=`"14`" Property=`"$property`" CheckBoxValue=`"1`" " +
                     "Text=`"!(loc.$property)`" />"
        $properties += "<Property Id=`"$property`" Secure=`"yes`" />"
        $names += "$name=$property"
        $choices += "$name=[$property]"
    }
    $properties += "<?define EngineProperties = `"$($names -join '|')`" ?>"
    $properties += "<?define EngineChoices = `"$($choices -join '|')`" ?>"
    foreach ($include in @(@{ Name = "Controls"; Lines = $controls },
                           @{ Name = "Properties"; Lines = $properties })) {
        [System.IO.File]::WriteAllText((Join-Path $directory "$($include.Name).wxi"),
            "<Include xmlns=`"http://wixtoolset.org/schemas/v4/wxs`">`n" +
            ($include.Lines -join "`n") + "`n</Include>`n")
    }
    foreach ($culture in @(@{ Name = "en-US"; Codepage = 1252; Language = "en" },
                           @{ Name = "zh-TW"; Codepage = 950; Language = "zh-Hant" })) {
        $encoding = [System.Text.Encoding]::GetEncoding($culture.Codepage)
        $strings = ""
        foreach ($name in $BuiltInEngines) {
            $label = Get-EngineDisplayName (Join-Path $engineSources "$name\manifest.json") $culture.Language
            # The folder's name for one the package cannot hold either: its
            # text is in the culture's code page, and a manifest may name an
            # engine in Chinese alone.
            if (-not $label -or
                $encoding.GetString($encoding.GetBytes($label)) -cne $label) { $label = $name }
            # A check box takes a single & for its access key, and brackets
            # for a property.
            $label = $label.Replace("&", "&&") -replace '[\[\]{}]', '[\$0]'
            $strings += "<String Id=`"$(Get-EngineProperty $name)`" Value=`"" +
                        [System.Security.SecurityElement]::Escape($label) + "`" />`n"
        }
        [System.IO.File]::WriteAllText((Join-Path $directory "$($culture.Name).wxl"),
            "<WixLocalization Culture=`"$($culture.Name)`" Codepage=`"$($culture.Codepage)`" " +
            "xmlns=`"http://wixtoolset.org/schemas/v4/wxl`">`n$strings</WixLocalization>`n")
    }
}

function Invoke-Package {
    Resolve-BuiltInEngines
    Assert-EnginePage
    $stamp = Get-VersionStamp
    $version = Get-ProductVersion
    Invoke-ExternalResources "--prepare"
    # Each native build chains the x86 TIP's, so that takes the stamp too.
    foreach ($name in @("x64", "ARM64")) {
        Invoke-Build "Release" -SkipResources -BuildPlatform $name `
            -Properties @("MacishTypeVersionStamp=$stamp")
    }
    Invoke-EngineSetup $BuiltInEngines
    Write-QuickJsLicense "x64"

    $packageRoot = Join-Path $windowsRoot "build\package"
    $stage = Join-Path $packageRoot "stage"
    Remove-Tree $stage
    New-Item -ItemType Directory -Force $stage | Out-Null
    $license = Join-Path $stage "License.rtf"
    Write-LicenseRtf $license
    # Both languages are built from one product code: the transform between
    # them would otherwise turn one product into another.
    $properties = @("MacishTypeVersionStamp=$stamp", "ProductVersion=$version",
                    "ProductCode={$([guid]::NewGuid().ToString().ToUpper())}",
                    "LicenseRtf=$license")
    if ($BuiltInEngines.Count -gt 0) {
        $enginesStage = Join-Path $stage "engines"
        foreach ($name in $BuiltInEngines) {
            Copy-EngineFolder (Join-Path $engineSources $name) (Join-Path $enginesStage $name)
        }
        $properties += "EnginesStage=$enginesStage"
        $enginePage = Join-Path $stage "engine-page"
        Write-EnginePage $enginePage
        $properties += "EnginePage=$enginePage"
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
        Assert-NoOtherInstall
        # The task and the logon start first, so the system starts no host
        # while the rest is taken away. An application that still has the
        # TIP loaded can start one after Uninstall-Tip stops the host, and
        # bin then stays, as reported below.
        Unregister-HostTask
        Unregister-LogonStart
        Uninstall-Tip
        Remove-InstalledKeyboard
        # With the chord the system's again, the settings app's switch for it
        # goes off too, as the app itself turns it off then.
        if (Restore-CtrlShift) {
            Remove-ItemProperty -LiteralPath "HKCU:\Software\MacishType\TextService" `
                -Name ctrlShiftCyclesEngines -ErrorAction SilentlyContinue
        }
        # The built-in engines go first, a link among them by itself: the
        # recursive delete below would follow it in Windows PowerShell. When
        # they cannot all go, bin stays, and says so below.
        try {
            Remove-Tree $builtInDir
            Remove-Item -Recurse -Force $binDir -ErrorAction SilentlyContinue
        } catch {
            Write-Host "cannot remove the built-in engines: $_"
        }
        # Nothing posts under it once the host is gone; the user's choices
        # for it stay.
        Remove-Item -LiteralPath $c_NotificationAppKey -Recurse -Force -ErrorAction SilentlyContinue
        Write-Host "unregistered and host stopped"
        # Applications that loaded the TIP keep its image mapped until they are
        # reopened, which leaves the renamed copies behind. Everything that
        # makes the input method reachable is gone either way.
        if (Test-Path $binDir) {
            Write-Host "service dir kept: $binDir is still in use"
        } else {
            Write-Host "service dir removed"
        }
        Write-LeftRegistration
    }
    # The elevated copy Invoke-MachinePhase starts reports through its exit
    # code; a failure reaches that copy's caller, which logs it.
    "install" {
        if ($Phase) { Invoke-MachineWork; exit 0 } else { Invoke-Install }
    }
    "uninstall" {
        if ($Phase) { Invoke-MachineWork; exit 0 } else { Invoke-Uninstall }
    }
    "install-engines" {
        Invoke-InstallEngines
    }
    "uninstall-engines" {
        Invoke-UninstallEngines
    }
    "restart" {
        Assert-NoOtherInstall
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
        Write-Host "  $usage install-engines"
        Write-Host "  Then pick MacishType from the input switcher (Win+Space)"
    }
}
