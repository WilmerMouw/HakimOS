param([string]$cmd)
$f = Join-Path $PSScriptRoot 'state.json'
$s = if (Test-Path $f) { Get-Content $f -Raw | ConvertFrom-Json } else { [pscustomobject]@{ mode = 'idle'; remaining = 0; endsAt = 0; running = $false } }
$now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
switch ($cmd) {
    'toggle' {
        if ($s.mode -eq 'idle') { $s.mode = 'work'; $s.remaining = 0; $s.running = $true; $s.endsAt = 0 }   # the loop fills in the length
        elseif ($s.running) { $s.remaining = [math]::Max(0, $s.endsAt - $now); $s.running = $false }
        else { $s.endsAt = $now + $s.remaining; $s.running = $true }
    }
    'reset' { $s.mode = 'idle'; $s.running = $false; $s.remaining = 0; $s.endsAt = 0 }
    'skip'  { if ($s.mode -ne 'idle') { $s.endsAt = $now; $s.running = $true } }
}
$s | ConvertTo-Json -Compress | Set-Content $f
