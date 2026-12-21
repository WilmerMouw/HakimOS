#!/usr/bin/env python3
# Linux version of weather.ps1: fetches the weather every 10 minutes and prints one JSON line (Open-Meteo, or OpenWeatherMap with your own key).
import json, os, sys, time, urllib.parse, urllib.request
HERE = os.path.dirname(os.path.abspath(__file__))
CONDS = {0:'Helder',1:'Overwegend helder',2:'Half bewolkt',3:'Bewolkt',45:'Mist',48:'Rijpmist',51:'Lichte motregen',53:'Motregen',55:'Zware motregen',56:'Ijzel',57:'Ijzel',61:'Lichte regen',63:'Regen',65:'Zware regen',66:'Ijsregen',67:'Ijsregen',71:'Lichte sneeuw',73:'Sneeuw',75:'Zware sneeuw',77:'Sneeuwkorrels',80:'Lichte buien',81:'Buien',82:'Zware buien',85:'Sneeuwbuien',86:'Zware sneeuwbuien',95:'Onweer',96:'Onweer met hagel',99:'Onweer met hagel'}
DAYS = ['Zo','Ma','Di','Wo','Do','Vr','Za']
def setting(k, d):
    try:
        v = json.load(open(os.path.join(HERE, 'settings.json'))).get(k)
        return str(v) if v else d
    except Exception:
        return d
def get(url):
    with urllib.request.urlopen(url, timeout=20) as r:
        return json.load(r)
def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
def weekday(date):  # 'YYYY-MM-DD' -> Zo..Za
    t = time.strptime(date, '%Y-%m-%d'); return DAYS[(t.tm_wday + 1) % 7]
def owm(city, key):
    q = urllib.parse.quote(city)
    c = get(f'https://api.openweathermap.org/data/2.5/weather?q={q}&units=metric&lang=nl&appid={key}')
    i = int(c['weather'][0]['id'])
    code = 95 if 200 <= i < 300 else 53 if i < 400 else 63 if i < 600 else 73 if i < 700 else 45 if i < 800 else 0 if i == 800 else 1 if i == 801 else 2 if i == 802 else 3
    now = time.time(); day = 1 if c['sys']['sunrise'] <= now < c['sys']['sunset'] else 0
    fc = get(f'https://api.openweathermap.org/data/2.5/forecast?q={q}&units=metric&appid={key}')
    by = {}
    for e in fc['list']:
        by.setdefault(time.strftime('%Y-%m-%d', time.gmtime(e['dt'])), []).append(e['main'])
    f = []
    for d in sorted(by)[1:4]:
        f.append('%s %d/%d' % (weekday(d), round(max(m['temp_max'] for m in by[d])), round(min(m['temp_min'] for m in by[d]))))
    return {'city': c['name'], 'cond': c['weather'][0]['description'].title(), 'temp': '%d C' % round(c['main']['temp']), 'forecast': '   '.join(f), 'code': code, 'is_day': day, 'wind': round(c['wind']['speed'] * 3.6)}
def meteo(city):
    g = get('https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=nl' % urllib.parse.quote(city))
    if not g.get('results'):
        return {'city': city, 'cond': 'Plaats niet gevonden', 'temp': '-', 'forecast': '', 'code': 0, 'is_day': 1, 'wind': 0}
    p = g['results'][0]
    w = get('https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&current=temperature_2m,weather_code,wind_speed_10m,is_day&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=4' % (p['latitude'], p['longitude']))
    f = ['%s %d/%d' % (weekday(w['daily']['time'][i]), round(w['daily']['temperature_2m_max'][i]), round(w['daily']['temperature_2m_min'][i])) for i in range(1, 4)]
    code = int(w['current']['weather_code'])
    return {'city': p['name'], 'cond': CONDS.get(code, 'Onbekend'), 'temp': '%d C' % round(w['current']['temperature_2m']), 'forecast': '   '.join(f), 'code': code, 'is_day': int(w['current']['is_day']), 'wind': round(w['current']['wind_speed_10m'])}
last, nxt = '', 0
try:
    while True:
        city = setting('city', 'Amsterdam')
        if city != last or time.time() >= nxt:
            try:
                key = setting('api_key', '')
                out(owm(city, key) if key else meteo(city))
                last, nxt = city, time.time() + 600
            except Exception:
                last, nxt = city, time.time() + 60
        time.sleep(5)
except (BrokenPipeError, KeyboardInterrupt):
    pass
