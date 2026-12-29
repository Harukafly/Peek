param([Parameter(Mandatory)][string]$Directory, [switch]$CheckFeeds)
$ErrorActionPreference = 'Stop'
$exe = Get-Item (Join-Path $Directory Peek.exe)
$version = $exe.VersionInfo.ProductVersion
$hash = (Get-FileHash $exe.FullName -Algorithm SHA256).Hash
$checksum = (Get-Content (Join-Path $Directory SHA256SUMS.txt) -Raw).Trim()
if ($checksum -notmatch "^$hash\s+Peek\.exe$") { throw 'Incorrect Release checksum' }
if ($env:GITHUB_REF_TYPE -eq 'tag' -and $env:GITHUB_REF_NAME -ne "v$version") {
    throw "Release tag must match executable v$version"
}
if ($CheckFeeds) {
    $root = Split-Path -Parent $PSScriptRoot
    $scoop = Get-Content "$root/bucket/peek.json" -Raw | ConvertFrom-Json
    $installer = $scoop.architecture.'64bit'
    $url = "https://github.com/Harukafly/Peek/releases/download/v$version/Peek.exe"
    if ($scoop.version -ne $version -or $installer.hash -ne $hash -or $installer.url -cne $url) {
        throw "Scoop does not match Release $version"
    }
    $manifest = Get-Content "$root/packaging/winget/HaBaDEDE.Peek/$version/HaBaDEDE.Peek.installer.yaml" |
        ForEach-Object { $_.Trim() }
    foreach ($line in "PackageVersion: $version", "InstallerUrl: $url", "InstallerSha256: $hash") {
        if ($manifest -notcontains $line) { throw "WinGet mismatch: $line" }
    }
}
Write-Host "Verified Peek $version SHA-256: $hash"
