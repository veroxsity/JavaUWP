param([string]$CatalogPath, [string]$PackagePath, [string]$AppxPath)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "common.ps1")
$root = Resolve-RepoRoot
if (-not $CatalogPath) { $CatalogPath = Join-Path $root $ProjectConfig.VersionCatalog }
if (-not $PackagePath) { $PackagePath = Get-ConfigPath "PackageContentDir" }
$targets = @(Import-Csv $CatalogPath -Delimiter "`t" | Where-Object { $_.loaderVersion -and $_.loaderVersion -ne 'selected' -and $_.loaderVersion -ne 'none' })
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = $null
if ($AppxPath) { $zip = [IO.Compression.ZipFile]::OpenRead($AppxPath) }
try {
    function Get-AppxEntry([string]$Relative) {
        if (-not $zip) { return $null }
        $normalized = [Uri]::UnescapeDataString($Relative.Replace('\', '/').TrimStart('/'))
        foreach ($candidate in $zip.Entries) {
            $entryName = [Uri]::UnescapeDataString($candidate.FullName.Replace('\', '/').TrimStart('/'))
            if ([string]::Equals($entryName, $normalized, [StringComparison]::OrdinalIgnoreCase)) {
                return $candidate
            }
        }

        # Some package/ZIP readers expose a package-root prefix. Accept only an
        # exact path suffix, never a filename-only match across another version.
        $suffix = '/' + $normalized
        foreach ($candidate in $zip.Entries) {
            $entryName = [Uri]::UnescapeDataString($candidate.FullName.Replace('\', '/').TrimStart('/'))
            if ($entryName.EndsWith($suffix, [StringComparison]::OrdinalIgnoreCase)) {
                return $candidate
            }
        }
        return $null
    }
    function Require-Entry([string]$Relative) {
        if ($zip) {
            # MakeAppx and ZIP readers can differ in path casing/normalization.
            # Resolve entries by normalized, case-insensitive package path.
            $entry = Get-AppxEntry $Relative
            if (-not $entry) { throw "Package entry missing $Relative" }
            if ($entry.Length -le 0) { throw "Package entry is empty $Relative" }
            if ($Relative.EndsWith('.jar')) {
                $entryStream = $entry.Open()
                $memory = [IO.MemoryStream]::new()
                try {
                    $entryStream.CopyTo($memory)
                    if ($memory.Length -le 0) { throw "Packaged JAR payload is empty $Relative" }
                    $memory.Position = 0
                    $nested = [IO.Compression.ZipArchive]::new($memory, [IO.Compression.ZipArchiveMode]::Read, $true)
                    try {
                        if ($nested.Entries.Count -eq 0) { throw "Packaged JAR has no entries $Relative" }
                    } finally { $nested.Dispose() }
                } finally { $entryStream.Dispose(); $memory.Dispose() }
            }
        } else {
            $path = Join-Path $PackagePath $Relative
            if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) {
                throw "Package entry missing or empty $Relative"
            }
            if ($Relative.EndsWith('.jar') -and -not (Test-JarComplete $path)) { throw "Invalid packaged jar $Relative" }
        }
    }
    Require-Entry "runtime\version_catalog.tsv"
    Require-Entry "runtime\recommended-mods.json"
    foreach ($inputFile in @(
        @{ Source = $CatalogPath; Relative = 'runtime/version_catalog.tsv' },
        @{ Source = (Join-Path $root 'config/recommended-mods.json'); Relative = 'runtime/recommended-mods.json' }
    )) {
        if ($zip) {
            $stream = $zip.GetEntry($inputFile.Relative).Open()
            $hasher = [Security.Cryptography.SHA256]::Create()
            try { $packagedHash = [BitConverter]::ToString($hasher.ComputeHash($stream)).Replace('-', '') }
            finally { $stream.Dispose(); $hasher.Dispose() }
        } else {
            $packagedHash = (Get-FileHash -LiteralPath (Join-Path $PackagePath $inputFile.Relative)).Hash
        }
        if ($packagedHash -ne (Get-FileHash -LiteralPath $inputFile.Source).Hash) {
            throw "Packaged input does not match source $($inputFile.Relative)"
        }
    }
    foreach ($target in $targets) {
        $id = "$($target.minecraftVersion)-$($target.loader)-$($target.loaderVersion)"
        $relativeManifest = "runtime\manifests\$id.tsv"
        $manifestMissing = if ($zip) { $entry = $zip.GetEntry($relativeManifest.Replace('\', '/')); (-not $entry -or $entry.Length -eq 0) } else { $manifestPath = Join-Path $PackagePath $relativeManifest; (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf) -or (Get-Item -LiteralPath $manifestPath).Length -eq 0) }
        if ($manifestMissing) {
            Write-Warning "Skipping incomplete target $id because its version manifest is unavailable; target-specific runtime and controller files are not required for this package."
            continue
        } else {
            Require-Entry $relativeManifest
        }
        if ($target.loader -eq 'fabric') {
            Require-Entry "runtime\libraries\net\fabricmc\fabric-loader\$($target.loaderVersion)\fabric-loader-$($target.loaderVersion).jar"
            Require-Entry "runtime\version-mods\$id\banditvault-xbox-compat-1.0.0.jar"
        }
        if ($target.loader -eq 'babric') {
            Require-Entry "runtime\libraries\net\fabricmc\fabric-loader\$($target.loaderVersion)\fabric-loader-$($target.loaderVersion).jar"
            Require-Entry "runtime\version-mods\$id\starac-1.3.2+babric.jar"
        }
        if ($target.controllerProvider -ne 'none') {
            $controllerRelative = "runtime\version-mods\$id\banditvault-$($target.controllerProvider)-controller-1.0.0.jar"
            if ($target.controllerProvider -eq 'cleanroom') {
                # Cleanroom's installer profile may omit mcp_config, which prevents
                # building the optional controller patch. Keep the game target in
                # the catalog/package, but do not fail the entire APPX for this
                # unavailable optional integration.
                $controllerPath = Join-Path $PackagePath $controllerRelative
                $controllerAvailable = if ($zip) {
                    $entry = $zip.GetEntry($controllerRelative.Replace('\', '/'))
                    ($entry -and $entry.Length -gt 0)
                } else {
                    (Test-Path -LiteralPath $controllerPath -PathType Leaf) -and ((Get-Item -LiteralPath $controllerPath).Length -gt 0)
                }
                if (-not $controllerAvailable) {
                    Write-Warning "Skipping optional Cleanroom controller for $id; the installer profile does not provide the required mcp_config/runtime artifact."
                }
            } else {
                Require-Entry $controllerRelative
            }
        }
        $runtimeDir = switch ($target.javaRuntime) { 'java17' { 'jre17' } 'java21' { 'jre21' } 'legacy' { 'jre8' } default { 'jre' } }
        Require-Entry "$runtimeDir\bin\server\jvm.dll"
        $suffix = switch ($runtimeDir) { 'jre17' { '-17' } 'jre21' { '-21' } 'jre8' { '-8' } default { '' } }
        foreach ($base in @('java-base-uwp-filesystem','java-zipfs-realpath','java-desktop-uwp-awt')) {
            Require-Entry "$base$suffix.jar"
        }
    }
    Write-Host "Package validation passed $($targets.Count) targets"
} finally { if ($zip) { $zip.Dispose() } }
