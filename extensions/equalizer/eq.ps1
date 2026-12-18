# Switches the system-wide equalizer preset through Equalizer APO (free; https://sourceforge.net/projects/equalizerapo/).
# Windows itself has no equalizer, so this needs Equalizer APO to be installed (one-time, with its Configurator).
param([Parameter(Mandatory)][string]$Preset)
$dir = $env:EQ_CONFIG_DIR; if (-not $dir) { $dir = 'C:\Program Files\EqualizerAPO\config' }
if ($Preset -eq 'install') { Start-Process 'https://sourceforge.net/projects/equalizerapo/'; exit 0 }
if (-not (Test-Path (Join-Path $dir 'config.txt'))) { [Console]::Error.WriteLine('Equalizer APO niet gevonden'); exit 2 }
$p = @{
  flat    = @('Preamp: 0 dB')
  bass    = @('Preamp: -6 dB', 'Filter: ON LSC Fc 110 Hz Gain 7 dB Q 0.7')
  treble  = @('Preamp: -5 dB', 'Filter: ON HSC Fc 6000 Hz Gain 6 dB Q 0.7')
  vocal   = @('Preamp: -4 dB', 'Filter: ON PK Fc 250 Hz Gain -3 dB Q 1', 'Filter: ON PK Fc 2500 Hz Gain 4 dB Q 1', 'Filter: ON PK Fc 4500 Hz Gain 2 dB Q 1')
  gaming  = @('Preamp: -5 dB', 'Filter: ON LSC Fc 90 Hz Gain 4 dB Q 0.7', 'Filter: ON PK Fc 3000 Hz Gain 3 dB Q 1', 'Filter: ON HSC Fc 8000 Hz Gain 3 dB Q 0.7')
  night   = @('Preamp: -3 dB', 'Filter: ON LSC Fc 120 Hz Gain -6 dB Q 0.7', 'Filter: ON PK Fc 2500 Hz Gain 3 dB Q 1')
}
if (-not $p.ContainsKey($Preset)) { [Console]::Error.WriteLine("onbekende preset $Preset"); exit 3 }
$lines = @("# HakimOS preset: $Preset") + $p[$Preset]
[IO.File]::WriteAllLines((Join-Path $dir 'hakimos.txt'), $lines)
$cfg = Join-Path $dir 'config.txt'
if (-not ((Get-Content $cfg -ErrorAction SilentlyContinue) -match '^\s*Include:\s*hakimos\.txt')) { Add-Content $cfg "`r`nInclude: hakimos.txt" }
