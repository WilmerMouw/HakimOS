# Prints one JSON line every 2 seconds. HakimOS starts this only while a PC Monitor widget is on a tab.
$ErrorActionPreference = 'Stop'
$nv = Get-Command nvidia-smi -ErrorAction SilentlyContinue
function Get-Bytes {
    $r = 0; $s = 0
    foreach ($n in [Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces()) {
        if ($n.OperationalStatus -eq 'Up' -and $n.NetworkInterfaceType -ne 'Loopback') {
            $st = $n.GetIPv4Statistics(); $r += $st.BytesReceived; $s += $st.BytesSent
        }
    }
    [pscustomobject]@{ r = $r; s = $s; t = [DateTime]::UtcNow }
}
$last = Get-Bytes
try {
    while ($true) {
        $os = Get-CimInstance Win32_OperatingSystem
        $ram = [math]::Round(100 * (1 - $os.FreePhysicalMemory / $os.TotalVisibleMemorySize))
        $cpu = [int](Get-CimInstance Win32_Processor | Measure-Object LoadPercentage -Average).Average
        $d = Get-PSDrive C
        $disk = [math]::Round(100 * $d.Used / ($d.Used + $d.Free))
        $now = Get-Bytes
        $dt = [math]::Max(0.1, ($now.t - $last.t).TotalSeconds)
        $down = ($now.r - $last.r) / $dt / 1MB; $up = ($now.s - $last.s) / $dt / 1MB
        $last = $now
        $o = [ordered]@{ cpu = $cpu; ram = $ram; disk = $disk; net = ('Down {0:N1}  Up {1:N1} MB/s' -f $down, $up); net_down = [int][math]::Round($down * 8); net_up = [int][math]::Round($up * 8) }
        if ($nv) {
            $g = (& nvidia-smi --query-gpu=utilization.gpu,temperature.gpu --format=csv,noheader,nounits) -split ','
            $o.gpu = [int]$g[0]; $o.gpu_temp = [int]$g[1]
        }
        [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush()
        Start-Sleep -Seconds 2
    }
} catch { exit 0 }   # stdout closed: the agent is gone
