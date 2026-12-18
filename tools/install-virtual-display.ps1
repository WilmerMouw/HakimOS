# Installs the open-source "Virtual Display Driver" (VirtualDrivers/Virtual-Display-Driver) so Windows gets a
# real extra monitor of 1280x800 that HakimOS can show on the tablet. Needs administrator rights (asks for them).
# Remove it again with:  pnputil /remove-device (Device Manager > Display adapters > "Virtual Display Driver")
$ErrorActionPreference = "Stop"
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell -Verb RunAs -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    return
}
$url = "https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/26.12.3/VirtualDisplayDriver-x64.Driver.Only.zip"
$tmp = Join-Path $env:TEMP "vdd-install"
Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory $tmp | Out-Null
Invoke-WebRequest $url -OutFile "$tmp\vdd.zip"
Expand-Archive "$tmp\vdd.zip" "$tmp\x"
foreach ($f in "MttVDD.dll", "MttVDD.cat") {
    $s = Get-AuthenticodeSignature "$tmp\x\$f"
    if ($s.Status -ne "Valid") { throw "$f heeft geen geldige handtekening ($($s.Status)). Gestopt." }
}
# the driver reads its settings from here; 1280x800 first so it matches the tablet
$cfg = "C:\VirtualDisplayDriver"
New-Item -ItemType Directory -Force $cfg | Out-Null
$xml = Get-Content "$tmp\x\vdd_settings.xml" -Raw
$res = "<resolutions>`r`n        <resolution><width>1280</width><height>800</height><refresh_rate>60</refresh_rate></resolution>"
$xml = $xml -replace "<resolutions>", $res
Set-Content "$cfg\vdd_settings.xml" $xml -Encoding UTF8
pnputil /add-driver "$tmp\x\MttVDD.inf" /install
& "$PSScriptRoot\add-root-device.ps1" -Inf "$tmp\x\MttVDD.inf"
Write-Host ""
Write-Host "KLAAR. Kijk in Windows bij Beeldscherminstellingen: er staat een extra scherm bij." -ForegroundColor Green
Read-Host "Druk op Enter om te sluiten"
