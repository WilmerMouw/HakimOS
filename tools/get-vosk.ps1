# Speech recognition for the voice helper ("he Hakim"): Vosk (Apache 2.0) its small Dutch model and its small English model, 97 MB together.
# Puts them in build\vosk; install.ps1 copies them along. Works offline afterwards.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$dest = Join-Path $PSScriptRoot '..\build\vosk'
$files = @(
    @{ url = 'https://github.com/alphacep/vosk-api/releases/download/v0.3.45/vosk-win64-0.3.45.zip'; sha = 'f1dcc9cca460630f81ea8f71794f69c80bed6556d2a4e6237b5785e1d2dff34b'; to = 'lib' },
    @{ url = 'https://alphacephei.com/vosk/models/vosk-model-small-nl-0.22.zip'; sha = '039811c3b829de64e4f123a9f684a53784005b212a346ac0b899dc7efce2ed0a'; to = 'model' }
    @{ url = 'https://alphacephei.com/vosk/models/vosk-model-small-en-us-0.15.zip'; sha = '30f26242c4eb449f948e42cb302dd7a686cb29a3423a8367f99ff41780942498'; to = 'model-en' }
)
foreach ($f in $files) {
    $tmp = Join-Path $env:TEMP ("hakim-" + $f.to)
    Remove-Item $tmp, "$tmp.zip" -Recurse -Force -ErrorAction SilentlyContinue
    Invoke-WebRequest $f.url -OutFile "$tmp.zip" -UseBasicParsing
    if ((Get-FileHash "$tmp.zip" -Algorithm SHA256).Hash -ne $f.sha) { throw "verkeerd bestand: $($f.url)" }
    Expand-Archive "$tmp.zip" $tmp
    New-Item -ItemType Directory -Force (Join-Path $dest $f.to) | Out-Null
    Copy-Item (Join-Path (Get-ChildItem $tmp -Directory | Select-Object -First 1).FullName '*') (Join-Path $dest $f.to) -Recurse -Force
    Remove-Item $tmp, "$tmp.zip" -Recurse -Force
}
"klaar: $dest (draai nu install.ps1)"
