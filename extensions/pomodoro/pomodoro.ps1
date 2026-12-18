# Prints the timer state once per second while it changes. State lives in state.json, stats in stats.json.
$ErrorActionPreference = 'Stop'
$sf = Join-Path $PSScriptRoot 'state.json'; $stf = Join-Path $PSScriptRoot 'stats.json'; $cf = Join-Path $PSScriptRoot 'settings.json'
function Get-Num($k, $d) { try { $v = [double](Get-Content $cf -Raw | ConvertFrom-Json).$k; if ($v -ge 1) { return $v } } catch {}; $d }
function Get-State { if (Test-Path $sf) { try { return Get-Content $sf -Raw | ConvertFrom-Json } catch {} }; [pscustomobject]@{ mode = 'idle'; remaining = 0; endsAt = 0; running = $false } }
function Save-State($s) { $s | ConvertTo-Json -Compress | Set-Content $sf }
function Get-Sessions { $d = (Get-Date).ToString('yyyy-MM-dd'); if (Test-Path $stf) { try { $x = Get-Content $stf -Raw | ConvertFrom-Json; if ($x.date -eq $d) { return [int]$x.count } } catch {} }; 0 }
function Add-Session { $d = (Get-Date).ToString('yyyy-MM-dd'); @{ date = $d; count = (Get-Sessions) + 1 } | ConvertTo-Json -Compress | Set-Content $stf }
$last = ''
try {
    while ($true) {
        $s = Get-State; $now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
        $work = (Get-Num 'work_min' 25) * 60; $brk = (Get-Num 'break_min' 5) * 60
        if ($s.mode -ne 'idle' -and $s.running -and $s.endsAt -eq 0) { $s.endsAt = $now + $(if ($s.mode -eq 'work') { $work } else { $brk }); Save-State $s }
        if ($s.mode -ne 'idle' -and $s.running -and $now -ge $s.endsAt) {
            if ($s.mode -eq 'work') { Add-Session; $s.mode = 'break'; $len = $brk } else { $s.mode = 'work'; $len = $work }
            $s.endsAt = $now + $len; Save-State $s
            [Console]::Beep(880, 250); [Console]::Beep(1175, 250); [Console]::Beep(1568, 400)
        }
        $total = if ($s.mode -eq 'break') { $brk } else { $work }
        $left = if ($s.mode -eq 'idle') { $work } elseif ($s.running) { [math]::Max(0, $s.endsAt - $now) } else { $s.remaining }
        $name = switch ($s.mode) { 'work' { 'Focus' } 'break' { 'Pauze' } default { 'Klaar' } }
        if ($s.mode -ne 'idle' -and -not $s.running) { $name += ' (pauze)' }
        $line = [ordered]@{ display = ('{0}  {1:00}:{2:00}' -f $name, [math]::Floor($left / 60), ($left % 60)); progress = [int](100 * (1 - $left / $total)); mode = $s.mode; sessions = ('{0}' -f (Get-Sessions)) } | ConvertTo-Json -Compress
        if ($line -ne $last) { [Console]::Out.WriteLine($line); [Console]::Out.Flush(); $last = $line }
        Start-Sleep -Milliseconds 500
    }
} catch { exit 0 }
