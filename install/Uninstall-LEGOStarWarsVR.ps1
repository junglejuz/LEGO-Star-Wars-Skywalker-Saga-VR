param([string]$GameDir = "", [switch]$Yes, [switch]$NoShortcuts)
$ErrorActionPreference = 'Stop'
$exeName = 'LEGOSTARWARSSKYWALKERSAGA_DX11.exe'
$title = 'LEGO Star Wars: The Skywalker Saga VR'
function Write-Info($m) { Write-Host $m -ForegroundColor Cyan }
function Write-Ok($m)   { Write-Host $m -ForegroundColor Green }
function Write-Warn($m) { Write-Host $m -ForegroundColor Yellow }
function Write-Err($m)  { Write-Host $m -ForegroundColor Red }

function Test-IsGameDir([string]$dir) {
    if ([string]::IsNullOrWhiteSpace($dir)) { return $false }
    try { return (Test-Path -LiteralPath ([IO.Path]::Combine($dir, $exeName))) } catch { return $false }
}

# Steam keeps libraries on unplugged drives in its list: only [IO.Path]::Combine and Test-Path -LiteralPath, never Join-Path.
function Find-GameSteamDir {
    $libs = New-Object System.Collections.Generic.List[string]
    foreach ($reg in @('HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
        $k = Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue
        $root = if ($k.SteamPath) { $k.SteamPath } else { $k.InstallPath }
        if (-not $root) { continue }
        $root = $root -replace '/', '\'
        if (-not $libs.Contains($root)) { $libs.Add($root) }
        $vdf = [IO.Path]::Combine($root, 'steamapps', 'libraryfolders.vdf')
        if (Test-Path -LiteralPath $vdf) {
            foreach ($line in (Get-Content -LiteralPath $vdf -Encoding UTF8 -ErrorAction SilentlyContinue)) {
                if ($line -match '"path"\s+"([^"]+)"') { $p = $Matches[1] -replace '\\\\', '\'; if (-not $libs.Contains($p)) { $libs.Add($p) } }
            }
        }
    }
    foreach ($lib in $libs) {
        try {
            $names = @('LEGO Star Wars - The Skywalker Saga')
            $acf = [IO.Path]::Combine($lib, 'steamapps', 'appmanifest_920210.acf')
            if (Test-Path -LiteralPath $acf) {
                foreach ($line in (Get-Content -LiteralPath $acf -Encoding UTF8 -ErrorAction SilentlyContinue)) { if ($line -match '"installdir"\s+"([^"]+)"') { $names = @($Matches[1]) + $names } }
            }
            foreach ($n in $names) { $c = [IO.Path]::Combine($lib, 'steamapps', 'common', $n); if (Test-IsGameDir $c) { return $c } }
        } catch {}
    }
    return $null
}

function Select-GameFolder {
    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = "Choose the game folder (the one with $exeName)"
    $dlg.ShowNewFolderButton = $false
    if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { return $dlg.SelectedPath }
    return $null
}

# our stand-in carries this marker
function Test-IsOurDll([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    return [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($path)).Contains('[vrcore-proxy]')
}

Write-Host ''
Write-Info "$title - uninstaller"
Write-Host ''
if (Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($exeName)) -ErrorAction SilentlyContinue) { Write-Err 'The game is running. Close it first.'; exit 1 }
$self = $MyInvocation.MyCommand.Path; $here = [IO.Path]::GetDirectoryName($self)
if ([string]::IsNullOrWhiteSpace($GameDir)) { $GameDir = if (Test-IsGameDir $here) { $here } else { Find-GameSteamDir } }
if (-not (Test-IsGameDir $GameDir)) {
    if ($Yes) { Write-Err 'Game folder not found.'; exit 1 }
    $GameDir = Select-GameFolder
    if (-not (Test-IsGameDir $GameDir)) { Write-Err 'Cancelled.'; exit 1 }
}
Write-Info "Game folder: $GameDir"
if (-not $Yes) {
    $a = Read-Host 'Remove the VR mod and its settings? Your saved games stay. [Y/n]'
    if ($a -and $a.Trim().ToLower() -notin @('y', 'yes')) { Write-Host 'Cancelled.'; exit 0 }
}

$proxy = [IO.Path]::Combine($GameDir, 'dinput8.dll'); $chain = [IO.Path]::Combine($GameDir, 'dinput8_chain.dll')
if (Test-IsOurDll $proxy) {
    Remove-Item -LiteralPath $proxy -Force
    if (Test-Path -LiteralPath $chain) { Move-Item -LiteralPath $chain -Destination $proxy; Write-Ok "The other mod's dinput8.dll is back." }
} elseif (Test-Path -LiteralPath $proxy) { Write-Warn 'dinput8.dll belongs to another mod and was left alone.' }
foreach ($f in @('legoswvr.dll', 'LEGO Star Wars VR.bat', 'LEGO Star Wars VR (SteamVR).bat')) { $p = [IO.Path]::Combine($GameDir, $f); if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }

# the mod's folder; snapshots the player took are kept
$mod = [IO.Path]::Combine($GameDir, 'legoswvr'); $shots = [IO.Path]::Combine($mod, 'captures')
if (Test-Path -LiteralPath $mod) {
    $keep = (Test-Path -LiteralPath $shots) -and @(Get-ChildItem -LiteralPath $shots -Recurse -File).Count -gt 0
    foreach ($i in (Get-ChildItem -LiteralPath $mod -Force)) { if (-not ($keep -and $i.Name -eq 'captures')) { Remove-Item -LiteralPath $i.FullName -Recurse -Force } }
    if ($keep) { Write-Info 'Your snapshots were kept in legoswvr\captures.' } else { Remove-Item -LiteralPath $mod -Recurse -Force }
}

# files the installer set aside
$aside = [IO.Path]::Combine($GameDir, 'LEGOStarWarsVR_backup')
if (Test-Path -LiteralPath $aside) {
    foreach ($f in @('d3d11.dll', 'dxgi.dll', 'nvapi64.dll')) {
        $from = [IO.Path]::Combine($aside, $f); $to = [IO.Path]::Combine($GameDir, $f)
        if ((Test-Path -LiteralPath $from) -and -not (Test-Path -LiteralPath $to)) { Move-Item -LiteralPath $from -Destination $to; Write-Ok "$f is back." }
    }
    if (@(Get-ChildItem -LiteralPath $aside -Force).Count -eq 0) { Remove-Item -LiteralPath $aside -Force }
}
if (-not $NoShortcuts) { $sm = [IO.Path]::Combine([Environment]::GetFolderPath('Programs'), 'LEGO Star Wars VR'); if (Test-Path -LiteralPath $sm) { Remove-Item -LiteralPath $sm -Recurse -Force } }

Write-Host ''
Write-Ok 'The VR mod has been removed.'
# the .bat that runs this file removes itself once this file is gone
foreach ($f in @('Uninstall-LEGOStarWarsVR.ps1', 'Uninstall-LEGOStarWarsVR.bat')) {
    $p = [IO.Path]::Combine($GameDir, $f)
    if ((Test-Path -LiteralPath $p) -and -not ($f -like '*.bat' -and $here.TrimEnd('\') -ieq $GameDir.TrimEnd('\'))) { Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue }
}
exit 0
