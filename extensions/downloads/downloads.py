#!/usr/bin/env python3
# Linux version of downloads.ps1: Steam's manifests and unfinished files in ~/Downloads, every 3 seconds.
import glob, json, os, re, sys, time
HOME = os.path.expanduser('~')
def steam_libs():
    libs = []
    for root in (f'{HOME}/.steam/steam', f'{HOME}/.local/share/Steam', f'{HOME}/.var/app/com.valvesoftware.Steam/.local/share/Steam'):
        if os.path.isdir(root + '/steamapps'):
            libs.append(root + '/steamapps')
            try: libs += [p + '/steamapps' for p in re.findall(r'"path"\s+"([^"]+)"', open(root + '/steamapps/libraryfolders.vdf').read())]
            except OSError: pass
    return list(dict.fromkeys(libs))
last = ''
try:
    while True:
        steam, pct = 'Geen downloads', -1
        for lib in steam_libs():
            for f in glob.glob(lib + '/appmanifest_*.acf'):
                try: t = open(f, errors='replace').read()
                except OSError: continue
                g = lambda k: (re.search(r'"%s"\s+"([^"]*)"' % k, t) or [None, '0'])[1]
                flags, need, got = int(g('StateFlags') or 0), float(g('BytesToDownload') or 0), float(g('BytesDownloaded') or 0)
                if flags & 1024 and need > 0 and got < need:
                    pct = int(100 * got / need); steam = '%s  %d%%' % (g('name'), pct)
        dl = f'{HOME}/Downloads'
        part = [f for f in glob.glob(dl + '/*') if f.endswith(('.crdownload', '.part', '.partial', '.download'))][:2]
        files = ', '.join('%s %d MB' % (os.path.splitext(os.path.basename(f))[0][:24], os.path.getsize(f) // 1048576) for f in part) or 'Geen downloads'
        line = json.dumps({'steam': steam, 'steam_pct': pct, 'epic': 'Geen downloads', 'files': files})
        if line != last:
            sys.stdout.write(line + '\n'); sys.stdout.flush(); last = line
        time.sleep(3)
except (BrokenPipeError, KeyboardInterrupt):
    pass
