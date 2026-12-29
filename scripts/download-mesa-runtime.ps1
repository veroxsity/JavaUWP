[CmdletBinding()]
param(
    [string]$Destination = (Join-Path (Split-Path $PSScriptRoot -Parent) "mesa-runtime")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

# Pin the upstream revision containing the Mesa 26.3.1 UWP runtime.
$Repository = "veroxsity/JavaUWP"
$Ref = "9de9e4f0822fe865f1ff6184bbf5ba3455d0452b"
$RequiredFiles = @(
    "dxil.dll",
    "libgallium_wgl.dll",
    "opengl32.dll",
    "spirv_to_dxil.dll",
    "vulkan_dzn.dll",
    "z-1.dll"
)

$headers = @{
    "User-Agent" = "JavaUWP-Update-MesaRuntime"
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null

foreach ($name in $RequiredFiles) {
    $relativePath = "mesa-runtime/$name"
    $url = "https://raw.githubusercontent.com/$Repository/$Ref/$relativePath"
    $output = Join-Path $Destination $name
    $temporary = "$output.download"

    try {
        Write-Host "Downloading Mesa 26.3.1: $name"
        Invoke-WebRequest -UseBasicParsing -Headers $headers -Uri $url -OutFile $temporary -TimeoutSec 180

        if (-not (Test-Path -LiteralPath $temporary -PathType Leaf) -or
            (Get-Item -LiteralPath $temporary).Length -le 0) {
            throw "Downloaded Mesa runtime file is empty: $name"
        }

        if (Test-Path -LiteralPath $output) {
            $backup = "$output.previous"
            if (Test-Path -LiteralPath $backup) {
                Remove-Item -LiteralPath $backup -Force
            }
            [IO.File]::Replace($temporary, $output, $backup)
            Remove-Item -LiteralPath $backup -Force -ErrorAction SilentlyContinue
        } else {
            [IO.File]::Move($temporary, $output)
        }

        Write-Host "Mesa 26.3.1 ready: $name"
    } catch {
        throw "Failed to download $relativePath from pinned upstream revision $Ref. $($_.Exception.Message)"
    } finally {
        Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "Mesa 26.3.1 runtime downloaded to $Destination"
