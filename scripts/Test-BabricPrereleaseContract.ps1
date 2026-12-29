$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$catalogPath = Join-Path $root "config\versions.tsv"
$catalog = @(Import-Csv -LiteralPath $catalogPath -Delimiter "`t")

$babric = @($catalog | Where-Object { $_.minecraftVersion -eq "b1.7.3" -and $_.loader -eq "babric" })
if ($babric.Count -ne 1) { throw "Expected exactly one Beta 1.7.3 Babric target in the catalog." }
if ($babric[0].loaderVersion -ne "0.18.3") { throw "Beta 1.7.3 must pin the Starac-tested Babric Loader 0.18.3." }
if ($babric[0].javaRuntime -ne "java21") { throw "Babric Beta 1.7.3 with Starac must select Java 21." }
if ($babric[0].controllerProvider -ne "babric") { throw "Babric Beta 1.7.3 must declare its bundled Xbox controller provider." }

# 26.4-pre-2 was intentionally removed from the supported catalog.
# Keep only legacy alias normalization checks below; do not require a launch target.

$build = Get-Content -LiteralPath (Join-Path $root "build.ps1") -Raw
$validator = Get-Content -LiteralPath (Join-Path $root "scripts\validate-modern-version-matrix.ps1") -Raw
$manifest = Get-Content -LiteralPath (Join-Path $root "scripts\new-download-manifest.ps1") -Raw
$common = Get-Content -LiteralPath (Join-Path $root "scripts\common.ps1") -Raw
$loaderCommon = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\loaders\loader_common.cpp") -Raw
$loaderDispatch = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\loaders\loader.cpp") -Raw
$fabric = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\loaders\fabric.cpp") -Raw
$mods = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\mods\mods_browser.cpp") -Raw
$compat = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\telemetry\compat_feed.cpp") -Raw
$cleanroom = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\loaders\cleanroom.cpp") -Raw
$nativePrep = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\runtime_manager.cpp") -Raw
$nativeLaunch = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\minecraft_launch.cpp") -Raw
$nativeManager = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\runtime_manager.cpp") -Raw
$babricNative = Get-Content -LiteralPath (Join-Path $root "MC.Xbox\launch\loaders\babric.cpp") -Raw

if (-not $build.Contains('$babricTargets') -or -not $build.Contains('$babricTargets | ForEach-Object { $_.loaderVersion }')) {
    throw "Build pipeline does not include Babric loader artifacts."
}
if (-not $build.Contains('$staracVersion = "fBYyB56e"') -or
    -not $build.Contains('$staracProject = "n9UZ6gzC"') -or
    $nativeManager -notmatch 'starac-1\.3\.2\+babric\.jar' -or
    $nativeManager -notmatch 'usesStaracLwjgl3' -or
    $validator -notmatch 'starac-1\.3\.2\+babric\.jar') {
    throw "Starac 1.3.2+babric is not bundled or its LWJGL3 native mode is missing."
}


if ($manifest -notmatch 'meta\.babric\.glass-launcher\.net' -or $manifest -notmatch 'Loader -eq "babric"') {
    throw "Babric metadata profile download is not configured."
}
if ($loaderCommon -notmatch 'L"babric".*LoaderId::Babric' -or $loaderDispatch -notmatch 'LoaderId::Babric' -or
    $fabric -notmatch 'LoaderId::Babric' -or $fabric -notmatch 'starac-1\.3\.2\+babric\.jar') {
    throw "Native Babric launch dispatch is incomplete."
}

if ($common -notmatch '\$lookupIds' -or $manifest -notmatch '\$versionLookupIds' -or
    $mods -notmatch '26\.4-pre-2.*26\.4-pre\.2' -or $compat -notmatch '26\.4-pre\.2') {
    throw "26.4 Pre-Release 2 alias normalization is incomplete."
}

if ($nativeLaunch -notmatch 'minecraftVersion.c_str\(\), L"b1.7.3"' -or
    $nativeLaunch -notmatch 'legacySession' -or $nativeLaunch -notmatch 'Using Beta 1.7.3 legacy argument layout') {
    throw "Beta 1.7.3 positional username/session arguments are missing."
}

if ($nativePrep -notmatch 'lwjgl-glfw' -or $nativePrep -notmatch 'lwjgl-sdl' -or
    $nativeLaunch -notmatch 'bool requiresGlfw' -or $nativeLaunch -match 'loaderId == LoaderId::Cleanroom.*CompareVersionNumbers') {
    throw "Legacy native requirements are still forced by loader type instead of the version manifest."
}

if ($cleanroom -notmatch '-Xmx1536M' -or $cleanroom -notmatch 'MaxDirectMemorySize=512M') {
    throw "Cleanroom memory limits are not constrained for the Xbox app container."
}
if ($cleanroom -match '-Xmx2560M' -or $cleanroom -match 'MaxDirectMemorySize=1G') {
    throw "Unsafe previous Cleanroom memory limits are still present."
}

if ($babricNative -notmatch 'packageDir \+ L"\\\\runtime\\\\version-mods\\\\"' -or
    $babricNative -match 'L"\\\\\\\\runtime' -or
    $babricNative -match 'java\.awt\.headless=false') {
    throw "Babric target path or AWT headless policy is invalid."
}
$appletMainPatch = Get-Content -LiteralPath (Join-Path $root "patch\AppletMain.java") -Raw
$patchFabric = Get-Content -LiteralPath (Join-Path $root "scripts\patch-fabric.ps1") -Raw
$buildScript = Get-Content -LiteralPath (Join-Path $root "build.ps1") -Raw
if ($appletMainPatch -notmatch 'banditvault\.awt\.skipAppletFrame' -or
    $appletMainPatch -notmatch 'bootstrap\.run\(\)' -or
    $appletMainPatch -notmatch 'new AppletFrame' -or
    $patchFabric -notmatch 'AppletMain\.java' -or
    $buildScript -notmatch '\$babricLoaderVersions' -or
    $buildScript -notmatch 'Babric AWT/AppletFrame bypass cannot be omitted') {
    throw "Babric AWT regression guard is missing: the patched AppletMain must bypass AppletFrame and patch failure must stop packaging."
}

if ($nativeLaunch -notmatch 'SharedLibraryExtractPath' -or $babricNative -notmatch 'java\.awt\.headless=true') {
    throw "Babric must use headless AWT and LWJGL 3.4 native extraction from the app-writable temp path."
}

if ($nativeLaunch -notmatch 'CoreWindow Vulkan WSI is not implemented' -or
    $nativeLaunch -notmatch 'falling back to OpenGL' -or
    $nativeLaunch -notmatch 'org\.lwjgl\.opengl\.libname') {
    throw "Vulkan-to-OpenGL fallback or LWJGL OpenGL binding is missing."
}
if (-not $build.Contains('gradleCommand.Source clean build --no-daemon') -or
    -not $build.Contains('banditvault-babric-controller-1.0.0.jar')) {
    throw "Babric controller mod is not built and copied into its version-specific mods directory."
}

Write-Host "Babric catalog and launch, legacy prerelease alias handling, and Cleanroom memory contracts passed."
