param([string]$name)
# For every entry: start the program (if it is not running yet), wait for its window, put it on the monitor.
# monitor: 1 = first screen. left/top/width/height are fractions (0..1) of that screen, or set "maximize": true.
$ErrorActionPreference = 'SilentlyContinue'
Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System; using System.Runtime.InteropServices;
public class W { [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);
                 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c); }
'@
$layout = (Get-Content (Join-Path $PSScriptRoot 'layout.json') -Raw | ConvertFrom-Json).$name
if (-not $layout) { exit 1 }
$screens = [System.Windows.Forms.Screen]::AllScreens
foreach ($e in $layout) {
    $base = [IO.Path]::GetFileNameWithoutExtension($e.exe)
    $before = @(Get-Process $base | ForEach-Object { $_.Id })
    $p = Start-Process $e.exe -PassThru
    $win = $null
    for ($i = 0; $i -lt 40 -and -not $win; $i++) {
        Start-Sleep -Milliseconds 250
        $win = Get-Process $base | Where-Object { $_.MainWindowHandle -ne 0 } | Sort-Object { $before -contains $_.Id } | Select-Object -First 1
    }
    if (-not $win) { continue }
    $idx = [math]::Min([math]::Max([int]$e.monitor, 1), $screens.Count) - 1
    $a = $screens[$idx].WorkingArea
    [W]::ShowWindow($win.MainWindowHandle, 9) | Out-Null
    if ($e.maximize) { [W]::SetWindowPos($win.MainWindowHandle, [IntPtr]::Zero, $a.X, $a.Y, $a.Width, $a.Height, 0x40) | Out-Null; [W]::ShowWindow($win.MainWindowHandle, 3) | Out-Null }
    else { [W]::SetWindowPos($win.MainWindowHandle, [IntPtr]::Zero, [int]($a.X + $a.Width * $e.left), [int]($a.Y + $a.Height * $e.top), [int]($a.Width * $e.width), [int]($a.Height * $e.height), 0x40) | Out-Null }
}
