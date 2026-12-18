param([switch]$List)   # -List prints the games instead of starting one
$ErrorActionPreference = 'SilentlyContinue'
$source = 'all'; $sf = Join-Path $PSScriptRoot 'settings.json'
if (Test-Path $sf) { $v = (Get-Content $sf -Raw | ConvertFrom-Json).source; if ($v) { $source = $v } }
$skip = 'Steamworks Common Redistributables|Steam Linux Runtime|Proton|SteamVR|Wallpaper Engine|Steam Controller'
$games = @()
if ($source -in 'all', 'steam') {
    $root = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath
    if ($root) {
        $libs = @("$root\steamapps")
        $vdf = "$root\steamapps\libraryfolders.vdf"
        if (Test-Path $vdf) { $libs += [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"') | ForEach-Object { ($_.Groups[1].Value -replace '\\\\', '\') + '\steamapps' } }
        foreach ($l in ($libs | Select-Object -Unique)) {
            Get-ChildItem "$l\appmanifest_*.acf" | ForEach-Object {
                $t = Get-Content $_.FullName -Raw
                $id = [regex]::Match($t, '"appid"\s+"(\d+)"').Groups[1].Value
                $name = [regex]::Match($t, '"name"\s+"([^"]+)"').Groups[1].Value
                $flags = [regex]::Match($t, '"StateFlags"\s+"(\d+)"').Groups[1].Value
                if ($id -and $name -and $flags -eq '4' -and $name -notmatch $skip) { $games += [pscustomobject]@{ name = $name; uri = "steam://rungameid/$id"; store = 'Steam' } }
            }
        }
    }
}
if ($source -in 'all', 'epic') {
    Get-ChildItem "$env:ProgramData\Epic\EpicGamesLauncher\Data\Manifests\*.item" | ForEach-Object {
        $j = Get-Content $_.FullName -Raw | ConvertFrom-Json
        if ($j.DisplayName -and $j.AppName -and $j.LaunchExecutable -and -not $j.bIsIncompleteInstall) { $games += [pscustomobject]@{ name = $j.DisplayName; uri = "com.epicgames.launcher://apps/$($j.AppName)?action=launch&silent=true"; store = 'Epic' } }
    }
}
if ($List) { $games | Format-Table -AutoSize; exit }
if ($games) { $g = $games | Get-Random; Start-Process $g.uri }
