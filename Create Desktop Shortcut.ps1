$ErrorActionPreference = 'Stop'
$gearsLauncher = Join-Path $PSScriptRoot 'Gears Reloaded + Atmos.exe'
if (-not (Test-Path -LiteralPath $gearsLauncher)) {
    throw 'Extract the complete GearsSpatial folder before creating the shortcut.'
}
$gearsDesktop = [Environment]::GetFolderPath('Desktop')
$gearsLinkPath = Join-Path $gearsDesktop 'Gears Reloaded + Atmos.lnk'
$gearsShell = New-Object -ComObject WScript.Shell
if (Test-Path -LiteralPath $gearsLinkPath) {
    $gearsExisting = $gearsShell.CreateShortcut($gearsLinkPath)
    if ($gearsExisting.TargetPath -and $gearsExisting.TargetPath -ne $gearsLauncher) {
        throw "A shortcut with this name already points elsewhere: $gearsLinkPath"
    }
}
$gearsLink = $gearsShell.CreateShortcut($gearsLinkPath)
$gearsLink.TargetPath = $gearsLauncher
$gearsLink.WorkingDirectory = $PSScriptRoot
$gearsLink.Description = 'Launch Gears of War: Reloaded (Game Pass) with directional Atmos audio. Single-player prototype.'
$gearsLink.IconLocation = "$gearsLauncher,0"
$gearsLink.Save()
Write-Output "Created desktop shortcut: $gearsLinkPath"
