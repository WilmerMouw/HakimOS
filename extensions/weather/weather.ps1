# Fetches the weather every 10 minutes (or right away when the city setting changes) and prints one JSON line.
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$conds = @{0='Helder';1='Overwegend helder';2='Half bewolkt';3='Bewolkt';45='Mist';48='Rijpmist';51='Lichte motregen';53='Motregen';55='Zware motregen';56='Ijzel';57='Ijzel';61='Lichte regen';63='Regen';65='Zware regen';66='Ijsregen';67='Ijsregen';71='Lichte sneeuw';73='Sneeuw';75='Zware sneeuw';77='Sneeuwkorrels';80='Lichte buien';81='Buien';82='Zware buien';85='Sneeuwbuien';86='Zware sneeuwbuien';95='Onweer';96='Onweer met hagel';99='Onweer met hagel'}
$days = @('Zo','Ma','Di','Wo','Do','Vr','Za')
function Get-Setting($k, $d) { $f = Join-Path $PSScriptRoot 'settings.json'; if (Test-Path $f) { try { $c = (Get-Content $f -Raw | ConvertFrom-Json).$k; if ($c) { return [string]$c } } catch {} }; $d }
function Get-City { Get-Setting 'city' 'Amsterdam' }
# Optional own key from openweathermap.org; without it the free Open-Meteo is used.
function Get-Owm($city, $key) {
    $q = [uri]::EscapeDataString($city)
    $c = Invoke-RestMethod -UseBasicParsing "https://api.openweathermap.org/data/2.5/weather?q=$q&units=metric&lang=nl&appid=$key"
    $id = [int]$c.weather[0].id
    $code = if ($id -ge 200 -and $id -lt 300) { 95 } elseif ($id -lt 400) { 53 } elseif ($id -lt 600) { 63 } elseif ($id -lt 700) { 73 } elseif ($id -lt 800) { 45 } elseif ($id -eq 800) { 0 } elseif ($id -eq 801) { 1 } elseif ($id -eq 802) { 2 } else { 3 }
    $now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    $day = if ($now -ge $c.sys.sunrise -and $now -lt $c.sys.sunset) { 1 } else { 0 }
    $fc = Invoke-RestMethod -UseBasicParsing "https://api.openweathermap.org/data/2.5/forecast?q=$q&units=metric&appid=$key"
    $by = $fc.list | Group-Object { ([DateTimeOffset]::FromUnixTimeSeconds($_.dt).UtcDateTime).Date } | Select-Object -Skip 1 -First 3
    $f = foreach ($g in $by) { $d = [DateTime]$g.Name; '{0} {1}/{2}' -f $days[[int]$d.DayOfWeek], [math]::Round(($g.Group.main.temp_max | Measure-Object -Maximum).Maximum), [math]::Round(($g.Group.main.temp_min | Measure-Object -Minimum).Minimum) }
    [ordered]@{ city = $c.name; cond = (Get-Culture).TextInfo.ToTitleCase([string]$c.weather[0].description); temp = ('{0} C' -f [math]::Round($c.main.temp)); forecast = ($f -join '   '); code = $code; is_day = $day; wind = [math]::Round($c.wind.speed * 3.6) }
}
function Out-Line($o) { [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush() }
$lastCity = ''; $next = [DateTime]::MinValue
try {
    while ($true) {
        $city = Get-City
        if ($city -ne $lastCity -or [DateTime]::UtcNow -ge $next) {
            try {
                $key = Get-Setting 'api_key' ''
                if ($key) { Out-Line (Get-Owm $city $key); $lastCity = $city; $next = [DateTime]::UtcNow.AddMinutes(10); continue }
                $g = Invoke-RestMethod -UseBasicParsing "https://geocoding-api.open-meteo.com/v1/search?name=$([uri]::EscapeDataString($city))&count=1&language=nl"
                if (-not $g.results) { Out-Line ([ordered]@{ city = $city; cond = 'Plaats niet gevonden'; temp = '-'; forecast = ''; code = 0; is_day = 1; wind = 0 }) }
                else {
                    $p = $g.results[0]
                    $w = Invoke-RestMethod -UseBasicParsing "https://api.open-meteo.com/v1/forecast?latitude=$($p.latitude)&longitude=$($p.longitude)&current=temperature_2m,weather_code,wind_speed_10m,is_day&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=4"
                    $f = for ($i = 1; $i -lt 4; $i++) { $d = [DateTime]::Parse($w.daily.time[$i]); '{0} {1}/{2}' -f $days[[int]$d.DayOfWeek], [math]::Round($w.daily.temperature_2m_max[$i]), [math]::Round($w.daily.temperature_2m_min[$i]) }
                    $code = [int]$w.current.weather_code
                    $cond = $conds[$code]; if (-not $cond) { $cond = 'Onbekend' }
                    Out-Line ([ordered]@{ city = $p.name; cond = $cond; temp = ('{0} C' -f [math]::Round($w.current.temperature_2m)); forecast = ($f -join '   '); code = $code; is_day = [int]$w.current.is_day; wind = [math]::Round($w.current.wind_speed_10m) })
                }
                $lastCity = $city; $next = [DateTime]::UtcNow.AddMinutes(10)
            } catch { $next = [DateTime]::UtcNow.AddMinutes(1); $lastCity = $city }
        }
        Start-Sleep -Seconds 5
    }
} catch { exit 0 }
