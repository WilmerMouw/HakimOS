# Reads the ICS link from settings every 10 minutes (or when it changes). Repeating events (RRULE) are not expanded.
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$days = @('zo', 'ma', 'di', 'wo', 'do', 'vr', 'za')
function Out-Line($o) { [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush() }
function Get-Url { $f = Join-Path $PSScriptRoot 'settings.json'; if (Test-Path $f) { try { return ((Get-Content $f -Raw | ConvertFrom-Json).ics_url) } catch {} }; '' }
function Parse-Time($v) {
    if ($v -match '^(\d{4})(\d{2})(\d{2})T(\d{2})(\d{2})(\d{2})(Z?)$') { $d = [DateTime]::new([int]$Matches[1], [int]$Matches[2], [int]$Matches[3], [int]$Matches[4], [int]$Matches[5], [int]$Matches[6]); if ($Matches[7]) { return [DateTime]::SpecifyKind($d, 'Utc').ToLocalTime() }; return $d }
    if ($v -match '^(\d{4})(\d{2})(\d{2})$') { return [DateTime]::new([int]$Matches[1], [int]$Matches[2], [int]$Matches[3]) }
    $null
}
$lastUrl = $null; $next = [DateTime]::MinValue
try {
    while ($true) {
        $url = Get-Url
        if ($url -ne $lastUrl -or [DateTime]::UtcNow -ge $next) {
            $lastUrl = $url; $next = [DateTime]::UtcNow.AddMinutes(10)
            if (-not $url) { Out-Line ([ordered]@{ next = 'Zet je ICS-link in de instellingen'; upcoming = '' }) }
            else {
                try {
                    $u = $url -replace '^webcal', 'https'
                    $raw = if (Test-Path $u) { Get-Content $u -Raw } else { (Invoke-WebRequest -UseBasicParsing $u).Content }
                    $raw = $raw -replace "`r?`n[ `t]", ''
                    $events = foreach ($blk in ($raw -split 'BEGIN:VEVENT')[1..9999]) {
                        if (-not $blk) { continue }
                        $s = [regex]::Match($blk, '(?m)^SUMMARY[^:]*:(.*)$').Groups[1].Value.Trim()
                        $t = [regex]::Match($blk, '(?m)^DTSTART[^:]*:(\S+)').Groups[1].Value
                        $d = Parse-Time $t
                        if ($d -and $s) { [pscustomobject]@{ when = $d; title = $s; allday = ($t.Length -eq 8) } }
                    }
                    $now = Get-Date
                    $up = $events | Where-Object { $_.when -ge $now.Date -and $_.when -le $now.AddDays(7) -and ($_.allday -or $_.when -ge $now) } | Sort-Object when | Select-Object -First 4
                    $fmt = { param($e) $day = if ($e.when.Date -eq $now.Date) { 'Vandaag' } elseif ($e.when.Date -eq $now.Date.AddDays(1)) { 'Morgen' } else { $days[[int]$e.when.DayOfWeek] + ' ' + $e.when.Day }; $tm = if ($e.allday) { '' } else { ' ' + $e.when.ToString('HH:mm') }; "$day$tm  $($e.title)" }
                    $n = if ($up) { & $fmt $up[0] } else { 'Geen afspraken de komende 7 dagen' }
                    Out-Line ([ordered]@{ next = $n; upcoming = (($up | ForEach-Object { & $fmt $_ }) -join "`n") })
                } catch { Out-Line ([ordered]@{ next = 'Agenda ophalen lukt niet'; upcoming = '' }); $next = [DateTime]::UtcNow.AddMinutes(1) }
            }
        }
        Start-Sleep -Seconds 5
    }
} catch { exit 0 }
