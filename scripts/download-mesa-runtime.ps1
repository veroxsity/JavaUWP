[CmdletBinding()]
param(
    [string]$Destination = (Join-Path (Split-Path $PSScriptRoot -Parent) "mesa-runtime")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

# Pin the upstream commit that explicitly records Mesa 26.3.1.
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
    "Accept" = "application/vnd.github+json"
}

$commit = Invoke-RestMethod -Headers $headers -Uri "https://api.github.com/repos/$Repository/commits/$Ref"
$treeSha = [string]$commit.commit.tree.sha
if (-not $treeSha) { throw "Could not resolve the pinned Mesa 26.3.1 source tree." }

$tree = Invoke-RestMethod -Headers $headers -Uri "https://api.github.com/repos/$Repository/git/trees/$treeSha?recursive=1"
if ($tree.truncated) { throw "Upstream Mesa source tree response was truncated." }

New-Item -ItemType Directory -Force -Path $Destination | Out-Null
foreach ($name in $RequiredFiles) {
    $relativePath = "mesa-runtime/$name"
    $entry = $tree.tree | Where-Object { $_.path -eq $relativePath -and $_.type -eq "blob" } | Select-Object -First 1
    if (-not $entry) { throw "Pinned Mesa 26.3.1 runtime is missing $relativePath." }

    $url = "https://raw.githubusercontent.com/$Repository/$Ref/$relativePath"
    $output = Join-Path $Destination $name
    $temporary = "$output.download"
    try {
        Invoke-WebRequest -UseBasicParsing -Headers $headers -Uri $url -OutFile $temporary -TimeoutSec 180
        if (-not (Test-Path -LiteralPath $temporary -PathType Leaf) -or (Get-Item -LiteralPath $temporary).Length -le 0) {
            throw "Downloaded Mesa runtime file is empty: $name"
        }
        if (Test-Path -LiteralPath $output) {
            [IO.File]::Replace($temporary, $output, "$output.previous")
            Remove-Item -LiteralPath "$output.previous" -Force
        } else {
            [IO.File]::Move($temporary, $output)
        }
        Write-Host "Mesa 26.3.1: $name"
    } finally {
        Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "Mesa 26.3.1 runtime downloaded to $Destination"
