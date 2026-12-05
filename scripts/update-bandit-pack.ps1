param(
    [string]$PackDir
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$root = Split-Path -Parent $PSScriptRoot
if (-not $PackDir) { $PackDir = Join-Path $root "config\bandit-pack" }
$pack = Get-Content -Raw -Path (Join-Path $PackDir "pack.json") | ConvertFrom-Json
$mc = [string]$pack.minecraft
$loader = ([string]$pack.loader).ToLowerInvariant()

$loaderKeys = @{ fabric = "fabric-loader"; quilt = "quilt-loader"; forge = "forge"; neoforge = "neoforge" }
$loaderKey = $loaderKeys[$loader]
if (-not $loaderKey) { throw "Unknown loader '$loader' in pack.json" }

$loaderVersion = $null
foreach ($line in Get-Content (Join-Path $root "config\versions.tsv")) {
    $parts = $line -split "`t"
    if ($parts.Count -ge 4 -and $parts[0] -eq $mc -and $parts[2].ToLowerInvariant() -eq $loader) {
        $loaderVersion = $parts[3]
        break
    }
}
if (-not $loaderVersion) { throw "config\versions.tsv has no $loader row for Minecraft $mc" }

$api = "https://api.modrinth.com/v2"
$headers = @{ "User-Agent" = "BanditLauncher-build/1.0" }
$loaderFilter = [uri]::EscapeDataString('["' + $loader + '"]')
$gameFilter = [uri]::EscapeDataString('["' + $mc + '"]')

function Get-ModrinthList([string]$Path) {
    $result = Invoke-RestMethod -Headers $headers -Uri ($api + $Path)
    if ($null -eq $result) { return , @() }
    return , @($result)
}

function Get-ModrinthItem([string]$Path) {
    Invoke-RestMethod -Headers $headers -Uri ($api + $Path)
}

function ConvertTo-JsonText([string]$Text) {
    $sb = New-Object System.Text.StringBuilder
    foreach ($ch in $Text.ToCharArray()) {
        $code = [int]$ch
        if ($ch -eq '"') { [void]$sb.Append('\"') }
        elseif ($ch -eq '\') { [void]$sb.Append('\\') }
        elseif ($code -eq 10) { [void]$sb.Append('\n') }
        elseif ($code -eq 13) { [void]$sb.Append('\r') }
        elseif ($code -eq 9) { [void]$sb.Append('\t') }
        elseif ($code -lt 32) { [void]$sb.Append(('\u{0:x4}' -f $code)) }
        else { [void]$sb.Append($ch) }
    }
    return '"' + $sb.ToString() + '"'
}

function ConvertTo-PackJson($Value, [int]$Depth = 0) {
    $pad = '  ' * ($Depth + 1)
    $end = '  ' * $Depth
    if ($null -eq $Value) { return 'null' }
    if ($Value -is [bool]) { if ($Value) { return 'true' } else { return 'false' } }
    if ($Value -is [string]) { return ConvertTo-JsonText $Value }
    if ($Value -is [int] -or $Value -is [long] -or $Value -is [double] -or $Value -is [decimal]) {
        return [string]::Format([Globalization.CultureInfo]::InvariantCulture, '{0}', $Value)
    }
    if ($Value -is [System.Collections.IDictionary]) {
        if ($Value.Count -eq 0) { return '{}' }
        $items = @(foreach ($key in $Value.Keys) { $pad + (ConvertTo-JsonText ([string]$key)) + ': ' + (ConvertTo-PackJson $Value[$key] ($Depth + 1)) })
        return "{`n" + ($items -join ",`n") + "`n$end}"
    }
    if ($Value -is [System.Collections.IEnumerable]) {
        $list = @($Value)
        if ($list.Count -eq 0) { return '[]' }
        $items = @(foreach ($item in $list) { $pad + (ConvertTo-PackJson $item ($Depth + 1)) })
        return "[`n" + ($items -join ",`n") + "`n$end]"
    }
    throw "Cannot write $($Value.GetType().FullName) as JSON"
}

function Get-EnvSide([string]$Side) {
    if ($Side -eq "required" -or $Side -eq "optional" -or $Side -eq "unsupported") { return $Side }
    return "optional"
}

$slugs = @($pack.mods | ForEach-Object { [string]$_.slug })
$idsJson = '[' + (($slugs | ForEach-Object { '"' + $_ + '"' }) -join ',') + ']'
$projects = Get-ModrinthList ("/projects?ids=" + [uri]::EscapeDataString($idsJson))
$projectById = @{}
foreach ($project in $projects) { $projectById[[string]$project.id] = $project }
foreach ($slug in $slugs) {
    if (-not ($projects | Where-Object { $_.slug -eq $slug -or $_.id -eq $slug })) { throw "Modrinth has no project '$slug'" }
}

$chosen = [ordered]@{}
foreach ($slug in $slugs) {
    $project = $projects | Where-Object { $_.slug -eq $slug -or $_.id -eq $slug } | Select-Object -First 1
    $versions = Get-ModrinthList ("/project/" + $project.id + "/version?loaders=" + $loaderFilter + "&game_versions=" + $gameFilter)
    $sorted = @($versions | Sort-Object { [datetime]$_.date_published } -Descending)
    $pick = $sorted | Where-Object { $_.version_type -eq "release" } | Select-Object -First 1
    if (-not $pick) { $pick = $sorted | Select-Object -First 1 }
    if (-not $pick) { throw "$($project.title) has no $loader build for Minecraft $mc" }
    $chosen[[string]$project.id] = $pick
}

$problems = @()
foreach ($id in $chosen.Keys) {
    $version = $chosen[$id]
    $title = $projectById[$id].title
    foreach ($dep in @($version.dependencies)) {
        if (-not $dep) { continue }
        $depId = [string]$dep.project_id
        if (-not $depId -and $dep.version_id) {
            $depId = [string](Get-ModrinthItem ("/version/" + $dep.version_id)).project_id
        }
        if (-not $depId) { continue }
        if ($dep.dependency_type -eq "required" -and -not $chosen.Contains($depId)) {
            $needed = Get-ModrinthItem ("/project/" + $depId)
            $problems += "$title $($version.version_number) needs $($needed.title) (slug $($needed.slug)), add it to pack.json"
        }
        if ($dep.dependency_type -eq "incompatible" -and $chosen.Contains($depId)) {
            $problems += "$title $($version.version_number) does not work with $($projectById[$depId].title)"
        }
    }
}
if ($problems.Count -gt 0) { throw ($problems -join "`n") }

$files = @(foreach ($id in $chosen.Keys) {
    $version = $chosen[$id]
    $project = $projectById[$id]
    $file = @($version.files | Where-Object { $_.primary }) | Select-Object -First 1
    if (-not $file) { $file = @($version.files)[0] }
    if (-not $file) { throw "$($project.title) $($version.version_number) has no file" }
    $client = if ($project.client_side -eq "unsupported") { "unsupported" } else { "required" }
    [ordered]@{
        path = "mods/" + [string]$file.filename
        hashes = [ordered]@{ sha1 = [string]$file.hashes.sha1; sha512 = [string]$file.hashes.sha512 }
        env = [ordered]@{ client = $client; server = (Get-EnvSide ([string]$project.server_side)) }
        downloads = @([string]$file.url)
        fileSize = [long]$file.size
    }
    Write-Host ("{0,-20} {1,-36} {2}" -f $project.title, $version.version_number, $file.filename)
})

$index = [ordered]@{
    formatVersion = 1
    game = "minecraft"
    versionId = [string]$pack.version
    name = [string]$pack.name
    summary = [string]$pack.summary
    files = @($files | Sort-Object { $_.path })
    dependencies = [ordered]@{ minecraft = $mc; $loaderKey = $loaderVersion }
}

$indexPath = Join-Path $PackDir "modrinth.index.json"
[IO.File]::WriteAllText($indexPath, (ConvertTo-PackJson $index) + "`n", (New-Object Text.UTF8Encoding $false))
Write-Host "Pinned $($files.Count) mods for Minecraft $mc $loader $loaderVersion in $indexPath"
