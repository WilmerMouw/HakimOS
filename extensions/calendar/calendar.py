#!/usr/bin/env python3
# Linux version of calendar.ps1: reads the ICS link from settings every 10 minutes. Repeating events (RRULE) are not expanded.
import datetime as dt, json, os, re, sys, time, urllib.request
HERE = os.path.dirname(os.path.abspath(__file__))
DAYS = ['zo', 'ma', 'di', 'wo', 'do', 'vr', 'za']
def url():
    try: return json.load(open(os.path.join(HERE, 'settings.json'))).get('ics_url') or ''
    except Exception: return ''
def out(o): sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
def parse(v):
    m = re.fullmatch(r'(\d{4})(\d{2})(\d{2})T(\d{2})(\d{2})(\d{2})(Z?)', v)
    if m:
        d = dt.datetime(*map(int, m.groups()[:6]))
        return d.replace(tzinfo=dt.timezone.utc).astimezone().replace(tzinfo=None) if m.group(7) else d
    m = re.fullmatch(r'(\d{4})(\d{2})(\d{2})', v)
    return dt.datetime(*map(int, m.groups())) if m else None
def fmt(e, now):
    d = e['when']
    day = 'Vandaag' if d.date() == now.date() else 'Morgen' if d.date() == (now + dt.timedelta(days=1)).date() else '%s %d' % (DAYS[(d.weekday() + 1) % 7], d.day)
    return '%s%s  %s' % (day, '' if e['allday'] else ' ' + d.strftime('%H:%M'), e['title'])
last, nxt = None, 0
try:
    while True:
        u = url()
        if u != last or time.time() >= nxt:
            last, nxt = u, time.time() + 600
            if not u: out({'next': 'Zet je ICS-link in de instellingen', 'upcoming': ''})
            else:
                try:
                    u = re.sub(r'^webcal', 'https', u)
                    raw = open(u, errors='replace').read() if os.path.exists(u) else urllib.request.urlopen(u, timeout=20).read().decode('utf-8', 'replace')
                    raw = re.sub(r'\r?\n[ \t]', '', raw); events = []
                    for blk in raw.split('BEGIN:VEVENT')[1:]:
                        s = re.search(r'(?m)^SUMMARY[^:]*:(.*)$', blk); t = re.search(r'(?m)^DTSTART[^:]*:(\S+)', blk)
                        if s and t and parse(t.group(1)): events.append({'when': parse(t.group(1)), 'title': s.group(1).strip(), 'allday': len(t.group(1)) == 8})
                    now = dt.datetime.now()
                    up = sorted([e for e in events if e['when'] >= dt.datetime.combine(now.date(), dt.time()) and e['when'] <= now + dt.timedelta(days=7) and (e['allday'] or e['when'] >= now)], key=lambda e: e['when'])[:4]
                    out({'next': fmt(up[0], now) if up else 'Geen afspraken de komende 7 dagen', 'upcoming': '\n'.join(fmt(e, now) for e in up)})
                except Exception:
                    out({'next': 'Agenda ophalen lukt niet', 'upcoming': ''}); nxt = time.time() + 60
        time.sleep(5)
except (BrokenPipeError, KeyboardInterrupt):
    pass
