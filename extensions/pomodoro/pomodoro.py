#!/usr/bin/env python3
# Linux version of pomodoro.ps1 (state in state.json, daily count in stats.json).
import json, os, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
SF, STF, CF = (os.path.join(HERE, n) for n in ('state.json', 'stats.json', 'settings.json'))
def num(k, d):
    try:
        v = float(json.load(open(CF)).get(k))
        if v >= 1: return v
    except Exception: pass
    return d
def get_state():
    try: return json.load(open(SF))
    except Exception: return {'mode': 'idle', 'remaining': 0, 'endsAt': 0, 'running': False}
def save(s): json.dump(s, open(SF, 'w'))
def sessions():
    try:
        x = json.load(open(STF))
        if x.get('date') == time.strftime('%Y-%m-%d'): return int(x['count'])
    except Exception: pass
    return 0
def add_session(): json.dump({'date': time.strftime('%Y-%m-%d'), 'count': sessions() + 1}, open(STF, 'w'))
def beep():
    for cmd in (['canberra-gtk-play', '-i', 'complete'], ['paplay', '/usr/share/sounds/freedesktop/stereo/complete.oga']):
        try: subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); return
        except OSError: pass
last = ''
try:
    while True:
        s = get_state(); now = int(time.time())
        work, brk = num('work_min', 25) * 60, num('break_min', 5) * 60
        if s['mode'] != 'idle' and s['running'] and s['endsAt'] == 0:
            s['endsAt'] = now + (work if s['mode'] == 'work' else brk); save(s)
        if s['mode'] != 'idle' and s['running'] and now >= s['endsAt']:
            if s['mode'] == 'work': add_session(); s['mode'] = 'break'; n = brk
            else: s['mode'] = 'work'; n = work
            s['endsAt'] = now + n; save(s); beep()
        total = brk if s['mode'] == 'break' else work
        left = work if s['mode'] == 'idle' else max(0, s['endsAt'] - now) if s['running'] else s['remaining']
        name = {'work': 'Focus', 'break': 'Pauze'}.get(s['mode'], 'Klaar')
        if s['mode'] != 'idle' and not s['running']: name += ' (pauze)'
        line = json.dumps({'display': '%s  %02d:%02d' % (name, left // 60, left % 60), 'progress': int(100 * (1 - left / total)), 'mode': s['mode'], 'sessions': str(sessions())})
        if line != last:
            sys.stdout.write(line + '\n'); sys.stdout.flush(); last = line
        time.sleep(0.5)
except (BrokenPipeError, KeyboardInterrupt):
    pass
