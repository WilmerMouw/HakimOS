#!/usr/bin/env python3
# Linux version of music.ps1: reads what is playing through MPRIS (needs `playerctl`: sudo apt install playerctl).
import json, os, subprocess, sys, time
def pc(*a):
    try:
        return subprocess.check_output(['playerctl', *a], text=True, stderr=subprocess.DEVNULL).strip()
    except Exception:
        return None
def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
cover = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'cover.rgb565')
last = ''
try:
    while True:
        status = pc('status')
        if status:
            title, artist = pc('metadata', 'title') or '', pc('metadata', 'artist') or ''
            playing = 1 if status == 'Playing' else 0
            key = f'{title}|{artist}|{playing}'
        else:
            title, artist, playing, key = 'Niets aan het spelen', '', 0, 'none'
        if key != last:
            last = key
            try: os.remove(cover)   # no cover art on Linux yet
            except OSError: pass
            out({'title': title, 'artist': artist, 'playing': playing, 'stamp': int(time.time())})
        time.sleep(1)
except (BrokenPipeError, KeyboardInterrupt):
    pass
