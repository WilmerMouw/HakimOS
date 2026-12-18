param([string]$name)
if ($name -eq '--stop') {
    Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" | Where-Object { $_.CommandLine -match 'play\.ps1' -and $_.ProcessId -ne $PID } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
    exit
}
$f = Join-Path (Join-Path $PSScriptRoot 'sounds') $name
if ((Test-Path $f) -and $f.ToLower().EndsWith('.wav')) { (New-Object Media.SoundPlayer $f).PlaySync() }
