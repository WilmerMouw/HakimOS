# Fetches aircraft around the chosen point every 8 seconds and prints one JSON line.
# Only runs while the map tab is open on the tablet (manifest: lazy).
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
function Get-Setting($k, $d) { $f = Join-Path $PSScriptRoot 'settings.json'; if (Test-Path $f) { try { $v = (Get-Content $f -Raw | ConvertFrom-Json).$k; if ($null -ne $v -and "$v" -ne '') { return [double]$v } } catch {} }; $d }
function Out-Line($o) { [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush() }
$ci = [Globalization.CultureInfo]::InvariantCulture
try {
    while ($true) {
        $lat = [math]::Max([double]-85, [math]::Min([double]85, (Get-Setting 'lat' 52.3))); $lon = Get-Setting 'lon' 4.8
        $r = [math]::Max(10, [math]::Min(250, [int](Get-Setting 'radius' 150)))
        try {
            $url = 'https://opendata.adsb.fi/api/v2/lat/{0}/lon/{1}/dist/{2}' -f $lat.ToString($ci), $lon.ToString($ci), $r
            $d = Invoke-RestMethod -UseBasicParsing -TimeoutSec 15 $url
            $list = @($d.aircraft | Where-Object { $null -ne $_.lat -and $null -ne $_.lon } | Select-Object -First 300 | ForEach-Object {
                $t = if ($null -ne $_.track) { [int]$_.track } else { -1 }
                '{0},{1},{2}' -f ([math]::Round($_.lat, 2)).ToString($ci), ([math]::Round($_.lon, 2)).ToString($ci), $t
            })
            Out-Line ([ordered]@{ lat = $lat; lon = $lon; r = $r; count = $list.Count; planes = ($list -join ';'); status = 'ok' })
        } catch {
            Out-Line ([ordered]@{ lat = $lat; lon = $lon; r = $r; count = 0; planes = ''; status = 'geen verbinding' })
        }
        Start-Sleep -Seconds 8
    }
} catch { exit 0 }
