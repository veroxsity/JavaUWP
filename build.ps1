# build.ps1 - Build and package MC Java UWP
param(
    [string]$MesaRuntimeDir = $env:MESA_UWP_DIR,
    [string]$McVersion,
    [string]$FabricLoader,
    [string]$AssetIndex,
    [string]$AppxVersion = $env:APPX_VERSION,
    [ValidateSet("", "nightly", "stable", "nightly-native")]
    [string]$ReleaseChannel = "",
    [switch]$KeepStaging,
    [switch]$SkipStopAppProcesses,
    [switch]$StopFileLockers,
    [switch]$SkipVersionManifests,
    [switch]$SkipVersionCompat,
    [switch]$IncludePrebuiltNeoForgeArtifacts,
    [switch]$StrictTargets
)

$ErrorActionPreference = "Stop"

$buildLockDirectory = Join-Path $PSScriptRoot ".local"
New-Item -ItemType Directory -Path $buildLockDirectory -Force | Out-Null
try {
    $buildLock = [System.IO.File]::Open(
        (Join-Path $buildLockDirectory "build.lock"),
        [System.IO.FileMode]::OpenOrCreate,
        [System.IO.FileAccess]::ReadWrite,
        [System.IO.FileShare]::None)
} catch [System.IO.IOException] {
    throw "Another Bandit Launcher build is already using this checkout."
}

try {

$script:BuildFailures = @()
function Add-BuildFailure {
    param(
        [Parameter(Mandatory = $true)][string]$Stage,
        [Parameter(Mandatory = $true)][string]$Target,
        [Parameter(Mandatory = $true)][string]$Reason
    )
    $script:BuildFailures += [pscustomobject]@{ Stage = $Stage; Target = $Target; Reason = $Reason }
    Write-Warning "${Stage} skipped for ${Target}: $Reason"
}

# capture inherited overrides before applying command line values
$inheritedMcVersion     = $env:MC_VERSION
$inheritedFabricLoader  = $env:FABRIC_LOADER_VERSION
$inheritedAssetIndex    = $env:MC_ASSET_INDEX

# Push command-line overrides into the environment before sourcing config.
# scripts/config.ps1 honors these so every downstream script (compat mod,
# patch-fabric, etc.) sees the same chosen version.
if ($McVersion)    { $env:MC_VERSION = $McVersion }
if ($FabricLoader) { $env:FABRIC_LOADER_VERSION = $FabricLoader }
if ($AssetIndex)   { $env:MC_ASSET_INDEX = $AssetIndex }

. (Join-Path $PSScriptRoot "scripts\common.ps1")

Write-Host "=== Build preflight ==="

$root = Resolve-RepoRoot
$pkg = Get-ConfigPath "PackageContentDir"
$buildDir = Get-ConfigPath "BuildDir"
$outDir = Get-ConfigPath "OutputDir"
$gameDir = Get-ConfigPath "GameDir"
$nativesSourceDir = Get-ConfigPath "NativesDir"
$certDir = Get-ConfigPath "CertificateDir"
$mcBuildDir = Join-Path $buildDir "MC.Xbox"
$glfwBuildDir = Join-Path $buildDir "glfw_shim"
$mouseSupportBuildDir = Join-Path $buildDir "mouse_support"
$mouseSupportDll = Join-Path $mouseSupportBuildDir "mouse_support.dll"
$mouseSupportLib = Join-Path $mouseSupportBuildDir "mouse_support.lib"
$mcExe = Join-Path $mcBuildDir "MC.Xbox.exe"
$shimDll = Join-Path $glfwBuildDir "glfw.dll"
$currentJavaMajor = (@(Import-Csv (Join-Path $root $ProjectConfig.VersionCatalog) -Delimiter "`t" | Where-Object { $_.javaRuntime -eq "current" } | ForEach-Object { Get-MinecraftJavaMajorVersion $_.minecraftVersion }) | Measure-Object -Maximum).Maximum
$jreSrc = Resolve-JavaHome -MajorVersion ([Math]::Max([int]$currentJavaMajor, [int]$ProjectConfig.JavaRelease))
$jre21Src = Resolve-JavaHomeExact -MajorVersion 21
$jarExe = Join-Path $jreSrc "bin\jar.exe"
if (-not (Test-Path $jarExe)) { $jarExe = "jar" }
$tools = Resolve-VSTools
$sdk = Resolve-WindowsSdk
$sdkRoot = $sdk.Root
$sdkVer = $sdk.Version
# some sdk installs ship makeappx and signtool only under an older bin version
$sdkToolsFallbackVer = "10.0.26100.0"

function Assert-AppxVersion {
    param([Parameter(Mandatory = $true)][string]$Version)

    $parts = $Version -split '\.'
    if ($parts.Count -ne 4) {
        throw "APPX version must have four numeric fields: $Version"
    }
    foreach ($part in $parts) {
        $value = 0
        if (-not [int]::TryParse($part, [ref]$value) -or $value -lt 0 -or $value -gt 65535) {
            throw "APPX version field is out of range 0..65535: $Version"
        }
    }
}

$manifestSourcePath = Join-Path $root "MC.Xbox\Package.appxmanifest"
[xml]$sourceManifest = Get-Content $manifestSourcePath
$baseVersionParts = ([string]$sourceManifest.Package.Identity.Version) -split '\.'
if ($baseVersionParts.Count -ne 4) {
    throw "Package.appxmanifest Identity Version must have four numeric fields."
}
$appVersionBase = "$($baseVersionParts[0]).$($baseVersionParts[1]).$($baseVersionParts[2])"

# Auto-increment local builds from the package manifest base version so installs
# update in place while CI can provide an exact APPX_VERSION for nightlies.
$verFile = Join-Path $root ".local\app_build.txt"
$verFileExisted = Test-Path $verFile
if ($AppxVersion) {
    Assert-AppxVersion $AppxVersion
    $appVersion = $AppxVersion
} else {
    $verRev = [int]$baseVersionParts[3]
    if ($verFileExisted) {
        $prevParts = ((Get-Content $verFile -Raw).Trim()) -split '\.'
        $prevBase = if ($prevParts.Count -eq 4) { "$($prevParts[0]).$($prevParts[1]).$($prevParts[2])" } else { "" }
        if ($prevBase -eq $appVersionBase) { $verRev = [int]$prevParts[3] + 1 }
    }
    if ($verRev -gt 65535) { $verRev = 65535 }
    $appVersion = "$appVersionBase.$verRev"
}
Ensure-Dir (Split-Path $verFile)
Set-Content -Path $verFile -Value $appVersion -NoNewline
$appx = Join-Path $outDir ("BanditLauncher_{0}.appx" -f $appVersion)

$mcVersionSource = if ($McVersion) {
    "-McVersion"
} elseif ($inheritedMcVersion) {
    "MC_VERSION inherited from this shell"
} else {
    "config.ps1 default"
}
$fabricLoaderSource = if ($FabricLoader) {
    "-FabricLoader"
} elseif ($inheritedFabricLoader) {
    "FABRIC_LOADER_VERSION inherited from this shell"
} else {
    "config.ps1 default"
}
$appVersionSource = if ($AppxVersion) {
    "-AppxVersion"
} elseif ($verFileExisted) {
    ".local\app_build.txt"
} else {
    "fresh worktree, first build off the manifest base"
}

Write-Host ""
Write-Host "Resolved build target:"
Write-Host ("  MC version      {0}  ({1})" -f $ProjectConfig.MinecraftVersion, $mcVersionSource)
Write-Host ("  Fabric loader   {0}  ({1})" -f $ProjectConfig.FabricLoaderVersion, $fabricLoaderSource)
Write-Host ("  Asset index     {0}" -f $ProjectConfig.MinecraftAssetIndex)
Write-Host ("  Appx version    {0}  ({1})" -f $appVersion, $appVersionSource)
Write-Host ""

foreach ($inherited in @(
    @{ Name = "MC_VERSION";            Value = $inheritedMcVersion;    Param = $McVersion },
    @{ Name = "FABRIC_LOADER_VERSION"; Value = $inheritedFabricLoader; Param = $FabricLoader },
    @{ Name = "MC_ASSET_INDEX";        Value = $inheritedAssetIndex;   Param = $AssetIndex })) {
    if ($inherited.Value -and -not $inherited.Param) {
        Write-Warning ("{0}={1} was already set in this shell and is retargeting this build. Clear it with `$env:{0} = `$null, or open a new terminal." -f $inherited.Name, $inherited.Value)
    }
}

if (-not $AppxVersion -and -not $verFileExisted) {
    Write-Warning "No .local\app_build.txt in this worktree, so the appx stamps $appVersion. Anything already installed on the console at a higher version will not be replaced by it."
}

function Stop-BuildBlockingProcesses {
    param(
        [Parameter(Mandatory = $true)]
        [string]$PackageName,

        [Parameter(Mandatory = $true)]
        [string]$RootPath,

        [Parameter(Mandatory = $true)]
        [string]$PackageContentPath,

        [Parameter(Mandatory = $true)]
        [string]$OutputPath,

        [string[]]$LockPaths = @()
    )

    $rootMatch = $RootPath.Replace('\', '\\')
    $pkgMatch = $PackageContentPath.Replace('\', '\\')
    $outMatch = $OutputPath.Replace('\', '\\')

    function Get-RestartManagerLockingProcessIds {
        param(
            [Parameter(Mandatory = $true)]
            [string[]]$Paths
        )

        $existingPaths = @($Paths | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })
        if (-not $existingPaths) { return @() }

        if (-not ("BuildRestartManager" -as [type])) {
            Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class BuildRestartManager
{
    const int CCH_RM_SESSION_KEY = 32;
    const int ERROR_MORE_DATA = 234;

    [StructLayout(LayoutKind.Sequential)]
    struct FILETIME
    {
        public uint dwLowDateTime;
        public uint dwHighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct RM_UNIQUE_PROCESS
    {
        public int dwProcessId;
        public FILETIME ProcessStartTime;
    }

    enum RM_APP_TYPE
    {
        RmUnknownApp = 0,
        RmMainWindow = 1,
        RmOtherWindow = 2,
        RmService = 3,
        RmExplorer = 4,
        RmConsole = 5,
        RmCritical = 1000
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct RM_PROCESS_INFO
    {
        public RM_UNIQUE_PROCESS Process;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
        public string strAppName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        public string strServiceShortName;
        public RM_APP_TYPE ApplicationType;
        public uint AppStatus;
        public uint TSSessionId;
        [MarshalAs(UnmanagedType.Bool)]
        public bool bRestartable;
    }

    [DllImport("rstrtmgr.dll", CharSet = CharSet.Unicode)]
    static extern int RmStartSession(out uint pSessionHandle, int dwSessionFlags, StringBuilder strSessionKey);

    [DllImport("rstrtmgr.dll", CharSet = CharSet.Unicode)]
    static extern int RmRegisterResources(uint pSessionHandle, uint nFiles, string[] rgsFilenames, uint nApplications, IntPtr rgApplications, uint nServices, string[] rgsServiceNames);

    [DllImport("rstrtmgr.dll")]
    static extern int RmGetList(uint dwSessionHandle, out uint pnProcInfoNeeded, ref uint pnProcInfo, [In, Out] RM_PROCESS_INFO[] rgAffectedApps, ref uint lpdwRebootReasons);

    [DllImport("rstrtmgr.dll")]
    static extern int RmEndSession(uint pSessionHandle);

    public static int[] GetLockingProcessIds(string[] paths)
    {
        uint handle;
        var key = new StringBuilder(CCH_RM_SESSION_KEY + 1);
        int result = RmStartSession(out handle, 0, key);
        if (result != 0) return new int[0];

        try
        {
            result = RmRegisterResources(handle, (uint)paths.Length, paths, 0, IntPtr.Zero, 0, null);
            if (result != 0) return new int[0];

            uint needed;
            uint count = 0;
            uint reasons = 0;
            result = RmGetList(handle, out needed, ref count, null, ref reasons);
            if (result != ERROR_MORE_DATA || needed == 0) return new int[0];

            count = needed;
            var processes = new RM_PROCESS_INFO[count];
            result = RmGetList(handle, out needed, ref count, processes, ref reasons);
            if (result != 0) return new int[0];

            var ids = new List<int>();
            for (int i = 0; i < count; i++)
            {
                int id = processes[i].Process.dwProcessId;
                if (!ids.Contains(id)) ids.Add(id);
            }
            return ids.ToArray();
        }
        finally
        {
            RmEndSession(handle);
        }
    }
}
"@
        }

        return [BuildRestartManager]::GetLockingProcessIds($existingPaths)
    }

    $allProcesses = @(Get-CimInstance Win32_Process)
    $lockProcessIds = @()
    if ($LockPaths -and $LockPaths.Count -gt 0) {
        Write-Host "Checking file lockers..."
        $lockProcessIds = @(Get-RestartManagerLockingProcessIds -Paths $LockPaths | Where-Object { $_ -and $_ -ne $PID })
    }

    $matches = $allProcesses |
        Where-Object {
            $name = $_.Name
            $path = [string]$_.ExecutablePath
            $cmd = [string]$_.CommandLine
            $matched = $false

            if ($_.ProcessId -ne $PID) {
                if ($lockProcessIds -contains $_.ProcessId) { $matched = $true }
                if ($name -ieq "MC.Xbox.exe") { $matched = $true }
                if ($PackageName -and ($path -like "*$PackageName*" -or $cmd -like "*$PackageName*")) { $matched = $true }

                $isPackagingTool = $name -ieq "makeappx.exe" -or $name -ieq "signtool.exe"
                if ($isPackagingTool -and (
                    $cmd -like "*$RootPath*" -or
                    $cmd -like "*$rootMatch*" -or
                    $cmd -like "*$PackageContentPath*" -or
                    $cmd -like "*$pkgMatch*" -or
                    $cmd -like "*$OutputPath*" -or
                    $cmd -like "*$outMatch*")) {
                    $matched = $true
                }
            }

            $matched
        }

    if (-not $matches) {
        Write-Host "No running app/package processes found."
        return
    }

    Write-Host "Stopping running app/package processes..."
    $restartExplorer = $false
    foreach ($proc in $matches) {
        Write-Host "  Stop PID $($proc.ProcessId) $($proc.Name)"
        if ($proc.Name -ieq "explorer.exe") {
            $restartExplorer = $true
        }
        Stop-Process -Id $proc.ProcessId -Force -ErrorAction SilentlyContinue
    }

    Start-Sleep -Milliseconds 500
    if ($restartExplorer) {
        Start-Process explorer.exe
    }
}

if (-not $SkipStopAppProcesses) {
    $packageName = $sourceManifest.Package.Identity.Name
    $lockPaths = if ($StopFileLockers) { @($appx) } else { @() }
    Stop-BuildBlockingProcesses `
        -PackageName $packageName `
        -RootPath $root `
        -PackageContentPath $pkg `
        -OutputPath $appx `
        -LockPaths $lockPaths
}

Ensure-Dir $buildDir, $outDir, $certDir, $mcBuildDir, $glfwBuildDir

Write-Host "=== Generating runtime_config.h ==="
# Token-substitute MC.Xbox/runtime_config.h.in into the build dir. App.cpp
# picks it up via the INCLUDE path below. Regenerated every build so the
# header always matches the currently selected MC version.
$runtimeConfigTemplate = Join-Path $root "MC.Xbox\runtime_config.h.in"
$runtimeConfigOutput   = Join-Path $mcBuildDir "runtime_config.h"
if (-not (Test-Path $runtimeConfigTemplate)) { throw "runtime_config.h.in not found at $runtimeConfigTemplate" }
$runtimeConfigContent = [System.IO.File]::ReadAllText($runtimeConfigTemplate)
$runtimeConfigContent = $runtimeConfigContent.Replace('@@MC_VERSION@@',           $ProjectConfig.MinecraftVersion)
$runtimeConfigContent = $runtimeConfigContent.Replace('@@FABRIC_LOADER_VERSION@@', $ProjectConfig.FabricLoaderVersion)
$runtimeConfigContent = $runtimeConfigContent.Replace('@@MC_ASSET_INDEX@@',       $ProjectConfig.MinecraftAssetIndex)
$runtimeConfigContent = $runtimeConfigContent.Replace('@@RELEASE_CHANNEL@@',      $ReleaseChannel)
if ($runtimeConfigContent -match '@@[A-Z_]+@@') { throw "runtime_config.h still contains unsubstituted tokens after generation: $($Matches[0])" }
[System.IO.File]::WriteAllText($runtimeConfigOutput, $runtimeConfigContent)
Write-Host "runtime_config.h written for MC $($ProjectConfig.MinecraftVersion) / fabric-loader $($ProjectConfig.FabricLoaderVersion) / asset index $($ProjectConfig.MinecraftAssetIndex)"

Write-Host "=== Building MC.Xbox.exe ==="
$mcSources = @(
    Get-ChildItem (Join-Path $root "MC.Xbox") -Recurse -File -Include *.cpp, *.c, *.h, *.hpp
    Get-ChildItem (Join-Path $root "mouse_support") -Recurse -File -Include *.cpp, *.h
) | Select-Object -ExpandProperty FullName
$mcStampPath = Join-Path $mcBuildDir "MC.Xbox.stamp"
$mcStamp = New-BuildStamp `
    -Values @("mc_xbox_exe", $tools.ClExe, $sdkVer, $jreSrc, ($CommonClFlags -join " ")) `
    -ContentFiles (@($PSCommandPath, $runtimeConfigOutput) + $mcSources)
$mcNeedsBuild = -not (Test-BuildStampCurrent -StampPath $mcStampPath -Stamp $mcStamp -RequiredOutputs @($mcExe))

if ($mcNeedsBuild) {
    Push-Location (Join-Path $root "MC.Xbox")

    $env:INCLUDE = "$mcBuildDir;$($tools.MsvcRoot)\include;${sdkRoot}Include\$sdkVer\ucrt;${sdkRoot}Include\$sdkVer\shared;${sdkRoot}Include\$sdkVer\um;${sdkRoot}Include\$sdkVer\winrt;${sdkRoot}Include\$sdkVer\cppwinrt;$jreSrc\include;$jreSrc\include\win32"
    $env:LIB = "$($tools.MsvcRoot)\lib\x64;${sdkRoot}Lib\$sdkVer\ucrt\x64;${sdkRoot}Lib\$sdkVer\um\x64"

    & $tools.ClExe App.cpp launch\app_globals.cpp common\launcher_common.cpp common\i18n.cpp common\themes.cpp common\crash_report.cpp mods\mod_defaults.cpp mods\mod_source.cpp mods\curseforge.cpp mods\manual_downloads.cpp mods\modpack_io.cpp mods\world_io.cpp net\http_client.cpp net\update_check.cpp profiles\profiles.cpp net\html_translate.cpp net\remote_file_server.cpp net\web_relay_server.cpp auth\minecraft_auth.cpp ui\launcher_ui.cpp ui\launcher_mouse.cpp ui\mods_ui_globals.cpp mods\mods_browser.cpp launch\runtime_manager.cpp launch\minecraft_launch.cpp launch\launch_internal.cpp launch\loaders\loader_common.cpp launch\loaders\loader.cpp launch\loaders\babric.cpp launch\loaders\fabric.cpp launch\loaders\neoforge.cpp launch\loaders\forge.cpp launch\loaders\cleanroom.cpp telemetry\telemetry.cpp telemetry\crash_fingerprint.cpp telemetry\crash_parse.cpp telemetry\compat_feed.cpp third_party\miniz\miniz.c /std:c++17 /EHsc $CommonClFlags /O2 /GL /Gw /MP /DNDEBUG /D_UNICODE /DUNICODE /D_WIN32_WINNT=0x0A00 /D_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS /DMINIZ_NO_STDIO /DMINIZ_NO_TIME /I. /Icommon /Inet /Iauth /Iui /Imods /Iprofiles /Ilaunch /Ilaunch\loaders /Itelemetry /I..\mouse_support /Fo"$mcBuildDir\" `
        /DWINAPI_FAMILY=WINAPI_FAMILY_APP `
        /link /LTCG /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup /MACHINE:X64 `
        /OUT:"$mcExe" kernel32.lib shell32.lib runtimeobject.lib windowsapp.lib ole32.lib oleaut32.lib d2d1.lib dwrite.lib d3d11.lib dxgi.lib windowscodecs.lib winhttp.lib bcrypt.lib ws2_32.lib
    if ($LASTEXITCODE -ne 0) { throw "Compile failed" }
    Pop-Location
    Set-BuildStamp -StampPath $mcStampPath -Stamp $mcStamp
    Write-Host "MC.Xbox.exe built"
} else {
    Write-Host "MC.Xbox.exe up to date, skipping compile."
}

Write-Host "=== Building mouse support DLL ==="
& (Join-Path $root "mouse_support\build_mouse_support.ps1") -OutputDir $mouseSupportBuildDir
if (-not (Test-Path $mouseSupportDll)) { throw "mouse_support DLL missing after build: $mouseSupportDll" }

Write-Host "=== Building GLFW CoreWindow shim ==="
& (Join-Path $root "glfw_shim\build_glfw.ps1") -OutputDir $glfwBuildDir -MouseSupportLib $mouseSupportLib -MouseSupportInclude (Join-Path $root "mouse_support")
if (-not (Test-Path $shimDll)) { throw "GLFW shim DLL missing after build: $shimDll" }

# SDL3 is required by Minecraft 26.3+. This launcher ships a multi-version
# catalog, so decide from every supported catalog entry, not only the build's
# default MC_VERSION (which may still be 1.21.11).
$catalogRequiresSdl3 = $false
$versionCatalogPath = Join-Path $root $ProjectConfig.VersionCatalog
if (Test-Path $versionCatalogPath) {
    foreach ($entry in (Import-Csv $versionCatalogPath -Delimiter "`t")) {
        if ([string]$entry.loader -eq "cleanroom") {
            $catalogRequiresSdl3 = $true
            break
        }
        if ([string]$entry.minecraftVersion -match '^\s*(\d+)\.(\d+)') {
            $major = [int]$Matches[1]
            $minor = [int]$Matches[2]
            if ($major -gt 26 -or ($major -eq 26 -and $minor -ge 3)) {
                $catalogRequiresSdl3 = $true
                break
            }
        }
    }
}
$selectedVersionRequiresSdl3 = $false
if ([string]$ProjectConfig.MinecraftVersion -match '^\s*(\d+)\.(\d+)') {
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    $selectedVersionRequiresSdl3 = ($major -gt 26 -or ($major -eq 26 -and $minor -ge 3))
}
$packageSdl3ForTarget = $catalogRequiresSdl3 -or $selectedVersionRequiresSdl3
$sdl3BuildOutput = Join-Path $buildDir "sdl3-uwp"
$sdl3Source = Join-Path $sdl3BuildOutput "SDL3.dll"
if ($packageSdl3ForTarget) {
    Write-Host "Building patched SDL3-UWP for the embedded JVM..."
    & (Join-Path $root "sdl3_uwp\build_sdl3.ps1") -OutputDir $sdl3BuildOutput
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $sdl3Source -PathType Leaf)) {
        throw "Patched SDL3-UWP build did not produce SDL3.dll: $sdl3Source"
    }
}

Write-Host "=== Building Xbox compatibility mod ==="
& (Join-Path $root "compat_mod\build_compat_mod.ps1")

Write-Host "=== Building default Fabric controller mod ==="
& (Join-Path $root "controller_mod\fabric\build_fabric_controller_mod.ps1") `
    -MinecraftVersion $ProjectConfig.MinecraftVersion `
    -LoaderVersion $ProjectConfig.FabricLoaderVersion `
    -OutputDir (Join-Path $gameDir "mods")

Write-Host "=== Assembling PackageContent ==="
Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
Ensure-Dir (Join-Path $pkg "Assets")
Ensure-Dir (Join-Path $pkg "natives")
Ensure-Dir (Join-Path $pkg "graphics\mesa")
# runtime/ holds only launcher-owned or intentionally patched runtime pieces.
# Mojang/Fabric game files are downloaded into LocalState after auth.
Ensure-Dir (Join-Path $pkg "runtime")
Ensure-Dir (Join-Path $pkg "runtime\log_configs")
Ensure-Dir (Join-Path $pkg "runtime\bundled-mods")
Ensure-Dir (Join-Path $pkg "runtime\libraries")

Copy-Item $mcExe (Join-Path $pkg "MC.Xbox.exe")

$manifestOut = Join-Path $pkg "AppxManifest.xml"
$manifestText = [System.IO.File]::ReadAllText($manifestSourcePath)
$manifestText = [regex]::Replace($manifestText, '(<Identity\b[^>]*\bVersion=")\d+\.\d+\.\d+\.\d+(")', ('${1}' + $appVersion + '${2}'))
[System.IO.File]::WriteAllText($manifestOut, $manifestText)
Write-Host "App package version: $appVersion"

Write-Host "Copying launcher-owned runtime files..."
$versionCatalogSource = Join-Path $root $ProjectConfig.VersionCatalog
if (-not (Test-Path $versionCatalogSource)) {
    throw "Version catalog not found at $versionCatalogSource"
}
Copy-Item $versionCatalogSource (Join-Path $pkg "runtime\version_catalog.tsv") -Force
Write-Host "Version catalog: $versionCatalogSource"

$recommendedModsSource = Join-Path $root "config\recommended-mods.json"
if (-not (Test-Path $recommendedModsSource)) {
    throw "Recommended mods file not found at $recommendedModsSource"
}
Copy-Item $recommendedModsSource (Join-Path $pkg "runtime\recommended-mods.json") -Force
Write-Host "Recommended mods: $recommendedModsSource"

# the launcher shows this when it cannot reach GitHub for a newer copy
$changelogSource = Join-Path $root "CHANGELOG.md"
if (-not (Test-Path $changelogSource)) {
    throw "Changelog not found at $changelogSource"
}
Copy-Item $changelogSource (Join-Path $pkg "CHANGELOG.md") -Force

$languageSource = Join-Path $root "MC.Xbox\lang"
Ensure-Dir (Join-Path $pkg "lang")
Copy-Item (Join-Path $languageSource "*.json") (Join-Path $pkg "lang") -Force

# NeoForge client jars are derived from the Minecraft client. Keep them out of normal and
# nightly builds; opt in only for private diagnostics while on-device generation is being fixed.
$prebuiltLibs = Join-Path $root "prebuilt\neoforge\libraries"
if (($IncludePrebuiltNeoForgeArtifacts -or $env:BANDIT_INCLUDE_PREBUILT_NEOFORGE_ARTIFACTS -eq "1") -and (Test-Path $prebuiltLibs)) {
    $prebuiltDst = Join-Path $pkg "runtime\libraries"
    Get-ChildItem $prebuiltLibs -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($prebuiltLibs.Length).TrimStart('\')
        $dst = Join-Path $prebuiltDst $rel
        Ensure-Dir (Split-Path $dst -Parent)
        Copy-Item $_.FullName $dst -Force
    }
    Write-Host "Packaged prebuilt NeoForge client jars from $prebuiltLibs"
} elseif (Test-Path $prebuiltLibs) {
    Write-Host "Skipping prebuilt NeoForge client jars. Use -IncludePrebuiltNeoForgeArtifacts for private diagnostics."
}

function Ensure-FabricLoaderJar {
    param([Parameter(Mandatory = $true)][string]$LoaderVersion)

    $loaderRelative = "net\fabricmc\fabric-loader\$LoaderVersion\fabric-loader-$LoaderVersion.jar"
    $loaderSrc = Join-Path $gameDir "libraries\$loaderRelative"
    $loaderUrl = "https://maven.fabricmc.net/net/fabricmc/fabric-loader/$LoaderVersion/fabric-loader-$LoaderVersion.jar"
    Save-RemoteFile -Uri $loaderUrl -Path $loaderSrc

    & (Join-Path $root "scripts\patch-fabric.ps1") -LoaderVersion $LoaderVersion

    $loaderDst = Join-Path $pkg "runtime\libraries\$loaderRelative"
    Ensure-Dir (Split-Path $loaderDst -Parent)
    Copy-Item $loaderSrc $loaderDst -Force
    Write-Host "Packaged patched Fabric loader $LoaderVersion"
}

function Ensure-TinyRemapperJar {
    param([Parameter(Mandatory = $true)][string]$TinyRemapperVersion)

    $tinyRelative = "net\fabricmc\tiny-remapper\$TinyRemapperVersion\tiny-remapper-$TinyRemapperVersion.jar"
    $tinySrc = Join-Path $gameDir "libraries\$tinyRelative"
    $tinyUrl = "https://maven.fabricmc.net/net/fabricmc/tiny-remapper/$TinyRemapperVersion/tiny-remapper-$TinyRemapperVersion.jar"
    Save-RemoteFile -Uri $tinyUrl -Path $tinySrc

    $java = Resolve-JavaHome
    $jarExe = Join-Path $java "bin\jar.exe"
    $tmp = Join-Path $buildDir "patch-tinyremapper\$TinyRemapperVersion"
    $srcTmp = Join-Path $tmp "src\net\fabricmc\tinyremapper"
    $classesTmp = Join-Path $tmp "classes"
    $jarTmp = Join-Path $tmp "jar"
    $patchedTiny = Join-Path $tmp "tiny-remapper-$TinyRemapperVersion-patched.jar"
    $tinyPatchSources = @("FileSystemReference.java", "FileSystemHandler.java", "OutputConsumerPath.java" | ForEach-Object { Join-Path $root "patch\$_" })
    $tinyStampPath = Join-Path $buildDir "patch-tinyremapper\$TinyRemapperVersion.stamp"
    $tinyStamp = New-BuildStamp `
        -Values @("tinyremapper_patch", $TinyRemapperVersion, $java) `
        -ContentFiles (@($PSCommandPath) + $tinyPatchSources) `
        -DependencyFiles @($tinySrc)

    if (-not (Test-BuildStampCurrent -StampPath $tinyStampPath -Stamp $tinyStamp -RequiredOutputs @($patchedTiny))) {
        Write-Host "Patching TinyRemapper $TinyRemapperVersion for Xbox filesystem..."
        Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
        Ensure-Dir $srcTmp, $classesTmp, $jarTmp

        foreach ($name in @("FileSystemReference.java", "FileSystemHandler.java", "OutputConsumerPath.java")) {
            $sourcePath = Join-Path $root "patch\$name"
            $sourceText = [System.IO.File]::ReadAllText($sourcePath)
            $sourceText = $sourceText.Replace(
                "package net.fabricmc.loader.impl.lib.tinyremapper;",
                "package net.fabricmc.tinyremapper;")
            [System.IO.File]::WriteAllText((Join-Path $srcTmp $name), $sourceText)
        }

        & (Join-Path $java "bin\javac.exe") --release 21 -cp $tinySrc -d $classesTmp `
            (Join-Path $srcTmp "FileSystemReference.java") `
            (Join-Path $srcTmp "FileSystemHandler.java") `
            (Join-Path $srcTmp "OutputConsumerPath.java")
        if ($LASTEXITCODE -ne 0) { throw "TinyRemapper patch compile failed for $TinyRemapperVersion" }

        Push-Location $jarTmp
        & $jarExe xf $tinySrc
        Pop-Location
        if ($LASTEXITCODE -ne 0) { throw "TinyRemapper JAR extract failed for $TinyRemapperVersion" }

        $classFiles = Get-ChildItem -LiteralPath $classesTmp -Recurse -Filter "*.class"
        foreach ($classFile in $classFiles) {
            $relativePath = $classFile.FullName.Substring($classesTmp.Length).TrimStart('\', '/')
            $dst = Join-Path $jarTmp $relativePath
            Ensure-Dir (Split-Path $dst -Parent)
            Copy-Item -LiteralPath $classFile.FullName -Destination $dst -Force
            Write-Host "  injected $($relativePath.Replace('\', '/'))"
        }

        $metaInf = Join-Path $jarTmp "META-INF"
        if (Test-Path $metaInf) {
            Get-ChildItem -LiteralPath $metaInf -File |
                Where-Object { $_.Name -match '\.(SF|RSA|DSA|EC)$' } |
                ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force }
        }
        $manifest = Join-Path $jarTmp "META-INF\MANIFEST.MF"
        $manifestCopy = Join-Path $tmp "MANIFEST.MF"
        if (Test-Path $manifest) {
            Copy-Item -LiteralPath $manifest -Destination $manifestCopy -Force
            Remove-Item -LiteralPath $manifest -Force
        }
        if (Test-Path $manifestCopy) {
            & $jarExe cfm $patchedTiny $manifestCopy -C $jarTmp .
        } else {
            & $jarExe cf $patchedTiny -C $jarTmp .
        }
        if ($LASTEXITCODE -ne 0) { throw "TinyRemapper JAR repack failed for $TinyRemapperVersion" }
        Set-BuildStamp -StampPath $tinyStampPath -Stamp $tinyStamp
    }

    $tinyDst = Join-Path $pkg "runtime\libraries\$tinyRelative"
    Ensure-Dir (Split-Path $tinyDst -Parent)
    Copy-Item $patchedTiny $tinyDst -Force
    Write-Host "Packaged patched TinyRemapper $TinyRemapperVersion"
}

$catalog = @(Import-Csv -Path $versionCatalogSource -Delimiter "`t")
$manifestTargets = @(
    $catalog |
        Where-Object { $_.loader -and $_.loaderVersion -and $_.loaderVersion -ne "selected" -and $_.loaderVersion -ne "none" }
)
$fabricTargets = @($manifestTargets | Where-Object { $_.loader -eq "fabric" })
$forgeTargets = @($manifestTargets | Where-Object { $_.loader -eq "forge" })
$neoForgeTargets = @($manifestTargets | Where-Object { $_.loader -eq "neoforge" })
$cleanroomTargets = @($manifestTargets | Where-Object { $_.loader -eq "cleanroom" })
$babricTargets = @($manifestTargets | Where-Object { $_.loader -eq "babric" })
function Test-ForgeControllerTarget {
    param([Parameter(Mandatory = $true)]$Target)

    return $Target.loader -eq "forge" -and $Target.controllerProvider -eq "forge"
}

function Test-FabricControllerTarget {
    param([Parameter(Mandatory = $true)]$Target)

    return $Target.loader -eq "fabric" -and $Target.controllerProvider -eq "fabric"
}

function Test-NeoForgeControllerTarget {
    param([Parameter(Mandatory = $true)]$Target)

    return $Target.loader -eq "neoforge" -and $Target.controllerProvider -eq "neoforge"
}

$fabricLoaderVersions = @($ProjectConfig.FabricLoaderVersion) + @($fabricTargets | ForEach-Object { $_.loaderVersion }) + @($babricTargets | ForEach-Object { $_.loaderVersion }) |
    Where-Object { $_ } |
    Select-Object -Unique
foreach ($loaderVersion in $fabricLoaderVersions) {
    try {
        Ensure-FabricLoaderJar -LoaderVersion $loaderVersion
    } catch {
        if ($loaderVersion -eq $ProjectConfig.FabricLoaderVersion) {
            throw
        }
        Add-BuildFailure -Stage "Patched Fabric loader" -Target $loaderVersion -Reason $_.Exception.Message
    }
}
if ($fabricLoaderVersions -contains "0.14.25") {
    Ensure-TinyRemapperJar -TinyRemapperVersion "0.8.2"
}
# Bundled mods (compat mod, optionally diagnostics) live under runtime\bundled-mods.
# App.cpp copies them into LocalState\game\mods on launch.
foreach ($name in @("banditvault-xbox-compat-1.0.0.jar", "banditvault-fabric-controller-1.0.0.jar")) {
    $source = Join-Path $gameDir "mods\$name"
    if (-not (Test-JarComplete $source)) { throw "Required bundled mod missing or incomplete $source" }
    Copy-Item -LiteralPath $source -Destination (Join-Path $pkg "runtime\bundled-mods\$name") -Force
}

Write-Host "Copying natives..."
Copy-Item (Join-Path $nativesSourceDir "*.dll") (Join-Path $pkg "natives\")

Write-Host "Extracting JNA native..."
Add-Type -AssemblyName System.IO.Compression.FileSystem
$jnaVersion = $ProjectConfig.JnaVersion
$jnaJar = Join-Path $gameDir "libraries\net\java\dev\jna\jna\$jnaVersion\jna-$jnaVersion.jar"
if (Test-Path $jnaJar) {
    $zip = [System.IO.Compression.ZipFile]::OpenRead($jnaJar)
    try {
        $entry = $zip.Entries | Where-Object { $_.FullName -eq "com/sun/jna/win32-x86-64/jnidispatch.dll" } | Select-Object -First 1
        if ($entry) {
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $pkg "natives\jnidispatch.dll"), $true)
            Write-Host "JNA: jnidispatch.dll"
        } else {
            Write-Warning "win32-x86-64/jnidispatch.dll not found in $jnaJar"
        }
    } finally {
        $zip.Dispose()
    }
}

Write-Host "Copying GLFW shim..."
Copy-Item $shimDll (Join-Path $pkg "natives\glfw.dll") -Force
Copy-Item $mouseSupportDll (Join-Path $pkg "mouse_support.dll") -Force
Copy-Item $mouseSupportDll (Join-Path $pkg "natives\mouse_support.dll") -Force

if ($packageSdl3ForTarget) {
    Copy-Item -LiteralPath $sdl3Source -Destination (Join-Path $pkg "natives\\SDL3.dll") -Force
    Write-Host "SDL3 UWP prebuilt copied to natives\\SDL3.dll"
}

Write-Host "Copying Mesa runtime..."
$mesaRuntime = Resolve-MesaRuntimeDir -MesaRuntimeDir $MesaRuntimeDir
Write-Host "Mesa runtime source: $mesaRuntime"

$mesaDestinations = @(
    $pkg,
    (Join-Path $pkg "natives"),
    (Join-Path $pkg "graphics\mesa")
)
foreach ($destination in $mesaDestinations) {
    Ensure-Dir $destination
}

$mesaMissing = @()
foreach ($dll in Get-MesaRuntimeDllNames) {
    $source = Join-Path $mesaRuntime $dll
    if (-not (Test-Path $source -PathType Leaf)) {
        $mesaMissing += $dll
        Write-Warning "Mesa runtime file not found: $source"
        continue
    }

    foreach ($destination in $mesaDestinations) {
        $target = Join-Path $destination $dll
        Copy-Item $source $target -Force
        if (-not (Test-Path $target -PathType Leaf)) {
            throw "Mesa runtime copy verification failed: $target"
        }
    }
    Write-Host "Mesa copied to package root, natives, and graphics\mesa: $dll"
}

# Validate the Vulkan runtime as one atomic loader + ICD set. Copying a
# manifest without its ICD (or a loader without a manifest) creates a package
# that looks Vulkan-enabled but cannot enumerate the Dozen driver.
$vulkanRuntimeReady = $true
$vulkanRequiredFiles = @("vulkan-1.dll", "vulkan_dzn.dll", "dzn_icd.x86_64.json")
foreach ($fileName in $vulkanRequiredFiles) {
    $source = Join-Path $mesaRuntime $fileName
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        $vulkanRuntimeReady = $false
        Write-Warning "Vulkan runtime incomplete: missing $fileName in $mesaRuntime"
    }
}

if ($vulkanRuntimeReady) {
    try {
        $icdManifestPath = Join-Path $mesaRuntime "dzn_icd.x86_64.json"
        $icdManifest = Get-Content -LiteralPath $icdManifestPath -Raw | ConvertFrom-Json
        $icdLibrary = [string]$icdManifest.ICD.library_path
        if (-not $icdLibrary -or [System.IO.Path]::IsPathRooted($icdLibrary) -or
            $icdLibrary -match '(^|[\\/])\.\.([\\/]|$)') {
            throw "ICD.library_path must be a safe relative path."
        }
        if ([string]$icdManifest.ICD.library_arch -ne "64") {
            throw "Dozen ICD manifest must declare library_arch=64 for this x64 UWP package."
        }
        if (-not (Test-Path -LiteralPath (Join-Path $mesaRuntime $icdLibrary) -PathType Leaf)) {
            throw "ICD library_path '$icdLibrary' does not resolve beside the manifest."
        }
        foreach ($destination in $mesaDestinations) {
            foreach ($fileName in $vulkanRequiredFiles) {
                if (-not (Test-Path -LiteralPath (Join-Path $destination $fileName) -PathType Leaf)) {
                    throw "Vulkan runtime copy verification failed: $(Join-Path $destination $fileName)"
                }
            }
            if (-not (Test-Path -LiteralPath (Join-Path $destination $icdLibrary) -PathType Leaf)) {
                throw "Packaged Dozen ICD library is missing beside manifest: $destination"
            }
        }
        Write-Host "Vulkan runtime package validated: loader + x64 Dozen ICD ($($icdManifest.ICD.api_version)); this does not imply GLFW/CoreWindow presentation support."
    } catch {
        $vulkanRuntimeReady = $false
        Write-Warning "Vulkan runtime validation failed: $($_.Exception.Message)"
    }
}

if (-not $vulkanRuntimeReady) {
    Write-Warning "Vulkan runtime is not ready. The launcher must retain OpenGL as the supported graphics path."
}

$manifestGenerator = Join-Path $root "scripts\new-download-manifest.ps1"
$manifestCacheRoot = Join-Path (Get-ConfigPath "StagingDir") "cache\manifests"
Ensure-Dir $manifestCacheRoot

function Test-VersionManifestContract {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$MinecraftVersion,
        [Parameter(Mandatory = $true)][string]$Loader,
        [Parameter(Mandatory = $true)][string]$LoaderVersion
    )
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }

    $lines = @(Get-Content -LiteralPath $Path)
    if ($lines.Count -lt 8) { return $false }

    $metadata = @{}
    $hasEntryHeader = $false
    $validEntryCount = 0
    foreach ($rawLine in $lines) {
        $line = ([string]$rawLine).TrimStart([char]0xFEFF).Trim()
        if ($line -match '^#\s*(minecraftVersion|loader|loaderVersion)\s+(.+?)\s*$') {
            $metadata[$Matches[1]] = $Matches[2].Trim()
            continue
        }
        if ($line -match '^# path\s+sha1\s+size\s+url
            continue
        }
        if (-not $line -or $line.StartsWith('#')) { continue }

        $columns = $line -split "`t", 4
        if ($columns.Count -eq 4 -and
            $columns[0] -and
            $columns[1] -match '^[0-9a-fA-F]{40}$' -and
            $columns[2] -match '^\d+$' -and
            $columns[3] -match '^https?://') {
            $validEntryCount++
        }
    }

    return (
        $metadata.ContainsKey("minecraftVersion") -and $metadata["minecraftVersion"] -eq $MinecraftVersion -and
        $metadata.ContainsKey("loader") -and $metadata["loader"] -eq $Loader -and
        $metadata.ContainsKey("loaderVersion") -and $metadata["loaderVersion"] -eq $LoaderVersion -and
        $hasEntryHeader -and $validEntryCount -gt 0
    )
}

function Copy-CachedVersionManifest {
    param(
        [Parameter(Mandatory = $true)][string]$MinecraftVersion,
        [Parameter(Mandatory = $true)][string]$Loader,
        [Parameter(Mandatory = $true)][string]$LoaderVersion,
        [Parameter(Mandatory = $true)][string]$OutputPath
    )

    $targetId = "$MinecraftVersion-$Loader-$LoaderVersion"
    $cachePath = Join-Path $manifestCacheRoot "$targetId.tsv"
    $stampPath = "$cachePath.stamp"
    $stamp = New-BuildStamp -Values @("download_manifest", $MinecraftVersion, $Loader, $LoaderVersion) -ContentFiles @($manifestGenerator, (Join-Path $root "scripts\common.ps1"))
    $cacheValid = Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion
    if ($Loader -eq "babric") { $cacheValid = $false }

    if ($cacheValid -and (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cachePath))) {
        Write-Host "Download manifest up to date: $targetId"
    } else {
        Write-Host "Generating download manifest: $targetId"
        Remove-Item -LiteralPath $cachePath,$stampPath -Force -ErrorAction SilentlyContinue
        $manifestArgs = @{
            MinecraftVersion = $MinecraftVersion
            Loader = $Loader
            LoaderVersion = $LoaderVersion
            OutputPath = $cachePath
        }
        & $manifestGenerator @manifestArgs
        if (-not (Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
            throw "Generated download manifest failed validation for $targetId; refusing to package a catalog entry without a usable manifest."
        }
        Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    }

    Ensure-Dir (Split-Path $OutputPath -Parent)
    Copy-Item -LiteralPath $cachePath -Destination $OutputPath -Force
    if (-not (Test-VersionManifestContract -Path $OutputPath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
        throw "Packaged download manifest failed validation for $targetId at $OutputPath."
    }
}

$defaultDownloadManifest = Join-Path $pkg "download_manifest.tsv"
Copy-CachedVersionManifest `
    -MinecraftVersion $ProjectConfig.MinecraftVersion `
    -Loader "fabric" `
    -LoaderVersion $ProjectConfig.FabricLoaderVersion `
    -OutputPath $defaultDownloadManifest

$manifestsDir = Join-Path $pkg "runtime\manifests"
Ensure-Dir $manifestsDir
$defaultTargetId = "$($ProjectConfig.MinecraftVersion)-fabric-$($ProjectConfig.FabricLoaderVersion)"
Ensure-Dir (Join-Path $pkg "runtime\version-mods\$defaultTargetId")
foreach ($name in @("banditvault-xbox-compat-1.0.0.jar", "banditvault-fabric-controller-1.0.0.jar")) {
    Copy-Item (Join-Path $pkg "runtime\bundled-mods\$name") (Join-Path $pkg "runtime\version-mods\$defaultTargetId\$name") -Force
}
Copy-Item -Force $defaultDownloadManifest (Join-Path $manifestsDir "$defaultTargetId.tsv")
Write-Host "Default per-version manifest: $defaultTargetId.tsv"

if (-not $SkipVersionManifests) {
    foreach ($row in $manifestTargets) {
        $lv = $row.loaderVersion
        $loader = $row.loader.ToLowerInvariant()
        $targetId = "$($row.minecraftVersion)-$loader-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $out = Join-Path $manifestsDir "$targetId.tsv"
        try {
            Copy-CachedVersionManifest `
                -MinecraftVersion $row.minecraftVersion `
                -Loader $loader `
                -LoaderVersion $lv `
                -OutputPath $out
        } catch {
            if ($loader -eq "babric" -or $loader -eq "cleanroom") {
                throw "Required runtime manifest generation failed for $targetId. Refusing to package an APPX that advertises this version without its manifest. $($_.Exception.Message)"
            }
            Add-BuildFailure -Stage "Download manifest" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $out) { Remove-Item -Force $out }
        }
    }
} else {
    if ($babricTargets.Count -gt 0 -or $cleanroomTargets.Count -gt 0) {
        throw "-SkipVersionManifests cannot be used while Babric or Cleanroom versions are present in the catalog; their runtime manifests are mandatory."
    }
    Write-Host "Skipping extra per-version manifests (-SkipVersionManifests)"
}

# Never ship a catalog entry whose per-version manifest is absent or empty.
foreach ($row in @($babricTargets) + @($cleanroomTargets)) {
    $requiredTargetId = "$($row.minecraftVersion)-$($row.loader.ToLowerInvariant())-$($row.loaderVersion)"
    $requiredManifest = Join-Path $manifestsDir "$requiredTargetId.tsv"
    if (-not (Test-Path -LiteralPath $requiredManifest -PathType Leaf) -or
        (Get-Item -LiteralPath $requiredManifest).Length -le 0) {
        throw "Required per-version manifest missing or empty for $requiredTargetId. Refusing to create an unusable APPX."
    }
}

if (-not $SkipVersionManifests) {
    foreach ($row in $babricTargets) {
        $targetId = "$($row.minecraftVersion)-babric-$($row.loaderVersion)"
        $versionModsDir = Join-Path $pkg "runtime\version-mods\$targetId"
        Ensure-Dir $versionModsDir

        # Starac supplies the LWJGL 3.4.0 compatibility facade for Beta 1.7.3.
        # Its jar-in-jar dependencies include LWJGL, GLFW and Windows natives.
        $staracVersion = "fBYyB56e"
        $staracProject = "n9UZ6gzC"
        $staracRelative = "maven\modrinth\$staracProject\$staracVersion\$staracProject-$staracVersion.jar"
        $staracSource = Join-Path $gameDir "libraries\$staracRelative"
        $staracUri = "https://api.modrinth.com/maven/maven/modrinth/$staracProject/$staracVersion/$staracProject-$staracVersion.jar"
        Save-RemoteFile -Uri $staracUri -Path $staracSource
        if (-not (Test-JarComplete $staracSource)) {
            throw "Required Starac Babric runtime is missing or invalid: $staracSource"
        }
        Copy-Item -LiteralPath $staracSource -Destination (Join-Path $versionModsDir "starac-1.3.2+babric.jar") -Force
        Write-Host "Packaged Starac 1.3.2+babric for $targetId"
    }
}

if (-not $SkipVersionCompat) {
    $versionModsRoot = Join-Path $pkg "runtime\version-mods"
    Ensure-Dir $versionModsRoot
    foreach ($row in $fabricTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-fabric-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version compat mod: $targetId"
        try {
            & (Join-Path $root "compat_mod\build_compat_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -LoaderVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Compat mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
        if (Test-FabricControllerTarget -Target $row) {
            Write-Host "Building per-version Fabric controller mod: $targetId"
            try {
                & (Join-Path $root "controller_mod\fabric\build_fabric_controller_mod.ps1") `
                    -MinecraftVersion $row.minecraftVersion `
                    -LoaderVersion $lv `
                    -OutputDir $outDir
            } catch {
                Add-BuildFailure -Stage "Fabric controller mod" -Target $targetId -Reason $_.Exception.Message
            }
        } else {
            Write-Host "Skipping per-version Fabric controller mod for ${targetId}: no bundled controller provider for this target"
        }
    }
    foreach ($row in $forgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-forge-$lv"
        if (-not (Test-ForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version forge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version forge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\forge\build_forge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -ForgeVersion "$($row.minecraftVersion)-$lv" `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Forge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $cleanroomTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-cleanroom-$lv"
        try {
            & (Join-Path $root "patch\cleanroom\build_cleanroom_patch.ps1") `
                -CleanroomVersion $lv `
                -OutputJar (Join-Path $pkg "cleanroom-uwp-patch.jar")
        } catch {
            Add-BuildFailure -Stage "Cleanroom UWP patch" -Target $targetId -Reason $_.Exception.Message
        }
        if ($row.controllerProvider -ne "cleanroom") {
            Write-Host "Skipping per-version Cleanroom controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version Cleanroom controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\cleanroom\build_cleanroom_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -CleanroomVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Cleanroom controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $neoForgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-neoforge-$lv"
        if (-not (Test-NeoForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version NeoForge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version NeoForge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\neoforge\build_neoforge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -NeoForgeVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "NeoForge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
} else {
    Write-Host "Skipping per-version compat mods (-SkipVersionCompat)"
}

Copy-Item -Force (Join-Path $root "log_configs\client-uwp.xml") (Join-Path $pkg "runtime\log_configs\client-uwp.xml")

$screenshotSource = Join-Path $root "MC.Xbox\Assets\screenshots"
if (Test-Path $screenshotSource) {
    $screenshotTarget = Join-Path $pkg "Assets\screenshots"
    Ensure-Dir $screenshotTarget
    Copy-Item -Force (Join-Path $screenshotSource "*.png") $screenshotTarget
    Write-Host "Copied menu screenshot assets from $screenshotSource"
}

function Copy-PackagedJre {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$PackageRelativeDir,
        [Parameter(Mandatory = $true)][string]$SecurityPropertiesPath
    )

    $dest = Join-Path $pkg $PackageRelativeDir
    Write-Host "Copying JRE ($PackageRelativeDir)..."
    Write-Host "JRE source: $JavaHome"
    Copy-Item -Recurse $JavaHome $dest
    # jmods is jlink input, nothing at runtime opens it, and it is about 80 MB of every packaged jre
    $jmods = Join-Path $dest "jmods"
    if (Test-Path $jmods) { Remove-Item -Recurse -Force $jmods }
    Copy-Item $SecurityPropertiesPath (Join-Path $dest "conf\security\xbox.properties") -Force
}

function Build-JavaBaseUwpFilesystemPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java base UWP filesystem patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java base UWP filesystem patch cannot be generated." }
    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_base_uwp_filesystem_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java base UWP filesystem patch up to date: $OutputJar"
        return
    }
    Write-Host "Building Java base UWP filesystem patch: $OutputJar"
    $javaBasePatchDir = Join-Path $buildDir $WorkName
    $javaBasePatchSrcDir = Join-Path $javaBasePatchDir "src"
    $javaBasePatchClassesDir = Join-Path $javaBasePatchDir "classes"
    Remove-Item -Recurse -Force $javaBasePatchDir -ErrorAction SilentlyContinue
    Ensure-Dir `
        (Join-Path $javaBasePatchSrcDir "java\io"), `
        (Join-Path $javaBasePatchSrcDir "sun\nio\fs"), `
        $javaBasePatchClassesDir
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $fileEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/java/io/File.java" } | Select-Object -First 1
        if (-not $fileEntry) { throw "File.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($fileEntry.Open())
        try {
            $fileSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }

        $windowsPathEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/sun/nio/fs/WindowsPath.java" } | Select-Object -First 1
        if (-not $windowsPathEntry) { throw "WindowsPath.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($windowsPathEntry.Open())
        try {
            $windowsPathSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }
    $javaBasePatchSources = @()

    # jdk 17 calls the field fs, 21 and later FS
    $fsField = if ($fileSource.Contains("int nameMax = FS.getNameMax(dir.getPath());")) { "FS" }
        elseif ($fileSource.Contains("int nameMax = fs.getNameMax(dir.getPath());")) { "fs" }
        else { throw "File.java temp-file nameMax patch target not found for $JavaHome." }
    $oldFileLine = "            int nameMax = $fsField.getNameMax(dir.getPath());"
    $newFileBlock = "            int nameMax;`r`n            try {`r`n                nameMax = $fsField.getNameMax(dir.getPath());`r`n            } catch (Throwable nameMaxFailure) {`r`n                nameMax = 255;`r`n            }"
    if (-not $fileSource.Contains($oldFileLine)) {
        throw "File.java temp-file nameMax patch target not found for $JavaHome."
    }
    $fileSource = $fileSource.Replace($oldFileLine, $newFileBlock)
    $fileSourcePath = Join-Path $javaBasePatchSrcDir "java\io\File.java"
    [System.IO.File]::WriteAllText($fileSourcePath, $fileSource)
    $javaBasePatchSources += $fileSourcePath

    $oldWindowsPathBlock = "        String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n        return createFromNormalizedPath(getFileSystem(), rp);"
    $newWindowsPathBlock = "        try {`r`n            String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n            return createFromNormalizedPath(getFileSystem(), rp);`r`n        } catch (IOException realPathFailure) {`r`n            return (WindowsPath)toAbsolutePath().normalize();`r`n        }"
    if (-not $windowsPathSource.Contains($oldWindowsPathBlock)) {
        throw "WindowsPath.java realpath patch target not found for $JavaHome."
    }
    $windowsPathSource = $windowsPathSource.Replace($oldWindowsPathBlock, $newWindowsPathBlock)
    $windowsPathSourcePath = Join-Path $javaBasePatchSrcDir "sun\nio\fs\WindowsPath.java"
    [System.IO.File]::WriteAllText($windowsPathSourcePath, $windowsPathSource)
    $javaBasePatchSources += $windowsPathSourcePath

    & $javacExe --patch-module "java.base=$javaBasePatchSrcDir" -d $javaBasePatchClassesDir $javaBasePatchSources
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch compile failed" }
    Push-Location $javaBasePatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java base UWP filesystem patch: $OutputJar"
}

function Build-JavaZipfsRealpathPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java ZipFS realpath patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java ZipFS patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java ZipFS patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_zipfs_realpath_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java ZipFS patch up to date: $OutputJar"
        return
    }

    $zipfsPatchDir = Join-Path $buildDir $WorkName
    $zipfsPatchSrcDir = Join-Path $zipfsPatchDir "src"
    $zipfsPatchClassesDir = Join-Path $zipfsPatchDir "classes"
    Remove-Item -Recurse -Force $zipfsPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs"), $zipfsPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $providerEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "jdk.zipfs/jdk/nio/zipfs/ZipFileSystemProvider.java" } | Select-Object -First 1
        if (-not $providerEntry) { throw "ZipFileSystemProvider.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($providerEntry.Open())
        try {
            $providerSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $providerSource = $providerSource.Replace("uriToPath(uri).toRealPath()", "safeRealPath(uriToPath(uri))")
    $providerSource = $providerSource.Replace("zfpath.toRealPath()", "safeRealPath(zfpath)")
    $providerSource = $providerSource.Replace("PrivilegedExceptionAction<Path> action = tempPath::toRealPath;", "PrivilegedExceptionAction<Path> action = () -> safeRealPath(tempPath);")
    $providerSource = $providerSource.Replace("path.toRealPath()", "safeRealPath(path)")

    $helper = "    private static Path safeRealPath(Path path) throws IOException {`r`n        try {`r`n            return path.toRealPath();`r`n        } catch (IOException realPathFailure) {`r`n            return path.toAbsolutePath().normalize();`r`n        }`r`n    }`r`n"
    $insertAfter = "    }`r`n`r`n    @Override`r`n    public FileSystem newFileSystem"
    if (-not $providerSource.Contains($insertAfter)) {
        $insertAfter = "    }`n`n    @Override`n    public FileSystem newFileSystem"
    }
    if (-not $providerSource.Contains($insertAfter)) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $insertIndex = $providerSource.IndexOf($insertAfter)
    if ($insertIndex -lt 0) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $replacement = "    }`r`n`r`n$helper    @Override`r`n    public FileSystem newFileSystem"
    $providerSource = $providerSource.Substring(0, $insertIndex) + $replacement + $providerSource.Substring($insertIndex + $insertAfter.Length)

    if ($providerSource -notmatch "safeRealPath\(path\)" -or
        $providerSource -match "uriToPath\(uri\)\.toRealPath\(\)|zfpath\.toRealPath\(\)|tempPath::toRealPath") {
        throw "ZipFileSystemProvider.java realpath patch did not apply cleanly."
    }

    $providerSourcePath = Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs\ZipFileSystemProvider.java"
    [System.IO.File]::WriteAllText($providerSourcePath, $providerSource)
    & $javacExe --patch-module "jdk.zipfs=$zipfsPatchSrcDir" -d $zipfsPatchClassesDir $providerSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch compile failed" }
    Push-Location $zipfsPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java ZipFS patch: $OutputJar"
}

function Build-JavaDesktopUwpAwtPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java desktop UWP AWT patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java desktop UWP AWT patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java desktop UWP AWT patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_desktop_uwp_awt_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java desktop UWP AWT patch up to date: $OutputJar"
        return
    }

    $desktopPatchDir = Join-Path $buildDir $WorkName
    $desktopPatchSrcDir = Join-Path $desktopPatchDir "src"
    $desktopPatchClassesDir = Join-Path $desktopPatchDir "classes"
    Remove-Item -Recurse -Force $desktopPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $desktopPatchSrcDir "sun\awt\windows"), $desktopPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $desktopEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.desktop/sun/awt/windows/WDesktopProperties.java" } | Select-Object -First 1
        if (-not $desktopEntry) { throw "WDesktopProperties.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($desktopEntry.Open())
        try {
            $desktopSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $oldDesktopCall = "        getWindowsParameters();"
    $newDesktopCall = "        if (!Boolean.getBoolean(`"banditvault.awt.skipDesktopProperties`")) {`r`n            getWindowsParameters();`r`n        }"
    if (-not $desktopSource.Contains($oldDesktopCall)) {
        throw "WDesktopProperties.java native desktop-properties call target not found for $JavaHome."
    }
    $desktopSource = $desktopSource.Replace($oldDesktopCall, $newDesktopCall)

    $desktopSourcePath = Join-Path $desktopPatchSrcDir "sun\awt\windows\WDesktopProperties.java"
    [System.IO.File]::WriteAllText($desktopSourcePath, $desktopSource)
    & $javacExe --patch-module "java.desktop=$desktopPatchSrcDir" -d $desktopPatchClassesDir $desktopSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch compile failed" }
    Push-Location $desktopPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java desktop UWP AWT patch: $OutputJar"
}

function Resolve-SecureJarHandlerJar {
    param([Parameter(Mandatory = $true)][string]$Version)

    $relative = "cpw\mods\securejarhandler\$Version\securejarhandler-$Version.jar"
    $candidates = @(
        (Join-Path $gameDir "libraries\$relative"),
        (Join-Path $root ".local\pcgen\mc\libraries\$relative")
    )

    foreach ($candidate in $candidates) {
        if (Test-JarComplete $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    $downloadPath = Join-Path $gameDir "libraries\$relative"
    $url = "https://maven.neoforged.net/releases/cpw/mods/securejarhandler/$Version/securejarhandler-$Version.jar"
    Save-RemoteFile -Uri $url -Path $downloadPath
    return (Resolve-Path $downloadPath).Path
}

function Build-SecureJarHandlerUwpPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$OutputJar
    )

    Write-Host "Building securejarhandler UWP patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; securejarhandler patch requires a JDK." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }

    $secureJar = Resolve-SecureJarHandlerJar -Version $Version
    $patchSourceRoot = Join-Path $root "patch\securejarhandler"
    $patchSources = @(Get-ChildItem -LiteralPath $patchSourceRoot -Recurse -Filter "*.java" | ForEach-Object { $_.FullName })
    if ($patchSources.Count -eq 0) {
        throw "securejarhandler patch sources missing: $patchSourceRoot"
    }

    $cacheJar = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.jar"
    $stampPath = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.stamp"
    $stamp = New-BuildStamp `
        -Values @("securejarhandler_uwp_patch", $Version, $JavaHome) `
        -ContentFiles (@($PSCommandPath) + $patchSources) `
        -DependencyFiles @($secureJar)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "securejarhandler UWP patch up to date: $OutputJar"
        return
    }

    $patchDir = Join-Path $buildDir "securejarhandler_uwp_patch\$Version"
    $classesDir = Join-Path $patchDir "classes"
    Remove-Item -Recurse -Force $patchDir -ErrorAction SilentlyContinue
    Ensure-Dir $classesDir

    & $javacExe --release 21 -cp $secureJar -d $classesDir $patchSources
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch compile failed" }

    & $runtimeJarExe cf $cacheJar -C $classesDir .
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "securejarhandler UWP patch: $OutputJar"
}

Write-Host "Copying JRE..."
$xboxSecurityProperties = Join-Path $root "xbox_security.properties"
Copy-Item $xboxSecurityProperties (Join-Path $pkg "xbox_security.properties") -Force
Copy-PackagedJre -JavaHome $jreSrc -PackageRelativeDir "jre" -SecurityPropertiesPath $xboxSecurityProperties
Copy-PackagedJre -JavaHome $jre21Src -PackageRelativeDir "jre21" -SecurityPropertiesPath $xboxSecurityProperties
try {
    $jre17Src = Resolve-JavaHomeExact -MajorVersion 17
    Copy-PackagedJre -JavaHome $jre17Src -PackageRelativeDir "jre17" -SecurityPropertiesPath $xboxSecurityProperties
    Build-JavaBaseUwpFilesystemPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-17.jar") -WorkName "java_base_uwp_filesystem_patch_17"
    Build-JavaZipfsRealpathPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-17.jar") -WorkName "java_zipfs_realpath_patch_17"
    Build-JavaDesktopUwpAwtPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-17.jar") -WorkName "java_desktop_uwp_awt_patch_17"
    Write-Host "Packaged Java 17 runtime for 1.18.x / 1.20.2-1.20.4 targets"
} catch {
    Add-BuildFailure -Stage "Java 17 JRE" -Target "javaRuntime=java17 targets" -Reason "$($_.Exception.Message). Needs JDK 17 on the build machine."
}
Build-JavaBaseUwpFilesystemPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-base-uwp-filesystem.jar") -WorkName "java_base_uwp_filesystem_patch_current"
Build-JavaBaseUwpFilesystemPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-21.jar") -WorkName "java_base_uwp_filesystem_patch_21"
Build-JavaZipfsRealpathPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-zipfs-realpath.jar") -WorkName "java_zipfs_realpath_patch_current"
Build-JavaZipfsRealpathPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-21.jar") -WorkName "java_zipfs_realpath_patch_21"
Build-JavaDesktopUwpAwtPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-desktop-uwp-awt.jar") -WorkName "java_desktop_uwp_awt_patch_current"
Build-JavaDesktopUwpAwtPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-21.jar") -WorkName "java_desktop_uwp_awt_patch_21"
Build-SecureJarHandlerUwpPatch -JavaHome $jre21Src -Version "3.0.8" -OutputJar (Join-Path $pkg "securejarhandler-uwp-patch.jar")

Write-Host "Copying UWP tile assets..."
$appxAssetSource = Join-Path $root "MC.Xbox\Assets\appx"
$appxAssetNames = @("StoreLogo.png", "Square44x44Logo.png", "Square150x150Logo.png", "Wide310x150Logo.png", "SplashScreen.png")
foreach ($name in $appxAssetNames) {
    $source = Join-Path $appxAssetSource $name
    if (-not (Test-Path $source)) { throw "Packaged tile asset missing: $source" }
    Copy-Item -Force $source (Join-Path $pkg "Assets\$name")
}

Write-Host "=== Packaging ==="
$cert = Join-Path $certDir $ProjectConfig.CertificateFileName
$certName = if ($env:APPX_CERT_SUBJECT) { $env:APPX_CERT_SUBJECT } else { $ProjectConfig.DefaultCertificateSubject }

if (-not (Test-Path $cert)) {
    $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
        -KeyUsage DigitalSignature -CertStoreLocation "Cert:\CurrentUser\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")
    Export-PfxCertificate -Cert $c -FilePath $cert `
        -Password (ConvertTo-SecureString $ProjectConfig.CertificatePassword -AsPlainText -Force) | Out-Null
    Write-Host "Generated cert"
}

$allSigningCertCandidates = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object {
        $_.HasPrivateKey -and
        ($_.EnhancedKeyUsageList | Where-Object { $_.FriendlyName -eq 'Code Signing' })
    }
$exactSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -eq $certName } | Sort-Object NotBefore -Descending
$banditVaultSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -like '*BanditVault*' -and $_.Subject -ne $certName } | Sort-Object NotBefore -Descending
$signingCertCandidates = @($exactSigningCertCandidates) + @($banditVaultSigningCertCandidates)
if (-not $signingCertCandidates) {
    throw "No signing certificate for '$certName' in Cert:\CurrentUser\My. Restore the BanditVault certificate, or set APPX_CERT_SUBJECT to the subject you want to sign with. Signing with an unrelated certificate changes the package family name and loses LocalState."
}

$makeappx = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\makeappx.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\makeappx.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $makeappx) {
    $cmd = Get-Command makeappx -ErrorAction SilentlyContinue
    if ($cmd) { $makeappx = $cmd.Source }
}
if (-not $makeappx) { throw "makeappx.exe not found. Add Windows SDK bin to PATH." }
$signtool = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\signtool.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\signtool.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { $signtool = "signtool" }

if (-not $SkipStopAppProcesses) {
    $lockPaths = if ($StopFileLockers) { @($appx) } else { @() }
    Stop-BuildBlockingProcesses `
        -PackageName $packageName `
        -RootPath $root `
        -PackageContentPath $pkg `
        -OutputPath $appx `
        -LockPaths $lockPaths
}

if ($StrictTargets -and ($SkipVersionManifests -or $SkipVersionCompat)) {
    $strictBuildReasons = @()
    if ($SkipVersionManifests) {
        $strictBuildReasons += "-SkipVersionManifests was supplied; extra version manifests were not built."
    }
    if ($SkipVersionCompat) {
        $strictBuildReasons += "-SkipVersionCompat was supplied; per-version compatibility/controller targets were not built."
    }
    $strictBuildDetails = $strictBuildReasons -join [Environment]::NewLine
    throw ("Strict build requires every configured target before packaging." +
        [Environment]::NewLine + $strictBuildDetails)
}

# In strict mode, validate the actual staged outputs instead of treating every
# non-fatal/optional build warning as a missing required target. The matrix
# validator checks every catalog target and fails only when a required package
# artifact (manifest, loader, runtime, compat/controller mod) is absent or invalid.
if ($StrictTargets -or (-not $SkipVersionManifests -and -not $SkipVersionCompat)) {
    & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -PackagePath $pkg
}
& $makeappx pack /d $pkg /p $appx /overwrite
if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed" }
if ($StrictTargets) { & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -AppxPath $appx }

function Invoke-AppxSign {
    param(
        [Parameter(Mandatory = $true)]
        [string]$AppxPath,

        [Parameter(Mandatory = $true)]
        [string]$CertificateThumbprint,

        [Parameter(Mandatory = $true)]
        [string]$SigntoolPath
    )

    & $SigntoolPath sign /fd SHA256 /sha1 $CertificateThumbprint $AppxPath | Write-Host
    return ($LASTEXITCODE -eq 0)
}

$signingSucceeded = $false
foreach ($signingCert in $signingCertCandidates) {
    if (Invoke-AppxSign -AppxPath $appx -CertificateThumbprint $signingCert.Thumbprint -SigntoolPath $signtool) {
        $signingSucceeded = $true
        Write-Host "Signed appx with $($signingCert.Subject)"
        break
    }
}

if (-not $signingSucceeded) {
    throw "Appx signing failed with every certificate matching '$certName'. The certificate is present but signtool rejected it, so check that it has not expired and that its private key is readable. Nothing was deleted."
}
if (-not (Test-Path $appx)) { throw "Appx package was not created" }

if (-not $KeepStaging) {
    Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
    Write-Host "Removed staging package directory"
}

Write-Host ""
Write-Host "=== Done ==="
Write-Host "Package: $appx"

if ($script:BuildFailures.Count -gt 0) {
    Write-Host ""
    Write-Host "=== $($script:BuildFailures.Count) target(s) skipped ==="
    $script:BuildFailures | Format-Table Stage, Target, Reason -AutoSize -Wrap | Out-String -Width 200 | Write-Host
    # Strict completeness is enforced by validate-modern-version-matrix.ps1
    # against the staged and final APPX contents. Do not fail here for
    # optional targets that were skipped but are not required by the catalog.
}
} finally {
    $buildLock.Dispose()
}
) {
            $hasEntryHeader = $true
            continue
        }
        if (-not $line -or $line.StartsWith('#')) { continue }

        $columns = $line -split "`t", 4
        if ($columns.Count -eq 4 -and
            $columns[0] -and
            $columns[1] -match '^[0-9a-fA-F]{40}$' -and
            $columns[2] -match '^\d+$' -and
            $columns[3] -match '^https?://') {
            $validEntryCount++
        }
    }

    return (
        $metadata.ContainsKey("minecraftVersion") -and $metadata["minecraftVersion"] -eq $MinecraftVersion -and
        $metadata.ContainsKey("loader") -and $metadata["loader"] -eq $Loader -and
        $metadata.ContainsKey("loaderVersion") -and $metadata["loaderVersion"] -eq $LoaderVersion -and
        $hasEntryHeader -and $validEntryCount -gt 0
    )
}

function Copy-CachedVersionManifest {
    param(
        [Parameter(Mandatory = $true)][string]$MinecraftVersion,
        [Parameter(Mandatory = $true)][string]$Loader,
        [Parameter(Mandatory = $true)][string]$LoaderVersion,
        [Parameter(Mandatory = $true)][string]$OutputPath
    )

    $targetId = "$MinecraftVersion-$Loader-$LoaderVersion"
    $cachePath = Join-Path $manifestCacheRoot "$targetId.tsv"
    $stampPath = "$cachePath.stamp"
    $stamp = New-BuildStamp -Values @("download_manifest", $MinecraftVersion, $Loader, $LoaderVersion) -ContentFiles @($manifestGenerator, (Join-Path $root "scripts\common.ps1"))
    $cacheValid = Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion
    if ($Loader -eq "babric") { $cacheValid = $false }

    if ($cacheValid -and (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cachePath))) {
        Write-Host "Download manifest up to date: $targetId"
    } else {
        Write-Host "Generating download manifest: $targetId"
        Remove-Item -LiteralPath $cachePath,$stampPath -Force -ErrorAction SilentlyContinue
        $manifestArgs = @{
            MinecraftVersion = $MinecraftVersion
            Loader = $Loader
            LoaderVersion = $LoaderVersion
            OutputPath = $cachePath
        }
        & $manifestGenerator @manifestArgs
        if (-not (Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
            throw "Generated download manifest failed validation for $targetId; refusing to package a catalog entry without a usable manifest."
        }
        Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    }

    Ensure-Dir (Split-Path $OutputPath -Parent)
    Copy-Item -LiteralPath $cachePath -Destination $OutputPath -Force
    if (-not (Test-VersionManifestContract -Path $OutputPath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
        throw "Packaged download manifest failed validation for $targetId at $OutputPath."
    }
}

$defaultDownloadManifest = Join-Path $pkg "download_manifest.tsv"
Copy-CachedVersionManifest `
    -MinecraftVersion $ProjectConfig.MinecraftVersion `
    -Loader "fabric" `
    -LoaderVersion $ProjectConfig.FabricLoaderVersion `
    -OutputPath $defaultDownloadManifest

$manifestsDir = Join-Path $pkg "runtime\manifests"
Ensure-Dir $manifestsDir
$defaultTargetId = "$($ProjectConfig.MinecraftVersion)-fabric-$($ProjectConfig.FabricLoaderVersion)"
Ensure-Dir (Join-Path $pkg "runtime\version-mods\$defaultTargetId")
foreach ($name in @("banditvault-xbox-compat-1.0.0.jar", "banditvault-fabric-controller-1.0.0.jar")) {
    Copy-Item (Join-Path $pkg "runtime\bundled-mods\$name") (Join-Path $pkg "runtime\version-mods\$defaultTargetId\$name") -Force
}
Copy-Item -Force $defaultDownloadManifest (Join-Path $manifestsDir "$defaultTargetId.tsv")
Write-Host "Default per-version manifest: $defaultTargetId.tsv"

if (-not $SkipVersionManifests) {
    foreach ($row in $manifestTargets) {
        $lv = $row.loaderVersion
        $loader = $row.loader.ToLowerInvariant()
        $targetId = "$($row.minecraftVersion)-$loader-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $out = Join-Path $manifestsDir "$targetId.tsv"
        try {
            Copy-CachedVersionManifest `
                -MinecraftVersion $row.minecraftVersion `
                -Loader $loader `
                -LoaderVersion $lv `
                -OutputPath $out
        } catch {
            if ($loader -eq "babric" -or $loader -eq "cleanroom") {
                throw "Required runtime manifest generation failed for $targetId. Refusing to package an APPX that advertises this version without its manifest. $($_.Exception.Message)"
            }
            Add-BuildFailure -Stage "Download manifest" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $out) { Remove-Item -Force $out }
        }
    }
} else {
    if ($babricTargets.Count -gt 0 -or $cleanroomTargets.Count -gt 0) {
        throw "-SkipVersionManifests cannot be used while Babric or Cleanroom versions are present in the catalog; their runtime manifests are mandatory."
    }
    Write-Host "Skipping extra per-version manifests (-SkipVersionManifests)"
}

# Never ship a catalog entry whose per-version manifest is absent or empty.
foreach ($row in @($babricTargets) + @($cleanroomTargets)) {
    $requiredTargetId = "$($row.minecraftVersion)-$($row.loader.ToLowerInvariant())-$($row.loaderVersion)"
    $requiredManifest = Join-Path $manifestsDir "$requiredTargetId.tsv"
    if (-not (Test-Path -LiteralPath $requiredManifest -PathType Leaf) -or
        (Get-Item -LiteralPath $requiredManifest).Length -le 0) {
        throw "Required per-version manifest missing or empty for $requiredTargetId. Refusing to create an unusable APPX."
    }
}

if (-not $SkipVersionManifests) {
    foreach ($row in $babricTargets) {
        $targetId = "$($row.minecraftVersion)-babric-$($row.loaderVersion)"
        $versionModsDir = Join-Path $pkg "runtime\version-mods\$targetId"
        Ensure-Dir $versionModsDir

        # Starac supplies the LWJGL 3.4.0 compatibility facade for Beta 1.7.3.
        # Its jar-in-jar dependencies include LWJGL, GLFW and Windows natives.
        $staracVersion = "fBYyB56e"
        $staracProject = "n9UZ6gzC"
        $staracRelative = "maven\modrinth\$staracProject\$staracVersion\$staracProject-$staracVersion.jar"
        $staracSource = Join-Path $gameDir "libraries\$staracRelative"
        $staracUri = "https://api.modrinth.com/maven/maven/modrinth/$staracProject/$staracVersion/$staracProject-$staracVersion.jar"
        Save-RemoteFile -Uri $staracUri -Path $staracSource
        if (-not (Test-JarComplete $staracSource)) {
            throw "Required Starac Babric runtime is missing or invalid: $staracSource"
        }
        Copy-Item -LiteralPath $staracSource -Destination (Join-Path $versionModsDir "starac-1.3.2+babric.jar") -Force
        Write-Host "Packaged Starac 1.3.2+babric for $targetId"
    }
}

if (-not $SkipVersionCompat) {
    $versionModsRoot = Join-Path $pkg "runtime\version-mods"
    Ensure-Dir $versionModsRoot
    foreach ($row in $fabricTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-fabric-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version compat mod: $targetId"
        try {
            & (Join-Path $root "compat_mod\build_compat_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -LoaderVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Compat mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
        if (Test-FabricControllerTarget -Target $row) {
            Write-Host "Building per-version Fabric controller mod: $targetId"
            try {
                & (Join-Path $root "controller_mod\fabric\build_fabric_controller_mod.ps1") `
                    -MinecraftVersion $row.minecraftVersion `
                    -LoaderVersion $lv `
                    -OutputDir $outDir
            } catch {
                Add-BuildFailure -Stage "Fabric controller mod" -Target $targetId -Reason $_.Exception.Message
            }
        } else {
            Write-Host "Skipping per-version Fabric controller mod for ${targetId}: no bundled controller provider for this target"
        }
    }
    foreach ($row in $forgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-forge-$lv"
        if (-not (Test-ForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version forge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version forge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\forge\build_forge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -ForgeVersion "$($row.minecraftVersion)-$lv" `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Forge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $cleanroomTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-cleanroom-$lv"
        try {
            & (Join-Path $root "patch\cleanroom\build_cleanroom_patch.ps1") `
                -CleanroomVersion $lv `
                -OutputJar (Join-Path $pkg "cleanroom-uwp-patch.jar")
        } catch {
            Add-BuildFailure -Stage "Cleanroom UWP patch" -Target $targetId -Reason $_.Exception.Message
        }
        if ($row.controllerProvider -ne "cleanroom") {
            Write-Host "Skipping per-version Cleanroom controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version Cleanroom controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\cleanroom\build_cleanroom_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -CleanroomVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Cleanroom controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $neoForgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-neoforge-$lv"
        if (-not (Test-NeoForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version NeoForge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version NeoForge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\neoforge\build_neoforge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -NeoForgeVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "NeoForge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
} else {
    Write-Host "Skipping per-version compat mods (-SkipVersionCompat)"
}

Copy-Item -Force (Join-Path $root "log_configs\client-uwp.xml") (Join-Path $pkg "runtime\log_configs\client-uwp.xml")

$screenshotSource = Join-Path $root "MC.Xbox\Assets\screenshots"
if (Test-Path $screenshotSource) {
    $screenshotTarget = Join-Path $pkg "Assets\screenshots"
    Ensure-Dir $screenshotTarget
    Copy-Item -Force (Join-Path $screenshotSource "*.png") $screenshotTarget
    Write-Host "Copied menu screenshot assets from $screenshotSource"
}

function Copy-PackagedJre {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$PackageRelativeDir,
        [Parameter(Mandatory = $true)][string]$SecurityPropertiesPath
    )

    $dest = Join-Path $pkg $PackageRelativeDir
    Write-Host "Copying JRE ($PackageRelativeDir)..."
    Write-Host "JRE source: $JavaHome"
    Copy-Item -Recurse $JavaHome $dest
    # jmods is jlink input, nothing at runtime opens it, and it is about 80 MB of every packaged jre
    $jmods = Join-Path $dest "jmods"
    if (Test-Path $jmods) { Remove-Item -Recurse -Force $jmods }
    Copy-Item $SecurityPropertiesPath (Join-Path $dest "conf\security\xbox.properties") -Force
}

function Build-JavaBaseUwpFilesystemPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java base UWP filesystem patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java base UWP filesystem patch cannot be generated." }
    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_base_uwp_filesystem_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java base UWP filesystem patch up to date: $OutputJar"
        return
    }
    Write-Host "Building Java base UWP filesystem patch: $OutputJar"
    $javaBasePatchDir = Join-Path $buildDir $WorkName
    $javaBasePatchSrcDir = Join-Path $javaBasePatchDir "src"
    $javaBasePatchClassesDir = Join-Path $javaBasePatchDir "classes"
    Remove-Item -Recurse -Force $javaBasePatchDir -ErrorAction SilentlyContinue
    Ensure-Dir `
        (Join-Path $javaBasePatchSrcDir "java\io"), `
        (Join-Path $javaBasePatchSrcDir "sun\nio\fs"), `
        $javaBasePatchClassesDir
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $fileEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/java/io/File.java" } | Select-Object -First 1
        if (-not $fileEntry) { throw "File.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($fileEntry.Open())
        try {
            $fileSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }

        $windowsPathEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/sun/nio/fs/WindowsPath.java" } | Select-Object -First 1
        if (-not $windowsPathEntry) { throw "WindowsPath.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($windowsPathEntry.Open())
        try {
            $windowsPathSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }
    $javaBasePatchSources = @()

    # jdk 17 calls the field fs, 21 and later FS
    $fsField = if ($fileSource.Contains("int nameMax = FS.getNameMax(dir.getPath());")) { "FS" }
        elseif ($fileSource.Contains("int nameMax = fs.getNameMax(dir.getPath());")) { "fs" }
        else { throw "File.java temp-file nameMax patch target not found for $JavaHome." }
    $oldFileLine = "            int nameMax = $fsField.getNameMax(dir.getPath());"
    $newFileBlock = "            int nameMax;`r`n            try {`r`n                nameMax = $fsField.getNameMax(dir.getPath());`r`n            } catch (Throwable nameMaxFailure) {`r`n                nameMax = 255;`r`n            }"
    if (-not $fileSource.Contains($oldFileLine)) {
        throw "File.java temp-file nameMax patch target not found for $JavaHome."
    }
    $fileSource = $fileSource.Replace($oldFileLine, $newFileBlock)
    $fileSourcePath = Join-Path $javaBasePatchSrcDir "java\io\File.java"
    [System.IO.File]::WriteAllText($fileSourcePath, $fileSource)
    $javaBasePatchSources += $fileSourcePath

    $oldWindowsPathBlock = "        String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n        return createFromNormalizedPath(getFileSystem(), rp);"
    $newWindowsPathBlock = "        try {`r`n            String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n            return createFromNormalizedPath(getFileSystem(), rp);`r`n        } catch (IOException realPathFailure) {`r`n            return (WindowsPath)toAbsolutePath().normalize();`r`n        }"
    if (-not $windowsPathSource.Contains($oldWindowsPathBlock)) {
        throw "WindowsPath.java realpath patch target not found for $JavaHome."
    }
    $windowsPathSource = $windowsPathSource.Replace($oldWindowsPathBlock, $newWindowsPathBlock)
    $windowsPathSourcePath = Join-Path $javaBasePatchSrcDir "sun\nio\fs\WindowsPath.java"
    [System.IO.File]::WriteAllText($windowsPathSourcePath, $windowsPathSource)
    $javaBasePatchSources += $windowsPathSourcePath

    & $javacExe --patch-module "java.base=$javaBasePatchSrcDir" -d $javaBasePatchClassesDir $javaBasePatchSources
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch compile failed" }
    Push-Location $javaBasePatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java base UWP filesystem patch: $OutputJar"
}

function Build-JavaZipfsRealpathPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java ZipFS realpath patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java ZipFS patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java ZipFS patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_zipfs_realpath_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java ZipFS patch up to date: $OutputJar"
        return
    }

    $zipfsPatchDir = Join-Path $buildDir $WorkName
    $zipfsPatchSrcDir = Join-Path $zipfsPatchDir "src"
    $zipfsPatchClassesDir = Join-Path $zipfsPatchDir "classes"
    Remove-Item -Recurse -Force $zipfsPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs"), $zipfsPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $providerEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "jdk.zipfs/jdk/nio/zipfs/ZipFileSystemProvider.java" } | Select-Object -First 1
        if (-not $providerEntry) { throw "ZipFileSystemProvider.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($providerEntry.Open())
        try {
            $providerSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $providerSource = $providerSource.Replace("uriToPath(uri).toRealPath()", "safeRealPath(uriToPath(uri))")
    $providerSource = $providerSource.Replace("zfpath.toRealPath()", "safeRealPath(zfpath)")
    $providerSource = $providerSource.Replace("PrivilegedExceptionAction<Path> action = tempPath::toRealPath;", "PrivilegedExceptionAction<Path> action = () -> safeRealPath(tempPath);")
    $providerSource = $providerSource.Replace("path.toRealPath()", "safeRealPath(path)")

    $helper = "    private static Path safeRealPath(Path path) throws IOException {`r`n        try {`r`n            return path.toRealPath();`r`n        } catch (IOException realPathFailure) {`r`n            return path.toAbsolutePath().normalize();`r`n        }`r`n    }`r`n"
    $insertAfter = "    }`r`n`r`n    @Override`r`n    public FileSystem newFileSystem"
    if (-not $providerSource.Contains($insertAfter)) {
        $insertAfter = "    }`n`n    @Override`n    public FileSystem newFileSystem"
    }
    if (-not $providerSource.Contains($insertAfter)) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $insertIndex = $providerSource.IndexOf($insertAfter)
    if ($insertIndex -lt 0) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $replacement = "    }`r`n`r`n$helper    @Override`r`n    public FileSystem newFileSystem"
    $providerSource = $providerSource.Substring(0, $insertIndex) + $replacement + $providerSource.Substring($insertIndex + $insertAfter.Length)

    if ($providerSource -notmatch "safeRealPath\(path\)" -or
        $providerSource -match "uriToPath\(uri\)\.toRealPath\(\)|zfpath\.toRealPath\(\)|tempPath::toRealPath") {
        throw "ZipFileSystemProvider.java realpath patch did not apply cleanly."
    }

    $providerSourcePath = Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs\ZipFileSystemProvider.java"
    [System.IO.File]::WriteAllText($providerSourcePath, $providerSource)
    & $javacExe --patch-module "jdk.zipfs=$zipfsPatchSrcDir" -d $zipfsPatchClassesDir $providerSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch compile failed" }
    Push-Location $zipfsPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java ZipFS patch: $OutputJar"
}

function Build-JavaDesktopUwpAwtPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java desktop UWP AWT patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java desktop UWP AWT patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java desktop UWP AWT patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_desktop_uwp_awt_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java desktop UWP AWT patch up to date: $OutputJar"
        return
    }

    $desktopPatchDir = Join-Path $buildDir $WorkName
    $desktopPatchSrcDir = Join-Path $desktopPatchDir "src"
    $desktopPatchClassesDir = Join-Path $desktopPatchDir "classes"
    Remove-Item -Recurse -Force $desktopPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $desktopPatchSrcDir "sun\awt\windows"), $desktopPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $desktopEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.desktop/sun/awt/windows/WDesktopProperties.java" } | Select-Object -First 1
        if (-not $desktopEntry) { throw "WDesktopProperties.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($desktopEntry.Open())
        try {
            $desktopSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $oldDesktopCall = "        getWindowsParameters();"
    $newDesktopCall = "        if (!Boolean.getBoolean(`"banditvault.awt.skipDesktopProperties`")) {`r`n            getWindowsParameters();`r`n        }"
    if (-not $desktopSource.Contains($oldDesktopCall)) {
        throw "WDesktopProperties.java native desktop-properties call target not found for $JavaHome."
    }
    $desktopSource = $desktopSource.Replace($oldDesktopCall, $newDesktopCall)

    $desktopSourcePath = Join-Path $desktopPatchSrcDir "sun\awt\windows\WDesktopProperties.java"
    [System.IO.File]::WriteAllText($desktopSourcePath, $desktopSource)
    & $javacExe --patch-module "java.desktop=$desktopPatchSrcDir" -d $desktopPatchClassesDir $desktopSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch compile failed" }
    Push-Location $desktopPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java desktop UWP AWT patch: $OutputJar"
}

function Resolve-SecureJarHandlerJar {
    param([Parameter(Mandatory = $true)][string]$Version)

    $relative = "cpw\mods\securejarhandler\$Version\securejarhandler-$Version.jar"
    $candidates = @(
        (Join-Path $gameDir "libraries\$relative"),
        (Join-Path $root ".local\pcgen\mc\libraries\$relative")
    )

    foreach ($candidate in $candidates) {
        if (Test-JarComplete $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    $downloadPath = Join-Path $gameDir "libraries\$relative"
    $url = "https://maven.neoforged.net/releases/cpw/mods/securejarhandler/$Version/securejarhandler-$Version.jar"
    Save-RemoteFile -Uri $url -Path $downloadPath
    return (Resolve-Path $downloadPath).Path
}

function Build-SecureJarHandlerUwpPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$OutputJar
    )

    Write-Host "Building securejarhandler UWP patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; securejarhandler patch requires a JDK." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }

    $secureJar = Resolve-SecureJarHandlerJar -Version $Version
    $patchSourceRoot = Join-Path $root "patch\securejarhandler"
    $patchSources = @(Get-ChildItem -LiteralPath $patchSourceRoot -Recurse -Filter "*.java" | ForEach-Object { $_.FullName })
    if ($patchSources.Count -eq 0) {
        throw "securejarhandler patch sources missing: $patchSourceRoot"
    }

    $cacheJar = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.jar"
    $stampPath = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.stamp"
    $stamp = New-BuildStamp `
        -Values @("securejarhandler_uwp_patch", $Version, $JavaHome) `
        -ContentFiles (@($PSCommandPath) + $patchSources) `
        -DependencyFiles @($secureJar)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "securejarhandler UWP patch up to date: $OutputJar"
        return
    }

    $patchDir = Join-Path $buildDir "securejarhandler_uwp_patch\$Version"
    $classesDir = Join-Path $patchDir "classes"
    Remove-Item -Recurse -Force $patchDir -ErrorAction SilentlyContinue
    Ensure-Dir $classesDir

    & $javacExe --release 21 -cp $secureJar -d $classesDir $patchSources
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch compile failed" }

    & $runtimeJarExe cf $cacheJar -C $classesDir .
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "securejarhandler UWP patch: $OutputJar"
}

Write-Host "Copying JRE..."
$xboxSecurityProperties = Join-Path $root "xbox_security.properties"
Copy-Item $xboxSecurityProperties (Join-Path $pkg "xbox_security.properties") -Force
Copy-PackagedJre -JavaHome $jreSrc -PackageRelativeDir "jre" -SecurityPropertiesPath $xboxSecurityProperties
Copy-PackagedJre -JavaHome $jre21Src -PackageRelativeDir "jre21" -SecurityPropertiesPath $xboxSecurityProperties
try {
    $jre17Src = Resolve-JavaHomeExact -MajorVersion 17
    Copy-PackagedJre -JavaHome $jre17Src -PackageRelativeDir "jre17" -SecurityPropertiesPath $xboxSecurityProperties
    Build-JavaBaseUwpFilesystemPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-17.jar") -WorkName "java_base_uwp_filesystem_patch_17"
    Build-JavaZipfsRealpathPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-17.jar") -WorkName "java_zipfs_realpath_patch_17"
    Build-JavaDesktopUwpAwtPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-17.jar") -WorkName "java_desktop_uwp_awt_patch_17"
    Write-Host "Packaged Java 17 runtime for 1.18.x / 1.20.2-1.20.4 targets"
} catch {
    Add-BuildFailure -Stage "Java 17 JRE" -Target "javaRuntime=java17 targets" -Reason "$($_.Exception.Message). Needs JDK 17 on the build machine."
}
Build-JavaBaseUwpFilesystemPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-base-uwp-filesystem.jar") -WorkName "java_base_uwp_filesystem_patch_current"
Build-JavaBaseUwpFilesystemPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-21.jar") -WorkName "java_base_uwp_filesystem_patch_21"
Build-JavaZipfsRealpathPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-zipfs-realpath.jar") -WorkName "java_zipfs_realpath_patch_current"
Build-JavaZipfsRealpathPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-21.jar") -WorkName "java_zipfs_realpath_patch_21"
Build-JavaDesktopUwpAwtPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-desktop-uwp-awt.jar") -WorkName "java_desktop_uwp_awt_patch_current"
Build-JavaDesktopUwpAwtPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-21.jar") -WorkName "java_desktop_uwp_awt_patch_21"
Build-SecureJarHandlerUwpPatch -JavaHome $jre21Src -Version "3.0.8" -OutputJar (Join-Path $pkg "securejarhandler-uwp-patch.jar")

Write-Host "Copying UWP tile assets..."
$appxAssetSource = Join-Path $root "MC.Xbox\Assets\appx"
$appxAssetNames = @("StoreLogo.png", "Square44x44Logo.png", "Square150x150Logo.png", "Wide310x150Logo.png", "SplashScreen.png")
foreach ($name in $appxAssetNames) {
    $source = Join-Path $appxAssetSource $name
    if (-not (Test-Path $source)) { throw "Packaged tile asset missing: $source" }
    Copy-Item -Force $source (Join-Path $pkg "Assets\$name")
}

Write-Host "=== Packaging ==="
$cert = Join-Path $certDir $ProjectConfig.CertificateFileName
$certName = if ($env:APPX_CERT_SUBJECT) { $env:APPX_CERT_SUBJECT } else { $ProjectConfig.DefaultCertificateSubject }

if (-not (Test-Path $cert)) {
    $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
        -KeyUsage DigitalSignature -CertStoreLocation "Cert:\CurrentUser\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")
    Export-PfxCertificate -Cert $c -FilePath $cert `
        -Password (ConvertTo-SecureString $ProjectConfig.CertificatePassword -AsPlainText -Force) | Out-Null
    Write-Host "Generated cert"
}

$allSigningCertCandidates = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object {
        $_.HasPrivateKey -and
        ($_.EnhancedKeyUsageList | Where-Object { $_.FriendlyName -eq 'Code Signing' })
    }
$exactSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -eq $certName } | Sort-Object NotBefore -Descending
$banditVaultSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -like '*BanditVault*' -and $_.Subject -ne $certName } | Sort-Object NotBefore -Descending
$signingCertCandidates = @($exactSigningCertCandidates) + @($banditVaultSigningCertCandidates)
if (-not $signingCertCandidates) {
    throw "No signing certificate for '$certName' in Cert:\CurrentUser\My. Restore the BanditVault certificate, or set APPX_CERT_SUBJECT to the subject you want to sign with. Signing with an unrelated certificate changes the package family name and loses LocalState."
}

$makeappx = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\makeappx.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\makeappx.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $makeappx) {
    $cmd = Get-Command makeappx -ErrorAction SilentlyContinue
    if ($cmd) { $makeappx = $cmd.Source }
}
if (-not $makeappx) { throw "makeappx.exe not found. Add Windows SDK bin to PATH." }
$signtool = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\signtool.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\signtool.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { $signtool = "signtool" }

if (-not $SkipStopAppProcesses) {
    $lockPaths = if ($StopFileLockers) { @($appx) } else { @() }
    Stop-BuildBlockingProcesses `
        -PackageName $packageName `
        -RootPath $root `
        -PackageContentPath $pkg `
        -OutputPath $appx `
        -LockPaths $lockPaths
}

if ($StrictTargets -and ($SkipVersionManifests -or $SkipVersionCompat)) {
    $strictBuildReasons = @()
    if ($SkipVersionManifests) {
        $strictBuildReasons += "-SkipVersionManifests was supplied; extra version manifests were not built."
    }
    if ($SkipVersionCompat) {
        $strictBuildReasons += "-SkipVersionCompat was supplied; per-version compatibility/controller targets were not built."
    }
    $strictBuildDetails = $strictBuildReasons -join [Environment]::NewLine
    throw ("Strict build requires every configured target before packaging." +
        [Environment]::NewLine + $strictBuildDetails)
}

# In strict mode, validate the actual staged outputs instead of treating every
# non-fatal/optional build warning as a missing required target. The matrix
# validator checks every catalog target and fails only when a required package
# artifact (manifest, loader, runtime, compat/controller mod) is absent or invalid.
if ($StrictTargets -or (-not $SkipVersionManifests -and -not $SkipVersionCompat)) {
    & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -PackagePath $pkg
}
& $makeappx pack /d $pkg /p $appx /overwrite
if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed" }
if ($StrictTargets) { & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -AppxPath $appx }

function Invoke-AppxSign {
    param(
        [Parameter(Mandatory = $true)]
        [string]$AppxPath,

        [Parameter(Mandatory = $true)]
        [string]$CertificateThumbprint,

        [Parameter(Mandatory = $true)]
        [string]$SigntoolPath
    )

    & $SigntoolPath sign /fd SHA256 /sha1 $CertificateThumbprint $AppxPath | Write-Host
    return ($LASTEXITCODE -eq 0)
}

$signingSucceeded = $false
foreach ($signingCert in $signingCertCandidates) {
    if (Invoke-AppxSign -AppxPath $appx -CertificateThumbprint $signingCert.Thumbprint -SigntoolPath $signtool) {
        $signingSucceeded = $true
        Write-Host "Signed appx with $($signingCert.Subject)"
        break
    }
}

if (-not $signingSucceeded) {
    throw "Appx signing failed with every certificate matching '$certName'. The certificate is present but signtool rejected it, so check that it has not expired and that its private key is readable. Nothing was deleted."
}
if (-not (Test-Path $appx)) { throw "Appx package was not created" }

if (-not $KeepStaging) {
    Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
    Write-Host "Removed staging package directory"
}

Write-Host ""
Write-Host "=== Done ==="
Write-Host "Package: $appx"

if ($script:BuildFailures.Count -gt 0) {
    Write-Host ""
    Write-Host "=== $($script:BuildFailures.Count) target(s) skipped ==="
    $script:BuildFailures | Format-Table Stage, Target, Reason -AutoSize -Wrap | Out-String -Width 200 | Write-Host
    # Strict completeness is enforced by validate-modern-version-matrix.ps1
    # against the staged and final APPX contents. Do not fail here for
    # optional targets that were skipped but are not required by the catalog.
}
} finally {
    $buildLock.Dispose()
}
) {
            $hasEntryHeader = $true
            continue
        }
        if (-not $line -or $line.StartsWith('#')) { continue }

        $columns = $line -split "`t", 4
        if ($columns.Count -eq 4 -and
            $columns[0] -and
            $columns[1] -match '^[0-9a-fA-F]{40}$' -and
            $columns[2] -match '^\d+$' -and
            $columns[3] -match '^https?://') {
            $validEntryCount++
        }
    }

    return (
        $metadata.ContainsKey("minecraftVersion") -and $metadata["minecraftVersion"] -eq $MinecraftVersion -and
        $metadata.ContainsKey("loader") -and $metadata["loader"] -eq $Loader -and
        $metadata.ContainsKey("loaderVersion") -and $metadata["loaderVersion"] -eq $LoaderVersion -and
        $hasEntryHeader -and $validEntryCount -gt 0
    )
}

function Copy-CachedVersionManifest {
    param(
        [Parameter(Mandatory = $true)][string]$MinecraftVersion,
        [Parameter(Mandatory = $true)][string]$Loader,
        [Parameter(Mandatory = $true)][string]$LoaderVersion,
        [Parameter(Mandatory = $true)][string]$OutputPath
    )

    $targetId = "$MinecraftVersion-$Loader-$LoaderVersion"
    $cachePath = Join-Path $manifestCacheRoot "$targetId.tsv"
    $stampPath = "$cachePath.stamp"
    $stamp = New-BuildStamp -Values @("download_manifest", $MinecraftVersion, $Loader, $LoaderVersion) -ContentFiles @($manifestGenerator, (Join-Path $root "scripts\common.ps1"))
    $cacheValid = Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion
    if ($Loader -eq "babric") { $cacheValid = $false }

    if ($cacheValid -and (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cachePath))) {
        Write-Host "Download manifest up to date: $targetId"
    } else {
        Write-Host "Generating download manifest: $targetId"
        Remove-Item -LiteralPath $cachePath,$stampPath -Force -ErrorAction SilentlyContinue
        $manifestArgs = @{
            MinecraftVersion = $MinecraftVersion
            Loader = $Loader
            LoaderVersion = $LoaderVersion
            OutputPath = $cachePath
        }
        & $manifestGenerator @manifestArgs
        if (-not (Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
            throw "Generated download manifest failed validation for $targetId; refusing to package a catalog entry without a usable manifest."
        }
        Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    }

    Ensure-Dir (Split-Path $OutputPath -Parent)
    Copy-Item -LiteralPath $cachePath -Destination $OutputPath -Force
    if (-not (Test-VersionManifestContract -Path $OutputPath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
        throw "Packaged download manifest failed validation for $targetId at $OutputPath."
    }
}

$defaultDownloadManifest = Join-Path $pkg "download_manifest.tsv"
Copy-CachedVersionManifest `
    -MinecraftVersion $ProjectConfig.MinecraftVersion `
    -Loader "fabric" `
    -LoaderVersion $ProjectConfig.FabricLoaderVersion `
    -OutputPath $defaultDownloadManifest

$manifestsDir = Join-Path $pkg "runtime\manifests"
Ensure-Dir $manifestsDir
$defaultTargetId = "$($ProjectConfig.MinecraftVersion)-fabric-$($ProjectConfig.FabricLoaderVersion)"
Ensure-Dir (Join-Path $pkg "runtime\version-mods\$defaultTargetId")
foreach ($name in @("banditvault-xbox-compat-1.0.0.jar", "banditvault-fabric-controller-1.0.0.jar")) {
    Copy-Item (Join-Path $pkg "runtime\bundled-mods\$name") (Join-Path $pkg "runtime\version-mods\$defaultTargetId\$name") -Force
}
Copy-Item -Force $defaultDownloadManifest (Join-Path $manifestsDir "$defaultTargetId.tsv")
Write-Host "Default per-version manifest: $defaultTargetId.tsv"

if (-not $SkipVersionManifests) {
    foreach ($row in $manifestTargets) {
        $lv = $row.loaderVersion
        $loader = $row.loader.ToLowerInvariant()
        $targetId = "$($row.minecraftVersion)-$loader-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $out = Join-Path $manifestsDir "$targetId.tsv"
        try {
            Copy-CachedVersionManifest `
                -MinecraftVersion $row.minecraftVersion `
                -Loader $loader `
                -LoaderVersion $lv `
                -OutputPath $out
        } catch {
            if ($loader -eq "babric" -or $loader -eq "cleanroom") {
                throw "Required runtime manifest generation failed for $targetId. Refusing to package an APPX that advertises this version without its manifest. $($_.Exception.Message)"
            }
            Add-BuildFailure -Stage "Download manifest" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $out) { Remove-Item -Force $out }
        }
    }
} else {
    if ($babricTargets.Count -gt 0 -or $cleanroomTargets.Count -gt 0) {
        throw "-SkipVersionManifests cannot be used while Babric or Cleanroom versions are present in the catalog; their runtime manifests are mandatory."
    }
    Write-Host "Skipping extra per-version manifests (-SkipVersionManifests)"
}

# Never ship a catalog entry whose per-version manifest is absent or empty.
foreach ($row in @($babricTargets) + @($cleanroomTargets)) {
    $requiredTargetId = "$($row.minecraftVersion)-$($row.loader.ToLowerInvariant())-$($row.loaderVersion)"
    $requiredManifest = Join-Path $manifestsDir "$requiredTargetId.tsv"
    if (-not (Test-Path -LiteralPath $requiredManifest -PathType Leaf) -or
        (Get-Item -LiteralPath $requiredManifest).Length -le 0) {
        throw "Required per-version manifest missing or empty for $requiredTargetId. Refusing to create an unusable APPX."
    }
}

if (-not $SkipVersionManifests) {
    foreach ($row in $babricTargets) {
        $targetId = "$($row.minecraftVersion)-babric-$($row.loaderVersion)"
        $versionModsDir = Join-Path $pkg "runtime\version-mods\$targetId"
        Ensure-Dir $versionModsDir

        # Starac supplies the LWJGL 3.4.0 compatibility facade for Beta 1.7.3.
        # Its jar-in-jar dependencies include LWJGL, GLFW and Windows natives.
        $staracVersion = "fBYyB56e"
        $staracProject = "n9UZ6gzC"
        $staracRelative = "maven\modrinth\$staracProject\$staracVersion\$staracProject-$staracVersion.jar"
        $staracSource = Join-Path $gameDir "libraries\$staracRelative"
        $staracUri = "https://api.modrinth.com/maven/maven/modrinth/$staracProject/$staracVersion/$staracProject-$staracVersion.jar"
        Save-RemoteFile -Uri $staracUri -Path $staracSource
        if (-not (Test-JarComplete $staracSource)) {
            throw "Required Starac Babric runtime is missing or invalid: $staracSource"
        }
        Copy-Item -LiteralPath $staracSource -Destination (Join-Path $versionModsDir "starac-1.3.2+babric.jar") -Force
        Write-Host "Packaged Starac 1.3.2+babric for $targetId"
    }
}

if (-not $SkipVersionCompat) {
    $versionModsRoot = Join-Path $pkg "runtime\version-mods"
    Ensure-Dir $versionModsRoot
    foreach ($row in $fabricTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-fabric-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version compat mod: $targetId"
        try {
            & (Join-Path $root "compat_mod\build_compat_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -LoaderVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Compat mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
        if (Test-FabricControllerTarget -Target $row) {
            Write-Host "Building per-version Fabric controller mod: $targetId"
            try {
                & (Join-Path $root "controller_mod\fabric\build_fabric_controller_mod.ps1") `
                    -MinecraftVersion $row.minecraftVersion `
                    -LoaderVersion $lv `
                    -OutputDir $outDir
            } catch {
                Add-BuildFailure -Stage "Fabric controller mod" -Target $targetId -Reason $_.Exception.Message
            }
        } else {
            Write-Host "Skipping per-version Fabric controller mod for ${targetId}: no bundled controller provider for this target"
        }
    }
    foreach ($row in $forgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-forge-$lv"
        if (-not (Test-ForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version forge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version forge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\forge\build_forge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -ForgeVersion "$($row.minecraftVersion)-$lv" `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Forge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $cleanroomTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-cleanroom-$lv"
        try {
            & (Join-Path $root "patch\cleanroom\build_cleanroom_patch.ps1") `
                -CleanroomVersion $lv `
                -OutputJar (Join-Path $pkg "cleanroom-uwp-patch.jar")
        } catch {
            Add-BuildFailure -Stage "Cleanroom UWP patch" -Target $targetId -Reason $_.Exception.Message
        }
        if ($row.controllerProvider -ne "cleanroom") {
            Write-Host "Skipping per-version Cleanroom controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version Cleanroom controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\cleanroom\build_cleanroom_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -CleanroomVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Cleanroom controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $neoForgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-neoforge-$lv"
        if (-not (Test-NeoForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version NeoForge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version NeoForge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\neoforge\build_neoforge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -NeoForgeVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "NeoForge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
} else {
    Write-Host "Skipping per-version compat mods (-SkipVersionCompat)"
}

Copy-Item -Force (Join-Path $root "log_configs\client-uwp.xml") (Join-Path $pkg "runtime\log_configs\client-uwp.xml")

$screenshotSource = Join-Path $root "MC.Xbox\Assets\screenshots"
if (Test-Path $screenshotSource) {
    $screenshotTarget = Join-Path $pkg "Assets\screenshots"
    Ensure-Dir $screenshotTarget
    Copy-Item -Force (Join-Path $screenshotSource "*.png") $screenshotTarget
    Write-Host "Copied menu screenshot assets from $screenshotSource"
}

function Copy-PackagedJre {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$PackageRelativeDir,
        [Parameter(Mandatory = $true)][string]$SecurityPropertiesPath
    )

    $dest = Join-Path $pkg $PackageRelativeDir
    Write-Host "Copying JRE ($PackageRelativeDir)..."
    Write-Host "JRE source: $JavaHome"
    Copy-Item -Recurse $JavaHome $dest
    # jmods is jlink input, nothing at runtime opens it, and it is about 80 MB of every packaged jre
    $jmods = Join-Path $dest "jmods"
    if (Test-Path $jmods) { Remove-Item -Recurse -Force $jmods }
    Copy-Item $SecurityPropertiesPath (Join-Path $dest "conf\security\xbox.properties") -Force
}

function Build-JavaBaseUwpFilesystemPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java base UWP filesystem patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java base UWP filesystem patch cannot be generated." }
    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_base_uwp_filesystem_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java base UWP filesystem patch up to date: $OutputJar"
        return
    }
    Write-Host "Building Java base UWP filesystem patch: $OutputJar"
    $javaBasePatchDir = Join-Path $buildDir $WorkName
    $javaBasePatchSrcDir = Join-Path $javaBasePatchDir "src"
    $javaBasePatchClassesDir = Join-Path $javaBasePatchDir "classes"
    Remove-Item -Recurse -Force $javaBasePatchDir -ErrorAction SilentlyContinue
    Ensure-Dir `
        (Join-Path $javaBasePatchSrcDir "java\io"), `
        (Join-Path $javaBasePatchSrcDir "sun\nio\fs"), `
        $javaBasePatchClassesDir
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $fileEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/java/io/File.java" } | Select-Object -First 1
        if (-not $fileEntry) { throw "File.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($fileEntry.Open())
        try {
            $fileSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }

        $windowsPathEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/sun/nio/fs/WindowsPath.java" } | Select-Object -First 1
        if (-not $windowsPathEntry) { throw "WindowsPath.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($windowsPathEntry.Open())
        try {
            $windowsPathSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }
    $javaBasePatchSources = @()

    # jdk 17 calls the field fs, 21 and later FS
    $fsField = if ($fileSource.Contains("int nameMax = FS.getNameMax(dir.getPath());")) { "FS" }
        elseif ($fileSource.Contains("int nameMax = fs.getNameMax(dir.getPath());")) { "fs" }
        else { throw "File.java temp-file nameMax patch target not found for $JavaHome." }
    $oldFileLine = "            int nameMax = $fsField.getNameMax(dir.getPath());"
    $newFileBlock = "            int nameMax;`r`n            try {`r`n                nameMax = $fsField.getNameMax(dir.getPath());`r`n            } catch (Throwable nameMaxFailure) {`r`n                nameMax = 255;`r`n            }"
    if (-not $fileSource.Contains($oldFileLine)) {
        throw "File.java temp-file nameMax patch target not found for $JavaHome."
    }
    $fileSource = $fileSource.Replace($oldFileLine, $newFileBlock)
    $fileSourcePath = Join-Path $javaBasePatchSrcDir "java\io\File.java"
    [System.IO.File]::WriteAllText($fileSourcePath, $fileSource)
    $javaBasePatchSources += $fileSourcePath

    $oldWindowsPathBlock = "        String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n        return createFromNormalizedPath(getFileSystem(), rp);"
    $newWindowsPathBlock = "        try {`r`n            String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n            return createFromNormalizedPath(getFileSystem(), rp);`r`n        } catch (IOException realPathFailure) {`r`n            return (WindowsPath)toAbsolutePath().normalize();`r`n        }"
    if (-not $windowsPathSource.Contains($oldWindowsPathBlock)) {
        throw "WindowsPath.java realpath patch target not found for $JavaHome."
    }
    $windowsPathSource = $windowsPathSource.Replace($oldWindowsPathBlock, $newWindowsPathBlock)
    $windowsPathSourcePath = Join-Path $javaBasePatchSrcDir "sun\nio\fs\WindowsPath.java"
    [System.IO.File]::WriteAllText($windowsPathSourcePath, $windowsPathSource)
    $javaBasePatchSources += $windowsPathSourcePath

    & $javacExe --patch-module "java.base=$javaBasePatchSrcDir" -d $javaBasePatchClassesDir $javaBasePatchSources
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch compile failed" }
    Push-Location $javaBasePatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java base UWP filesystem patch: $OutputJar"
}

function Build-JavaZipfsRealpathPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java ZipFS realpath patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java ZipFS patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java ZipFS patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_zipfs_realpath_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java ZipFS patch up to date: $OutputJar"
        return
    }

    $zipfsPatchDir = Join-Path $buildDir $WorkName
    $zipfsPatchSrcDir = Join-Path $zipfsPatchDir "src"
    $zipfsPatchClassesDir = Join-Path $zipfsPatchDir "classes"
    Remove-Item -Recurse -Force $zipfsPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs"), $zipfsPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $providerEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "jdk.zipfs/jdk/nio/zipfs/ZipFileSystemProvider.java" } | Select-Object -First 1
        if (-not $providerEntry) { throw "ZipFileSystemProvider.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($providerEntry.Open())
        try {
            $providerSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $providerSource = $providerSource.Replace("uriToPath(uri).toRealPath()", "safeRealPath(uriToPath(uri))")
    $providerSource = $providerSource.Replace("zfpath.toRealPath()", "safeRealPath(zfpath)")
    $providerSource = $providerSource.Replace("PrivilegedExceptionAction<Path> action = tempPath::toRealPath;", "PrivilegedExceptionAction<Path> action = () -> safeRealPath(tempPath);")
    $providerSource = $providerSource.Replace("path.toRealPath()", "safeRealPath(path)")

    $helper = "    private static Path safeRealPath(Path path) throws IOException {`r`n        try {`r`n            return path.toRealPath();`r`n        } catch (IOException realPathFailure) {`r`n            return path.toAbsolutePath().normalize();`r`n        }`r`n    }`r`n"
    $insertAfter = "    }`r`n`r`n    @Override`r`n    public FileSystem newFileSystem"
    if (-not $providerSource.Contains($insertAfter)) {
        $insertAfter = "    }`n`n    @Override`n    public FileSystem newFileSystem"
    }
    if (-not $providerSource.Contains($insertAfter)) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $insertIndex = $providerSource.IndexOf($insertAfter)
    if ($insertIndex -lt 0) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $replacement = "    }`r`n`r`n$helper    @Override`r`n    public FileSystem newFileSystem"
    $providerSource = $providerSource.Substring(0, $insertIndex) + $replacement + $providerSource.Substring($insertIndex + $insertAfter.Length)

    if ($providerSource -notmatch "safeRealPath\(path\)" -or
        $providerSource -match "uriToPath\(uri\)\.toRealPath\(\)|zfpath\.toRealPath\(\)|tempPath::toRealPath") {
        throw "ZipFileSystemProvider.java realpath patch did not apply cleanly."
    }

    $providerSourcePath = Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs\ZipFileSystemProvider.java"
    [System.IO.File]::WriteAllText($providerSourcePath, $providerSource)
    & $javacExe --patch-module "jdk.zipfs=$zipfsPatchSrcDir" -d $zipfsPatchClassesDir $providerSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch compile failed" }
    Push-Location $zipfsPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java ZipFS patch: $OutputJar"
}

function Build-JavaDesktopUwpAwtPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java desktop UWP AWT patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java desktop UWP AWT patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java desktop UWP AWT patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_desktop_uwp_awt_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java desktop UWP AWT patch up to date: $OutputJar"
        return
    }

    $desktopPatchDir = Join-Path $buildDir $WorkName
    $desktopPatchSrcDir = Join-Path $desktopPatchDir "src"
    $desktopPatchClassesDir = Join-Path $desktopPatchDir "classes"
    Remove-Item -Recurse -Force $desktopPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $desktopPatchSrcDir "sun\awt\windows"), $desktopPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $desktopEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.desktop/sun/awt/windows/WDesktopProperties.java" } | Select-Object -First 1
        if (-not $desktopEntry) { throw "WDesktopProperties.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($desktopEntry.Open())
        try {
            $desktopSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $oldDesktopCall = "        getWindowsParameters();"
    $newDesktopCall = "        if (!Boolean.getBoolean(`"banditvault.awt.skipDesktopProperties`")) {`r`n            getWindowsParameters();`r`n        }"
    if (-not $desktopSource.Contains($oldDesktopCall)) {
        throw "WDesktopProperties.java native desktop-properties call target not found for $JavaHome."
    }
    $desktopSource = $desktopSource.Replace($oldDesktopCall, $newDesktopCall)

    $desktopSourcePath = Join-Path $desktopPatchSrcDir "sun\awt\windows\WDesktopProperties.java"
    [System.IO.File]::WriteAllText($desktopSourcePath, $desktopSource)
    & $javacExe --patch-module "java.desktop=$desktopPatchSrcDir" -d $desktopPatchClassesDir $desktopSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch compile failed" }
    Push-Location $desktopPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java desktop UWP AWT patch: $OutputJar"
}

function Resolve-SecureJarHandlerJar {
    param([Parameter(Mandatory = $true)][string]$Version)

    $relative = "cpw\mods\securejarhandler\$Version\securejarhandler-$Version.jar"
    $candidates = @(
        (Join-Path $gameDir "libraries\$relative"),
        (Join-Path $root ".local\pcgen\mc\libraries\$relative")
    )

    foreach ($candidate in $candidates) {
        if (Test-JarComplete $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    $downloadPath = Join-Path $gameDir "libraries\$relative"
    $url = "https://maven.neoforged.net/releases/cpw/mods/securejarhandler/$Version/securejarhandler-$Version.jar"
    Save-RemoteFile -Uri $url -Path $downloadPath
    return (Resolve-Path $downloadPath).Path
}

function Build-SecureJarHandlerUwpPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$OutputJar
    )

    Write-Host "Building securejarhandler UWP patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; securejarhandler patch requires a JDK." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }

    $secureJar = Resolve-SecureJarHandlerJar -Version $Version
    $patchSourceRoot = Join-Path $root "patch\securejarhandler"
    $patchSources = @(Get-ChildItem -LiteralPath $patchSourceRoot -Recurse -Filter "*.java" | ForEach-Object { $_.FullName })
    if ($patchSources.Count -eq 0) {
        throw "securejarhandler patch sources missing: $patchSourceRoot"
    }

    $cacheJar = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.jar"
    $stampPath = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.stamp"
    $stamp = New-BuildStamp `
        -Values @("securejarhandler_uwp_patch", $Version, $JavaHome) `
        -ContentFiles (@($PSCommandPath) + $patchSources) `
        -DependencyFiles @($secureJar)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "securejarhandler UWP patch up to date: $OutputJar"
        return
    }

    $patchDir = Join-Path $buildDir "securejarhandler_uwp_patch\$Version"
    $classesDir = Join-Path $patchDir "classes"
    Remove-Item -Recurse -Force $patchDir -ErrorAction SilentlyContinue
    Ensure-Dir $classesDir

    & $javacExe --release 21 -cp $secureJar -d $classesDir $patchSources
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch compile failed" }

    & $runtimeJarExe cf $cacheJar -C $classesDir .
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "securejarhandler UWP patch: $OutputJar"
}

Write-Host "Copying JRE..."
$xboxSecurityProperties = Join-Path $root "xbox_security.properties"
Copy-Item $xboxSecurityProperties (Join-Path $pkg "xbox_security.properties") -Force
Copy-PackagedJre -JavaHome $jreSrc -PackageRelativeDir "jre" -SecurityPropertiesPath $xboxSecurityProperties
Copy-PackagedJre -JavaHome $jre21Src -PackageRelativeDir "jre21" -SecurityPropertiesPath $xboxSecurityProperties
try {
    $jre17Src = Resolve-JavaHomeExact -MajorVersion 17
    Copy-PackagedJre -JavaHome $jre17Src -PackageRelativeDir "jre17" -SecurityPropertiesPath $xboxSecurityProperties
    Build-JavaBaseUwpFilesystemPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-17.jar") -WorkName "java_base_uwp_filesystem_patch_17"
    Build-JavaZipfsRealpathPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-17.jar") -WorkName "java_zipfs_realpath_patch_17"
    Build-JavaDesktopUwpAwtPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-17.jar") -WorkName "java_desktop_uwp_awt_patch_17"
    Write-Host "Packaged Java 17 runtime for 1.18.x / 1.20.2-1.20.4 targets"
} catch {
    Add-BuildFailure -Stage "Java 17 JRE" -Target "javaRuntime=java17 targets" -Reason "$($_.Exception.Message). Needs JDK 17 on the build machine."
}
Build-JavaBaseUwpFilesystemPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-base-uwp-filesystem.jar") -WorkName "java_base_uwp_filesystem_patch_current"
Build-JavaBaseUwpFilesystemPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-21.jar") -WorkName "java_base_uwp_filesystem_patch_21"
Build-JavaZipfsRealpathPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-zipfs-realpath.jar") -WorkName "java_zipfs_realpath_patch_current"
Build-JavaZipfsRealpathPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-21.jar") -WorkName "java_zipfs_realpath_patch_21"
Build-JavaDesktopUwpAwtPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-desktop-uwp-awt.jar") -WorkName "java_desktop_uwp_awt_patch_current"
Build-JavaDesktopUwpAwtPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-21.jar") -WorkName "java_desktop_uwp_awt_patch_21"
Build-SecureJarHandlerUwpPatch -JavaHome $jre21Src -Version "3.0.8" -OutputJar (Join-Path $pkg "securejarhandler-uwp-patch.jar")

Write-Host "Copying UWP tile assets..."
$appxAssetSource = Join-Path $root "MC.Xbox\Assets\appx"
$appxAssetNames = @("StoreLogo.png", "Square44x44Logo.png", "Square150x150Logo.png", "Wide310x150Logo.png", "SplashScreen.png")
foreach ($name in $appxAssetNames) {
    $source = Join-Path $appxAssetSource $name
    if (-not (Test-Path $source)) { throw "Packaged tile asset missing: $source" }
    Copy-Item -Force $source (Join-Path $pkg "Assets\$name")
}

Write-Host "=== Packaging ==="
$cert = Join-Path $certDir $ProjectConfig.CertificateFileName
$certName = if ($env:APPX_CERT_SUBJECT) { $env:APPX_CERT_SUBJECT } else { $ProjectConfig.DefaultCertificateSubject }

if (-not (Test-Path $cert)) {
    $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
        -KeyUsage DigitalSignature -CertStoreLocation "Cert:\CurrentUser\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")
    Export-PfxCertificate -Cert $c -FilePath $cert `
        -Password (ConvertTo-SecureString $ProjectConfig.CertificatePassword -AsPlainText -Force) | Out-Null
    Write-Host "Generated cert"
}

$allSigningCertCandidates = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object {
        $_.HasPrivateKey -and
        ($_.EnhancedKeyUsageList | Where-Object { $_.FriendlyName -eq 'Code Signing' })
    }
$exactSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -eq $certName } | Sort-Object NotBefore -Descending
$banditVaultSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -like '*BanditVault*' -and $_.Subject -ne $certName } | Sort-Object NotBefore -Descending
$signingCertCandidates = @($exactSigningCertCandidates) + @($banditVaultSigningCertCandidates)
if (-not $signingCertCandidates) {
    throw "No signing certificate for '$certName' in Cert:\CurrentUser\My. Restore the BanditVault certificate, or set APPX_CERT_SUBJECT to the subject you want to sign with. Signing with an unrelated certificate changes the package family name and loses LocalState."
}

$makeappx = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\makeappx.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\makeappx.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $makeappx) {
    $cmd = Get-Command makeappx -ErrorAction SilentlyContinue
    if ($cmd) { $makeappx = $cmd.Source }
}
if (-not $makeappx) { throw "makeappx.exe not found. Add Windows SDK bin to PATH." }
$signtool = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\signtool.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\signtool.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { $signtool = "signtool" }

if (-not $SkipStopAppProcesses) {
    $lockPaths = if ($StopFileLockers) { @($appx) } else { @() }
    Stop-BuildBlockingProcesses `
        -PackageName $packageName `
        -RootPath $root `
        -PackageContentPath $pkg `
        -OutputPath $appx `
        -LockPaths $lockPaths
}

if ($StrictTargets -and ($SkipVersionManifests -or $SkipVersionCompat)) {
    $strictBuildReasons = @()
    if ($SkipVersionManifests) {
        $strictBuildReasons += "-SkipVersionManifests was supplied; extra version manifests were not built."
    }
    if ($SkipVersionCompat) {
        $strictBuildReasons += "-SkipVersionCompat was supplied; per-version compatibility/controller targets were not built."
    }
    $strictBuildDetails = $strictBuildReasons -join [Environment]::NewLine
    throw ("Strict build requires every configured target before packaging." +
        [Environment]::NewLine + $strictBuildDetails)
}

# In strict mode, validate the actual staged outputs instead of treating every
# non-fatal/optional build warning as a missing required target. The matrix
# validator checks every catalog target and fails only when a required package
# artifact (manifest, loader, runtime, compat/controller mod) is absent or invalid.
if ($StrictTargets -or (-not $SkipVersionManifests -and -not $SkipVersionCompat)) {
    & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -PackagePath $pkg
}
& $makeappx pack /d $pkg /p $appx /overwrite
if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed" }
if ($StrictTargets) { & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -AppxPath $appx }

function Invoke-AppxSign {
    param(
        [Parameter(Mandatory = $true)]
        [string]$AppxPath,

        [Parameter(Mandatory = $true)]
        [string]$CertificateThumbprint,

        [Parameter(Mandatory = $true)]
        [string]$SigntoolPath
    )

    & $SigntoolPath sign /fd SHA256 /sha1 $CertificateThumbprint $AppxPath | Write-Host
    return ($LASTEXITCODE -eq 0)
}

$signingSucceeded = $false
foreach ($signingCert in $signingCertCandidates) {
    if (Invoke-AppxSign -AppxPath $appx -CertificateThumbprint $signingCert.Thumbprint -SigntoolPath $signtool) {
        $signingSucceeded = $true
        Write-Host "Signed appx with $($signingCert.Subject)"
        break
    }
}

if (-not $signingSucceeded) {
    throw "Appx signing failed with every certificate matching '$certName'. The certificate is present but signtool rejected it, so check that it has not expired and that its private key is readable. Nothing was deleted."
}
if (-not (Test-Path $appx)) { throw "Appx package was not created" }

if (-not $KeepStaging) {
    Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
    Write-Host "Removed staging package directory"
}

Write-Host ""
Write-Host "=== Done ==="
Write-Host "Package: $appx"

if ($script:BuildFailures.Count -gt 0) {
    Write-Host ""
    Write-Host "=== $($script:BuildFailures.Count) target(s) skipped ==="
    $script:BuildFailures | Format-Table Stage, Target, Reason -AutoSize -Wrap | Out-String -Width 200 | Write-Host
    # Strict completeness is enforced by validate-modern-version-matrix.ps1
    # against the staged and final APPX contents. Do not fail here for
    # optional targets that were skipped but are not required by the catalog.
}
} finally {
    $buildLock.Dispose()
}
) {
            $hasEntryHeader = $true
            continue
        }
        if (-not $line -or $line.StartsWith('#')) { continue }

        $columns = $line -split "`t", 4
        if ($columns.Count -eq 4 -and
            $columns[0] -and
            $columns[1] -match '^[0-9a-fA-F]{40}$' -and
            $columns[2] -match '^\d+$' -and
            $columns[3] -match '^https?://') {
            $validEntryCount++
        }
    }

    return (
        $metadata.ContainsKey("minecraftVersion") -and $metadata["minecraftVersion"] -eq $MinecraftVersion -and
        $metadata.ContainsKey("loader") -and $metadata["loader"] -eq $Loader -and
        $metadata.ContainsKey("loaderVersion") -and $metadata["loaderVersion"] -eq $LoaderVersion -and
        $hasEntryHeader -and $validEntryCount -gt 0
    )
}

function Copy-CachedVersionManifest {
    param(
        [Parameter(Mandatory = $true)][string]$MinecraftVersion,
        [Parameter(Mandatory = $true)][string]$Loader,
        [Parameter(Mandatory = $true)][string]$LoaderVersion,
        [Parameter(Mandatory = $true)][string]$OutputPath
    )

    $targetId = "$MinecraftVersion-$Loader-$LoaderVersion"
    $cachePath = Join-Path $manifestCacheRoot "$targetId.tsv"
    $stampPath = "$cachePath.stamp"
    $stamp = New-BuildStamp -Values @("download_manifest", $MinecraftVersion, $Loader, $LoaderVersion) -ContentFiles @($manifestGenerator, (Join-Path $root "scripts\common.ps1"))
    $cacheValid = Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion
    if ($Loader -eq "babric") { $cacheValid = $false }

    if ($cacheValid -and (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cachePath))) {
        Write-Host "Download manifest up to date: $targetId"
    } else {
        Write-Host "Generating download manifest: $targetId"
        Remove-Item -LiteralPath $cachePath,$stampPath -Force -ErrorAction SilentlyContinue
        $manifestArgs = @{
            MinecraftVersion = $MinecraftVersion
            Loader = $Loader
            LoaderVersion = $LoaderVersion
            OutputPath = $cachePath
        }
        & $manifestGenerator @manifestArgs
        if (-not (Test-VersionManifestContract -Path $cachePath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
            throw "Generated download manifest failed validation for $targetId; refusing to package a catalog entry without a usable manifest."
        }
        Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    }

    Ensure-Dir (Split-Path $OutputPath -Parent)
    Copy-Item -LiteralPath $cachePath -Destination $OutputPath -Force
    if (-not (Test-VersionManifestContract -Path $OutputPath -MinecraftVersion $MinecraftVersion -Loader $Loader -LoaderVersion $LoaderVersion)) {
        throw "Packaged download manifest failed validation for $targetId at $OutputPath."
    }
}

$defaultDownloadManifest = Join-Path $pkg "download_manifest.tsv"
Copy-CachedVersionManifest `
    -MinecraftVersion $ProjectConfig.MinecraftVersion `
    -Loader "fabric" `
    -LoaderVersion $ProjectConfig.FabricLoaderVersion `
    -OutputPath $defaultDownloadManifest

$manifestsDir = Join-Path $pkg "runtime\manifests"
Ensure-Dir $manifestsDir
$defaultTargetId = "$($ProjectConfig.MinecraftVersion)-fabric-$($ProjectConfig.FabricLoaderVersion)"
Ensure-Dir (Join-Path $pkg "runtime\version-mods\$defaultTargetId")
foreach ($name in @("banditvault-xbox-compat-1.0.0.jar", "banditvault-fabric-controller-1.0.0.jar")) {
    Copy-Item (Join-Path $pkg "runtime\bundled-mods\$name") (Join-Path $pkg "runtime\version-mods\$defaultTargetId\$name") -Force
}
Copy-Item -Force $defaultDownloadManifest (Join-Path $manifestsDir "$defaultTargetId.tsv")
Write-Host "Default per-version manifest: $defaultTargetId.tsv"

if (-not $SkipVersionManifests) {
    foreach ($row in $manifestTargets) {
        $lv = $row.loaderVersion
        $loader = $row.loader.ToLowerInvariant()
        $targetId = "$($row.minecraftVersion)-$loader-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $out = Join-Path $manifestsDir "$targetId.tsv"
        try {
            Copy-CachedVersionManifest `
                -MinecraftVersion $row.minecraftVersion `
                -Loader $loader `
                -LoaderVersion $lv `
                -OutputPath $out
        } catch {
            if ($loader -eq "babric" -or $loader -eq "cleanroom") {
                throw "Required runtime manifest generation failed for $targetId. Refusing to package an APPX that advertises this version without its manifest. $($_.Exception.Message)"
            }
            Add-BuildFailure -Stage "Download manifest" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $out) { Remove-Item -Force $out }
        }
    }
} else {
    if ($babricTargets.Count -gt 0 -or $cleanroomTargets.Count -gt 0) {
        throw "-SkipVersionManifests cannot be used while Babric or Cleanroom versions are present in the catalog; their runtime manifests are mandatory."
    }
    Write-Host "Skipping extra per-version manifests (-SkipVersionManifests)"
}

# Never ship a catalog entry whose per-version manifest is absent or empty.
foreach ($row in @($babricTargets) + @($cleanroomTargets)) {
    $requiredTargetId = "$($row.minecraftVersion)-$($row.loader.ToLowerInvariant())-$($row.loaderVersion)"
    $requiredManifest = Join-Path $manifestsDir "$requiredTargetId.tsv"
    if (-not (Test-Path -LiteralPath $requiredManifest -PathType Leaf) -or
        (Get-Item -LiteralPath $requiredManifest).Length -le 0) {
        throw "Required per-version manifest missing or empty for $requiredTargetId. Refusing to create an unusable APPX."
    }
}

if (-not $SkipVersionManifests) {
    foreach ($row in $babricTargets) {
        $targetId = "$($row.minecraftVersion)-babric-$($row.loaderVersion)"
        $versionModsDir = Join-Path $pkg "runtime\version-mods\$targetId"
        Ensure-Dir $versionModsDir

        # Starac supplies the LWJGL 3.4.0 compatibility facade for Beta 1.7.3.
        # Its jar-in-jar dependencies include LWJGL, GLFW and Windows natives.
        $staracVersion = "fBYyB56e"
        $staracProject = "n9UZ6gzC"
        $staracRelative = "maven\modrinth\$staracProject\$staracVersion\$staracProject-$staracVersion.jar"
        $staracSource = Join-Path $gameDir "libraries\$staracRelative"
        $staracUri = "https://api.modrinth.com/maven/maven/modrinth/$staracProject/$staracVersion/$staracProject-$staracVersion.jar"
        Save-RemoteFile -Uri $staracUri -Path $staracSource
        if (-not (Test-JarComplete $staracSource)) {
            throw "Required Starac Babric runtime is missing or invalid: $staracSource"
        }
        Copy-Item -LiteralPath $staracSource -Destination (Join-Path $versionModsDir "starac-1.3.2+babric.jar") -Force
        Write-Host "Packaged Starac 1.3.2+babric for $targetId"
    }
}

if (-not $SkipVersionCompat) {
    $versionModsRoot = Join-Path $pkg "runtime\version-mods"
    Ensure-Dir $versionModsRoot
    foreach ($row in $fabricTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-fabric-$lv"
        if ($targetId -eq $defaultTargetId) { continue }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version compat mod: $targetId"
        try {
            & (Join-Path $root "compat_mod\build_compat_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -LoaderVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Compat mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
        if (Test-FabricControllerTarget -Target $row) {
            Write-Host "Building per-version Fabric controller mod: $targetId"
            try {
                & (Join-Path $root "controller_mod\fabric\build_fabric_controller_mod.ps1") `
                    -MinecraftVersion $row.minecraftVersion `
                    -LoaderVersion $lv `
                    -OutputDir $outDir
            } catch {
                Add-BuildFailure -Stage "Fabric controller mod" -Target $targetId -Reason $_.Exception.Message
            }
        } else {
            Write-Host "Skipping per-version Fabric controller mod for ${targetId}: no bundled controller provider for this target"
        }
    }
    foreach ($row in $forgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-forge-$lv"
        if (-not (Test-ForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version forge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version forge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\forge\build_forge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -ForgeVersion "$($row.minecraftVersion)-$lv" `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Forge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $cleanroomTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-cleanroom-$lv"
        try {
            & (Join-Path $root "patch\cleanroom\build_cleanroom_patch.ps1") `
                -CleanroomVersion $lv `
                -OutputJar (Join-Path $pkg "cleanroom-uwp-patch.jar")
        } catch {
            Add-BuildFailure -Stage "Cleanroom UWP patch" -Target $targetId -Reason $_.Exception.Message
        }
        if ($row.controllerProvider -ne "cleanroom") {
            Write-Host "Skipping per-version Cleanroom controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version Cleanroom controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\cleanroom\build_cleanroom_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -CleanroomVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "Cleanroom controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
    foreach ($row in $neoForgeTargets) {
        $lv = $row.loaderVersion
        $targetId = "$($row.minecraftVersion)-neoforge-$lv"
        if (-not (Test-NeoForgeControllerTarget -Target $row)) {
            Write-Host "Skipping per-version NeoForge controller mod for ${targetId}: no bundled controller provider for this target"
            continue
        }
        $outDir = Join-Path $versionModsRoot $targetId
        Write-Host "Building per-version NeoForge controller mod: $targetId"
        try {
            & (Join-Path $root "controller_mod\neoforge\build_neoforge_controller_mod.ps1") `
                -MinecraftVersion $row.minecraftVersion `
                -NeoForgeVersion $lv `
                -OutputDir $outDir
        } catch {
            Add-BuildFailure -Stage "NeoForge controller mod" -Target $targetId -Reason $_.Exception.Message
            if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        }
    }
} else {
    Write-Host "Skipping per-version compat mods (-SkipVersionCompat)"
}

Copy-Item -Force (Join-Path $root "log_configs\client-uwp.xml") (Join-Path $pkg "runtime\log_configs\client-uwp.xml")

$screenshotSource = Join-Path $root "MC.Xbox\Assets\screenshots"
if (Test-Path $screenshotSource) {
    $screenshotTarget = Join-Path $pkg "Assets\screenshots"
    Ensure-Dir $screenshotTarget
    Copy-Item -Force (Join-Path $screenshotSource "*.png") $screenshotTarget
    Write-Host "Copied menu screenshot assets from $screenshotSource"
}

function Copy-PackagedJre {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$PackageRelativeDir,
        [Parameter(Mandatory = $true)][string]$SecurityPropertiesPath
    )

    $dest = Join-Path $pkg $PackageRelativeDir
    Write-Host "Copying JRE ($PackageRelativeDir)..."
    Write-Host "JRE source: $JavaHome"
    Copy-Item -Recurse $JavaHome $dest
    # jmods is jlink input, nothing at runtime opens it, and it is about 80 MB of every packaged jre
    $jmods = Join-Path $dest "jmods"
    if (Test-Path $jmods) { Remove-Item -Recurse -Force $jmods }
    Copy-Item $SecurityPropertiesPath (Join-Path $dest "conf\security\xbox.properties") -Force
}

function Build-JavaBaseUwpFilesystemPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java base UWP filesystem patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java base UWP filesystem patch cannot be generated." }
    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_base_uwp_filesystem_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java base UWP filesystem patch up to date: $OutputJar"
        return
    }
    Write-Host "Building Java base UWP filesystem patch: $OutputJar"
    $javaBasePatchDir = Join-Path $buildDir $WorkName
    $javaBasePatchSrcDir = Join-Path $javaBasePatchDir "src"
    $javaBasePatchClassesDir = Join-Path $javaBasePatchDir "classes"
    Remove-Item -Recurse -Force $javaBasePatchDir -ErrorAction SilentlyContinue
    Ensure-Dir `
        (Join-Path $javaBasePatchSrcDir "java\io"), `
        (Join-Path $javaBasePatchSrcDir "sun\nio\fs"), `
        $javaBasePatchClassesDir
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $fileEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/java/io/File.java" } | Select-Object -First 1
        if (-not $fileEntry) { throw "File.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($fileEntry.Open())
        try {
            $fileSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }

        $windowsPathEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.base/sun/nio/fs/WindowsPath.java" } | Select-Object -First 1
        if (-not $windowsPathEntry) { throw "WindowsPath.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($windowsPathEntry.Open())
        try {
            $windowsPathSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }
    $javaBasePatchSources = @()

    # jdk 17 calls the field fs, 21 and later FS
    $fsField = if ($fileSource.Contains("int nameMax = FS.getNameMax(dir.getPath());")) { "FS" }
        elseif ($fileSource.Contains("int nameMax = fs.getNameMax(dir.getPath());")) { "fs" }
        else { throw "File.java temp-file nameMax patch target not found for $JavaHome." }
    $oldFileLine = "            int nameMax = $fsField.getNameMax(dir.getPath());"
    $newFileBlock = "            int nameMax;`r`n            try {`r`n                nameMax = $fsField.getNameMax(dir.getPath());`r`n            } catch (Throwable nameMaxFailure) {`r`n                nameMax = 255;`r`n            }"
    if (-not $fileSource.Contains($oldFileLine)) {
        throw "File.java temp-file nameMax patch target not found for $JavaHome."
    }
    $fileSource = $fileSource.Replace($oldFileLine, $newFileBlock)
    $fileSourcePath = Join-Path $javaBasePatchSrcDir "java\io\File.java"
    [System.IO.File]::WriteAllText($fileSourcePath, $fileSource)
    $javaBasePatchSources += $fileSourcePath

    $oldWindowsPathBlock = "        String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n        return createFromNormalizedPath(getFileSystem(), rp);"
    $newWindowsPathBlock = "        try {`r`n            String rp = WindowsLinkSupport.getRealPath(this, Util.followLinks(options));`r`n            return createFromNormalizedPath(getFileSystem(), rp);`r`n        } catch (IOException realPathFailure) {`r`n            return (WindowsPath)toAbsolutePath().normalize();`r`n        }"
    if (-not $windowsPathSource.Contains($oldWindowsPathBlock)) {
        throw "WindowsPath.java realpath patch target not found for $JavaHome."
    }
    $windowsPathSource = $windowsPathSource.Replace($oldWindowsPathBlock, $newWindowsPathBlock)
    $windowsPathSourcePath = Join-Path $javaBasePatchSrcDir "sun\nio\fs\WindowsPath.java"
    [System.IO.File]::WriteAllText($windowsPathSourcePath, $windowsPathSource)
    $javaBasePatchSources += $windowsPathSourcePath

    & $javacExe --patch-module "java.base=$javaBasePatchSrcDir" -d $javaBasePatchClassesDir $javaBasePatchSources
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch compile failed" }
    Push-Location $javaBasePatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java base UWP filesystem patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java base UWP filesystem patch: $OutputJar"
}

function Build-JavaZipfsRealpathPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java ZipFS realpath patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java ZipFS patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java ZipFS patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_zipfs_realpath_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java ZipFS patch up to date: $OutputJar"
        return
    }

    $zipfsPatchDir = Join-Path $buildDir $WorkName
    $zipfsPatchSrcDir = Join-Path $zipfsPatchDir "src"
    $zipfsPatchClassesDir = Join-Path $zipfsPatchDir "classes"
    Remove-Item -Recurse -Force $zipfsPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs"), $zipfsPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $providerEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "jdk.zipfs/jdk/nio/zipfs/ZipFileSystemProvider.java" } | Select-Object -First 1
        if (-not $providerEntry) { throw "ZipFileSystemProvider.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($providerEntry.Open())
        try {
            $providerSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $providerSource = $providerSource.Replace("uriToPath(uri).toRealPath()", "safeRealPath(uriToPath(uri))")
    $providerSource = $providerSource.Replace("zfpath.toRealPath()", "safeRealPath(zfpath)")
    $providerSource = $providerSource.Replace("PrivilegedExceptionAction<Path> action = tempPath::toRealPath;", "PrivilegedExceptionAction<Path> action = () -> safeRealPath(tempPath);")
    $providerSource = $providerSource.Replace("path.toRealPath()", "safeRealPath(path)")

    $helper = "    private static Path safeRealPath(Path path) throws IOException {`r`n        try {`r`n            return path.toRealPath();`r`n        } catch (IOException realPathFailure) {`r`n            return path.toAbsolutePath().normalize();`r`n        }`r`n    }`r`n"
    $insertAfter = "    }`r`n`r`n    @Override`r`n    public FileSystem newFileSystem"
    if (-not $providerSource.Contains($insertAfter)) {
        $insertAfter = "    }`n`n    @Override`n    public FileSystem newFileSystem"
    }
    if (-not $providerSource.Contains($insertAfter)) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $insertIndex = $providerSource.IndexOf($insertAfter)
    if ($insertIndex -lt 0) {
        throw "ZipFileSystemProvider.java patch insert point not found."
    }
    $replacement = "    }`r`n`r`n$helper    @Override`r`n    public FileSystem newFileSystem"
    $providerSource = $providerSource.Substring(0, $insertIndex) + $replacement + $providerSource.Substring($insertIndex + $insertAfter.Length)

    if ($providerSource -notmatch "safeRealPath\(path\)" -or
        $providerSource -match "uriToPath\(uri\)\.toRealPath\(\)|zfpath\.toRealPath\(\)|tempPath::toRealPath") {
        throw "ZipFileSystemProvider.java realpath patch did not apply cleanly."
    }

    $providerSourcePath = Join-Path $zipfsPatchSrcDir "jdk\nio\zipfs\ZipFileSystemProvider.java"
    [System.IO.File]::WriteAllText($providerSourcePath, $providerSource)
    & $javacExe --patch-module "jdk.zipfs=$zipfsPatchSrcDir" -d $zipfsPatchClassesDir $providerSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch compile failed" }
    Push-Location $zipfsPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java ZipFS patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java ZipFS patch: $OutputJar"
}

function Build-JavaDesktopUwpAwtPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$OutputJar,
        [Parameter(Mandatory = $true)][string]$WorkName
    )

    Write-Host "Building Java desktop UWP AWT patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; Java desktop UWP AWT patch requires a JDK, not a JRE." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }
    $srcZip = Join-Path $JavaHome "lib\src.zip"
    if (-not (Test-Path $srcZip)) { throw "JDK source archive not found at $srcZip; Java desktop UWP AWT patch cannot be generated." }

    $cacheJar = Join-Path $buildDir "$WorkName.jar"
    $stampPath = Join-Path $buildDir "$WorkName.stamp"
    $stamp = New-BuildStamp `
        -Values @("java_desktop_uwp_awt_patch", $JavaHome) `
        -ContentFiles @($PSCommandPath, (Join-Path $JavaHome "release")) `
        -ImmutableFiles @($srcZip)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "Java desktop UWP AWT patch up to date: $OutputJar"
        return
    }

    $desktopPatchDir = Join-Path $buildDir $WorkName
    $desktopPatchSrcDir = Join-Path $desktopPatchDir "src"
    $desktopPatchClassesDir = Join-Path $desktopPatchDir "classes"
    Remove-Item -Recurse -Force $desktopPatchDir -ErrorAction SilentlyContinue
    Ensure-Dir (Join-Path $desktopPatchSrcDir "sun\awt\windows"), $desktopPatchClassesDir

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $srcArchive = [System.IO.Compression.ZipFile]::OpenRead($srcZip)
    try {
        $desktopEntry = $srcArchive.Entries | Where-Object { $_.FullName -eq "java.desktop/sun/awt/windows/WDesktopProperties.java" } | Select-Object -First 1
        if (-not $desktopEntry) { throw "WDesktopProperties.java not found inside $srcZip" }
        $reader = [System.IO.StreamReader]::new($desktopEntry.Open())
        try {
            $desktopSource = $reader.ReadToEnd()
        } finally {
            $reader.Dispose()
        }
    } finally {
        $srcArchive.Dispose()
    }

    $oldDesktopCall = "        getWindowsParameters();"
    $newDesktopCall = "        if (!Boolean.getBoolean(`"banditvault.awt.skipDesktopProperties`")) {`r`n            getWindowsParameters();`r`n        }"
    if (-not $desktopSource.Contains($oldDesktopCall)) {
        throw "WDesktopProperties.java native desktop-properties call target not found for $JavaHome."
    }
    $desktopSource = $desktopSource.Replace($oldDesktopCall, $newDesktopCall)

    $desktopSourcePath = Join-Path $desktopPatchSrcDir "sun\awt\windows\WDesktopProperties.java"
    [System.IO.File]::WriteAllText($desktopSourcePath, $desktopSource)
    & $javacExe --patch-module "java.desktop=$desktopPatchSrcDir" -d $desktopPatchClassesDir $desktopSourcePath
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch compile failed" }
    Push-Location $desktopPatchClassesDir
    & $runtimeJarExe cf $cacheJar .
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "Java desktop UWP AWT patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "Java desktop UWP AWT patch: $OutputJar"
}

function Resolve-SecureJarHandlerJar {
    param([Parameter(Mandatory = $true)][string]$Version)

    $relative = "cpw\mods\securejarhandler\$Version\securejarhandler-$Version.jar"
    $candidates = @(
        (Join-Path $gameDir "libraries\$relative"),
        (Join-Path $root ".local\pcgen\mc\libraries\$relative")
    )

    foreach ($candidate in $candidates) {
        if (Test-JarComplete $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    $downloadPath = Join-Path $gameDir "libraries\$relative"
    $url = "https://maven.neoforged.net/releases/cpw/mods/securejarhandler/$Version/securejarhandler-$Version.jar"
    Save-RemoteFile -Uri $url -Path $downloadPath
    return (Resolve-Path $downloadPath).Path
}

function Build-SecureJarHandlerUwpPatch {
    param(
        [Parameter(Mandatory = $true)][string]$JavaHome,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$OutputJar
    )

    Write-Host "Building securejarhandler UWP patch: $OutputJar"
    $javacExe = Join-Path $JavaHome "bin\javac.exe"
    if (-not (Test-Path $javacExe)) { throw "javac.exe not found at $javacExe; securejarhandler patch requires a JDK." }
    $runtimeJarExe = Join-Path $JavaHome "bin\jar.exe"
    if (-not (Test-Path $runtimeJarExe)) { $runtimeJarExe = $jarExe }

    $secureJar = Resolve-SecureJarHandlerJar -Version $Version
    $patchSourceRoot = Join-Path $root "patch\securejarhandler"
    $patchSources = @(Get-ChildItem -LiteralPath $patchSourceRoot -Recurse -Filter "*.java" | ForEach-Object { $_.FullName })
    if ($patchSources.Count -eq 0) {
        throw "securejarhandler patch sources missing: $patchSourceRoot"
    }

    $cacheJar = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.jar"
    $stampPath = Join-Path $buildDir "securejarhandler_uwp_patch\$Version.stamp"
    $stamp = New-BuildStamp `
        -Values @("securejarhandler_uwp_patch", $Version, $JavaHome) `
        -ContentFiles (@($PSCommandPath) + $patchSources) `
        -DependencyFiles @($secureJar)
    if (Test-BuildStampCurrent -StampPath $stampPath -Stamp $stamp -RequiredOutputs @($cacheJar)) {
        Copy-Item $cacheJar $OutputJar -Force
        Write-Host "securejarhandler UWP patch up to date: $OutputJar"
        return
    }

    $patchDir = Join-Path $buildDir "securejarhandler_uwp_patch\$Version"
    $classesDir = Join-Path $patchDir "classes"
    Remove-Item -Recurse -Force $patchDir -ErrorAction SilentlyContinue
    Ensure-Dir $classesDir

    & $javacExe --release 21 -cp $secureJar -d $classesDir $patchSources
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch compile failed" }

    & $runtimeJarExe cf $cacheJar -C $classesDir .
    if ($LASTEXITCODE -ne 0) { throw "securejarhandler UWP patch jar creation failed" }
    Set-BuildStamp -StampPath $stampPath -Stamp $stamp
    Copy-Item $cacheJar $OutputJar -Force
    Write-Host "securejarhandler UWP patch: $OutputJar"
}

Write-Host "Copying JRE..."
$xboxSecurityProperties = Join-Path $root "xbox_security.properties"
Copy-Item $xboxSecurityProperties (Join-Path $pkg "xbox_security.properties") -Force
Copy-PackagedJre -JavaHome $jreSrc -PackageRelativeDir "jre" -SecurityPropertiesPath $xboxSecurityProperties
Copy-PackagedJre -JavaHome $jre21Src -PackageRelativeDir "jre21" -SecurityPropertiesPath $xboxSecurityProperties
try {
    $jre17Src = Resolve-JavaHomeExact -MajorVersion 17
    Copy-PackagedJre -JavaHome $jre17Src -PackageRelativeDir "jre17" -SecurityPropertiesPath $xboxSecurityProperties
    Build-JavaBaseUwpFilesystemPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-17.jar") -WorkName "java_base_uwp_filesystem_patch_17"
    Build-JavaZipfsRealpathPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-17.jar") -WorkName "java_zipfs_realpath_patch_17"
    Build-JavaDesktopUwpAwtPatch -JavaHome $jre17Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-17.jar") -WorkName "java_desktop_uwp_awt_patch_17"
    Write-Host "Packaged Java 17 runtime for 1.18.x / 1.20.2-1.20.4 targets"
} catch {
    Add-BuildFailure -Stage "Java 17 JRE" -Target "javaRuntime=java17 targets" -Reason "$($_.Exception.Message). Needs JDK 17 on the build machine."
}
Build-JavaBaseUwpFilesystemPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-base-uwp-filesystem.jar") -WorkName "java_base_uwp_filesystem_patch_current"
Build-JavaBaseUwpFilesystemPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-base-uwp-filesystem-21.jar") -WorkName "java_base_uwp_filesystem_patch_21"
Build-JavaZipfsRealpathPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-zipfs-realpath.jar") -WorkName "java_zipfs_realpath_patch_current"
Build-JavaZipfsRealpathPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-zipfs-realpath-21.jar") -WorkName "java_zipfs_realpath_patch_21"
Build-JavaDesktopUwpAwtPatch -JavaHome $jreSrc -OutputJar (Join-Path $pkg "java-desktop-uwp-awt.jar") -WorkName "java_desktop_uwp_awt_patch_current"
Build-JavaDesktopUwpAwtPatch -JavaHome $jre21Src -OutputJar (Join-Path $pkg "java-desktop-uwp-awt-21.jar") -WorkName "java_desktop_uwp_awt_patch_21"
Build-SecureJarHandlerUwpPatch -JavaHome $jre21Src -Version "3.0.8" -OutputJar (Join-Path $pkg "securejarhandler-uwp-patch.jar")

Write-Host "Copying UWP tile assets..."
$appxAssetSource = Join-Path $root "MC.Xbox\Assets\appx"
$appxAssetNames = @("StoreLogo.png", "Square44x44Logo.png", "Square150x150Logo.png", "Wide310x150Logo.png", "SplashScreen.png")
foreach ($name in $appxAssetNames) {
    $source = Join-Path $appxAssetSource $name
    if (-not (Test-Path $source)) { throw "Packaged tile asset missing: $source" }
    Copy-Item -Force $source (Join-Path $pkg "Assets\$name")
}

Write-Host "=== Packaging ==="
$cert = Join-Path $certDir $ProjectConfig.CertificateFileName
$certName = if ($env:APPX_CERT_SUBJECT) { $env:APPX_CERT_SUBJECT } else { $ProjectConfig.DefaultCertificateSubject }

if (-not (Test-Path $cert)) {
    $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
        -KeyUsage DigitalSignature -CertStoreLocation "Cert:\CurrentUser\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")
    Export-PfxCertificate -Cert $c -FilePath $cert `
        -Password (ConvertTo-SecureString $ProjectConfig.CertificatePassword -AsPlainText -Force) | Out-Null
    Write-Host "Generated cert"
}

$allSigningCertCandidates = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object {
        $_.HasPrivateKey -and
        ($_.EnhancedKeyUsageList | Where-Object { $_.FriendlyName -eq 'Code Signing' })
    }
$exactSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -eq $certName } | Sort-Object NotBefore -Descending
$banditVaultSigningCertCandidates = $allSigningCertCandidates | Where-Object { $_.Subject -like '*BanditVault*' -and $_.Subject -ne $certName } | Sort-Object NotBefore -Descending
$signingCertCandidates = @($exactSigningCertCandidates) + @($banditVaultSigningCertCandidates)
if (-not $signingCertCandidates) {
    throw "No signing certificate for '$certName' in Cert:\CurrentUser\My. Restore the BanditVault certificate, or set APPX_CERT_SUBJECT to the subject you want to sign with. Signing with an unrelated certificate changes the package family name and loses LocalState."
}

$makeappx = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\makeappx.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\makeappx.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $makeappx) {
    $cmd = Get-Command makeappx -ErrorAction SilentlyContinue
    if ($cmd) { $makeappx = $cmd.Source }
}
if (-not $makeappx) { throw "makeappx.exe not found. Add Windows SDK bin to PATH." }
$signtool = Get-ChildItem "${sdkRoot}bin\$sdkVer\x64\signtool.exe","${sdkRoot}bin\$sdkToolsFallbackVer\x64\signtool.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { $signtool = "signtool" }

if (-not $SkipStopAppProcesses) {
    $lockPaths = if ($StopFileLockers) { @($appx) } else { @() }
    Stop-BuildBlockingProcesses `
        -PackageName $packageName `
        -RootPath $root `
        -PackageContentPath $pkg `
        -OutputPath $appx `
        -LockPaths $lockPaths
}

if ($StrictTargets -and ($SkipVersionManifests -or $SkipVersionCompat)) {
    $strictBuildReasons = @()
    if ($SkipVersionManifests) {
        $strictBuildReasons += "-SkipVersionManifests was supplied; extra version manifests were not built."
    }
    if ($SkipVersionCompat) {
        $strictBuildReasons += "-SkipVersionCompat was supplied; per-version compatibility/controller targets were not built."
    }
    $strictBuildDetails = $strictBuildReasons -join [Environment]::NewLine
    throw ("Strict build requires every configured target before packaging." +
        [Environment]::NewLine + $strictBuildDetails)
}

# In strict mode, validate the actual staged outputs instead of treating every
# non-fatal/optional build warning as a missing required target. The matrix
# validator checks every catalog target and fails only when a required package
# artifact (manifest, loader, runtime, compat/controller mod) is absent or invalid.
if ($StrictTargets -or (-not $SkipVersionManifests -and -not $SkipVersionCompat)) {
    & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -PackagePath $pkg
}
& $makeappx pack /d $pkg /p $appx /overwrite
if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed" }
if ($StrictTargets) { & (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -AppxPath $appx }

function Invoke-AppxSign {
    param(
        [Parameter(Mandatory = $true)]
        [string]$AppxPath,

        [Parameter(Mandatory = $true)]
        [string]$CertificateThumbprint,

        [Parameter(Mandatory = $true)]
        [string]$SigntoolPath
    )

    & $SigntoolPath sign /fd SHA256 /sha1 $CertificateThumbprint $AppxPath | Write-Host
    return ($LASTEXITCODE -eq 0)
}

$signingSucceeded = $false
foreach ($signingCert in $signingCertCandidates) {
    if (Invoke-AppxSign -AppxPath $appx -CertificateThumbprint $signingCert.Thumbprint -SigntoolPath $signtool) {
        $signingSucceeded = $true
        Write-Host "Signed appx with $($signingCert.Subject)"
        break
    }
}

if (-not $signingSucceeded) {
    throw "Appx signing failed with every certificate matching '$certName'. The certificate is present but signtool rejected it, so check that it has not expired and that its private key is readable. Nothing was deleted."
}
if (-not (Test-Path $appx)) { throw "Appx package was not created" }

if (-not $KeepStaging) {
    Remove-Item -Recurse -Force $pkg -ErrorAction SilentlyContinue
    Write-Host "Removed staging package directory"
}

Write-Host ""
Write-Host "=== Done ==="
Write-Host "Package: $appx"

if ($script:BuildFailures.Count -gt 0) {
    Write-Host ""
    Write-Host "=== $($script:BuildFailures.Count) target(s) skipped ==="
    $script:BuildFailures | Format-Table Stage, Target, Reason -AutoSize -Wrap | Out-String -Width 200 | Write-Host
    # Strict completeness is enforced by validate-modern-version-matrix.ps1
    # against the staged and final APPX contents. Do not fail here for
    # optional targets that were skipped but are not required by the catalog.
}
} finally {
    $buildLock.Dispose()
}
