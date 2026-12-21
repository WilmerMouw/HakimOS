#!/usr/bin/env python3
# Linux version of map.ps1: aircraft around a point, every 8 seconds, one JSON line.
import json, os, sys, time, urllib.request
HERE = os.path.dirname(os.path.abspath(__file__))
def setting(k, d):
    try:
        v = json.load(open(os.path.join(HERE, 'settings.json'))).get(k)
        return float(v) if v not in (None, '') else d
    except Exception:
        return d
def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
try:
    while True:
        lat = max(-85.0, min(85.0, setting('lat', 52.3))); lon = setting('lon', 4.8); r = max(10, min(250, int(setting('radius', 150))))
        try:
            with urllib.request.urlopen(f'https://opendata.adsb.fi/api/v2/lat/{lat}/lon/{lon}/dist/{r}', timeout=15) as resp:
                d = json.load(resp)
            planes = ['%.2f,%.2f,%d' % (a['lat'], a['lon'], int(a['track']) if a.get('track') is not None else -1) for a in d.get('aircraft', []) if a.get('lat') is not None and a.get('lon') is not None][:300]
            out({'lat': lat, 'lon': lon, 'r': r, 'count': len(planes), 'planes': ';'.join(planes), 'status': 'ok'})
        except Exception:
            out({'lat': lat, 'lon': lon, 'r': r, 'count': 0, 'planes': '', 'status': 'geen verbinding'})
        time.sleep(8)
except (BrokenPipeError, KeyboardInterrupt):
    pass
