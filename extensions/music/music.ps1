# Reads what Windows is playing (Spotify, browser, ...): title, artist, state and cover art.
# The cover is saved as 128x128 RGB565 in cover.rgb565 for the tablet. Prints a JSON line when something changes.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime, System.Drawing
$M = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager, Windows.Media.Control, ContentType = WindowsRuntime]
$P = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties, Windows.Media.Control, ContentType = WindowsRuntime]
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
$asStream = [System.IO.WindowsRuntimeStreamExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsStreamForRead' -and $_.GetParameters().Count -eq 1 } | Select-Object -First 1
function Await($op, $type) { $t = $asTask.MakeGenericMethod($type).Invoke($null, @($op)); [void]$t.Wait(5000); $t.Result }
function Out-Line($o) { [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush() }
$file = Join-Path $PSScriptRoot 'cover.rgb565'

function Save-Cover($props) {
    try {
        if (-not $props.Thumbnail) { Remove-Item $file -ErrorAction SilentlyContinue; return }
        $ras = Await ($props.Thumbnail.OpenReadAsync()) ([Windows.Storage.Streams.IRandomAccessStreamWithContentType, Windows.Storage.Streams, ContentType = WindowsRuntime])
        $src = [System.Drawing.Image]::FromStream($asStream.Invoke($null, @($ras)))
        $bmp = New-Object System.Drawing.Bitmap 128, 128
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = 'HighQualityBicubic'
        $s = [math]::Min($src.Width, $src.Height)                       # centre square
        $g.DrawImage($src, (New-Object System.Drawing.Rectangle 0, 0, 128, 128), [int](($src.Width - $s) / 2), [int](($src.Height - $s) / 2), $s, $s, 'Pixel')
        $bytes = New-Object byte[] (128 * 128 * 2); $i = 0
        for ($y = 0; $y -lt 128; $y++) { for ($x = 0; $x -lt 128; $x++) {
            $c = $bmp.GetPixel($x, $y)
            $v = (($c.R -band 0xF8) -shl 8) -bor (($c.G -band 0xFC) -shl 3) -bor ($c.B -shr 3)
            $bytes[$i++] = $v -band 255; $bytes[$i++] = $v -shr 8
        } }
        [System.IO.File]::WriteAllBytes($file + '.tmp', $bytes); Move-Item -Force ($file + '.tmp') $file
        $g.Dispose(); $bmp.Dispose(); $src.Dispose()
    } catch { Remove-Item $file -ErrorAction SilentlyContinue }
}

$last = ''
try {
    $mgr = Await ($M::RequestAsync()) $M
    while ($true) {
        $s = $mgr.GetCurrentSession()
        if ($s) {
            $props = Await ($s.TryGetMediaPropertiesAsync()) $P
            $playing = [int]($s.GetPlaybackInfo().PlaybackStatus -eq 'Playing')
            $key = "$($props.Title)|$($props.Artist)|$playing"
            if ($key -ne $last) {
                if (($last -split '\|')[0, 1] -join '|' -ne "$($props.Title)|$($props.Artist)") { Save-Cover $props }
                $last = $key
                Out-Line ([ordered]@{ title = [string]$props.Title; artist = [string]$props.Artist; playing = $playing; stamp = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() })
            }
        } elseif ($last -ne 'none') {
            $last = 'none'; Remove-Item $file -ErrorAction SilentlyContinue
            Out-Line ([ordered]@{ title = 'Niets aan het spelen'; artist = ''; playing = 0; stamp = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() })
        }
        Start-Sleep -Milliseconds 1000
    }
} catch { exit 0 }
