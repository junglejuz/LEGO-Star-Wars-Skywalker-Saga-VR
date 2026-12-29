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
Write-Info "$title 0.1.0 - installer"
Write-Host ''
if (Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($exeName)) -ErrorAction SilentlyContinue) { Write-Err 'The game is running. Close it first, then run this installer again.'; exit 1 }

# 1. the package itself
$here = [IO.Path]::GetDirectoryName($MyInvocation.MyCommand.Path)
$files = [IO.Path]::Combine($here, 'files')
foreach ($f in @('dinput8.dll', 'legoswvr.dll', 'LEGO Star Wars VR.bat', 'LEGO Star Wars VR (SteamVR).bat', 'legoswvr\nvngx_dlss.dll', 'legoswvr\ofxr_osr.dll', 'legoswvr\launch.ini', 'legoswvr\legoswvr.ini')) {
    if (-not (Test-Path -LiteralPath ([IO.Path]::Combine($files, $f)))) { Write-Err "Missing: files\$f. Unpack the whole zip first, then run the installer from the unpacked folder."; exit 1 }
}

# 2. the game
if ([string]::IsNullOrWhiteSpace($GameDir)) { $GameDir = Find-GameSteamDir }
if (-not (Test-IsGameDir $GameDir)) {
    if ($Yes) { Write-Err "No $exeName in: $GameDir"; exit 1 }
    Write-Warn 'The game was not found in your Steam libraries. Please choose its folder.'
    $GameDir = Select-GameFolder
    if (-not (Test-IsGameDir $GameDir)) { Write-Err "That folder has no $exeName. Nothing was changed."; exit 1 }
}
Write-Info "Game folder: $GameDir"
# the text, not the number fields: the build number is too large for those
$verText = ([string](Get-Item -LiteralPath ([IO.Path]::Combine($GameDir, $exeName))).VersionInfo.FileVersion).Trim()
if ($verText -ne '1.0.0.21999217') { Write-Warn "This mod is made for game version 1.0.0.21999217; yours is $verText. The game will only show as a flat screen in VR." }
if (-not $Yes) {
    $a = Read-Host 'Install here? [Y/n]'
    if ($a -and $a.Trim().ToLower() -notin @('y', 'yes')) { Write-Host 'Cancelled.'; exit 0 }
}

# 3. other mods' files: 3D fixes and overlays that hook the picture are set aside, another dinput8.dll keeps working behind ours
$proxy = [IO.Path]::Combine($GameDir, 'dinput8.dll'); $chain = [IO.Path]::Combine($GameDir, 'dinput8_chain.dll')
$foreign = (Test-Path -LiteralPath $proxy) -and -not (Test-IsOurDll $proxy)
if ($foreign -and (Test-Path -LiteralPath $chain)) { Write-Err 'Both dinput8.dll and dinput8_chain.dll belong to other mods. Remove one of them first. Nothing was changed.'; exit 1 }
if ($foreign) { Move-Item -LiteralPath $proxy -Destination $chain; Write-Warn "Another mod's dinput8.dll was found. It is now dinput8_chain.dll and keeps working." }
$aside = [IO.Path]::Combine($GameDir, 'LEGOStarWarsVR_backup')
foreach ($f in @('d3d11.dll', 'dxgi.dll', 'nvapi64.dll')) {
    $p = [IO.Path]::Combine($GameDir, $f)
    if (-not (Test-Path -LiteralPath $p)) { continue }
    $to = [IO.Path]::Combine($aside, $f)
    if (Test-Path -LiteralPath $to) { $to = [IO.Path]::Combine($aside, ('{0}.{1:yyyyMMdd_HHmmss}' -f $f, (Get-Date))) }
    New-Item -ItemType Directory -Force -Path $aside | Out-Null
    Move-Item -LiteralPath $p -Destination $to
    Write-Warn "$f (from a 3D fix or an overlay such as ReShade) does not work together with this mod. Moved to LEGOStarWarsVR_backup; the uninstaller puts it back."
}

# 4. the mod. Settings of an earlier install stay as they are.
$mod = [IO.Path]::Combine($GameDir, 'legoswvr')
New-Item -ItemType Directory -Force -Path $mod | Out-Null
foreach ($f in @('dinput8.dll', 'legoswvr.dll', 'LEGO Star Wars VR.bat', 'LEGO Star Wars VR (SteamVR).bat', 'legoswvr\nvngx_dlss.dll', 'legoswvr\ofxr_osr.dll')) {
    Copy-Item -LiteralPath ([IO.Path]::Combine($files, $f)) -Destination ([IO.Path]::Combine($GameDir, $f)) -Force
}
$first = -not (Test-Path -LiteralPath ([IO.Path]::Combine($mod, 'launch.ini')))
if ($first) {
    foreach ($f in @('launch.ini', 'legoswvr.ini')) { $d = [IO.Path]::Combine($mod, $f); if (-not (Test-Path -LiteralPath $d)) { Copy-Item -LiteralPath ([IO.Path]::Combine($files, 'legoswvr', $f)) -Destination $d } }
} else { Write-Info 'Your VR settings were kept.' }
foreach ($f in @('Uninstall-LEGOStarWarsVR.bat', 'Uninstall-LEGOStarWarsVR.ps1')) { Copy-Item -LiteralPath ([IO.Path]::Combine($here, $f)) -Destination ([IO.Path]::Combine($GameDir, $f)) -Force }
foreach ($f in @('README.md', 'LICENSE', 'THIRD-PARTY-NOTICES.md')) { Copy-Item -LiteralPath ([IO.Path]::Combine($here, $f)) -Destination ([IO.Path]::Combine($mod, $f)) -Force }
Copy-Item -LiteralPath ([IO.Path]::Combine($here, 'licenses')) -Destination $mod -Recurse -Force

# 5. Microsoft's C++ runtime (Steam installs one with the game; an old one is not enough)
$rt = [IO.Path]::Combine($env:SystemRoot, 'System32', 'msvcp140.dll')
$rtOk = $false
if (Test-Path -LiteralPath $rt) { $v = (Get-Item -LiteralPath $rt).VersionInfo; $rtOk = ([version]('{0}.{1}' -f $v.FileMajorPart, $v.FileMinorPart)) -ge [version]'14.38' }
if (-not $rtOk) { Write-Warn 'Please also install the current "Visual C++ Redistributable" (x64) from Microsoft, or the mod may not start: https://aka.ms/vs/17/release/vc_redist.x64.exe' }

# 6. Start menu
if (-not $NoShortcuts) {
    try {
        $sm = [IO.Path]::Combine([Environment]::GetFolderPath('Programs'), 'LEGO Star Wars VR')
        New-Item -ItemType Directory -Force -Path $sm | Out-Null
        $wsh = New-Object -ComObject WScript.Shell
        foreach ($s in @(@('Play LEGO Star Wars VR', 'LEGO Star Wars VR.bat'), @('Play LEGO Star Wars VR (SteamVR)', 'LEGO Star Wars VR (SteamVR).bat'), @('Uninstall LEGO Star Wars VR', 'Uninstall-LEGOStarWarsVR.bat'))) {
            $l = $wsh.CreateShortcut([IO.Path]::Combine($sm, $s[0] + '.lnk'))
            $l.TargetPath = [IO.Path]::Combine($GameDir, $s[1]); $l.WorkingDirectory = $GameDir
            if ($s[0] -like 'Play*') { $l.IconLocation = [IO.Path]::Combine($GameDir, $exeName) + ',0' }
            $l.Save()
        }
    } catch { Write-Warn 'The Start menu entries could not be made. Use the .bat files in the game folder.' }
}

Write-Host ''
Write-Ok "$title 0.1.0 is installed."
Write-Host ''
Write-Host 'To play: connect the headset, then start "Play LEGO Star Wars VR" from the Start menu,'
Write-Host 'or "LEGO Star Wars VR.bat" in the game folder.'
Write-Host 'VR settings in the game: hold both thumbsticks for half a second, or press F10.'
Write-Host 'Starting the game from Steam as usual plays it flat, without the mod.'
exit 0
