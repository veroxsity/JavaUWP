# Build SDL3 UWP (WinRT) from the XboxEmulationHub fork.
# This packages SDL3.dll alongside the existing GLFW shim; it does not replace
# LWJGL's GLFW calls or make Minecraft use SDL3 automatically.
param(
    [string]$OutputDir
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "..\scripts\common.ps1")

$repoUrl = "https://github.com/XboxEmulationHub/SDL3-uwp.git"
$repoRef = "uwp-3.4.20"
$commit = "ec2e0e7c77ec9a04437eb3ae884d62ae0e6129b4"
$cacheRoot = Join-Path (Get-ConfigPath "CacheDir") "SDL3-uwp"
$sourceDir = Join-Path $cacheRoot "src"
$buildDir = Join-Path $cacheRoot "build"
$installDir = Join-Path $cacheRoot "install"
$stampPath = Join-Path $cacheRoot "build.stamp"
$stamp = "SDL3-UWP|$commit|x64|WindowsStore|10.0|jvm-main-ready-embedded-v6-xbox-video-fallback"

if (-not $OutputDir) {
    $OutputDir = Join-Path (Get-ConfigPath "BuildDir") "sdl3-uwp"
}
Ensure-Dir $OutputDir
$dllPath = Join-Path $OutputDir "SDL3.dll"

$git = Get-Command git -ErrorAction SilentlyContinue
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if (-not $git) { throw "git is required to fetch SDL3-UWP." }
if (-not $cmake) { throw "CMake is required to build SDL3-UWP." }

if (-not (Test-Path (Join-Path $sourceDir "CMakeLists.txt"))) {
    Ensure-Dir $cacheRoot
    & $git.Source clone --branch $repoRef --depth 1 $repoUrl $sourceDir
    if ($LASTEXITCODE -ne 0) { throw "Could not clone SDL3-UWP." }
}

$head = (& $git.Source -C $sourceDir rev-parse HEAD).Trim()
if ($head -ne $commit) {
    & $git.Source -C $sourceDir fetch --depth 1 origin $commit
    if ($LASTEXITCODE -ne 0) { throw "Could not fetch pinned SDL3-UWP commit $commit." }
    & $git.Source -C $sourceDir checkout --detach $commit
    if ($LASTEXITCODE -ne 0) { throw "Could not checkout pinned SDL3-UWP commit $commit." }
}

# Minecraft loads SDL3 from the embedded JVM, not through SDL_main.h.
# SDL3's SDL_MAIN_NEEDED default blocks SDL_Init() until SDL_SetMainReady() is
# called by SDL_main. This launcher has no SDL main, so mark it ready on UWP.
$sdlCore = Join-Path $sourceDir "src\SDL.c"
$sdlText = [IO.File]::ReadAllText($sdlCore)
$mainReadyPattern = '(?s)#ifdef SDL_MAIN_NEEDED\s+static bool SDL_MainIsReady = false;\s+#else\s+static bool SDL_MainIsReady = true;\s+#endif'
$newMainReady = @'
static bool SDL_MainIsReady = true;
'@
$mainReadyMatch = [regex]::Match($sdlText, $mainReadyPattern)
if ($mainReadyMatch.Success) {
    $sdlText = $sdlText.Substring(0, $mainReadyMatch.Index) + $newMainReady + $sdlText.Substring($mainReadyMatch.Index + $mainReadyMatch.Length)
    [IO.File]::WriteAllText($sdlCore, $sdlText)
} elseif ($sdlText -notmatch '(?s)#if defined\(SDL_PLATFORM_WINRT\)\s+static bool SDL_MainIsReady = true;') {
    throw "Could not locate SDL_MainIsReady declaration in SDL.c; refusing to build an unpatched SDL3."
}

# SDL video initialization can fail before window creation when DXGI factory
# discovery is unavailable in the Xbox UWP app container. The WinRT driver
# already knows the active Xbox output size; register a single CoreWindow
# display as a fallback instead of aborting SDL_INIT_VIDEO.
$winrtVideo = Join-Path $sourceDir "src\\video\\winrt\\SDL_winrtvideo.cpp"
$videoText = [IO.File]::ReadAllText($winrtVideo)
$dxgiInitPattern = '(?s)hr = CreateDXGIFactory1\\(SDL_IID_IDXGIFactory2, \\(void \\*\\*\\)&dxgiFactory2\\);\\s+if \\(FAILED\\(hr\\)\\) \\{\\s+return WIN_SetErrorFromHRESULT\\(__FUNCTION__ ", CreateDXGIFactory1\\(\\) failed", hr\\);\\s+\\}'
$dxgiFallback = @'
hr = CreateDXGIFactory1(SDL_IID_IDXGIFactory2, (void **)&dxgiFactory2);
    if (FAILED(hr)) {
        if (SDL_GetWinRTDeviceFamily() != SDL_WINRT_DEVICEFAMILY_XBOX) {
            return WIN_SetErrorFromHRESULT(__FUNCTION__ ", CreateDXGIFactory1() failed", hr);
        }

        SDL_VideoDisplay display;
        SDL_DisplayMode mode;
        SDL_zero(display);
        SDL_zero(mode);
        const int fallbackWidth = WINRT_CachedOutputValid ? WINRT_CachedOutputWidth : 1920;
        const int fallbackHeight = WINRT_CachedOutputValid ? WINRT_CachedOutputHeight : 1080;
        display.name = SDL_strdup("Xbox CoreWindow fallback display");
        mode.w = fallbackWidth;
        mode.h = fallbackHeight;
        mode.format = SDL_PIXELFORMAT_ARGB8888;
        mode.pixel_density = 1.0f;
        display.desktop_mode = mode;
        if (SDL_AddVideoDisplay(&display, false) == 0) {
            if (display.name) {
                SDL_free(display.name);
            }
            return SDL_SetError("Failed to register Xbox CoreWindow fallback display");
        }
        if (display.name) {
            SDL_free(display.name);
        }
        SDL_Log("WinRT: CreateDXGIFactory1 failed (HRESULT=0x%08X); using CoreWindow fallback display %dx%d",
                (unsigned)hr, fallbackWidth, fallbackHeight);
        return true;
    }
'@
$dxgiMatch = [regex]::Match($videoText, $dxgiInitPattern)
if ($dxgiMatch.Success) {
    $videoText = $videoText.Substring(0, $dxgiMatch.Index) + $dxgiFallback + $videoText.Substring($dxgiMatch.Index + $dxgiMatch.Length)
    [IO.File]::WriteAllText($winrtVideo, $videoText)
} elseif ($videoText -notmatch 'Xbox CoreWindow fallback display') {
    throw "Could not locate WINRT_InitModes DXGI factory failure path; refusing to build SDL3 without the Xbox video fallback."
}

if ((Test-Path $dllPath) -and (Test-Path $stampPath) -and ([IO.File]::ReadAllText($stampPath).Trim() -eq $stamp)) {
    Write-Host "SDL3-UWP is up to date -> $dllPath"
    return
}

Remove-Item -Recurse -Force $buildDir,$installDir -ErrorAction SilentlyContinue
Ensure-Dir $buildDir
Ensure-Dir $installDir

# Configure CMake as a Windows Store/UWP target. WINDOWS_STORE is an SDL
# option; by itself it does not select CMake's WindowsStore platform toolchain.
# The WindowsStore system name makes the VS generator emit the UWP project
# properties that provide the default platform.winmd metadata references.
& $cmake.Source -S "$sourceDir" -B "$buildDir" -G "Visual Studio 18 2026" -A "x64" "-DCMAKE_SYSTEM_NAME=WindowsStore" "-DCMAKE_SYSTEM_VERSION=10.0" "-DWINDOWS_STORE=ON" "-DSDL_SHARED=ON" "-DSDL_STATIC=OFF" "-DSDL_TESTS=OFF" "-DSDL_TEST_LIBRARY=OFF" "-DSDL_EXAMPLES=OFF" "-DSDL_INSTALL=ON"
if ($LASTEXITCODE -ne 0) { throw "SDL3-UWP CMake configuration failed." }

& $cmake.Source --build $buildDir --config Release
if ($LASTEXITCODE -ne 0) { throw "SDL3-UWP build failed." }

& $cmake.Source --install $buildDir --config Release --prefix $installDir
if ($LASTEXITCODE -ne 0) { throw "SDL3-UWP install failed." }

$builtDll = Get-ChildItem $installDir -Filter "SDL3.dll" -File -Recurse | Select-Object -First 1
if (-not $builtDll) {
    $builtDll = Get-ChildItem $buildDir -Filter "SDL3.dll" -File -Recurse | Select-Object -First 1
}
if (-not $builtDll) { throw "SDL3.dll was not produced by the SDL3-UWP build." }

Copy-Item $builtDll.FullName $dllPath -Force
[IO.File]::WriteAllText($stampPath, $stamp)
Write-Host "SDL3-UWP built OK -> $dllPath"
