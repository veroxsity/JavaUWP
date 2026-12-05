param(
    [Parameter(Mandatory = $true)][string]$OutFile,
    [string]$PackDir
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression

$root = Split-Path -Parent $PSScriptRoot
if (-not $PackDir) { $PackDir = Join-Path $root "config\bandit-pack" }
$pack = Get-Content -Raw -Path (Join-Path $PackDir "pack.json") | ConvertFrom-Json
$indexPath = Join-Path $PackDir "modrinth.index.json"
if (-not (Test-Path $indexPath)) { throw "Bandit Pack has no modrinth.index.json, run scripts\update-bandit-pack.ps1" }
$indexText = [IO.File]::ReadAllText($indexPath)
$index = $indexText | ConvertFrom-Json

$stale = @()
if ([string]$index.name -ne [string]$pack.name) { $stale += "name" }
if ([string]$index.summary -ne [string]$pack.summary) { $stale += "summary" }
if ([string]$index.versionId -ne [string]$pack.version) { $stale += "version" }
if ([string]$index.dependencies.minecraft -ne [string]$pack.minecraft) { $stale += "minecraft version" }
if (@($index.files).Count -ne @($pack.mods).Count) { $stale += "mod list" }
if ($stale.Count -gt 0) { throw "Bandit Pack index is out of date ($($stale -join ', ')), run scripts\update-bandit-pack.ps1" }

$loader = ([string]$pack.loader).ToLowerInvariant()
foreach ($line in Get-Content (Join-Path $root "config\versions.tsv")) {
    $parts = $line -split "`t"
    if ($parts.Count -ge 4 -and $parts[0] -eq $pack.minecraft -and $parts[2].ToLowerInvariant() -eq $loader) {
        $pinned = @($index.dependencies.PSObject.Properties | Where-Object { $_.Name -ne "minecraft" } | ForEach-Object { [string]$_.Value })
        if ($pinned -notcontains $parts[3]) {
            Write-Warning "Bandit Pack was pinned against $loader $($pinned -join ', ') but versions.tsv now has $($parts[3]), run scripts\update-bandit-pack.ps1"
        }
        break
    }
}

$about = New-Object System.Text.StringBuilder
[void]$about.Append([string]$pack.intro).Append("`n`n## Mods`n")
foreach ($mod in $pack.mods) { [void]$about.Append("- **$($mod.name)** - $($mod.about)`n") }
[void]$about.Append("`n## Settings`n").Append([string]$pack.settings).Append("`n")
if (@($pack.servers).Count -gt 0) {
    [void]$about.Append("`n## Server`n")
    foreach ($server in $pack.servers) { [void]$about.Append("- **$($server.name)** - $($server.ip)`n") }
}

$nbt = New-Object System.Collections.Generic.List[byte]
function Add-U16([int]$Value) {
    $nbt.Add([byte](($Value -shr 8) -band 0xFF))
    $nbt.Add([byte]($Value -band 0xFF))
}
function Add-I32([int]$Value) {
    foreach ($shift in 24, 16, 8, 0) { $nbt.Add([byte](($Value -shr $shift) -band 0xFF)) }
}
function Add-NbtText([string]$Text) {
    $encoded = New-Object System.Collections.Generic.List[byte]
    foreach ($ch in $Text.ToCharArray()) {
        $code = [int]$ch
        if ($code -ge 1 -and $code -le 0x7F) {
            $encoded.Add([byte]$code)
        } elseif ($code -le 0x7FF) {
            $encoded.Add([byte](0xC0 -bor ($code -shr 6)))
            $encoded.Add([byte](0x80 -bor ($code -band 0x3F)))
        } else {
            $encoded.Add([byte](0xE0 -bor ($code -shr 12)))
            $encoded.Add([byte](0x80 -bor (($code -shr 6) -band 0x3F)))
            $encoded.Add([byte](0x80 -bor ($code -band 0x3F)))
        }
    }
    if ($encoded.Count -gt 65535) { throw "Server entry text is too long: $Text" }
    Add-U16 $encoded.Count
    $nbt.AddRange($encoded)
}
function Add-NbtTag([byte]$Type, [string]$Name) {
    $nbt.Add($Type)
    Add-NbtText $Name
}

Add-NbtTag 10 ""
Add-NbtTag 9 "servers"
$nbt.Add([byte]10)
Add-I32 (@($pack.servers).Count)
foreach ($server in $pack.servers) {
    Add-NbtTag 8 "name"
    Add-NbtText ([string]$server.name)
    Add-NbtTag 8 "ip"
    Add-NbtText ([string]$server.ip)
    if ($null -ne $server.acceptTextures) {
        Add-NbtTag 1 "acceptTextures"
        $nbt.Add([byte]([int][bool]$server.acceptTextures))
    }
    $nbt.Add([byte]0)
}
$nbt.Add([byte]0)

$utf8 = New-Object System.Text.UTF8Encoding $false
$entries = [ordered]@{}
$entries["modrinth.index.json"] = $utf8.GetBytes($indexText)
$entries["about.md"] = $utf8.GetBytes($about.ToString())
$overridesDir = Join-Path $PackDir "overrides"
if (Test-Path $overridesDir) {
    $base = (Resolve-Path $overridesDir).Path.TrimEnd('\') + '\'
    foreach ($file in Get-ChildItem -Path $overridesDir -Recurse -File | Sort-Object FullName) {
        $relative = $file.FullName.Substring($base.Length).Replace('\', '/')
        $entries["overrides/$relative"] = [IO.File]::ReadAllBytes($file.FullName)
    }
}
if (@($pack.servers).Count -gt 0 -and -not $entries.Contains("overrides/servers.dat")) {
    $entries["overrides/servers.dat"] = $nbt.ToArray()
}

$outDir = Split-Path -Parent $OutFile
if ($outDir) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }
$stamp = New-Object DateTimeOffset 2026, 1, 1, 0, 0, 0, ([TimeSpan]::Zero)
$stream = [IO.File]::Open($OutFile, [IO.FileMode]::Create, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    $zip = New-Object System.IO.Compression.ZipArchive -ArgumentList $stream, ([System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $entries.Keys) {
            $bytes = [byte[]]$entries[$name]
            $entry = $zip.CreateEntry($name, [System.IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = $stamp
            $target = $entry.Open()
            try { $target.Write($bytes, 0, $bytes.Length) } finally { $target.Dispose() }
        }
    } finally {
        $zip.Dispose()
    }
} finally {
    $stream.Dispose()
}

Write-Host "Bandit Pack $($pack.version): $(@($index.files).Count) mods, $($entries.Count) entries -> $OutFile"
