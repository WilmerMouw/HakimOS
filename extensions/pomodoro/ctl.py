#!/usr/bin/env python3
import json, os, sys, time
f = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'state.json')
try: s = json.load(open(f))
except Exception: s = {'mode': 'idle', 'remaining': 0, 'endsAt': 0, 'running': False}
now = int(time.time()); cmd = sys.argv[1] if len(sys.argv) > 1 else ''
if cmd == 'toggle':
    if s['mode'] == 'idle': s.update(mode='work', remaining=0, running=True, endsAt=0)
    elif s['running']: s.update(remaining=max(0, s['endsAt'] - now), running=False)
    else: s.update(endsAt=now + s['remaining'], running=True)
elif cmd == 'reset': s.update(mode='idle', running=False, remaining=0, endsAt=0)
elif cmd == 'skip' and s['mode'] != 'idle': s.update(endsAt=now, running=True)
json.dump(s, open(f, 'w'))
