# Installs tabdeck for the current user: program files, autostart at login, Studio shortcut on the desktop.
# Remove again: delete "tabdeck.lnk" from shell:startup, "HakimOS Studio.lnk" from the desktop, and the folder.
$ErrorActionPreference = 'Stop'
$src  = $PSScriptRoot
$dest = Join-Path $env:USERPROFILE 'tabdeck'

Get-Process tabdeck-agent, tabdeck-shell -ErrorAction SilentlyContinue | Stop-Process
Get-Process adb -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$src\*" -or $_.Path -like "$dest\*" } | Stop-Process
Start-Sleep 1

New-Item -ItemType Directory -Force "$dest\bin", "$dest\profiles", "$dest\extensions" | Out-Null
Copy-Item "$src\build\tabdeck-agent.exe" "$dest\bin\" -Force
Copy-Item "$src\build\platform-tools" "$dest\bin\" -Recurse -Force
# Bundled extensions; ones installed later from Studio are left alone.
Copy-Item "$src\extensions\*" "$dest\extensions\" -Recurse -Force
# Extension registry (the store in Studio falls back to this copy when GitHub cannot be reached).
New-Item -ItemType Directory -Force "$dest\registry" | Out-Null
Copy-Item "$src\registry\*" "$dest\registry\" -Recurse -Force
# Speech recognition for the voice helper, if tools\get-vosk.ps1 fetched it.
if (Test-Path "$src\build\vosk\lib\libvosk.dll") {
    New-Item -ItemType Directory -Force "$dest\vosk" | Out-Null
    Copy-Item "$src\build\vosk\*" "$dest\vosk\" -Recurse -Force
}
# Never overwrite a layout that is already installed.
if (-not (Test-Path "$dest\profiles\default.json")) { Copy-Item "$src\profiles\default.json" "$dest\profiles\" }

$conhost = "$env:SystemRoot\System32\conhost.exe"
$sh = New-Object -ComObject WScript.Shell
function New-TabdeckLink($path, $arguments) {
    $l = $sh.CreateShortcut($path)
    $l.TargetPath = $conhost
    $l.Arguments = $arguments
    $l.WorkingDirectory = "$dest\bin"
    $l.WindowStyle = 7
    $l.Save()
}
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) 'tabdeck.lnk'
$studio  = Join-Path ([Environment]::GetFolderPath('Desktop')) 'HakimOS Studio.lnk'
New-TabdeckLink $startup "--headless `"$dest\bin\tabdeck-agent.exe`""
New-TabdeckLink $studio  "--headless `"$dest\bin\tabdeck-agent.exe`" --studio"

Invoke-Item $startup
Start-Sleep 10
"autostart:  $startup  ($(Test-Path $startup))"
"snelkoppeling: $studio  ($(Test-Path $studio))"
Get-Process tabdeck-agent -ErrorAction SilentlyContinue | ForEach-Object { "agent draait vanaf: $($_.Path)" }
$out = & "$dest\bin\platform-tools\adb.exe" shell 'grep -qE ":2253 01" /proc/net/tcp && echo VERBONDEN || echo niet verbonden'
"tablet: $out"
