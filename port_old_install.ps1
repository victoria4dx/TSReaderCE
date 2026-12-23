# One-time port of an existing TSReaderPro 2.8.55 install into the self-built TSReader folder.
#   - Binaries the old install has (newer/extra plugins, forwarders, helper DLLs, tools) -> source\user_overlay\
#     (build_and_install.ps1 re-applies the overlay after every rebuild)
#   - User settings (BISS keys, satellites, ini files)  -> main folder
#   - Registry: HKCU\Software\COOL.STF\TSReader*  ->  HKCU\Software\TSReaderPro\TSReader*  (paths rewritten)
# Run this from your own terminal: started by the Claude app, its registry changes stay in that app's private copy.
param(
    [string]$Old = 'C:\Program Files (x86)\COOL.STF\TSReaderPro',
    [string]$App = (Split-Path $PSScriptRoot -Parent)
)
$ErrorActionPreference = 'Stop'
$Src     = $PSScriptRoot
$Overlay = Join-Path $Src 'user_overlay'
$Backup  = Join-Path $Src ('port_backup_' + (Get-Date -Format 'yyyyMMdd_HHmmss'))
$VStore  = Join-Path $env:LOCALAPPDATA ('VirtualStore' + $Old.Substring(2))
New-Item -ItemType Directory -Force $Overlay, $Backup | Out-Null

function Copy-Files($from, $dest) {
    New-Item -ItemType Directory -Force $dest | Out-Null
    $n = 0
    foreach ($f in Get-Item -Path $from -ErrorAction SilentlyContinue) { Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $dest $f.Name) -Force; $n++ }
    "  {0,4}  {1}  ->  {2}" -f $n, $from, $dest
}

"== Binaries -> overlay"
# Source plugins + their ini/ax side files, forwarders: user's working set wins over the repo copies
Copy-Files "$Old\Sources\*.dll" "$Overlay\Sources"
Copy-Files "$Old\Sources\*.ax"  "$Overlay\Sources"
Copy-Files "$Old\Sources\*.txt" "$Overlay\Sources"
Copy-Files "$Old\Forwarders\*"  "$Overlay\Forwarders"
Copy-Files "$Old\rbf\*"         "$Overlay\rbf"
# Root helper DLLs/tools the new build does not ship (repo copies of shared files are kept)
$keepRepo = 'TSReaderPro.exe','TSReader_SourceHelper.dll','unins000.exe'
$repoRoot = Get-ChildItem $App -File | ForEach-Object Name     # files the new install already ships
New-Item -ItemType Directory -Force "$Overlay\root" | Out-Null
$n = 0
foreach ($f in Get-ChildItem "$Old\*.dll","$Old\*.exe","$Old\*.ax","$Old\*.mdl","$Old\*.manifest") {
    if ($keepRepo -contains $f.Name) { continue }
    if ($repoRoot -contains $f.Name) { continue }
    Copy-Item -LiteralPath $f.FullName "$Overlay\root\$($f.Name)" -Force; $n++
}
"  {0,4}  root helper files  ->  $Overlay\root" -f $n

"== Settings -> main folder (old copies of overwritten files saved in $Backup)"
function Set-UserFile($from, $to) {
    if (Test-Path -LiteralPath $to) { Copy-Item -LiteralPath $to (Join-Path $Backup ([IO.Path]::GetFileName($to))) -Force }
    Copy-Item -LiteralPath $from $to -Force
    "  $from  ->  $to"
}
foreach ($f in 'BISS.INI','mis.ini','StreamReader.ini','diseqcU.ini','dvbt.ini','S2emu.ini') {
    if (Test-Path "$Old\$f") {
        $existing = Get-ChildItem $App -Filter $f -File | Select-Object -First 1     # keep the new folder's file-name casing
        Set-UserFile "$Old\$f" ($(if ($existing) { $existing.FullName } else { Join-Path $App $f }))
    }
}
foreach ($f in Get-ChildItem "$Old\*.lst","$Old\*.tmc","$VStore\*.lst","$VStore\*.ini" -ErrorAction SilentlyContinue) { Set-UserFile $f.FullName (Join-Path $App $f.Name) }
foreach ($f in Get-ChildItem "$Old\Sources\*.ini","$VStore\Sources\*.ini" -ErrorAction SilentlyContinue) { Set-UserFile $f.FullName (Join-Path "$App\Sources" $f.Name) }

# Satellites: mirror the old install's set exactly (Program Files + VirtualStore), repo defaults moved to backup
$sat = Join-Path $App 'Satellites'
New-Item -ItemType Directory -Force "$Backup\Satellites" | Out-Null
Get-ChildItem "$sat\*.ini" -ErrorAction SilentlyContinue | Move-Item -Destination "$Backup\Satellites" -Force
Copy-Files "$Old\Satellites\*.ini" $sat
Copy-Files "$VStore\Satellites\*.ini" $sat

"== Registry"
& reg.exe export 'HKCU\Software\COOL.STF' "$Backup\HKCU_COOL.STF.reg" /y | Out-Null
if (Test-Path 'HKCU:\Software\TSReaderPro') {
    & reg.exe export 'HKCU\Software\TSReaderPro' "$Backup\HKCU_TSReaderPro_before.reg" /y | Out-Null
    Remove-Item 'HKCU:\Software\TSReaderPro' -Recurse -Force
}
$oldPathRx = [regex]::Escape($Old)
$hkcu = [Microsoft.Win32.Registry]::CurrentUser
function Copy-RegKey($srcKey, $dstPath) {
    $dst = $hkcu.CreateSubKey($dstPath)
    $script:vals += $srcKey.ValueCount
    foreach ($name in $srcKey.GetValueNames()) {
        $kind = $srcKey.GetValueKind($name)
        $val  = $srcKey.GetValue($name, $null, 'DoNotExpandEnvironmentNames')
        if ($kind -in 'String','ExpandString' -and $val -match $oldPathRx) { $val = $val -replace $oldPathRx, $App.Replace('$','$$'); $script:rewritten++ }
        elseif ($kind -eq 'MultiString') { $val = @($val | ForEach-Object { $_ -replace $oldPathRx, $App.Replace('$','$$') }) }
        $dst.SetValue($name, $val, $kind)
    }
    foreach ($sub in $srcKey.GetSubKeyNames()) { Copy-RegKey $srcKey.OpenSubKey($sub) "$dstPath\$sub" }
    $dst.Close()
}
$script:vals = 0; $script:rewritten = 0; $keys = 0
$root = $hkcu.OpenSubKey('Software\COOL.STF')
foreach ($k in $root.GetSubKeyNames() | Where-Object { $_ -like 'TSReader*' }) { Copy-RegKey $root.OpenSubKey($k) "Software\TSReaderPro\$k"; $keys++ }
"  copied $keys profile keys ($script:vals values), rewrote $script:rewritten paths  $Old -> $App"
"Backups: $Backup"
