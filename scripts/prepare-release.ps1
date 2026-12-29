# Run from a release checkout after building and reviewing the Windows previews.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Exe)
$ErrorActionPreference = 'Stop'
$file = Get-Item $Exe
Set-Location (Split-Path -Parent $PSScriptRoot)
$v = $file.VersionInfo.ProductVersion
if ($v -notmatch '^\d+\.\d+\.\d+$' -or !(Select-String -SimpleMatch "project(Peek VERSION $v " CMakeLists.txt)) {
    throw 'Expected an x64 release matching CMakeLists.txt'
}
$hash = (Get-FileHash $file.FullName).Hash
$size = ($file.Length / 1KB).ToString('0.#',[cultureinfo]::InvariantCulture)
$date = [datetime]::UtcNow.ToString('yyyy-MM-dd')
$old = (Get-Content bucket/peek.json -Raw | ConvertFrom-Json).version
if ([version]$v -le [version]$old) { throw 'Use a new version; never replace published files' }
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/ci-smoke.ps1 -Exe $file.FullName
if ($LASTEXITCODE) { throw 'Self-test failed' }
function Save($path,$text) {
    [IO.File]::WriteAllText($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path),$text,[Text.UTF8Encoding]::new($false))
}
$dir = "packaging/winget/HaBaDEDE.Peek"
New-Item -ItemType Directory "$dir/$v" -Force | Out-Null
foreach ($yaml in Get-ChildItem "$dir/$old/*.yaml") {
    $text = (Get-Content $yaml.FullName -Raw -Encoding UTF8).Replace($old,$v)
    $text = $text -replace 'InstallerSha256: \w+', "InstallerSha256: $hash" -replace 'ReleaseDate: [\d-]+',"ReleaseDate: $date"
    Save "$dir/$v/$($yaml.Name)" $text
}
winget validate --manifest "$dir/$v"
if ($LASTEXITCODE) { throw 'WinGet validation failed' }
$bucket = (Get-Content bucket/peek.json -Raw).Replace($old,$v) -replace '[0-9A-Fa-f]{64}', $hash
$page = (Get-Content docs/index.html -Encoding UTF8 -Raw).Replace($old,$v) -replace '[\d.]+ KiB', "$size KiB"
$readme = (Get-Content README.md -Encoding UTF8 -Raw).Replace("v$old","v$v").Replace("低于 $old","低于 $v")
Save docs/index.html $page
Save README.md $readme
Save bucket/peek.json $bucket
Copy-Item $file.FullName dist/Peek.exe
Save dist/SHA256SUMS.txt ("$hash  Peek.exe" + [Environment]::NewLine)
& ./scripts/check-release.ps1 -Directory dist -CheckFeeds
