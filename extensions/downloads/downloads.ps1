# Looks at Steam's and Epic's manifest files and the Downloads folder every 3 seconds.
$ErrorActionPreference = 'SilentlyContinue'
$last = ''
try {
    while ($true) {
        $steam = 'Geen downloads'; $pct = -1; $epic = 'Geen downloads'
        $root = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath
        if ($root) {
            $libs = @("$root\steamapps")
            $vdf = "$root\steamapps\libraryfolders.vdf"
            if (Test-Path $vdf) { $libs += [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"') | ForEach-Object { ($_.Groups[1].Value -replace '\\\\', '\') + '\steamapps' } }
            foreach ($l in ($libs | Select-Object -Unique)) {
                Get-ChildItem "$l\appmanifest_*.acf" | ForEach-Object {
                    $t = Get-Content $_.FullName -Raw
                    $name = [regex]::Match($t, '"name"\s+"([^"]+)"').Groups[1].Value
                    $flags = [int][regex]::Match($t, '"StateFlags"\s+"(\d+)"').Groups[1].Value
                    $need = [double][regex]::Match($t, '"BytesToDownload"\s+"(\d+)"').Groups[1].Value
                    $got = [double][regex]::Match($t, '"BytesDownloaded"\s+"(\d+)"').Groups[1].Value
                    if (($flags -band 1024) -and $need -gt 0 -and $got -lt $need) { $pct = [int](100 * $got / $need); $steam = "$name  $pct%" }
                }
            }
        }
        $busy = Get-ChildItem "$env:ProgramData\Epic\EpicGamesLauncher\Data\Manifests\*.item" | ForEach-Object { $j = Get-Content $_.FullName -Raw | ConvertFrom-Json; if ($j.bIsIncompleteInstall) { $j.DisplayName } }
        if ($busy) { $epic = (($busy | Select-Object -First 2) -join ', ') + ' wordt geinstalleerd' }
        $dl = (New-Object -ComObject Shell.Application).NameSpace('shell:Downloads').Self.Path
        $part = Get-ChildItem $dl -File | Where-Object { $_.Extension -in '.crdownload', '.part', '.partial', '.download' }
        $files = if ($part) { ($part | Select-Object -First 2 | ForEach-Object { $_.BaseName.Substring(0, [math]::Min(24, $_.BaseName.Length)) + ' ' + [math]::Round($_.Length / 1MB) + ' MB' }) -join ', ' } else { 'Geen downloads' }
        $line = [ordered]@{ steam = $steam; steam_pct = $pct; epic = $epic; files = $files } | ConvertTo-Json -Compress
        if ($line -ne $last) { [Console]::Out.WriteLine($line); [Console]::Out.Flush(); $last = $line }
        Start-Sleep -Seconds 3
    }
} catch { exit 0 }
