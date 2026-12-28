$ErrorActionPreference = 'Stop'

if (-not [Environment]::Is64BitOperatingSystem) {
    throw 'Peek requires 64-bit Windows.'
}

$toolsDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
$exePath = Join-Path $toolsDir 'Peek.exe'

$packageArgs = @{
    packageName    = $env:ChocolateyPackageName
    fileFullPath  = $exePath
    url64bit      = 'https://github.com/Harukafly/Peek/releases/download/v1.0.0/Peek.exe'
    checksum64    = '6EFC694D8985F9B1DECFA1C7B2EE1368FFB411E8F7395701B040A0D52CA66977'
    checksumType64 = 'sha256'
}

Get-ChocolateyWebFile @packageArgs

$shortcutPath = Join-Path ([Environment]::GetFolderPath('CommonStartMenu')) 'Programs\Peek.lnk'
Install-ChocolateyShortcut `
    -ShortcutFilePath $shortcutPath `
    -TargetPath $exePath `
    -WorkingDirectory $toolsDir `
    -IconLocation $exePath
