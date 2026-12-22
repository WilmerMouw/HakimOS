# Lists everything on this PC that can be opened, as JSON [[name, target], ...]. Reads only.
$ErrorActionPreference = 'SilentlyContinue'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$list = New-Object Collections.ArrayList
function Add-Found($name, $target) { if ($name -and $target) { [void]$list.Add(@([string]$name, [string]$target)) } }

# Start menu, Store apps included
Get-StartApps | ForEach-Object { if ($_.AppID -match '^[a-z.]+://') { Add-Found $_.Name $_.AppID } else { Add-Found $_.Name ('shell:AppsFolder\' + $_.AppID) } }
# Desktop
foreach ($d in [Environment]::GetFolderPath('Desktop'), [Environment]::GetFolderPath('CommonDesktopDirectory')) {
    Get-ChildItem -LiteralPath $d -File | Where-Object { $_.Extension -in '.lnk', '.url', '.exe', '.appref-ms' } | ForEach-Object { Add-Found $_.BaseName $_.FullName }
}
# Steam, every library
$steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath
if ($steam) {
    $libs = @($steam) + @(Select-String -Path "$steam\steamapps\libraryfolders.vdf" -Pattern '"path"\s+"(.+)"' | ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\\\', '\' })
    $libs | ForEach-Object { Get-ChildItem "$_\steamapps\appmanifest_*.acf" } | ForEach-Object {
        $t = [IO.File]::ReadAllText($_.FullName)
        if ($t -match '"appid"\s+"(\d+)"') { $id = $Matches[1]; if ($t -match '"name"\s+"([^"]+)"' -and $Matches[1] -notmatch '^appid_|Redistributables|^Proton |Steam Linux Runtime') { Add-Found $Matches[1] "steam://rungameid/$id" } }
    }
}
# Epic Games
Get-ChildItem "$env:ProgramData\Epic\EpicGamesLauncher\Data\Manifests\*.item" | ForEach-Object {
    $m = [IO.File]::ReadAllText($_.FullName) | ConvertFrom-Json
    if ($m.bIsApplication -and $m.LaunchExecutable) { Add-Found $m.DisplayName ('com.epicgames.launcher://apps/' + $m.CatalogNamespace + '%3A' + $m.CatalogItemId + '%3A' + $m.AppName + '?action=launch&silent=true') }
}
# GOG
Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\GOG.com\Games\*' | ForEach-Object { if (Test-Path -LiteralPath $_.exe) { Add-Found $_.gameName $_.exe } }
# Installed programs without any shortcut (EA, Ubisoft and others): only when Windows knows their own exe
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' |
    Where-Object { $_.DisplayName -and -not $_.SystemComponent -and $_.DisplayIcon } | ForEach-Object {
        $exe = ($_.DisplayIcon -replace ',\s*-?\d+$', '').Trim('" ')
        if ($exe -match '\.exe$' -and [IO.Path]::GetFileName($exe) -notmatch 'unins|setup|install|maintenance|update|redist|remove' -and $exe -notmatch '\\Package Cache\\' -and (Test-Path -LiteralPath $exe)) {
            Add-Found ($_.DisplayName -replace '\s+\(User\)|\s+\((x64|x86|64-bit|32-bit)\)', '' -replace '\s+(version\s+)?v?\d+(\.\d+)+\S*$', '') $exe
        }
    }
ConvertTo-Json -Compress -Depth 3 @($list.ToArray())
