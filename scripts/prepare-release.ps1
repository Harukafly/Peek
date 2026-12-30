# Run from a release checkout after building and reviewing the Windows previews.
# Without -ReleaseDate this is a read-only trial: verify the EXE and print identity.
# With -ReleaseDate yyyy-MM-dd this stages release files after preflight.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Exe,
    [string]$ReleaseDate
)
$ErrorActionPreference = 'Stop'
$file = Get-Item $Exe
Set-Location (Split-Path -Parent $PSScriptRoot)

function Assert-PeX64([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) {
        throw 'Expected a PE executable'
    }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($pe -lt 0 -or ($pe + 6) -gt $bytes.Length) { throw 'Expected a PE executable' }
    if ($bytes[$pe] -ne 0x50 -or $bytes[$pe + 1] -ne 0x45 -or $bytes[$pe + 2] -ne 0 -or $bytes[$pe + 3] -ne 0) {
        throw 'Expected a PE executable'
    }
    $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
    if ($machine -ne 0x8664) { throw 'Expected a PE x64 executable' }
}

function Save($path, $text) {
    [IO.File]::WriteAllText($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path), $text, [Text.UTF8Encoding]::new($false))
}

$v = $file.VersionInfo.ProductVersion
if ($v) { $v = $v.Trim() }
if ($v -notmatch '^\d+\.\d+\.\d+$' -or !(Select-String -SimpleMatch "project(Peek VERSION $v " CMakeLists.txt)) {
    throw 'Expected an x64 release matching CMakeLists.txt'
}
Assert-PeX64 $file.FullName

$formal = $PSBoundParameters.ContainsKey('ReleaseDate')
if ($formal) {
    $parsedDate = [datetime]::MinValue
    if (-not [datetime]::TryParseExact($ReleaseDate, 'yyyy-MM-dd', [cultureinfo]::InvariantCulture, [System.Globalization.DateTimeStyles]::None, [ref]$parsedDate)) {
        throw 'ReleaseDate must be yyyy-MM-dd'
    }
}

$old = (Get-Content bucket/peek.json -Raw | ConvertFrom-Json).version
if ([version]$v -le [version]$old) { throw 'Use a new version; never replace published files' }

& powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/ci-smoke.ps1 -Exe $file.FullName
if ($LASTEXITCODE) { throw 'Self-test failed' }
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-single-instance.ps1 -Exe $file.FullName
if ($LASTEXITCODE) { throw 'Single-instance tests failed' }

$file = Get-Item -LiteralPath $file.FullName
Assert-PeX64 $file.FullName
$hash = (Get-FileHash $file.FullName -Algorithm SHA256).Hash
$bytes = $file.Length
$size = ($bytes / 1KB).ToString('0.#', [cultureinfo]::InvariantCulture)
Write-Host "ProductVersion: $v"
Write-Host "SHA-256: $hash"
Write-Host "Byte length: $bytes"
Write-Host "KiB size: $size"

if (-not $formal) {
    Write-Host 'Trial complete. No release files were written.'
    exit 0
}

$notesPath = "releases/v$v.md"
if (!(Test-Path -LiteralPath $notesPath)) { throw "Missing $notesPath" }
$notes = Get-Content -LiteralPath $notesPath -Raw -Encoding UTF8
$nl = if ($notes.Contains("`r`n")) { "`r`n" } elseif ($notes.Contains("`n")) { "`n" } else { '' }
if ($nl) {
    $breakAt = $notes.IndexOf($nl)
    $first = $notes.Substring(0, $breakAt)
    $rest = $notes.Substring($breakAt)
} else {
    $first = $notes
    $rest = ''
}
if ($first -match 'KiB') {
    $updatedFirst = [regex]::Replace($first, '[\d.]+ KiB', "$size KiB", 1)
    if ($updatedFirst -eq $first -and $first -notmatch [regex]::Escape("$size KiB")) {
        throw 'Release notes first line has KiB but no replaceable size'
    }
    $first = $updatedFirst
} else {
    $marker = 'Windows 10/11 x64'
    if ($first.IndexOf($marker) -lt 0) { throw 'Release notes first line is missing Windows 10/11 x64' }
    $first = $first.Replace($marker, "$marker · $size KiB")
}
$updatedNotes = $first + $rest

$page = Get-Content docs/index.html -Encoding UTF8 -Raw
$softwareVersion = '"softwareVersion": "' + $old + '"'
if ($page.IndexOf($softwareVersion) -lt 0) { throw 'docs/index.html is missing the current softwareVersion pin' }
$page = $page.Replace($softwareVersion, '"softwareVersion": "' + $v + '"')
$releaseInfo = [regex]::Matches($page, '<strong class="release-info">v[\d.]+ · [\d.]+ KiB</strong>')
if ($releaseInfo.Count -ne 2) { throw 'docs/index.html must contain two release-info version pins' }
$page = [regex]::Replace($page, '<strong class="release-info">v[\d.]+ · [\d.]+ KiB</strong>', "<strong class=`"release-info`">v$v · $size KiB</strong>")

$readme = Get-Content README.md -Encoding UTF8 -Raw
foreach ($pair in @(
    @{ From = "**v$old**"; To = "**v$v**" },
    @{ From = "低于 $old"; To = "低于 $v" },
    @{ From = "releases/tag/v$old"; To = "releases/tag/v$v" }
)) {
    if ($readme.IndexOf($pair.From) -lt 0) { throw "README.md is missing current pin $($pair.From)" }
    $readme = $readme.Replace($pair.From, $pair.To)
}

$bucket = (Get-Content bucket/peek.json -Raw).Replace($old, $v) -replace '[0-9A-Fa-f]{64}', $hash
$wingetRoot = 'packaging/winget/HaBaDEDE.Peek'
$previousDir = Join-Path $wingetRoot $old
$finalDir = Join-Path $wingetRoot $v
if (!(Test-Path -LiteralPath $previousDir -PathType Container)) { throw "Missing $previousDir" }
if (Test-Path -LiteralPath $finalDir) { throw "Refusing to overwrite existing $finalDir" }
$manifestNames = @(
    'HaBaDEDE.Peek.yaml',
    'HaBaDEDE.Peek.installer.yaml',
    'HaBaDEDE.Peek.locale.en-US.yaml',
    'HaBaDEDE.Peek.locale.zh-CN.yaml'
)
foreach ($name in $manifestNames) {
    if (!(Test-Path -LiteralPath (Join-Path $previousDir $name) -PathType Leaf)) {
        throw "Missing previous WinGet manifest $name"
    }
}

$stageDir = Join-Path ([IO.Path]::GetTempPath()) ('PeekRelease-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $stageDir) { throw "Temporary directory already exists: $stageDir" }
New-Item -ItemType Directory -Path $stageDir | Out-Null
$backups = @{}
$createdWinget = $false
try {
    foreach ($name in $manifestNames) {
        $text = (Get-Content -LiteralPath (Join-Path $previousDir $name) -Raw -Encoding UTF8).Replace($old, $v)
        $text = $text -replace 'InstallerSha256: \w+', "InstallerSha256: $hash" -replace 'ReleaseDate: [\d-]+', "ReleaseDate: $ReleaseDate"
        # The currently supported manifest schema is 1.10.0; 1.12.0 only adds Font.
        # Accept already-normalized prior releases as well, so subsequent updates work.
        $schemaHeaders = [regex]::Matches($text, 'winget-manifest\.[A-Za-z]+\.1\.(?:10|12)\.0\.schema\.json')
        $schemaVersions = [regex]::Matches($text, '(?m)^ManifestVersion: 1\.(?:10|12)\.0\r?$')
        if ($schemaHeaders.Count -ne 1 -or $schemaVersions.Count -ne 1) {
            throw "Previous WinGet manifest $name must contain one supported schema header and one ManifestVersion"
        }
        $text = $text.Replace('1.12.0.schema.json', '1.10.0.schema.json')
        $text = [regex]::Replace($text, '(?m)^ManifestVersion: 1\.12\.0(?=\r?$)', 'ManifestVersion: 1.10.0')
        Save (Join-Path $stageDir $name) $text
    }
    winget validate --manifest $stageDir
    if ($LASTEXITCODE) { throw 'WinGet validation failed' }

    foreach ($path in @($notesPath, 'docs/index.html', 'README.md', 'bucket/peek.json', 'dist/Peek.exe', 'dist/SHA256SUMS.txt')) {
        $full = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path)
        if (Test-Path -LiteralPath $full) { $backups[$full] = [IO.File]::ReadAllBytes($full) }
        else { $backups[$full] = $null }
    }

    Save $notesPath $updatedNotes
    Save docs/index.html $page
    Save README.md $readme
    New-Item -ItemType Directory -Path $finalDir | Out-Null
    $createdWinget = $true
    foreach ($name in $manifestNames) {
        Copy-Item -LiteralPath (Join-Path $stageDir $name) -Destination (Join-Path $finalDir $name)
    }
    Copy-Item -LiteralPath $file.FullName -Destination dist/Peek.exe -Force
    Save dist/SHA256SUMS.txt ("$hash  Peek.exe" + [Environment]::NewLine)
    $distExe = (Resolve-Path dist/Peek.exe).Path
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-single-instance.ps1 -Exe $distExe
    if ($LASTEXITCODE) { throw 'Staged executable failed single-instance tests' }

    # Bucket version is the last commit marker.
    Save bucket/peek.json $bucket
    & ./scripts/check-release.ps1 -Directory dist -CheckFeeds
} catch {
    $failure = $_
    $rollbackErrors = New-Object System.Collections.Generic.List[string]
    foreach ($full in @($backups.Keys)) {
        try {
            if ($null -eq $backups[$full]) {
                if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Force }
            } else {
                [IO.File]::WriteAllBytes($full, $backups[$full])
            }
        } catch {
            $rollbackErrors.Add("$full : $_")
        }
    }
    try {
        if ($createdWinget -and (Test-Path -LiteralPath $finalDir)) {
            Remove-Item -LiteralPath $finalDir -Recurse -Force
        }
    } catch {
        $rollbackErrors.Add("$finalDir : $_")
    }
    if ($rollbackErrors.Count -gt 0) {
        throw "Release staging failed: $failure Rollback errors: $($rollbackErrors -join '; ')"
    }
    throw $failure
} finally {
    if (Test-Path -LiteralPath $stageDir) {
        Remove-Item -LiteralPath $stageDir -Recurse -Force
    }
}
