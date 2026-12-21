#!/usr/bin/env python3
# Linux version of play.ps1: plays a .wav from the sounds folder (paplay, or aplay), or stops them with --stop.
import os, subprocess, sys
name = sys.argv[1] if len(sys.argv) > 1 else ''
if name == '--stop':
    subprocess.call(['pkill', '-x', 'paplay']); subprocess.call(['pkill', '-x', 'aplay']); sys.exit()
f = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sounds', os.path.basename(name))
if os.path.isfile(f) and f.lower().endswith('.wav'):
    for p in ('paplay', 'aplay'):
        try: sys.exit(subprocess.call([p, f]))
        except OSError: pass
