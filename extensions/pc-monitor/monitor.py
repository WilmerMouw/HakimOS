#!/usr/bin/env python3
# Linux version of monitor.ps1: one JSON line every 2 seconds (cpu, ram, disk, network, NVIDIA gpu if nvidia-smi exists).
import json, os, shutil, subprocess, sys, time
def cpu_times():
    v = [int(x) for x in open('/proc/stat').readline().split()[1:]]
    return sum(v), v[3] + v[4]
def net_bytes():
    r = s = 0
    for line in open('/proc/net/dev').read().splitlines()[2:]:
        name, data = line.split(':'); name = name.strip(); f = data.split()
        if name != 'lo': r += int(f[0]); s += int(f[8])
    return r, s
nv = shutil.which('nvidia-smi')
t0, i0 = cpu_times(); n0 = net_bytes(); tm = time.time()
try:
    while True:
        time.sleep(2)
        t1, i1 = cpu_times(); n1 = net_bytes(); now = time.time(); dt = max(0.1, now - tm)
        cpu = round(100 * (1 - (i1 - i0) / max(1, t1 - t0)))
        mem = {l.split(':')[0]: int(l.split()[1]) for l in open('/proc/meminfo')}
        ram = round(100 * (1 - mem['MemAvailable'] / mem['MemTotal']))
        d = shutil.disk_usage('/'); disk = round(100 * d.used / d.total)
        down = (n1[0] - n0[0]) / dt / 1048576; up = (n1[1] - n0[1]) / dt / 1048576
        o = {'cpu': cpu, 'ram': ram, 'disk': disk, 'net': 'Down %.1f  Up %.1f MB/s' % (down, up), 'net_down': round(down * 8), 'net_up': round(up * 8)}
        if nv:
            try:
                g = subprocess.check_output([nv, '--query-gpu=utilization.gpu,temperature.gpu', '--format=csv,noheader,nounits'], text=True).split(',')
                o['gpu'] = int(g[0]); o['gpu_temp'] = int(g[1])
            except Exception:
                pass
        sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
        t0, i0, n0, tm = t1, i1, n1, now
except (BrokenPipeError, KeyboardInterrupt):
    pass
